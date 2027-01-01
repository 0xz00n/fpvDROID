package com.fpvdroid.app

import android.Manifest
import android.app.Activity
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import org.robolectric.Robolectric
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.Shadows.shadowOf
import org.robolectric.annotation.Config
import org.robolectric.shadows.ShadowToast
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit

@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35], shadows = [RecordingUsbManager::class])
class DvrControlTest : ReceiverSteps() {
    private fun clip(id: Long, bytes: Long, millis: Long) =
        SavedClip(id, bytes, millis, added = id * 100, name = "fpvDROID-$id.mp4")

    @Test
    fun countsClipsAndOpensTheirFolder() {
        fake.clips = listOf(clip(1, 200_000_000, 300_000), clip(2, 112_300_000, 152_400), clip(3, 100_000_000, 100_000))
        running()
        dvr.keepAndCountClips()
        waitUntil("the clips counted") { counted?.count == 3 }
        assertEquals("3 clips · 412 MB · 9 min 12 s", counted!!.summary(app.resources))
        assertTrue(DvrFolder.shared.open(activity, made = true))
        val opened = checkNotNull(shadowOf(activity).nextStartedActivity)
        assertEquals(android.content.Intent.ACTION_VIEW, opened.action)
        assertEquals("vnd.android.document/directory", opened.type)
        assertEquals("content://com.android.externalstorage.documents/document/primary%3AMovies%2FfpvDROID",
            opened.data.toString())
        assertEquals("com.google.android.documentsui", opened.`package`)
        fake.locked = true
        advance(300)
        toggleRecording()
        fake.clips = fake.clips + clip(4, 1_000_000_000, 3_200_000)
        checkNotNull(fake.clipDone).invoke("Saved test clip")
        waitUntil("the new clip counted") { counted?.count == 4 }
        assertEquals("4 clips · 1.4 GB · 1 h 2 min", counted!!.summary(app.resources))
        assertEquals("1 clip · 800 kB · 42 s", DvrClips(1, 800_000, 42_000).summary(app.resources))
        assertEquals("No clips", DvrClips(0, 0, 0).summary(app.resources))
    }

    @Test
    fun countsFreeSpaceAndKeepsTheClipsToALimit() {
        fake.clips = listOf(clip(1, 9_000_000_000, 100_000), clip(2, 3_100_000_000, 152_400),
            clip(3, 15_000_000_000, 200_000), clip(4, 4_300_000_000, 100_000))
        fake.free = 41_234_000_000
        running()
        dvr.keepAndCountClips()
        waitUntil("the clips counted") { counted?.count == 4 }
        assertEquals("4 clips · 31.4 GB · 9 min 12 s", counted!!.summary(app.resources))
        assertEquals(fake.free, freeBytes)
        assertEquals(0, savedSettings().dvrKeepGb)
        assertEquals(emptyList<Long>(), fake.deleted.toList())
        fake.free = 53_334_000_000
        settings.dvrKeepGb = 20
        dvr.keepAndCountClips()
        waitUntil("the clips counted again") { counted?.count == 2 }
        assertEquals("2 clips · 19.3 GB · 5 min 0 s", counted!!.summary(app.resources))
        assertEquals(fake.free, freeBytes)
        assertEquals(20, savedSettings().dvrKeepGb)
        assertEquals(listOf(1L, 2L), fake.deleted.toList())
        assertEquals(DvrClips(2, 12_100_000_000, 252_400) to 20, removed)
        for (limit in listOf(35, 0)) {
            settings.dvrKeepGb = limit
            counted = null
            dvr.keepAndCountClips()
            waitUntil("the clips counted with limit $limit") { counted?.count == 2 }
            assertEquals(limit, savedSettings().dvrKeepGb)
            assertEquals(listOf(1L, 2L), fake.deleted.toList())
        }
    }

    private fun countWithLimit(recorder: Recorder) {
        running()
        settings.dvrKeepGb = 1
        var finished = false
        val control = DvrControl(fake, recorder, settings, Handler(Looper.getMainLooper()),
            {}, {}, {}, { clips, free -> counted = clips; freeBytes = free; finished = true },
            { gone, limit -> removed = gone to limit })
        try {
            control.keepAndCountClips()
            waitUntil("retention finished") { finished }
        } finally { control.close() }
    }

