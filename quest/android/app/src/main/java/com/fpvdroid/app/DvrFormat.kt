package com.fpvdroid.app

import android.media.MediaCodecInfo
import android.media.MediaCodecList
import android.media.MediaFormat
import java.math.BigDecimal

internal const val DEFAULT_DVR_BITRATE = 6_000_000

/** Keep the order used by the Quest quality selector. */
enum class DvrQuality { SPACE_SAVING, BALANCED, BEST, CUSTOM }

/** The clip snapshots the user's choice. Resolve a preset only after the raster and codec
 * are known: an AVC retry can need a different target from the rejected HEVC candidate. */
data class DvrBitrate(val quality: DvrQuality, val custom: Int) {
    internal fun target(output: DvrFormat, encoder: DvrEncoder): Int? {
        if (quality == DvrQuality.CUSTOM) return custom.takeIf { it in encoder.bitrates }
        val row = recordingRates[output] ?: return null
        val rates = when (encoder.mime) {
            MediaFormat.MIMETYPE_VIDEO_HEVC -> row.hevc
            MediaFormat.MIMETYPE_VIDEO_AVC -> row.avc
            else -> return null
        }
        val mbps = when (quality) {
            DvrQuality.SPACE_SAVING -> rates.low
            DvrQuality.BALANCED -> rates.balanced
            DvrQuality.BEST -> rates.best
            DvrQuality.CUSTOM -> error("Custom bitrate handled above")
        }
        return (mbps * 1_000_000).coerceIn(encoder.bitrates)
    }
}

private data class Rates(val low: Int, val balanced: Int, val best: Int)
private data class CodecRates(val hevc: Rates, val avc: Rates)

// Whole Mb/s. Reproduce with scripts/dvr-bitrates.mjs against the pinned AndroidX data
// in docs/development.md.
private val recordingRates = mapOf(
    DvrFormat(768, 576, 50) to CodecRates(Rates(4, 8, 14), Rates(5, 9, 15)),
    DvrFormat(1024, 576, 50) to CodecRates(Rates(4, 9, 17), Rates(5, 10, 19)),
    DvrFormat(646, 484, 60) to CodecRates(Rates(4, 7, 13), Rates(4, 8, 14)),
    DvrFormat(640, 480, 60) to CodecRates(Rates(4, 7, 13), Rates(4, 8, 14)),
    DvrFormat(860, 484, 60) to CodecRates(Rates(4, 8, 16), Rates(5, 9, 17)),
    DvrFormat(864, 480, 60) to CodecRates(Rates(4, 8, 15), Rates(5, 9, 17)),
    DvrFormat(960, 720, 60) to CodecRates(Rates(5, 10, 19), Rates(6, 12, 22)),
    DvrFormat(1280, 720, 60) to CodecRates(Rates(6, 11, 22), Rates(7, 14, 26)),
    DvrFormat(720, 536, 90) to CodecRates(Rates(5, 9, 18), Rates(6, 11, 20)),
    DvrFormat(720, 528, 90) to CodecRates(Rates(5, 9, 18), Rates(6, 11, 20)),
    DvrFormat(720, 536, 60) to CodecRates(Rates(4, 8, 15), Rates(5, 9, 16)),
    DvrFormat(720, 528, 60) to CodecRates(Rates(4, 8, 15), Rates(5, 9, 16)),
    DvrFormat(1920, 1080, 30) to CodecRates(Rates(6, 12, 23), Rates(8, 15, 29)),
)

internal fun bitrateMbps(bits: Int): String = BigDecimal.valueOf(bits.toLong(), 6).stripTrailingZeros().toPlainString()

/** Store bits/s exactly as required by MediaFormat. Decimal Mb/s is only the user-facing unit. */
internal fun parseBitrateMbps(text: String): Int? {
    val decimal = text.trim().replace(',', '.')
    if (decimal.any { it !in '0'..'9' && it != '.' }) return null
    return try {
        decimal.toBigDecimalOrNull()?.movePointRight(6)?.intValueExact()?.takeIf { it > 0 }
    } catch (_: ArithmeticException) { null }
}

