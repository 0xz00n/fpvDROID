package com.fpvdroid.app

import android.media.MediaCodecInfo
import android.media.MediaCodecList
import android.media.MediaFormat
import java.math.BigDecimal

internal const val DEFAULT_DVR_BITRATE = 6_000_000

enum class DvrQuality(val title: String) {
    SPACE_SAVING("Low"), BALANCED("Balanced"), BEST("Best"), CUSTOM("Custom bitrate")
}

/** Snapshot at clip start. Resolve against the actual output size, including a fallback on another feed.
 * Only Custom fixes the same number of bits per second across all resolutions. */
data class DvrBitrate(val quality: DvrQuality, val custom: Int) {
    fun target(size: DvrResolution): Int = when (quality) {
        DvrQuality.SPACE_SAVING -> size.balanced * 2 / 3
        DvrQuality.BALANCED -> size.balanced
        DvrQuality.BEST -> size.balanced * 3 / 2
        DvrQuality.CUSTOM -> custom
    }
}

internal fun bitrateMbps(bits: Int): String = BigDecimal.valueOf(bits.toLong(), 6).stripTrailingZeros().toPlainString()

/** Store bits/s exactly as required by MediaFormat. Decimal Mb/s is only the user-facing unit. */
internal fun parseBitrateMbps(text: String): Int? {
    val decimal = text.trim().replace(',', '.')
    if (decimal.any { it !in '0'..'9' && it != '.' }) return null
    return try {
        decimal.toBigDecimalOrNull()?.movePointRight(6)?.intValueExact()?.takeIf { it > 0 }
    } catch (_: ArithmeticException) { null }
}

/** Square-pixel MP4 dimensions. The decoder and its strip queue always keep their original dimensions. */
enum class DvrResolution(val title: String, private val lines: Int, val balanced: Int) {
    DEFAULT("Default", 0, DEFAULT_DVR_BITRATE), P720("720p", 720, 7_500_000),
    P1080("1080p", 1080, 12_000_000), P1440("1440p", 1440, 24_000_000);

    fun output(pal: Boolean, wide: Boolean): DvrFormat {
        val h = if (lines > 0) lines else if (pal) 576 else if (wide) 540 else 480
        return DvrFormat(if (wide) h * 16 / 9 else h * 4 / 3, h, if (pal) 50 else 60)
    }

    companion object {
        /** Before lock, offer sizes usable with either standard. Once locked, a PAL-only or NTSC-only
         * hardware mode becomes available. The menu and recorder share the same list of supported formats. */
        fun supported(formats: Map<DvrFormat, List<DvrEncoder>>, pal: Boolean?, wide: Boolean, bitrate: DvrBitrate) = entries.filter { size ->
            val target = bitrate.target(size)
            fun canEncode(isPal: Boolean) = formats[size.output(isPal, wide)].orEmpty().any { target in it.bitrates }
            (pal == true || canEncode(false)) && (pal == false || canEncode(true))
        }
    }
}

data class DvrFormat(val width: Int, val height: Int, val fps: Int) {
    internal fun avc(bitrate: Int? = null) = MediaFormat.createVideoFormat(MediaFormat.MIMETYPE_VIDEO_AVC, width, height).apply {
        setInteger(MediaFormat.KEY_COLOR_FORMAT, MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface)
        if (bitrate != null) setInteger(MediaFormat.KEY_BIT_RATE, bitrate)
        setInteger(MediaFormat.KEY_FRAME_RATE, fps)
        setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, 1)
        setInteger(MediaFormat.KEY_MAX_B_FRAMES, 0)
    }
}

data class DvrEncoder(val name: String, val bitrates: IntRange)

/** Discover size, cadence and surface-input support once on a worker. Keep each encoder's bitrate range
 * separately: another codec on the same phone can support the same picture at a different rate. */
internal object DvrEncoders {
    val byFormat: Map<DvrFormat, List<DvrEncoder>> by lazy {
        val mime = MediaFormat.MIMETYPE_VIDEO_AVC
        val encoders = MediaCodecList(MediaCodecList.REGULAR_CODECS).codecInfos.mapNotNull { codec ->
            if (!codec.isEncoder || !codec.isHardwareAccelerated || mime !in codec.supportedTypes) return@mapNotNull null
            val caps = codec.getCapabilitiesForType(mime)
            if (MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface in caps.colorFormats) codec.name to caps else null
        }
        buildMap {
            for (wide in listOf(false, true)) for (pal in listOf(false, true)) for (size in DvrResolution.entries) {
                val output = size.output(pal, wide)
                val format = output.avc()
                val matching = encoders.mapNotNull { (name, caps) ->
                    val video = caps.videoCapabilities ?: return@mapNotNull null
                    if (video.areSizeAndRateSupported(output.width, output.height, output.fps.toDouble()) &&
                        caps.isFormatSupported(format)) {
                        DvrEncoder(name, video.bitrateRange.lower..video.bitrateRange.upper)
                    } else null
                }
                if (matching.isNotEmpty()) put(output, matching)
            }
        }
    }
}