    @Test
    fun aFailedDeleteStopsRetentionAndReportsEarlierRemovals() {
        fake.clips = (1L..4L).map { clip(it, 900_000_000, 1000) }
        fake.free = 5_000_000_000
        val attempts = mutableListOf<Long>()
        countWithLimit(object : Recorder by fake {
            override fun delete(clip: SavedClip): Boolean {
                attempts += clip.id
                if (clip.id == 2L) error("MediaStore deletion failed")
                return fake.delete(clip)
            }
        })
        assertEquals(listOf(1L, 2L), attempts)
        assertEquals(listOf(1L), fake.deleted.toList())
        assertEquals(DvrClips(1, 900_000_000, 1000) to 1, removed)
        assertEquals(DvrClips(3, 2_700_000_000, 3000), counted)
        assertEquals(fake.free, freeBytes)
    }

    @Test
    fun lostDeleteReplyRefreshesTheCountWithoutClaimingAnUnconfirmedDeletion() {
        fake.clips = (1L..4L).map { clip(it, 900_000_000, 1000) }
        countWithLimit(object : Recorder by fake {
            override fun delete(clip: SavedClip): Boolean {
                fake.delete(clip)
                if (clip.id == 2L) error("Lost reply")
                return true
            }
        })
        assertEquals(listOf(1L, 2L), fake.deleted.toList())
        assertEquals(DvrClips(1, 900_000_000, 1000) to 1, removed)
        assertEquals(DvrClips(2, 1_800_000_000, 2000), counted)
    }

    @Test
    fun aFailedFolderQueryInvalidatesOldFigures() {
        counted = DvrClips(1, 900_000_000, 1000)
        freeBytes = 5_000_000_000
        countWithLimit(object : Recorder by fake {
            override fun clips(): List<SavedClip> = error("MediaStore unavailable")
        })
        assertNull(counted)
        assertNull(freeBytes)
        assertNull(removed)
    }

    @Test
    fun lostReplyAndFailedRecountDoNotPublishAnEstimatedCount() {
        fake.clips = (1L..4L).map { clip(it, 900_000_000, 1000) }
        countWithLimit(object : Recorder by fake {
            override fun clips(): List<SavedClip> {
                check(fake.deleted.isEmpty())
                return fake.clips
            }
            override fun delete(clip: SavedClip): Boolean {
                fake.delete(clip)
                if (clip.id == 2L) error("Lost reply")
                return true
            }
        })
        assertEquals(DvrClips(1, 900_000_000, 1000) to 1, removed)
        assertNull(counted)
    }

    @Test
    fun unavailableFreeSpaceKeepsTheClipCountAndRemovalNotice() {
        fake.clips = listOf(clip(1, 900_000_000, 1000), clip(2, 800_000_000, 2000))
        freeBytes = 5_000_000_000
        countWithLimit(object : Recorder by fake {
            override fun free(): Long? = error("Storage unavailable")
        })
        assertEquals(DvrClips(1, 900_000_000, 1000) to 1, removed)
        assertEquals(DvrClips(1, 800_000_000, 2000), counted)
        assertNull(freeBytes)
    }

    @Test
    fun retentionCountsImmediatelyButWaitsForTheClipWarningAndAnyLaterNotice() {
        running()
        fake.locked = true
        advance(300)
        settings.dvrKeepGb = 1
        fake.clips = listOf(clip(1, 900_000_000, 1000), clip(2, 900_000_000, 1000))
        val ui = Handler(Looper.getMainLooper())
        var notice = ""
        var until = 0L
        fun message(text: String) {
            notice = text
            until = SystemClock.elapsedRealtime() + 1000
        }
        val control = DvrControl(fake, fake, settings, ui,
            ::message, { error("Recording refused") }, {}, { clips, _ -> counted = clips },
            { gone, limit -> ui.afterNotice({ until }) { message("Removed ${gone.count} for $limit GB") } })
        try {
            control.update(status?.video, true)
            control.toggle(true)
            checkNotNull(fake.clipDone).invoke("Microphone failed")
            waitUntil("retention finished") { counted?.count == 1 }
            assertEquals("Microphone failed", notice)

            advance(600)
            message("Screen centered")
            advance(600)
            assertEquals("Screen centered", notice)
            advance(500)
            assertEquals("Removed 1 for 1 GB", notice)
        } finally { control.close() }
    }

