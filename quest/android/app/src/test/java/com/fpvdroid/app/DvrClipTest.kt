package com.fpvdroid.app

import android.content.ContentProvider
import android.content.ContentUris
import android.content.ContentValues
import android.database.MatrixCursor
import android.graphics.SurfaceTexture
import android.media.MediaCodec
import android.media.MediaFormat
import android.media.MediaMuxer
import android.net.Uri
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.provider.MediaStore
import android.view.Surface
import org.junit.After
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment
import org.robolectric.Shadows.shadowOf
import org.robolectric.annotation.Config
import org.robolectric.annotation.Implementation
import org.robolectric.annotation.Implements
import org.robolectric.shadow.api.Shadow
import org.robolectric.shadows.ShadowContentResolver
import org.robolectric.shadows.ShadowMediaCodec
import org.robolectric.shadows.ShadowStatFs
import org.robolectric.shadows.ShadowSystemClock
import java.io.File
import java.io.FileDescriptor
import java.io.FileOutputStream
import java.nio.ByteBuffer
import java.time.Duration
import java.util.concurrent.CancellationException
import java.util.concurrent.CompletableFuture
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean

/** Stand-in for quest/native/jni/dvr.cpp. Tests control how [run] ends and observe [detach]. */
@Implements(DvrInput::class)
class ShadowDvrInput {
    @Implementation fun begin(width: Int, height: Int, osd: Boolean) = 1L
    @Implementation fun detach(handle: Long) { if (!detached) { detached = true; onDetach() } }
    @Implementation fun stopped(handle: Long): Boolean {
        onStatus()
        return detached || formatChanged
    }
    @Implementation fun run(handle: Long) = answer
    @Implementation fun calmThread(what: String) = onWorker(what)
    @Implementation fun dispose(handle: Long): Int {
        check(detached)
        disposed++
        return 0
    }

    companion object {
        @Volatile var detached = false
        var disposed = 0
        var onWorker: (String) -> Unit = {}
        var formatChanged = false
        var answer = 0
        var onDetach = {}
        var onStatus = {}

        fun reset() {
            detached = false
            disposed = 0
            onWorker = {}
            formatChanged = false
            answer = 0
            onDetach = {}
            onStatus = {}
        }
    }
}

/** A codec whose process was killed: Android has it uninitialized from then on, and refuses to stop it. */
@Implements(MediaCodec::class)
class ShadowKilledCodec : ShadowMediaCodec() {
    @Implementation fun native_stop(): Unit = throw IllegalStateException()
}

@Implements(MediaCodec::class)
class ShadowFailingCodecCleanup : ShadowMediaCodec() {
    var failStop = false
    var releases = 0

    @Implementation fun native_stop() {
        if (failStop) throw IllegalArgumentException("Cannot stop codec")
    }

    @Implementation fun release() {
        if (++releases == 1) error("Cannot release codec")
    }
}

/** The test supplies EOS on the byte-buffer input instead of an encoder surface. */
@Implements(MediaCodec::class)
class ShadowSurfaceEosCodec : ShadowMediaCodec() {
    @Implementation fun signalEndOfInputStream() {}
}

/** A file that takes no sound, its second track. */
@Implements(MediaMuxer::class)
class ShadowDeafMuxer {
    companion object {
        private var tracks = 0
        private var pictures = 0
        var stopFailure: Exception? = null

        /** How many tracks and pictures it has been given since it was last asked. */
        fun took() = (tracks to pictures).also { tracks = 0; pictures = 0 }

        @Implementation
        @JvmStatic
        fun nativeSetup(file: FileDescriptor, format: Int) = 1L

        @Implementation
        @JvmStatic
        fun nativeAddTrack(muxer: Long, keys: Array<String>, values: Array<Any>) = tracks++

        @Implementation
        @JvmStatic
        fun nativeWriteSampleData(muxer: Long, track: Int, data: ByteBuffer, offset: Int, size: Int, us: Long, flags: Int) {
            check(track == 0)
            pictures++
        }

        @Implementation
        @JvmStatic
        fun nativeStop(muxer: Long) {
            stopFailure?.let { throw it }
        }
    }
}

