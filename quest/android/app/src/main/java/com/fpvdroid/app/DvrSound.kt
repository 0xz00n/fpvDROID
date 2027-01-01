package com.fpvdroid.app

import android.annotation.SuppressLint
import android.media.AudioFormat
import android.media.AudioRecord
import android.media.AudioTimestamp
import android.media.MediaCodec
import android.media.MediaCodecInfo
import android.media.MediaFormat
import android.media.MediaMuxer
import android.media.MediaRecorder
import android.os.SystemClock
import java.nio.ByteBuffer
import kotlin.concurrent.thread

private const val RATE = 48_000   // samples a second
private const val BLOCK = 1024    // samples: an AAC frame's

private fun lengthNs(samples: Long) = samples * 1_000_000_000L / RATE

/**
 * Mono AAC from the headset's microphone. The listener feeds the encoder until [close] or a failure.
 * The clip's output worker calls [ready], [joinTo], [upTo] and [end] as it writes the file.
 *
 * A microphone failure sets [failed] and lets the clip continue without sound.
 */
internal class MicSound private constructor(private val record: AudioRecord, private val codec: MediaCodec,
                                           private val cancelled: () -> Boolean) {
    /** The microphone or its encoder failed during the clip. */
    @Volatile var failed = false
        private set
    @Volatile private var listening = true
    private val clock = SoundClock()
    private val frames = SoundFrames()
    private val info = MediaCodec.BufferInfo()
    private var mux: MediaMuxer? = null   // the clip's file, once the sound has a [track] in it
    private var track = -1
    private var closed = false // Only the clip's output worker closes the audio resources.
    private val listener = thread(name = "DVR mic") {
        DvrInput.calmThread("DVR mic")
        orFail { listen() }
        hush()   // (again, where it was to stop before it had started)
    }

    private inline fun orFail(work: () -> Unit) {
        try {
            work()
        } catch (_: Exception) {
            if (!listening) return   // it has failed already, or been closed
            failed = true
            hush()
        }
    }

    /** The microphone off, which ends a read under way and with it the [listener]. Again: nothing more. */
    private fun hush() {
        synchronized(this) { listening = false }
        runCatching { record.stop() }
    }

    private fun listen() {
        val stamp = AudioTimestamp()
        var heard = 0L   // samples read so far
        // close() uses a bounded join. Synchronize the native status check
        // with hush() so a late listener cannot query a disposed handle.
        if (synchronized(this) { !listening || cancelled() }) return
        record.startRecording()
        while (listening) {
            val index = codec.dequeueInputBuffer(WAIT_US)
            if (index < 0) continue
            val buffer = checkNotNull(codec.getInputBuffer(index))
            val bytes = record.read(buffer, minOf(buffer.capacity(), BLOCK * 2))
            if (!listening) return
            check(bytes > 0) { "AudioRecord.read: $bytes" }
            // when the first of these samples was heard, on the pictures' clock: as the headset says, but no later than
            // they came, which is all there is to go by where it cannot say
            val came = System.nanoTime() - lengthNs(bytes / 2L)
            val at = if (record.getTimestamp(stamp, AudioTimestamp.TIMEBASE_MONOTONIC) == AudioRecord.SUCCESS)
                minOf(came, stamp.nanoTime + lengthNs(heard - stamp.framePosition))
            else came
            val counted = lengthNs(heard)
            clock.heard(counted, at)
            codec.queueInputBuffer(index, 0, bytes, counted / 1000, 0)
            heard += bytes / 2
        }
    }

    /** The next thing out of the encoder, waited for [waitUs] at most; false: nothing (more). */
    private fun take(waitUs: Long): Boolean {
        val index = codec.dequeueOutputBuffer(info, waitUs)
        if (index >= 0) {
            try {
                if (info.size > 0 && info.flags and MediaCodec.BUFFER_FLAG_CODEC_CONFIG == 0) {
                    val data = ByteArray(info.size)
                    checkNotNull(codec.getOutputBuffer(index)).get(data)
                    frames.add(SoundFrame(data, info.presentationTimeUs + clock.aheadNs / 1000))
                }
            } finally { codec.releaseOutputBuffer(index, false) }
        }
        return index != MediaCodec.INFO_TRY_AGAIN_LATER
    }

    private fun write(data: ByteArray, us: Long) {
        info.set(0, data.size, us, MediaCodec.BUFFER_FLAG_KEY_FRAME)
        mux?.writeSampleData(track, ByteBuffer.wrap(data), info)
    }

    /**
     * The microphone is heard: its first sound has come out of the encoder, waited for here ([START_MS] at most).
     * Asked before the clip takes pictures, as the MP4 needs both tracks before its first picture, and a track that
     * then stays empty would fail the whole file ([SoundFrames] always has a frame to write).
     */
    fun ready(): Boolean {
        orFail {
            val until = SystemClock.elapsedRealtime() + START_MS
            while (listening && frames.none) {
                if (cancelled()) return false
                check(SystemClock.elapsedRealtime() <= until) { "nothing heard in $START_MS ms" }
                take(WAIT_US)
            }
        }
        return listening && !failed
    }

    /** The sound's track in [mux], beside the pictures' and before its start. */
    fun joinTo(mux: MediaMuxer) = orFail {
        track = mux.addTrack(codec.outputFormat)
        this.mux = mux
    }

    /**
     * What was heard up to the last picture in the file, captured at [pictureUs] (-1: there is none yet), goes there too.
     * Also to be called while no picture comes: an encoder that nobody empties takes no more sound.
     */
    fun upTo(pictureUs: Long) {
        if (listening) orFail { while (take(0)) { } }
        if (pictureUs >= 0) orFail { frames.upTo(pictureUs, ::write) }
    }

    /** The clip is over, its last picture captured at [pictureUs]: the rest of its sound to the file, and [close]. */
    fun end(pictureUs: Long) {
        upTo(pictureUs)
        orFail { frames.end(pictureUs, ::write) }
        close()
    }

    /** The microphone let go of. Again: nothing more. */
    fun close() {
        if (closed) return
        closed = true
        hush()
        try {
            listener.join(STOP_MS)
        } finally {
            runCatching { record.release() }
            runCatching { codec.release() }
        }
    }

    companion object {
        private const val BITRATE = 96_000
        private const val WAIT_US = 20_000L
        private const val START_MS = 2000L
        private const val STOP_MS = 1000L

        /** Start the listener, or return null if opening failed or the clip was cancelled. */
        @SuppressLint("MissingPermission")   // the setting is on only while Android allows it (MicSwitch)
        fun start(cancelled: () -> Boolean = { false }): MicSound? = if (cancelled()) null else try {
            val pcm = AudioFormat.Builder().setSampleRate(RATE).setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                .setChannelMask(AudioFormat.CHANNEL_IN_MONO).build()
            // room for a second: the thread that reads it is a slow one, out of the radio's way
            val record = AudioRecord.Builder().setAudioSource(MediaRecorder.AudioSource.MIC).setAudioFormat(pcm)
                .setBufferSizeInBytes(RATE * 2).build()
            var codec: MediaCodec? = null
            try {
                codec = MediaCodec.createEncoderByType(MediaFormat.MIMETYPE_AUDIO_AAC)
                codec.configure(MediaFormat.createAudioFormat(MediaFormat.MIMETYPE_AUDIO_AAC, RATE, 1).apply {
                    setInteger(MediaFormat.KEY_AAC_PROFILE, MediaCodecInfo.CodecProfileLevel.AACObjectLC)
                    setInteger(MediaFormat.KEY_BIT_RATE, BITRATE)
                }, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE)
                if (cancelled()) {
                    record.release()
                    codec.release()
                    null
                } else {
                    codec.start()
                    MicSound(record, codec, cancelled)
                }
            } catch (e: Exception) {
                record.release()
                codec?.release()
                throw e
            }
        } catch (_: Exception) {
            null
        }
    }
}

