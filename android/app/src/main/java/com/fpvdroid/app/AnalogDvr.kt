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
import java.util.concurrent.CompletableFuture
import java.util.concurrent.CompletionException
import kotlin.concurrent.thread

/** JNI owns the picture pool for one clip. Only the input worker uses the last three surface operations. The
 * decoder's pictures go to the clip from the first [openSurface] that succeeds until [detach]. */
internal object DvrInput {
    external fun begin(height: Int): Long
    external fun detach(handle: Long)
    external fun dispose(handle: Long): Int
    external fun openSurface(handle: Long, surface: Surface, height: Int): Boolean
    /** 1 submitted, 0 empty, -1 graphics error, -2 the queue emptied after the video standard changed. */
    external fun draw(handle: Long, finishing: Boolean): Int
    /** After a [draw] of 0: asleep until there may be something to draw, or [detach] (at most 0.1 s). */
    external fun await(handle: Long)
    external fun closeSurface(handle: Long)
    /** The calling thread out of the way of the radio's: nice 10, on the slow cores (kp::calm_thread). */
    external fun calmThread(what: String)
}

/** EGL is thread-affine. The worker that validates the candidate keeps its context and feeds the
 * accepted surface. A rejected worker has finished all native teardown before the next trial. */
internal fun startDvrInput(open: () -> Boolean, feed: () -> Unit, close: () -> Unit): Thread {
    val ready = CompletableFuture<Unit>()
    val worker = thread(name = "DVR input") {
        try {
            check(open()) { "Cannot draw to DVR encoder surface" }
            ready.complete(Unit)
            feed()
        } catch (e: Throwable) {
            if (!ready.completeExceptionally(e)) throw e
        } finally { close() }
    }
    try {
        ready.join()
    } catch (e: CompletionException) {
        worker.join()
        throw IllegalStateException("Cannot start DVR input", e.cause)
    }
    return worker
}

internal fun <T> startDvrCandidate(candidates: List<DvrCandidate>, start: (DvrCandidate) -> T): T {
    var lastError: Exception? = null
    for (candidate in candidates) {
        try {
            return start(candidate)
        } catch (e: Exception) {
            android.util.Log.w("fpvDROID", "DVR: ${candidate.encoder.name} rejected ${candidate.output}", e)
            lastError = e
        }
    }
    throw IllegalStateException("No hardware encoder could start for this feed and bitrate setting", lastError)
}

/** One foreground recording. The main thread starts/stops admission, the input worker submits complete
 * pictures, and a second worker drains the encoder to disk. A full codec surface can block its submitter:
 * draining on a separate thread lets the encoder keep returning output even during a slow swap.
 */
internal class AnalogDvr(private val context: Context, private val pal: Boolean, private val wide: Boolean,
                         private val policy: DvrBitrate) {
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
            // First, so that the codec's and the muxer's threads, which this one starts, inherit its cores.
            DvrInput.calmThread("DVR output")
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

    private data class Started(val codec: MediaCodec, val surface: Surface, val output: DvrFormat, val input: Thread)

    private fun startEncoder(): Started {
        val candidates = DvrEncoders.candidates(DvrEncoders.byFormat, pal, policy)
        return startDvrCandidate(candidates) { (output, encoder, bitrate) ->
            var codec: MediaCodec? = null
            var surface: Surface? = null
            try {
                codec = MediaCodec.createByCodecName(encoder.name)
                val format = output.mediaFormat(encoder.mime, bitrate)
                output.setPixelAspect(format, wide)
                codec.configure(format, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE)
                surface = codec.createInputSurface()
                codec.start()
                // (ART gives a Java thread its own priority at its start, whatever its starter's: calm it again)
                val input = startDvrInput({
                    DvrInput.calmThread("DVR input")
                    DvrInput.openSurface(handle, surface, output.height)
                },
                    { feed(codec) }, { DvrInput.closeSurface(handle) })
                Started(codec, surface, output, input)
            } catch (e: Exception) {
                // Release this vendor instance before trying another. No samples have entered the MP4.
                try { surface?.release() } finally { codec?.release() }
                throw e
            }
        }
    }

    private fun encode(fd: FileDescriptor) {
        val (codec, surface, output, input) = startEncoder()
        try {
            try {
                val mux = MediaMuxer(fd, MediaMuxer.OutputFormat.MUXER_OUTPUT_MPEG_4)
                try { drain(codec, mux, output) } finally { mux.release() }
            } finally {
                abortInput = true
                // Disconnect a blocked surface before joining its worker, including on disk errors.
                try { codec.stop() } finally { input.join() }
            }
        } finally {
            try { surface.release() } finally { codec.release() }
        }
    }

    private fun feed(codec: MediaCodec) {
        try {
            while (!abortInput) {
                val finishing = stopAt != 0L
                when (DvrInput.draw(handle, finishing)) {
                    1 -> continue
                    -1 -> error("Cannot submit picture to encoder")
                    -2 -> break
                }
                // Reading stopAt before draw means detach has finished and an empty queue is final.
                if (finishing) break
                DvrInput.await(handle)
            }
            if (!abortInput) {
                eosAt = SystemClock.elapsedRealtime()
                codec.signalEndOfInputStream()
            }
        } catch (e: Exception) {
            inputError = e
        }
    }

    private fun drain(codec: MediaCodec, mux: MediaMuxer, output: DvrFormat) {
        val info = MediaCodec.BufferInfo()
        var track = -1
        var samples = 0
        var lastOutput = 0L
        while (true) {
            inputError?.let { throw it }
            val index = codec.dequeueOutputBuffer(info, 20_000)
            if (index == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
                track = mux.addTrack(codec.outputFormat.apply { output.setPixelAspect(this, wide) })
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