/** Run [work] while advancing the simulated Android clock faster than real time. */
fun <T> asTimeGoesBy(work: () -> T): T {
    val over = AtomicBoolean()
    val time = Thread { while (!over.get()) { ShadowSystemClock.advanceBy(Duration.ofMillis(100)); Thread.sleep(1) } }
        .apply { start() }
    try {
        return work()
    } finally {
        over.set(true)
        time.join()
    }
}

/** What becomes of a clip under way when something goes wrong ([DvrClip.drain]): the file is finished with what it has. */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35], shadows = [ShadowDvrInput::class, ShadowMic::class])
class DvrClipTest {
    @get:Rule val folder = TemporaryFolder()
    private val app get() = RuntimeEnvironment.getApplication()
    private val clip by lazy {
        DvrClip(app, VideoStd.NTSC, wide = false, osd = false, mic = false,
            DvrBitrate(DvrQuality.BALANCED, DEFAULT_DVR_BITRATE))
    }
    private val codec = MediaCodec.createByCodecName("test")   // (Robolectric's: what goes in comes out)
    private lateinit var file: File
    private lateinit var mux: MediaMuxer
    private var sound: MicSound? = null

    @Before
    fun up() {
        free(10_000)
        ShadowDvrInput.reset()
        ShadowDvrInput.onDetach = { put(end = true) }
        codec.configure(MediaFormat.createVideoFormat("video/hevc", 646, 484), null, null, MediaCodec.CONFIGURE_FLAG_ENCODE)
        codec.start()
        file = folder.newFile()
        mux = MediaMuxer(FileOutputStream(file).fd, MediaMuxer.OutputFormat.MUXER_OUTPUT_MPEG_4)
    }

    @After
    fun down() {
        ShadowDvrInput.reset()
        sound?.close()
        mux.release()
        codec.release()
        ShadowStatFs.reset()
    }

    /** [megabytes] free on the simulated volume. */
    private fun free(megabytes: Int) {
        val blocks = megabytes * (1_000_000 / ShadowStatFs.BLOCK_SIZE)
        ShadowStatFs.registerStats(app.dataDir().path, 100 * blocks, blocks, blocks)
    }

    /** The encoder is given a picture of these [bytes], captured at [us], or is told that there are no more. */
    private fun put(vararg bytes: Byte, us: Long = 0, end: Boolean = false) {
        val i = codec.dequeueInputBuffer(0)
        checkNotNull(codec.getInputBuffer(i)).put(bytes)
        codec.queueInputBuffer(i, 0, bytes.size, us, if (end) MediaCodec.BUFFER_FLAG_END_OF_STREAM else 0)
    }

    /** The microphone has heard a block of each of [sounds] (21.3 ms each, from 0 on), and the encoder has made its frames. */
    private fun hear(vararg sounds: Byte) {
        ShadowMic.reset()
        ShadowMic.hear(*sounds, 0)   // (the last may not have come as far)
        sound = MicSound.start()
        assertTrue(sound!!.ready())
        ShadowMic.heard()
    }

    private fun assertFinishedWith(vararg bytes: Byte) {
        assertArrayEquals(bytes, file.readBytes())
        assertThrows(IllegalStateException::class.java) { mux.stop() }  // it has been, by drain()
    }

    @Test
    fun aClipThatIsStoppedIsWhole() {
        put(1); put(2)
        clip.stop()   // onDetach queues EOS behind the accepted pictures
        assertTrue(clip.stopping)
        assertNull(clip.drain(codec, mux, sound))
        assertFinishedWith(1, 2)
    }

    private fun stopDuringStartup(stop: (DvrClip) -> Unit) {
        val pending = DvrClip(app, VideoStd.NTSC, wide = false, osd = false, mic = true,
            DvrBitrate(DvrQuality.BALANCED, DEFAULT_DVR_BITRATE))
        val output = CompletableFuture<Thread>()
        val release = CountDownLatch(1)
        val microphone = AtomicBoolean()
        ShadowDvrInput.onDetach = {}
        ShadowDvrInput.onWorker = { name ->
            if (name == "DVR output") {
                output.complete(Thread.currentThread())
                check(release.await(10, TimeUnit.SECONDS))
            } else if (name == "DVR mic") microphone.set(true)
        }
        val results = mutableListOf<String>()
        pending.start { results.add(it) }
        val worker = output.get(5, TimeUnit.SECONDS)
        try {
            stop(pending)
            assertTrue(pending.stopping)
        } finally { release.countDown() }
        worker.join(5000)
        assertFalse(worker.isAlive)
        shadowOf(Looper.getMainLooper()).idle()
        assertFalse(microphone.get())
        assertEquals(1, ShadowDvrInput.disposed)
        assertEquals(listOf(str(R.string.dvr_failed, str(R.string.dvr_no_pictures))), results)
    }