    @Test
    fun pendingRemovalNoticeIsDroppedOnQuit() {
        val ui = Handler(Looper.getMainLooper())
        var until: Long? = SystemClock.elapsedRealtime() + 100
        ui.afterNotice({ until }) { error("Reported after quit") }
        until = null
        looper.idleFor(200, TimeUnit.MILLISECONDS)
    }

    @Test
    fun changingTheLimitDuringAQueryPreservesClipsAndReportsOnlyTheFreshCount() {
        running()
        val queried = CountDownLatch(1)
        val resume = CountDownLatch(1)
        val recorder = object : Recorder by fake {
            override fun clips(): List<SavedClip> {
                val snapshot = fake.clips
                queried.countDown()
                check(resume.await(5, TimeUnit.SECONDS))
                return snapshot
            }
        }
        val counts = mutableListOf<Int>()
        val control = DvrControl(fake, recorder, settings, Handler(Looper.getMainLooper()),
            {}, {}, {}, { clips, _ -> counts += checkNotNull(clips).count }, { _, _ -> error("Used obsolete limit") })
        try {
            fake.clips = listOf(clip(1, 900_000_000, 1000), clip(2, 900_000_000, 1000))
            settings.dvrKeepGb = 1
            control.keepAndCountClips()
            assertTrue(queried.await(5, TimeUnit.SECONDS))
            settings.dvrKeepGb = 0
            fake.clips = fake.clips + clip(3, 100_000_000, 1000)
            control.keepAndCountClips()
            resume.countDown()
            waitUntil("fresh clip count") { counts.isNotEmpty() }
            assertEquals(listOf(3), counts)
            assertTrue(fake.deleted.isEmpty())
        } finally {
            control.close()
            resume.countDown()
        }
    }

    @Test
    fun recordingCanBeStoppedThroughLossOfSyncAndScanningFinalizesTheClip() {
        running()
        fake.locked = true
        advance(300)
        toggleRecording()
        fake.locked = false
        fake.screenGeneration = 2
        advance(300)
        assertFalse(fake.clipStopped)
        assertTrue(dvr.state is RecordState.Recording)
        fake.scan(f2, false)
        assertTrue(fake.clipStopped)
        checkNotNull(fake.clipDone).invoke("Saved test clip")
    }

    @Test
    fun autoRecordIsOneSwitchOffByDefaultAndItsClipRunsThroughABlink() {
        assertFalse(savedSettings().autoRecord)
        running()
        settings.autoRecord = true
        assertTrue(savedSettings().autoRecord)
        fake.locked = true
        advance(1500)
        checkNotNull(fake.clipDone)
        fake.locked = false
        advance(500)
        assertFalse(fake.clipStopped)
        // A fade and a new picture, both before Android polls.
        fake.screenGeneration += 2
        fake.locked = true
        advance(1500)
        assertFalse(fake.clipStopped)
    }

    @Test
    fun autoRecordWaitsForLockAndHonoursManualStopUntilTheNextFeed() {
        running()
        settings.autoRecord = true
        assertTrue(savedSettings().autoRecord)
        fake.locked = true
        advance(700)
        assertEquals(null, fake.clipDone)
        fake.locked = false
        advance(300)
        fake.locked = true
        advance(1500)
        val first = checkNotNull(fake.clipDone)
        toggleRecording()
        first("Saved test clip")
        advance(1500)
        assertTrue(fake.clipDone === first)
        // a loss that a clip would have gone on through is not a new feed
        fake.screenGeneration += 2
        advance(1500)
        assertTrue(fake.clipDone === first)
        fake.screenGeneration++
        advance(10_500)
        fake.screenGeneration++
        advance(1500)
        assertTrue(fake.clipDone !== first)
    }

    @Test
    fun reacquisitionWaitsForThePreviousClipToFinishSaving() {
        running()
        settings.autoRecord = true
        fake.locked = true
        advance(1500)
        val first = checkNotNull(fake.clipDone)
        fake.screenGeneration = 2
        advance(10_500)
        assertTrue(fake.clipStopped)
        fake.screenGeneration = 3
        advance(1500)
        assertTrue(fake.clipDone === first)
        first("Saved test clip")
        advance(250) // Quest reevaluates auto-record on the next status poll.
        assertTrue(fake.clipDone !== first)
    }