/** A clip's raster, its pixels square, and its pictures a second. */
data class DvrFormat(val width: Int, val height: Int, val fps: Int) {
    internal fun mediaFormat(mime: String, bitrate: Int? = null) = MediaFormat.createVideoFormat(mime, width, height).apply {
        setInteger(MediaFormat.KEY_COLOR_FORMAT, MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface)
        if (bitrate != null) setInteger(MediaFormat.KEY_BIT_RATE, bitrate)
        setInteger(MediaFormat.KEY_FRAME_RATE, fps)
        setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, 1)
        setInteger(MediaFormat.KEY_MAX_B_FRAMES, 0)
    }

    companion object {
        /**
         * The rasters of a clip in [std], in the order they are tried, for a picture shown at 16:9 ([wide]) or 4:3.
         * Square pixels, so that no player or editor has to read an aspect from the file: the decoder's lines as they
         * are, and across the width that gives the picture its shape. See quest/native/render/dvr_resample.h.
         * Resample analog's 720 samples per line. For encoders that need multiples of 16, the 480-line NTSC
         * fallback crops two rows at each edge. The 528-line HDZero fallback crops four from each edge of 536.
         * An HDZero picture's pixels are already square where it is shown at its own shape (720p60 at 4:3, the 540
         * modes, always 4:3); the rest are widened as the goggles show them (720p60 at 16:9, 1080p30, always 16:9).
         */
        fun sizes(std: VideoStd, wide: Boolean): List<DvrFormat> = when (std) {
            VideoStd.PAL -> listOf(DvrFormat(if (wide) 1024 else 768, std.height, std.fps))
            VideoStd.NTSC -> listOf(DvrFormat(if (wide) 860 else 646, std.height, std.fps),
                DvrFormat(if (wide) 864 else 640, 480, std.fps))
            VideoStd.HDZERO_720P60 -> listOf(DvrFormat(if (wide) 1280 else std.width, std.height, std.fps))
            VideoStd.HDZERO_540P90, VideoStd.HDZERO_540P60 ->
                listOf(DvrFormat(std.width, std.height, std.fps), DvrFormat(std.width, 528, std.fps))
            VideoStd.HDZERO_1080P30 -> listOf(DvrFormat(1920, std.height, std.fps))
        }

        /** Every raster a clip may have. */
        val all = VideoStd.entries.flatMap { std -> listOf(false, true).flatMap { wide -> sizes(std, wide) } }.distinct()
    }
}

data class DvrEncoder(val name: String, val bitrates: IntRange, val mime: String)
internal data class DvrCandidate(val output: DvrFormat, val encoder: DvrEncoder, val bitrate: Int)

internal object DvrEncoders {
    private val types = listOf(MediaFormat.MIMETYPE_VIDEO_HEVC, MediaFormat.MIMETYPE_VIDEO_AVC)

    /** Try the exact raster then the crop of 16s within each codec family. Codec startup also walks
     * this list, since a vendor can advertise a format and still reject configure() or start(). */
    fun candidates(formats: Map<DvrFormat, List<DvrEncoder>>, std: VideoStd, wide: Boolean,
                   policy: DvrBitrate): List<DvrCandidate> =
        types.flatMap { mime -> DvrFormat.sizes(std, wide).flatMap { size ->
            formats[size].orEmpty().filter { it.mime == mime }.mapNotNull { encoder ->
                policy.target(size, encoder)?.let { DvrCandidate(size, encoder, it) }
            }
        } }

    /** A clip can be made in [std], of a picture shown at 16:9 ([wide]) or 4:3. */
    fun supports(formats: Map<DvrFormat, List<DvrEncoder>>, std: VideoStd, wide: Boolean, policy: DvrBitrate) =
        candidates(formats, std, wide, policy).isNotEmpty()

    val byFormat: Map<DvrFormat, List<DvrEncoder>> by lazy {
        val codecs = MediaCodecList(MediaCodecList.REGULAR_CODECS).codecInfos.filter {
            it.isEncoder && it.isHardwareAccelerated && !it.isAlias
        }
        buildMap {
            for (output in DvrFormat.all) {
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