    @Test
    fun explicitStopBeforeOutputStartsSkipsCapture() = stopDuringStartup { it.stop() }

    @Test
    fun usbDetachBeforeOutputStartsSkipsCapture() = stopDuringStartup {
        ShadowDvrInput.detached = true   // native end_dvr_clip(), without a Kotlin stop()
    }

    @Test
    fun cancellationBeforeAudioSetupSkipsTheMicrophone() {
        ShadowMic.reset()
        assertNull(MicSound.start { true })
        assertFalse(ShadowMic.on)
    }

    @Test
    fun stopAfterAudioSetupBeforeTheListenerRuns() {
        ShadowMic.reset()
        val listener = CompletableFuture<Thread>()
        ShadowDvrInput.onWorker = { name ->
            if (name == "DVR mic") {
                ShadowDvrInput.detached = true
                listener.complete(Thread.currentThread())
            }
        }
        val pending = clip
        sound = MicSound.start { pending.stopping }
        val worker = listener.get(5, TimeUnit.SECONDS)
        worker.join(5000)
        assertFalse(worker.isAlive)
        assertFalse(sound!!.ready())
        assertFalse(sound!!.failed)
    }

    @Test
    fun cancelledEncoderStartupDoesNotTryTheNextCandidate() {
        val output = DvrFormat.sizes(VideoStd.PAL, false).single()
        val candidates = listOf("video/hevc", "video/avc").map { mime ->
            DvrCandidate(output, DvrEncoder(mime, 1..12_000_000, mime), DEFAULT_DVR_BITRATE)
        }
        var attempts = 0
        assertThrows(CancellationException::class.java) {
            startDvrCandidate<Unit>(candidates) {
                attempts++
                throw CancellationException()
            }
        }
        assertEquals(1, attempts)
    }

    private fun registerClipProvider(committed: Boolean = true, readable: Boolean = true,
                                     publish: () -> Unit, discard: () -> Unit) {
        val pending = MediaStore.MediaColumns.IS_PENDING
        val provider = object : ContentProvider() {
            override fun onCreate() = true
            override fun getType(uri: Uri) = "video/mp4"
            override fun insert(uri: Uri, values: ContentValues?): Uri {
                check(values?.getAsInteger(pending) == 1)
                return ContentUris.withAppendedId(uri, 7L)
            }
            override fun update(uri: Uri, values: ContentValues?, selection: String?,
                                selectionArgs: Array<out String>?): Int {
                check(values?.getAsInteger(pending) == 0)
                publish()
                return 1
            }
            override fun query(uri: Uri, projection: Array<out String>?, selection: String?,
                               selectionArgs: Array<out String>?, sortOrder: String?) =
                if (selection != null) null else MatrixCursor(arrayOf(pending)).apply {
                    check(readable)
                    newRow().add(if (committed) 0 else 1)
                }
            override fun delete(uri: Uri, selection: String?, selectionArgs: Array<out String>?): Int {
                discard()
                return 1
            }
        }
        ShadowContentResolver.registerProviderInternal(MediaStore.AUTHORITY, provider)
    }

    @Test
    fun missingFolderCursorIsNotAnEmptyRecordingList() {
        registerClipProvider(publish = {}, discard = {})
        assertThrows(IllegalStateException::class.java) { DvrFolder.clips(app) }
    }

    private fun failedPublish(committed: Boolean, readable: Boolean = true) {
        val lostReply = IllegalStateException("MediaStore update failed")
        var deleted = false
        registerClipProvider(committed, readable, { throw lostReply }, { deleted = true })
        put(1); put(2); put(end = true)
        fun save() = clip.finish {
            DvrFolder.shared.put(app, "clip.mp4", "video/mp4") { clip.drain(codec, mux, null) }
        }
        if (committed && readable) assertNull(save())
        else assertTrue(lostReply === assertThrows(IllegalStateException::class.java) { save() })
        assertFinishedWith(1, 2)
        assertEquals("Only a confirmed pending file may be deleted", readable && !committed, deleted)
    }