    @Test
    fun customBitrateOnlyChangesSubsequentClips() {
        running()
        fake.locked = true
        advance(300)
        assertEquals(DEFAULT_DVR_BITRATE, savedSettings().dvrBitrate)
        settings.dvrBitrate = 8_750_000
        settings.dvrQuality = DvrQuality.CUSTOM
        assertEquals(8_750_000, savedSettings().dvrBitrate)
        assertEquals(8_750_000, DvrFormat.sizes(VideoStd.NTSC, false).first().mediaFormat("video/hevc", 8_750_000)
            .getInteger(android.media.MediaFormat.KEY_BIT_RATE))
        toggleRecording()
        assertEquals(8_750_000, fake.clipBitrate)
        settings.dvrQuality = DvrQuality.BALANCED
        assertEquals(DvrQuality.BALANCED, savedSettings().dvrQuality)
        assertEquals(8_750_000, savedSettings().dvrBitrate) // retained for the next custom edit
        assertEquals(8_750_000, fake.clipBitrate)
    }

    @Test
    fun rejectedHevcEglSurfaceClosesBeforeAvcFeedsOnItsOwnThread() {
        val output = DvrFormat.sizes(VideoStd.PAL, false).single()
        val candidates = listOf("video/hevc", "video/avc").map { mime ->
            DvrCandidate(output, DvrEncoder(mime, 1..12_000_000, mime), DEFAULT_DVR_BITRATE)
        }
        val events = java.util.Collections.synchronizedList(mutableListOf<String>())
        val input = startDvrCandidate(candidates) { candidate ->
            val mime = candidate.encoder.mime
            var owner: Thread? = null
            startDvrInput({
                events.add("open $mime")
                owner = Thread.currentThread()
                mime == "video/avc"
            }, {
                events.add("feed $mime on owner=${Thread.currentThread() === owner}")
            }, {
                events.add("close $mime on owner=${Thread.currentThread() === owner}")
            })
        }
        checkNotNull(input).join()
        assertEquals(listOf("open video/hevc", "close video/hevc on owner=true", "open video/avc",
            "feed video/avc on owner=true", "close video/avc on owner=true"), events)
    }

    @Test
    fun squareRasterAndCodecFallbackRespectTheRequestedRate() {
        val (ntsc, cropped) = DvrFormat.sizes(VideoStd.NTSC, false)
        val pal = DvrFormat.sizes(VideoStd.PAL, false).single()
        val avc = DvrEncoder("avc", 1..20_000_000, "video/avc")
        val hevc = DvrEncoder("hevc", 1..10_000_000, "video/hevc")
        val formats = mapOf(ntsc to listOf(avc, hevc), cropped to listOf(hevc), pal to listOf(avc))
        val balanced = DvrBitrate(DvrQuality.BALANCED, DEFAULT_DVR_BITRATE)
        assertEquals(listOf(DvrCandidate(ntsc, hevc, 7_000_000), DvrCandidate(cropped, hevc, 7_000_000),
            DvrCandidate(ntsc, avc, 8_000_000)), DvrEncoders.candidates(formats, VideoStd.NTSC, false, balanced))
        val best = balanced.copy(quality = DvrQuality.BEST)
        assertEquals(10_000_000, DvrEncoders.candidates(formats, VideoStd.NTSC, false, best).first().bitrate)
        val custom = DvrBitrate(DvrQuality.CUSTOM, 12_000_000)
        assertEquals(listOf(DvrCandidate(ntsc, avc, custom.custom)),
            DvrEncoders.candidates(formats, VideoStd.NTSC, false, custom))
        val analog = VideoStd.of(hdzero = false)
        assertTrue(analog.all { DvrEncoders.supports(formats, it, false, custom) })
        assertFalse(analog.all { DvrEncoders.supports(formats, it, false, custom.copy(custom = 21_000_000)) })
        assertEquals(9_000_000, balanced.target(DvrFormat(720, 536, 90), hevc))
        // A 16:9 camera's clip is a raster of its own: no encoder for it, no recording offered.
        assertTrue(DvrEncoders.candidates(formats, VideoStd.NTSC, true, balanced).isEmpty())
        assertFalse(DvrEncoders.supports(formats, VideoStd.NTSC, true, balanced))

        // Square pixels: every raster is the camera's shape (the decoder's picture over the rows it keeps), the
        // decoder's own rows within 0.2 %, the 480-line crop within 1 %; each has its bitrates.
        val any = DvrEncoder("any", 1..100_000_000, "video/hevc")
        for (std in analog) for (wide in listOf(false, true)) {
            val lines = std.height
            DvrFormat.sizes(std, wide).forEachIndexed { i, size ->
                val shape = (if (wide) 16.0 / 9 else 4.0 / 3) * lines / size.height
                assertEquals("$size", shape, size.width.toDouble() / size.height, shape * if (i == 0) 0.002 else 0.01)
                assertEquals("$size", if (i == 0) lines else lines - 4, size.height)
                assertEquals("$size", 0, size.width % 2)
                assertTrue("$size", balanced.target(size, any) != null)
                assertTrue("$size", size in DvrFormat.all)
            }
        }

        // HDZero: the decoder's own pixels where they are square already (720p60 shown at 4:3, the 540 modes), and
        // widened as the goggles show the rest (720p60 at 16:9, 1080p30); 540's crop of 16s leaves out four rows at
        // each edge. The 540 modes and 1080p30 have one shape whatever the VTX says.
        assertEquals(listOf(DvrFormat(960, 720, 60)), DvrFormat.sizes(VideoStd.HDZERO_720P60, false))
        assertEquals(listOf(DvrFormat(1280, 720, 60)), DvrFormat.sizes(VideoStd.HDZERO_720P60, true))
        for (wide in listOf(false, true)) {
            assertEquals(listOf(DvrFormat(720, 536, 90), DvrFormat(720, 528, 90)),
                DvrFormat.sizes(VideoStd.HDZERO_540P90, wide))
            assertEquals(listOf(DvrFormat(720, 536, 60), DvrFormat(720, 528, 60)),
                DvrFormat.sizes(VideoStd.HDZERO_540P60, wide))
            assertEquals(listOf(DvrFormat(1920, 1080, 30)), DvrFormat.sizes(VideoStd.HDZERO_1080P30, wide))
        }
        for (std in VideoStd.of(hdzero = true)) for (wide in listOf(false, true)) for (size in DvrFormat.sizes(std, wide)) {
            assertTrue("$size", size.height <= std.height && (std.height - size.height) % 2 == 0)
            assertTrue("$size", balanced.target(size, any) != null)
            assertTrue("$size", size in DvrFormat.all)
        }
        assertEquals(11_000_000, balanced.target(DvrFormat(1280, 720, 60), any))
        assertEquals(12_000_000, balanced.target(DvrFormat(1920, 1080, 30), any))
    }