/**
 * What to add to the sound's own time, its samples counted, for the pictures' clock ([aheadNs]). The headset says when each
 * block was heard, but those readings wander by a little, and sound cut to them would click; the count alone would drift
 * from the pictures over a long clip. So this follows them by a thousandth of a block at each. Only where one is
 * [JUMP_NS] ahead were samples lost: the sound after them goes where it was heard.
 *
 * The encoder is given the count, and what comes out of it gets this added. It cannot be given the sum: from Android 11
 * on, Android's own moves a block that begins before the last one's end to there, so sound that was late stayed late.
 */
internal class SoundClock {
    /** (Read as a frame leaves the encoder, a block or two behind: too new by 21 us each, and a gap opens that much early.) */
    @Volatile var aheadNs = 0L
        private set

    /** The block at [countedNs] was heard at [atNs]. (The first one's reading is far ahead of 0: the headset's uptime.) */
    fun heard(countedNs: Long, atNs: Long) {
        val off = atNs - countedNs - aheadNs
        aheadNs += if (off > JUMP_NS) off else off.coerceIn(-STEP_NS, STEP_NS)
    }

    companion object {
        /** Sound this far from its picture begins to be noticed. */
        const val JUMP_NS = 40_000_000L
        private val STEP_NS = lengthNs(BLOCK.toLong()) / 1000
    }
}

/** An encoded piece of sound, heard at [atUs] on the pictures' clock. */
internal class SoundFrame(val data: ByteArray, val atUs: Long)

/**
 * The encoded sound on its way to the file, which gets it only up to its last picture: a clip that ends in a loss of the
 * picture ends with the last one, not with the wait, and MediaMuxer takes nothing back. The newest frame always stays
 * here: the microphone is heard before the clip's first picture, so there is one to write however short the clip.
 */
internal class SoundFrames {
    private val waiting = ArrayDeque<SoundFrame>()
    private var startUs = -1L     // the clip's first picture's time (-1: none yet)
    private var writtenUs = -1L   // the time the last frame was written at (-1: none yet)

    val none get() = waiting.isEmpty()

    fun add(frame: SoundFrame) {
        waiting += frame
        if (waiting.size > MOST) waiting.removeFirst()
    }

    /** The frames up to the picture at [pictureUs], given to [write] with their times. The first such picture is the
     * clip's start: of the sound before it only the last frame is written, which reaches into the clip. */
    fun upTo(pictureUs: Long, write: (ByteArray, Long) -> Unit) {
        if (startUs < 0) startUs = pictureUs
        while (waiting.size > 1 && waiting[1].atUs <= startUs) waiting.removeFirst()
        while (waiting.size > 1 && waiting[0].atUs <= pictureUs) writeNext(write)
    }

    /** After the last [upTo], with the same picture: the frame that left, if it is not past that, or is the only one. */
    fun end(pictureUs: Long, write: (ByteArray, Long) -> Unit) {
        val next = waiting.firstOrNull() ?: return
        if (next.atUs <= pictureUs || writtenUs < 0) writeNext(write)
    }

    private fun writeNext(write: (ByteArray, Long) -> Unit) {
        val frame = waiting.removeFirst()
        writtenUs = maxOf(frame.atUs, startUs, writtenUs + 1)   // (MediaMuxer fails a track whose times do not rise)
        write(frame.data, writtenUs)
    }

    companion object {
        /** The newest 30 s, for a picture that stays away: all of it is written at once when that is back. */
        const val MOST = 30 * RATE / BLOCK
    }
}