    @Test
    fun aLostPublishReplyDoesNotDeleteAnAlreadyVisibleClip() = failedPublish(committed = true)
    @Test
    fun failedPublicationDiscardsAConfirmedPendingClip() = failedPublish(committed = false)
    @Test
    fun unreadablePublicationStatePreservesTheClipAndReportsFailure() =
        failedPublish(committed = true, readable = false)

    @Test
    fun failedDiscardPreservesTheOriginalWriteError() {
        val write = IllegalStateException("Cannot finalize MP4")
        val cleanup = IllegalStateException("Cannot delete pending clip")
        registerClipProvider(publish = { error("Published a failed clip") }, discard = { throw cleanup })
        val failure = assertThrows(IllegalStateException::class.java) {
            DvrFolder.shared.put<Unit>(app, "clip.mp4", "video/mp4") { throw write }
        }
        assertTrue(failure === write)
        assertEquals(listOf(cleanup), failure.suppressed.toList())
    }

    @Test(timeout = 5000)
    @Config(shadows = [ShadowDvrInput::class, ShadowSurfaceEosCodec::class])
    fun aDifferentSizeFinishesTheExistingPicturesBeforeRearming() {
        put(1); put(2)
        ShadowDvrInput.answer = 1
        clip.feed(codec)
        assertFalse(clip.formatChanged)
        put(end = true)
        assertNull(clip.finish { clip.drain(codec, mux, sound) })
        assertTrue(clip.formatChanged)
        assertFinishedWith(1, 2)
    }

    @Test(timeout = 5000)
    @Config(shadows = [ShadowDvrInput::class, ShadowSurfaceEosCodec::class])
    fun aDifferentSizeBeforeAnyPictureRearmsAfterDiscardingTheEmptyClip() {
        ShadowDvrInput.answer = 1
        clip.feed(codec)
        put(end = true)
        val error = assertThrows(IllegalStateException::class.java) {
            clip.finish { clip.drain(codec, mux, sound) }
        }
        assertEquals(str(R.string.dvr_no_pictures), error.message)
        assertTrue(clip.formatChanged)
    }

    @Test
    @Config(shadows = [ShadowDvrInput::class, ShadowSurfaceEosCodec::class])
    fun aSizeChangeCannotMaskAnEncoderOrStorageFailure() {
        ShadowDvrInput.answer = 1
        clip.feed(codec)
        assertEquals("Storage low", clip.finish { "Storage low" })
        assertFalse(clip.formatChanged)
        assertThrows(IllegalStateException::class.java) { clip.finish { error("Could not publish") } }
        assertFalse(clip.formatChanged)
    }

    // Drive the real auto-record policy and output drain together. On an empty
    // encoder poll advance virtual time, so the card can outlast the five-second
    // codec watchdog without an expensive real-time wait or a racing test thread.
    private fun autoOutage(returns: Boolean) {
        val engine = FakeEngine()
        val settings = Settings(app).apply { autoRecord = true }
        var starts = 0
        val recorder = object : Recorder by engine {
            override fun start(std: VideoStd, wide: Boolean, osd: Boolean, mic: Boolean,
                               bitrate: DvrBitrate, done: (String) -> Unit): Clip {
                assertEquals(VideoStd.NTSC, std)
                ++starts
                return clip
            }
        }
        val control = DvrControl(engine, recorder, settings, Handler(Looper.getMainLooper()),
            {}, { error("Failed to start recording") }, {}, { _, _ -> }, { _, _ -> })
        fun poll(ms: Long, absent: Boolean) {
            ShadowSystemClock.advanceBy(Duration.ofMillis(ms))
            val video = RadioStatus.Video(org.json.JSONObject()
                .put("std", "NTSC").put("locked", true).put("signalAbsent", absent))
            control.update(video, true)
        }
        try {
            poll(0, false)
            poll(1250, false)
            assertEquals(1, starts)
            put(1)
            poll(250, true)
            put(2, us = 250_000) // a complete snow picture
            var empty = 0
            ShadowDvrInput.onStatus = {
                when (++empty) {
                    1 -> {
                        engine.screenGeneration++ // No Signal after a short lock
                        poll(750, true)
                    }
                    2 -> poll(6000, true)
                    3 -> {
                        poll(2500, true)
                        assertFalse(ShadowDvrInput.detached)
                        if (returns) {
                            engine.screenGeneration++
                            poll(250, false)
                            put(3, us = 9_750_000)
                        }
                    }
                    4 -> {
                        poll(1000, !returns)
                        assertEquals(!returns, ShadowDvrInput.detached)
                        if (returns) control.toggle(true)
                    }
                    else -> error("Missing end of stream")
                }
            }
            assertNull(clip.drain(codec, mux, null))
            assertEquals(4, empty)
            assertEquals(1, starts)
            assertTrue(ShadowDvrInput.detached)
            if (returns) assertFinishedWith(1, 2, 3) else assertFinishedWith(1, 2)
        } finally {
            ShadowDvrInput.onStatus = {}
            control.close()
        }
    }