    /** Each of the status's names for a picture is a [VideoStd], the HDZero modes of one raster and rate as one. */
    @Test
    fun theStatusNamesEachStandard() {
        val named = mapOf("NTSC" to VideoStd.NTSC, "PAL" to VideoStd.PAL,
            "HDZero 720p60" to VideoStd.HDZERO_720P60, "HDZero 960x720p60" to VideoStd.HDZERO_720P60,
            "HDZero 540p90" to VideoStd.HDZERO_540P90, "HDZero 540p90 crop" to VideoStd.HDZERO_540P90,
            "HDZero 540p60" to VideoStd.HDZERO_540P60, "HDZero 1080p30" to VideoStd.HDZERO_1080P30)
        for ((name, std) in named) assertEquals(name, std, VideoStd.named(name))
        for (name in listOf("", "HDZero 1080p24", "HDZero 720p50", "hdzero 720p60")) assertEquals(name, null, VideoStd.named(name))
        assertEquals(VideoStd.entries.toSet(), named.values.toSet())
        assertEquals(listOf(VideoStd.NTSC, VideoStd.PAL), VideoStd.of(hdzero = false))
    }

    /**
     * Record HDZero at the aspect reported by the VTX. A rate change on the same channel keeps the clip
     * going. A scan stops input and Auto-record can start a new clip in the next mode.
     */
    @Test
    fun anHdzeroPictureIsRecordedAtTheShapeItsVtxSays() {
        savedSettings().hdzero = true
        running()
        assertTrue(fake.watchHdz)
        fake.locked = true
        fake.hdzAspect = "16:9"
        advance(300)
        toggleRecording()
        assertEquals(VideoStd.HDZERO_720P60, fake.clipStd)
        assertTrue("the VTX's shape, not the analog camera's", fake.clipWide)
        assertEquals(11_000_000, fake.clipBitrate)
        assertTrue(dvr.state is RecordState.Recording)
        pickRate(SampleRate.R20)
        assertEquals(call("watch", f2, false, "hdzero"), fake.calls("watch").last())
        advance(300)
        assertFalse(fake.clipStopped)
        // The scan stops input. The clip can still finish saving.
        fake.scan(f2, true)
        assertTrue(fake.clipStopped)
        checkNotNull(fake.clipDone).invoke("Saved test clip")

        fake.clipDone = null
        fake.hdzStd = FakeEngine.Std("HDZero 540p90 crop", 90.0)
        fake.finishScan(emptyList())
        settings.autoRecord = true
        advance(1500)
        checkNotNull(fake.clipDone)
        assertEquals(VideoStd.HDZERO_540P90, fake.clipStd)
    }

