package com.fpvdroid.app

import android.media.MediaCodecInfo
import android.media.MediaCodecList
import android.media.MediaFormat
import java.math.BigDecimal

internal const val DEFAULT_DVR_BITRATE = 6_000_000

enum class DvrQuality(val title: String) {
    SPACE_SAVING("Low"), BALANCED("Balanced"), BEST("Best"), CUSTOM("Custom bitrate")
}

/** The next clip takes a snapshot of the target bitrate in bits per second. */
data class DvrBitrate(val quality: DvrQuality, val custom: Int) {
    fun target(): Int = when (quality) {
        DvrQuality.SPACE_SAVING -> 4_000_000
        DvrQuality.BALANCED -> DEFAULT_DVR_BITRATE
        DvrQuality.BEST -> 12_000_000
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

data class DvrFormat(val width: Int, val height: Int, val fps: Int) {
    internal fun mediaFormat(mime: String, bitrate: Int? = null) = MediaFormat.createVideoFormat(mime, width, height).apply {
        setInteger(MediaFormat.KEY_COLOR_FORMAT, MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface)
        if (bitrate != null) setInteger(MediaFormat.KEY_BIT_RATE, bitrate)
        setInteger(MediaFormat.KEY_FRAME_RATE, fps)
        setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, 1)
        setInteger(MediaFormat.KEY_MAX_B_FRAMES, 0)
    }

    // The decoder's pixels are rectangular. Store the display aspect in the MP4 track even if the
    // codec leaves these keys out of its output format. Players can then present either camera shape.
    fun setPixelAspect(format: MediaFormat, wide: Boolean) {
        val hSpacing = height * if (wide) 16 else 4
        val vSpacing = width * if (wide) 9 else 3
        val divisor = hSpacing.toBigInteger().gcd(vSpacing.toBigInteger()).toInt()
        format.setInteger(MediaFormat.KEY_PIXEL_ASPECT_RATIO_WIDTH, hSpacing / divisor)
        format.setInteger(MediaFormat.KEY_PIXEL_ASPECT_RATIO_HEIGHT, vSpacing / divisor)
    }

    companion object {
        // Try every decoded row first. Some encoders accept a standard 480-line NTSC raster only.
        fun sizes(pal: Boolean) = if (pal) listOf(DvrFormat(720, 576, 50))
            else listOf(DvrFormat(720, 484, 60), DvrFormat(720, 480, 60))
    }
}

data class DvrEncoder(val name: String, val bitrates: IntRange, val mime: String)
internal data class DvrCandidate(val output: DvrFormat, val encoder: DvrEncoder)

internal object DvrEncoders {
    private val types = listOf(MediaFormat.MIMETYPE_VIDEO_HEVC, MediaFormat.MIMETYPE_VIDEO_AVC)

    /** Try the exact raster then the NTSC crop within each codec family. Codec startup also walks
     * this list, since a vendor can advertise a format and still reject configure() or start(). */
    fun candidates(formats: Map<DvrFormat, List<DvrEncoder>>, pal: Boolean, bitrate: Int): List<DvrCandidate> =
        types.flatMap { mime -> DvrFormat.sizes(pal).flatMap { size ->
            formats[size].orEmpty().filter { it.mime == mime && bitrate in it.bitrates }.map { DvrCandidate(size, it) }
        } }

    fun supports(formats: Map<DvrFormat, List<DvrEncoder>>, pal: Boolean?, bitrate: Int) =
        (pal == true || candidates(formats, false, bitrate).isNotEmpty()) &&
        (pal == false || candidates(formats, true, bitrate).isNotEmpty())

    val byFormat: Map<DvrFormat, List<DvrEncoder>> by lazy {
        val codecs = MediaCodecList(MediaCodecList.REGULAR_CODECS).codecInfos.filter {
            it.isEncoder && it.isHardwareAccelerated && !it.isAlias
        }
        buildMap {
            for (output in DvrFormat.sizes(false) + DvrFormat.sizes(true)) {
                val matching = types.flatMap { mime -> codecs.mapNotNull { codec ->
                    if (mime !in codec.supportedTypes) return@mapNotNull null
                    val caps = codec.getCapabilitiesForType(mime)
                    val video = caps.videoCapabilities ?: return@mapNotNull null
                    if (MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface in caps.colorFormats &&
                        video.areSizeAndRateSupported(output.width, output.height, output.fps.toDouble()) &&
                        caps.isFormatSupported(output.mediaFormat(mime))) {
                        DvrEncoder(codec.name, video.bitrateRange.lower..video.bitrateRange.upper, mime)
                    } else null
                } }
                if (matching.isNotEmpty()) put(output, matching)
            }
        }
    }
}