    @Test(timeout = 5000)
    fun shortLockThenLongSnowAndCardFinalizeTheAutomaticClip() = autoOutage(false)

    @Test(timeout = 5000)
    fun signalReturningDuringTheCardWaitAppendsToTheOriginalClip() = autoOutage(true)

    /** A new picture size ends input while the last swap is blocked. Neither detach nor EOS has happened. */
    @Test(timeout = 5000)
    fun aFormatChangeArmsTheWatchdogBeforeEosAndKeepsWrittenPictures() {
        put(1); put(2)
        assertFalse(clip.stopping)
        ShadowDvrInput.formatChanged = true
        assertTrue(clip.stopping)

        val start = SystemClock.elapsedRealtime()
        val cut = asTimeGoesBy { clip.drain(codec, mux, sound) }
        assertEquals(str(R.string.dvr_encoder_stuck), cut)
        assertTrue(SystemClock.elapsedRealtime() - start > 5000)
        assertFalse(ShadowDvrInput.detached)
        assertFinishedWith(1, 2)
    }

    /** The encoder's surface fails (a graphics error) with two pictures written: they are the clip, and it says why. */
    @Test
    fun anErrorKeepsWhatWasWritten() {
        put(1); put(2)
        ShadowDvrInput.answer = -1
        val worker = Thread { while (file.length() < 2) Thread.sleep(1); clip.feed(codec) }.apply { start() }
        assertEquals(str(R.string.dvr_encoder_refused), clip.drain(codec, mux, sound))
        worker.join()
        assertFinishedWith(1, 2)
    }

    /** ... also when it was the encoder that failed, which then cannot be stopped: that is no error of the clip's. */
    @Test
    @Config(shadows = [ShadowDvrInput::class, ShadowKilledCodec::class])
    fun anEncoderThatWasKilledCostsNoClip() {
        assertThrows(IllegalStateException::class.java) { codec.stop() }
        val worker = Thread { while (!ShadowDvrInput.detached) Thread.sleep(1) }.apply { start() }
        clip.end(codec, Surface(SurfaceTexture(0)), worker)
        assertFalse(worker.isAlive)
    }

    private fun saveWithFailingCleanup(failStop: Boolean): String? {
        val cleanup = Shadow.extract<ShadowFailingCodecCleanup>(codec)
        cleanup.failStop = failStop
        put(1); put(end = true)
        ShadowDvrInput.onDetach = {}
        return clip.finish {
            DvrFolder.shared.put(app, "clip.mp4", "video/mp4") {
                val surface = Surface(SurfaceTexture(0))
                val worker = Thread { while (!ShadowDvrInput.detached) Thread.sleep(1) }.apply { start() }
                try {
                    clip.writeClip(codec, surface, worker, null) { mux }
                } finally {
                    assertEquals(1, cleanup.releases)
                    assertFalse(worker.isAlive)
                    assertFalse(surface.isValid)
                }
            }
        }
    }