    // Only Android's permission API needs an Activity. No viewer or JNI.
    private val activity by lazy { Robolectric.buildActivity(Activity::class.java).setup().get() }
    private val mic by lazy { MicSwitch(activity, settings) {} }

    /** The permission request Android was given last (null: none), and the user's answer to it. */
    private fun micRequest() = shadowOf(activity).lastRequestedPermission
    private fun answerMic(allowed: Boolean) {
        val request = micRequest()
        assertEquals(listOf(Manifest.permission.RECORD_AUDIO), request.requestedPermissions.toList())
        if (allowed) shadowOf(app).grantPermissions(Manifest.permission.RECORD_AUDIO)
        mic.answered(request.requestCode)
        settle()
    }

    private fun recordAClip() {
        advance(300)
        toggleRecording()
        toggleRecording()
        checkNotNull(fake.clipDone).invoke("Saved test clip")
    }

    @Test
    fun theMicrophoneIsOffAndNotAskedForUntilItsSwitchIsTurnedOn() {
        running()
        fake.locked = true
        assertFalse(savedSettings().dvrMic)
        recordAClip()
        assertFalse(fake.clipMic)
        settings.dvrOsd = false
        settings.dvrOsd = true
        assertNull(micRequest())

        mic.turnOn()
        assertNotNull(micRequest())
        assertFalse("on before Android allows it", savedSettings().dvrMic)
        answerMic(allowed = true)
        assertTrue(savedSettings().dvrMic)
        recordAClip()
        assertTrue(fake.clipMic)

        settings.dvrMic = false
        assertFalse(savedSettings().dvrMic)
        recordAClip()
        assertFalse(fake.clipMic)
    }

    @Test
    fun aMicrophoneRefusedLeavesItsSwitchOff() {
        running()
        fake.locked = true
        mic.turnOn()
        answerMic(allowed = false)
        assertFalse(savedSettings().dvrMic)
        assertEquals(str(R.string.dvr_mic_not_allowed, str(R.string.app_name)), ShadowToast.getTextOfLatestToast())
        recordAClip()
        assertFalse(fake.clipMic)
    }

    /** Allowed "only this time", or taken back in Android's settings: said when the app opens, and not asked for again. */
    @Test
    fun aMicrophoneTakenBackTurnsItsSwitchOffWhenTheAppOpens() {
        savedSettings().dvrMic = true
        running()
        mic.check()
        assertFalse(savedSettings().dvrMic)
        assertEquals(str(R.string.dvr_mic_not_allowed, str(R.string.app_name)), ShadowToast.getTextOfLatestToast())
        assertNull(micRequest())
    }

    @Test
    fun aMicrophoneStillAllowedStaysOnWithoutAsking() {
        shadowOf(app).grantPermissions(Manifest.permission.RECORD_AUDIO)
        savedSettings().dvrMic = true
        running()
        mic.check()
        assertTrue(savedSettings().dvrMic)
        assertNull(micRequest())
    }

    /**
     * HDZero: Record OSD (on by default) is the clip's, as the switch stands when it starts: off, the next clip is
     * made without the OSD, which stays on screen.
     */
    @Test
    fun recordHdzeroOsdIsTakenByTheClipThatStarts() {
        savedSettings().hdzero = true
        assertTrue(savedSettings().dvrOsd)
        running()
        fake.locked = true
        advance(300)
        toggleRecording()
        assertTrue(fake.clipOsd)
        toggleRecording()
        assertTrue(fake.clipStopped)
        checkNotNull(fake.clipDone).invoke("Saved test clip")
        settings.dvrOsd = false
        assertFalse(savedSettings().dvrOsd)
        assertEquals("the OSD is still shown", true, fake.osdShown)
        advance(300)
        toggleRecording()
        assertFalse(fake.clipOsd)
    }
}
