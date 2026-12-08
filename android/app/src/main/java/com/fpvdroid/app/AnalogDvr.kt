package com.fpvdroid.app

import android.content.ContentValues
import android.content.Context
import android.media.MediaCodec
import android.media.MediaMuxer
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.provider.MediaStore
import android.view.Surface
import java.io.FileDescriptor
import java.time.LocalDateTime
import java.time.format.DateTimeFormatter
import kotlin.concurrent.thread

/** JNI owns the strip pool for one clip. Only the input worker uses the last three surface operations. */
internal object DvrInput {
    external fun begin(height: Int): Long
    external fun detach(handle: Long)
    external fun dispose(handle: Long): Int
    external fun openSurface(handle: Long, surface: Surface, bicubic: Boolean): Boolean
    /** 1 submitted, 0 empty, -1 graphics error, -2 the queue emptied after the video standard changed. */
    external fun draw(handle: Long): Int
    external fun closeSurface(handle: Long)
}

/** One foreground recording. The main thread starts/stops admission, the input worker submits complete
 * pictures, and a second worker drains the encoder to disk. A full codec surface can block its submitter:
 * draining on a separate thread lets the encoder keep returning output even during a slow swap.
 */
internal class AnalogDvr(private val context: Context, private val pal: Boolean, private val wide: Boolean,
                         private val resolution: DvrResolution, private val policy: DvrBitrate) {
    @Volatile private var stopAt = 0L
    @Volatile private var abortInput = false
    @Volatile private var inputError: Exception? = null
    @Volatile private var eosAt = 0L
    private var handle = 0L

    /** The completion and the returned stop action both run on the main thread. Detach synchronously before
     * a retune or close can deliver another channel. The workers can then finish the queued pictures and MP4
     * without holding up the radio. The handle stays valid until the input worker has released its EGL context.
     */
    fun start(done: (String) -> Unit): () -> Unit {
        handle = DvrInput.begin(if (pal) 576 else 484)
        check(handle != 0L) { "DVR input is unavailable" }
        val main = Handler(Looper.getMainLooper())
        thread(name = "DVR output") {
            val result = try {
                saveClip()
            } catch (e: Exception) {
                "DVR: ${e.message ?: e.javaClass.simpleName}"
            }
            main.post {
                stop()
                val drops = DvrInput.dispose(handle)
                handle = 0
                done(if (drops == 0) result else "$result ($drops DVR frames dropped)")
            }
        }
        return ::stop
    }

    private fun stop() {
        if (stopAt == 0L && handle != 0L) {
            DvrInput.detach(handle)
            stopAt = SystemClock.elapsedRealtime()
        }
    }

    private fun saveClip(): String {
        val resolver = context.contentResolver
        val name = "fpvDROID-" + LocalDateTime.now().format(DateTimeFormatter.ofPattern("yyyyMMdd-HHmmss-SSS")) + ".mp4"
        val values = ContentValues().apply {
            put(MediaStore.Video.Media.DISPLAY_NAME, name)
            put(MediaStore.Video.Media.MIME_TYPE, "video/mp4")
            put(MediaStore.Video.Media.RELATIVE_PATH, "Movies/fpvDROID")
            put(MediaStore.Video.Media.IS_PENDING, 1)
        }
        val uri = checkNotNull(resolver.insert(MediaStore.Video.Media.EXTERNAL_CONTENT_URI, values)) { "Cannot create DVR file" }
        var published = false
        try {
            checkNotNull(resolver.openFileDescriptor(uri, "rw")).use { encode(it.fileDescriptor) }
            values.clear()
            values.put(MediaStore.Video.Media.IS_PENDING, 0)
            check(resolver.update(uri, values, null, null) == 1) { "Cannot publish DVR file" }
            published = true
            return "Saved Movies/fpvDROID/$name"
        } finally {
            // An empty clip or a failed codec, write or finalization leaves no broken gallery entry.
            if (!published) resolver.delete(uri, null, null)
        }
    }

    private fun encode(fd: FileDescriptor) {
        // A saved choice can outlive a standard or aspect change. Use the first supported size (Default
        // when available) for this clip and keep the preference for the next compatible feed.
        val encoders = DvrEncoders.byFormat
        val sizes = DvrResolution.supported(encoders, pal, wide, policy)
        val size = resolution.takeIf { it in sizes } ?: sizes.firstOrNull()
            ?: error("No supported output size for this feed and recording bitrate")
        val bitrate = policy.target(size)
        val output = size.output(pal, wide)
        val format = output.avc(bitrate)
        val encoder = encoders.getValue(output).first { bitrate in it.bitrates }
        val codec = MediaCodec.createByCodecName(encoder.name)
        try {
            codec.configure(format, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE)
            val surface = codec.createInputSurface()
            try {
                codec.start()
                // Use the size the encoder accepted. A saved HD preset can fall back to Default
                // after a change of signal standard, aspect or bitrate.
                val input = thread(name = "DVR input") { feed(codec, surface, size != DvrResolution.DEFAULT) }
                try {
                    val mux = MediaMuxer(fd, MediaMuxer.OutputFormat.MUXER_OUTPUT_MPEG_4)
                    try { drain(codec, mux) } finally { mux.release() }
                } finally {
                    abortInput = true
                    // On disk/codec failure the input worker might be blocked in a swap. Stopping the codec
                    // disconnects its consumer before joining; the Surface and native session still outlive it.
                    try { codec.stop() } finally { input.join() }
                }
            } finally { surface.release() }
        } finally { codec.release() }
    }

    private fun feed(codec: MediaCodec, surface: Surface, bicubic: Boolean) {
        try {
            check(DvrInput.openSurface(handle, surface, bicubic)) { "Cannot open DVR encoder surface" }
            while (!abortInput) {
                when (DvrInput.draw(handle)) {
                    1 -> continue
                    -1 -> error("Cannot submit picture to encoder")
                    -2 -> break
                }
                if (stopAt != 0L) {
                    // A draw just before detach can observe the old empty queue. After reading stopAt,
                    // drain once more: detach has now waited out the last producer.
                    when (DvrInput.draw(handle)) {
                        1 -> continue
                        -1 -> error("Cannot submit picture to encoder")
                    }
                    break
                }
                Thread.sleep(3)
            }
            if (!abortInput) {
                eosAt = SystemClock.elapsedRealtime()
                codec.signalEndOfInputStream()
            }
        } catch (e: Exception) {
            inputError = e
        } finally { DvrInput.closeSurface(handle) }
    }

    private fun drain(codec: MediaCodec, mux: MediaMuxer) {
        val info = MediaCodec.BufferInfo()
        var track = -1
        var samples = 0
        var lastOutput = 0L
        while (true) {
            inputError?.let { throw it }
            val index = codec.dequeueOutputBuffer(info, 20_000)
            if (index == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
                track = mux.addTrack(codec.outputFormat)
                mux.start()
            } else if (index >= 0) {
                lastOutput = SystemClock.elapsedRealtime()
                try {
                    if (info.size > 0 && info.flags and MediaCodec.BUFFER_FLAG_CODEC_CONFIG == 0) {
                        mux.writeSampleData(track, checkNotNull(codec.getOutputBuffer(index)), info)
                        samples++
                    }
                } finally { codec.releaseOutputBuffer(index, false) }
                if (info.flags and MediaCodec.BUFFER_FLAG_END_OF_STREAM != 0) break
            } else {
                // Include a producer stuck submitting its last frame, before it could send EOS. Once Stop
                // is requested, five seconds without output is a codec failure; release it and discard the file.
                val finishing = maxOf(stopAt, eosAt)
                if (finishing > 0 && SystemClock.elapsedRealtime() - maxOf(finishing, lastOutput) > 5000)
                    error("Encoder timed out finishing the clip")
            }
        }
        check(samples > 0) { "No complete pictures to save" }
        mux.stop()  // finalizes the MP4 before the pending MediaStore entry is published
    }
}