    @Test
    @Config(shadows = [ShadowDvrInput::class, ShadowFailingCodecCleanup::class])
    fun codecReleaseFailureKeepsTheFinalizedClip() {
        val actions = mutableListOf<String>()
        registerClipProvider(publish = { actions.add("publish") }, discard = { actions.add("discard") })
        assertNull(saveWithFailingCleanup(failStop = false))
        assertFinishedWith(1)
        assertEquals(listOf("publish"), actions)
    }

    @Test
    @Config(shadows = [ShadowDvrInput::class, ShadowFailingCodecCleanup::class, ShadowDeafMuxer::class])
    fun failedFinalizationDiscardsTheFileEvenWhenCodecStopAndReleaseFail() {
        val actions = mutableListOf<String>()
        registerClipProvider(publish = { actions.add("publish") }, discard = { actions.add("discard") })
        val failure = IllegalStateException("Cannot finalize MP4")
        ShadowDeafMuxer.took()
        ShadowDeafMuxer.stopFailure = failure
        try {
            assertTrue(failure === assertThrows(IllegalStateException::class.java) {
                saveWithFailingCleanup(failStop = true)
            })
            assertEquals(1 to 1, ShadowDeafMuxer.took())
            assertEquals(listOf("discard"), actions)
        } finally { ShadowDeafMuxer.stopFailure = null }
    }

    @Test
    fun anErrorBeforeTheFirstPictureIsNoClip() {
        ShadowDvrInput.answer = -1
        clip.feed(codec)
        assertEquals(str(R.string.dvr_encoder_refused),
            assertThrows(IllegalStateException::class.java) { clip.drain(codec, mux, sound) }.message)
    }

    /** Stop before the recording volume fills up. */
    @Test
    fun aClipEndsWhileThereIsStillRoom() {
        put(1)
        var wentOn = false
        val filling = Thread {
            while (file.length() < 1) Thread.sleep(1)
            ShadowSystemClock.advanceBy(Duration.ofSeconds(5))
            Thread.sleep(50)
            put(2)
            for (i in 1..500) if (file.length() < 2) Thread.sleep(10)
            wentOn = file.length() == 2L
            free(299)
            ShadowSystemClock.advanceBy(Duration.ofSeconds(1))
        }.apply { start() }
        assertEquals(str(R.string.dvr_storage_low), clip.drain(codec, mux, sound))
        filling.join()
        assertTrue(wentOn)
        assertFinishedWith(1, 2)
    }

    /** ... also before its first picture: what is said is that, not that there were no pictures. */
    @Test
    fun aFullPhoneIsNoClip() {
        free(299)
        assertEquals(str(R.string.dvr_storage_low),
            assertThrows(IllegalStateException::class.java) { asTimeGoesBy { clip.drain(codec, mux, sound) } }.message)
    }

    /** The picture was lost at 50 ms, and the microphone went on: a player would show the last picture meanwhile. */
    @Test
    fun theSoundEndsWithTheLastPicture() {
        hear(101, 102, 103, 104, 105)
        put(1); put(2, us = 50_000); put(end = true)
        assertNull(clip.drain(codec, mux, sound))
        assertFinishedWith(1, 101, 2, 102, 103)
        assertFalse(sound!!.failed)
    }

    /** A sound track with nothing in it would cost the clip its file: it has the frame from before the clip, at least. */
    @Test
    fun aClipCutAfterItsFirstPictureHasSomeSound() {
        hear(101)
        put(1, us = 1_000_000)
        ShadowDvrInput.answer = -1
        val worker = Thread { while (file.length() < 1) Thread.sleep(1); clip.feed(codec) }.apply { start() }
        assertEquals(str(R.string.dvr_encoder_refused), clip.drain(codec, mux, sound))
        worker.join()
        assertEquals(2, file.length())
        assertEquals(1, file.readBytes().first().toInt())
    }

    @Test
    @Config(shadows = [ShadowDvrInput::class, ShadowMic::class, ShadowDeafMuxer::class])
    fun soundThatCannotBeWrittenCostsNoPictures() {
        ShadowDeafMuxer.took()
        hear(101, 102, 103)
        put(1); put(2, us = 50_000); put(3, us = 100_000); put(end = true)
        assertNull(clip.drain(codec, mux, sound))
        assertEquals(2 to 3, ShadowDeafMuxer.took())
        assertTrue(sound!!.failed)
    }
}
