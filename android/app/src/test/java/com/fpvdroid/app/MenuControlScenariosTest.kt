package com.fpvdroid.app

import android.Manifest
import android.content.pm.PackageManager
import android.graphics.Bitmap
import android.graphics.Canvas
import android.os.SystemClock
import android.view.MotionEvent
import android.view.View
import android.view.ViewGroup
import android.view.accessibility.AccessibilityNodeInfo
import android.widget.ScrollView
import android.widget.TextView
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
import java.time.Duration

/** The menu's sliders, switches and choices, under a finger and a screen reader. Against the fake native side. */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35], qualifiers = AppHarness.PHONE, shadows = [RecordingUsbManager::class])
class MenuControlScenariosTest : MenuScenarioSteps() {
    @Test
    fun recordingCanBeStoppedThroughLossOfSyncAndScanningFinalizesTheClip() {
        running()
        fake.locked = true
        advance(300)
        assertFalse(recordButton(R.string.record).isShown)
        closeTheMenu()
        tapOn(recordButton(R.string.record))
        assertFalse(menuShowing)
        fake.locked = false
        fake.screenGeneration = 2
        advance(300)
        assertFalse(fake.clipStopped)
        assertTrue(recordButton(R.string.record_stop).isEnabled)
        activity.onBackPressed()
        fades()
        click(pill(R.string.scan))
        assertTrue(fake.clipStopped)
        checkNotNull(fake.clipDone).invoke("Saved test clip")
        assertFalse(recordButton(R.string.record).isShown)
    }

    @Test
    fun autoRecordIsOneSwitchOffByDefaultAndItsClipRunsThroughABlink() {
        assertFalse(savedSettings().autoRecord)
        running()
        showTab(R.string.tab_dvr)
        assertTrue(views(menu).none { it is TextView && it.text.toString() == "Auto-stop" })
        click(control(R.string.dvr_auto_record))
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
        showTab(R.string.tab_dvr)
        click(control(R.string.dvr_auto_record))
        assertTrue(savedSettings().autoRecord)
        fake.locked = true
        advance(700)
        assertEquals(null, fake.clipDone)
        fake.locked = false
        advance(300)
        fake.locked = true
        advance(1500)
        val first = checkNotNull(fake.clipDone)
        closeTheMenu()
        tapOn(recordButton(R.string.record_stop))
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
        showTab(R.string.tab_dvr)
        click(control(R.string.dvr_auto_record))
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
        assertTrue(fake.clipDone !== first)
    }

    @Test
    fun shortMenuCanScrollToDvrWhileKeepingThePreviewVisible() {
        running()
        layOut(w = 1600, h = 640)
        val recordingTab = tab(R.string.tab_dvr)
        val rail = recordingTab.parent.parent as android.widget.ScrollView
        assertTrue(rail.canScrollVertically(1))
        rail.scrollTo(0, recordingTab.bottom)
        val visible = android.graphics.Rect()
        assertTrue(recordingTab.getGlobalVisibleRect(visible))
        assertEquals(recordingTab.height, visible.height())
        assertTrue(preview().getGlobalVisibleRect(visible))
        val centre = at(recordingTab)
        val down = SystemClock.uptimeMillis()
        finger(MotionEvent.ACTION_DOWN, centre[0], centre[1], down)
        finger(MotionEvent.ACTION_UP, centre[0], centre[1], down)
        settle()
        assertEquals(Tab.DVR, menu.tab)
    }

    @Test
    fun dvrTabCountsTheClipsAndOpensTheirFolder() {
        fake.clips = listOf(clip(1, 200_000_000, 300_000), clip(2, 112_300_000, 152_400), clip(3, 100_000_000, 100_000))
        running()
        showTab(R.string.tab_dvr)
        val row = control(R.string.dvr_recordings).parent as SettingRow
        waitUntil("the clips counted") { row.detailView.text.toString() != DvrFolder.PATH }
        assertEquals("3 clips · 412 MB · 9 min 12 s in Movies/fpvDROID", row.detailView.text.toString())
        click(control(R.string.dvr_recordings))
        val opened = checkNotNull(org.robolectric.Shadows.shadowOf(activity).nextStartedActivity)
        assertEquals(android.content.Intent.ACTION_VIEW, opened.action)
        assertEquals("vnd.android.document/directory", opened.type)
        assertEquals("content://com.android.externalstorage.documents/document/primary%3AMovies%2FfpvDROID",
            opened.data.toString())
        assertEquals("com.google.android.documentsui", opened.`package`)
        // A clip saved is counted at once.
        fake.locked = true
        advance(300)
        closeTheMenu()
        tapOn(recordButton(R.string.record))
        fake.clips = fake.clips + clip(4, 1_000_000_000, 3_200_000)
        checkNotNull(fake.clipDone).invoke("Saved test clip")
        waitUntil("the new clip counted") { row.detailView.text.startsWith("4 clips") }
        assertEquals("4 clips · 1.4 GB · 1 h 2 min in Movies/fpvDROID", row.detailView.text.toString())
        assertEquals("1 clip · 800 kB · 42 s", DvrClips(1, 800_000, 42_000).summary(app.resources))
        assertEquals("No clips", DvrClips(0, 0, 0).summary(app.resources))
    }

    /** A clip of [bytes] and [millis] in the DVR's folder: the higher its [id], the later it was added. */
    private fun clip(id: Long, bytes: Long, millis: Long) = SavedClip(id, bytes, millis, added = id * 100, name = "fpvDROID-$id.mp4")

    @Test
    fun dvrTabShowsTheSpaceFreeAndKeepsTheClipsToALimit() {
        // oldest first: 9 + 3.1 + 15 + 4.3 = 31.4 GB
        fake.clips = listOf(clip(1, 9_000_000_000, 100_000), clip(2, 3_100_000_000, 152_400),
            clip(3, 15_000_000_000, 200_000), clip(4, 4_300_000_000, 100_000))
        fake.free = 41_234_000_000
        running()
        showTab(R.string.tab_dvr)
        val row = control(R.string.dvr_recordings).parent as SettingRow
        waitUntil("the clips counted") { row.detailView.text.toString() != DvrFolder.PATH }
        assertEquals("4 clips · 31.4 GB · 9 min 12 s in Movies/fpvDROID\n41.2 GB free on this phone",
            row.detailView.text.toString())
        assertEquals(emptyList<Long>(), fake.deleted.toList())   // all kept: none deleted
        val keepButton = control(R.string.dvr_keep) as TextView
        assertEquals("All", keepButton.text.toString())
        fun choose(label: String) {
            click(keepButton)
            val chooser = org.robolectric.shadows.ShadowAlertDialog.getLatestAlertDialog()
            val at = (0 until chooser.listView.count).first { chooser.listView.adapter.getItem(it).toString() == label }
            chooser.listView.performItemClick(null, at, 0)
        }
        // under what the clips come to: asked first, and Cancel keeps them all
        choose("20 GB")
        var confirm = org.robolectric.shadows.ShadowAlertDialog.getLatestAlertDialog()
        assertEquals("The clips come to 31.4 GB. The oldest are deleted now, until the rest fit in 20 GB.",
            org.robolectric.Shadows.shadowOf(confirm).message.toString())
        confirm.getButton(android.app.AlertDialog.BUTTON_NEGATIVE).performClick()
        settle()
        assertEquals(0, savedSettings().dvrKeepGb)
        assertEquals("All", keepButton.text.toString())
        // Delete: kept, and the oldest go at once until the rest fit, said in a toast
        fake.free = 53_334_000_000
        choose("20 GB")
        confirm = org.robolectric.shadows.ShadowAlertDialog.getLatestAlertDialog()
        confirm.getButton(android.app.AlertDialog.BUTTON_POSITIVE).performClick()
        waitUntil("the clips counted again") { row.detailView.text.startsWith("2 clips ") }
        assertEquals("2 clips · 19.3 GB · 5 min 0 s in Movies/fpvDROID\n53.3 GB free on this phone",
            row.detailView.text.toString())
        assertEquals(20, savedSettings().dvrKeepGb)
        assertEquals("20 GB", keepButton.text.toString())
        assertEquals(listOf(1L, 2L), fake.deleted.toList())
        assertEquals("Deleted 2 oldest clips (12.1 GB) to keep within 20 GB",
            org.robolectric.shadows.ShadowToast.getTextOfLatestToast())
        // the presets, then a custom figure, checked; above what the clips come to it asks nothing and deletes none
        click(keepButton)
        val presets = org.robolectric.shadows.ShadowAlertDialog.getLatestAlertDialog()
        assertEquals(listOf("All", "1 GB", "5 GB", "20 GB", "Custom..."),
            (0 until presets.listView.count).map { presets.listView.adapter.getItem(it).toString() })
        presets.dismiss()
        choose("Custom...")
        val editor = org.robolectric.shadows.ShadowAlertDialog.getLatestAlertDialog()
        val field = views(editor.window!!.decorView).filterIsInstance<android.widget.EditText>().single()
        assertEquals("20", field.text.toString())
        field.setText("0")
        editor.getButton(android.app.AlertDialog.BUTTON_POSITIVE).performClick()
        assertTrue(editor.isShowing)
        assertEquals("Enter a whole number of GB, 1 to 10000", field.error.toString())
        field.setText("35")
        editor.getButton(android.app.AlertDialog.BUTTON_POSITIVE).performClick()
        assertFalse(editor.isShowing)
        assertEquals(35, savedSettings().dvrKeepGb)
        assertEquals("35 GB", keepButton.text.toString())
        // back to All: nothing more deleted
        choose("All")
        settle()
        assertEquals(0, savedSettings().dvrKeepGb)
        assertEquals(listOf(1L, 2L), fake.deleted.toList())
    }

    @Test
    fun bitrateEditorValidatesTheEncoderRangeAndOnlyChangesSubsequentClips() {
        running()
        fake.locked = true
        advance(300)
        showTab(R.string.tab_dvr)
        fun editor(): android.app.AlertDialog {
            click(control(R.string.dvr_quality))
            val chooser = org.robolectric.shadows.ShadowAlertDialog.getLatestAlertDialog()
            chooser.listView.performItemClick(null, chooser.listView.count - 1, 0)
            return org.robolectric.shadows.ShadowAlertDialog.getLatestAlertDialog()
        }
        val dialog = editor()
        val field = views(dialog.window!!.decorView).filterIsInstance<android.widget.EditText>().single()
        val save = dialog.getButton(android.app.AlertDialog.BUTTON_POSITIVE)
        assertEquals("6", field.text.toString())
        field.setText("0")
        save.performClick()
        assertTrue(dialog.isShowing)
        field.setText("26")
        save.performClick()
        assertTrue(dialog.isShowing)
        assertEquals(DEFAULT_DVR_BITRATE, savedSettings().dvrBitrate)
        field.setText("8.75")
        save.performClick()
        assertFalse(dialog.isShowing)
        assertEquals(8_750_000, savedSettings().dvrBitrate)
        assertEquals(8_750_000, DvrFormat.sizes(VideoStd.NTSC, false).first().mediaFormat("video/hevc", 8_750_000)
            .getInteger(android.media.MediaFormat.KEY_BIT_RATE))
        closeTheMenu()
        tapOn(recordButton(R.string.record))
        assertEquals(8_750_000, fake.clipBitrate)
        activity.onBackPressed()
        fades()
        editor().getButton(android.app.AlertDialog.BUTTON_NEUTRAL).performClick()
        settle()   // Android dispatches the standard dialog button's callback through the main looper.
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
     * An HDZero picture is recorded as an analog one: Record once it locks, the clip of the VTX's mode at the shape
     * the VTX says, through a retune of the same channel, and ended by another channel. Auto-record takes it too.
     */
    @Test
    fun anHdzeroPictureIsRecordedAtTheShapeItsVtxSays() {
        savedSettings().hdzero = true
        running()
        assertTrue(fake.watchHdz)
        fake.locked = true
        fake.hdzAspect = "16:9"
        advance(300)
        closeTheMenu()
        tapOn(recordButton("Record"))
        assertEquals(VideoStd.HDZERO_720P60, fake.clipStd)
        assertTrue("the VTX's shape, not the analog camera's", fake.clipWide)
        assertEquals(11_000_000, fake.clipBitrate)
        assertTrue(recordButton("Stop recording").isEnabled)
        // the same channel tuned again for a setting: the clip goes on
        activity.onBackPressed()
        fades()
        showTab("Signal")
        pickRate(SampleRate.R20)
        assertEquals(call("watch", f2, false, "hdzero"), fake.calls("watch").last())
        advance(300)
        assertFalse(fake.clipStopped)
        // a scan ends it
        showTab("Channel")
        click(pill("Scan"))
        assertTrue(fake.clipStopped)
        checkNotNull(fake.clipDone).invoke("Saved test clip")

        fake.clipDone = null
        fake.hdzStd = FakeEngine.Std("HDZero 540p90 crop", 90.0)
        fake.finishScan(emptyList())
        showTab("DVR")
        click(control(R.string.dvr_auto_record))
        advance(1500)
        checkNotNull(fake.clipDone)
        assertEquals(VideoStd.HDZERO_540P90, fake.clipStd)
    }

    /** The permission request Android was given last (null: none), and the user's answer to it. */
    private fun micRequest() = shadowOf(activity).lastRequestedPermission
    private fun answerMic(allowed: Boolean) {
        val request = micRequest()
        assertEquals(listOf(Manifest.permission.RECORD_AUDIO), request.requestedPermissions.toList())
        if (allowed) shadowOf(app).grantPermissions(Manifest.permission.RECORD_AUDIO)
        activity.onRequestPermissionsResult(request.requestCode, request.requestedPermissions,
            intArrayOf(if (allowed) PackageManager.PERMISSION_GRANTED else PackageManager.PERMISSION_DENIED))
        settle()
    }

    /** A clip from Record to its saving, from the open menu and back to it. */
    private fun recordAClip() {
        advance(300)
        closeTheMenu()
        tapOn(recordButton(R.string.record))
        tapOn(recordButton(R.string.record_stop))
        checkNotNull(fake.clipDone).invoke("Saved test clip")
        activity.onBackPressed()
        fades()
    }

    @Test
    fun theMicrophoneIsOffAndNotAskedForUntilItsSwitchIsTurnedOn() {
        running()
        fake.locked = true
        assertFalse(savedSettings().dvrMic)
        recordAClip()
        assertFalse(fake.clipMic)
        showTab(R.string.tab_dvr)
        click(control(R.string.dvr_record_osd))   // the tab's other switches ask for nothing either
        click(control(R.string.dvr_record_osd))
        assertNull(micRequest())

        click(control(R.string.dvr_mic))
        assertNotNull(micRequest())
        assertFalse("on before Android allows it", savedSettings().dvrMic)
        answerMic(allowed = true)
        assertTrue(savedSettings().dvrMic)
        assertTrue((control(R.string.dvr_mic) as Toggle).isOn)
        recordAClip()
        assertTrue(fake.clipMic)

        showTab(R.string.tab_dvr)
        click(control(R.string.dvr_mic))
        assertFalse(savedSettings().dvrMic)
        recordAClip()
        assertFalse(fake.clipMic)
    }

    @Test
    fun aMicrophoneRefusedLeavesItsSwitchOff() {
        running()
        fake.locked = true
        showTab(R.string.tab_dvr)
        click(control(R.string.dvr_mic))
        answerMic(allowed = false)
        assertFalse(savedSettings().dvrMic)
        assertFalse((control(R.string.dvr_mic) as Toggle).isOn)
        assertEquals(str(R.string.dvr_mic_not_allowed), ShadowToast.getTextOfLatestToast())
        recordAClip()
        assertFalse(fake.clipMic)
    }

    /** Allowed "only this time", or taken back in Android's settings: said when the app opens, and not asked for again. */
    @Test
    fun aMicrophoneTakenBackTurnsItsSwitchOffWhenTheAppOpens() {
        savedSettings().dvrMic = true
        running()
        assertFalse(savedSettings().dvrMic)
        assertFalse((control(R.string.dvr_mic) as Toggle).isOn)
        assertEquals(str(R.string.dvr_mic_not_allowed), ShadowToast.getTextOfLatestToast())
        assertNull(micRequest())
    }

    @Test
    fun aMicrophoneStillAllowedStaysOnWithoutAsking() {
        shadowOf(app).grantPermissions(Manifest.permission.RECORD_AUDIO)
        savedSettings().dvrMic = true
        running()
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
        closeTheMenu()
        tapOn(recordButton(R.string.record))
        assertTrue(fake.clipOsd)
        tapOn(recordButton(R.string.record_stop))
        assertTrue(fake.clipStopped)
        checkNotNull(fake.clipDone).invoke("Saved test clip")
        activity.onBackPressed()
        fades()
        showTab(R.string.tab_dvr)
        click(control(R.string.dvr_record_osd))
        assertFalse(savedSettings().dvrOsd)
        assertEquals("the OSD is still shown", true, fake.osdShown)
        advance(300)
        closeTheMenu()
        tapOn(recordButton(R.string.record))
        assertFalse(fake.clipOsd)
    }

    @Test
    fun bitrateChooserShowsHdzerosRates() {
        savedSettings().hdzero = true
        running()
        showTab("DVR")
        assertEquals("Balanced · HDZero 8–12 Mb/s", (control(R.string.dvr_quality) as PillButton).text.toString())
        fake.locked = true
        advance(300)
        assertEquals("Balanced · HDZero 720p60 10 Mb/s", (control(R.string.dvr_quality) as PillButton).text.toString())
        fake.hdzStd = FakeEngine.Std("HDZero 1080p30", 30.0)
        advance(300)
        assertEquals("Balanced · HDZero 1080p30 12 Mb/s", (control(R.string.dvr_quality) as PillButton).text.toString())
    }

    @Test
    fun bitrateChooserShowsEachStandardsRateBeforeALock() {
        running()
        showTab(R.string.tab_dvr)
        assertEquals("Balanced · NTSC 7, PAL 8 Mb/s", (control(R.string.dvr_quality) as PillButton).text.toString())
        click(control(R.string.dvr_quality))
        val chooser = org.robolectric.shadows.ShadowAlertDialog.getLatestAlertDialog()
        val options = chooser.listView.adapter
        assertEquals(listOf("Low · NTSC/PAL 4 Mb/s", "Balanced · NTSC 7, PAL 8 Mb/s", "Best · NTSC 13, PAL 14 Mb/s",
            "Custom bitrate..."),
            (0 until options.count).map { options.getItem(it).toString() })
        chooser.dismiss()
        fake.locked = true
        advance(300)
        assertEquals("Balanced · NTSC 7 Mb/s", (control(R.string.dvr_quality) as PillButton).text.toString())
    }

    @Test
    fun bitrateChooserShowsEachPresetsRate() {
        assertEquals(DvrQuality.BALANCED, savedSettings().dvrQuality)
        running()
        fake.locked = true
        advance(300)
        showTab(R.string.tab_dvr)
        click(control(R.string.dvr_quality))
        val chooser = org.robolectric.shadows.ShadowAlertDialog.getLatestAlertDialog()
        val options = chooser.listView.adapter
        assertEquals(listOf("Low · NTSC 4 Mb/s", "Balanced · NTSC 7 Mb/s", "Best · NTSC 13 Mb/s", "Custom bitrate..."),
            (0 until options.count).map { options.getItem(it).toString() })
        chooser.listView.performItemClick(null, 0, 0)
        assertTrue((control(R.string.dvr_quality) as PillButton).text.contains("4 Mb/s"))
        closeTheMenu()
        tapOn(recordButton(R.string.record))
        assertEquals(4_000_000, fake.clipBitrate)
    }

    @Test
    fun sliderTapSetsTheValueAtThatPoint() {
        running()
        viewTab()
        val s = sizeSlider()
        val x = xOf(s, 0.75f)
        val y = midY(s)
        fake.clearCalls()
        val t = SystemClock.uptimeMillis()
        finger(MotionEvent.ACTION_DOWN, x, y, t)
        finger(MotionEvent.ACTION_UP, x, y, t)
        settle()
        assertEquals(0.75f, s.value, 0.02f)
        assertEquals(0.75f, viewOf(fake.last("setView")).scale, 0.02f)
        assertEquals(0.75f, savedSettings().scale, 0.02f)
    }

    @Test
    fun sliderTouchedAndMovedMostlyVerticallyChangesNothing() {
        running()
        viewTab()
        val s = sizeSlider()
        val before = s.value
        val x = xOf(s, 0.75f)
        val y = midY(s)
        fake.clearCalls()
        val t = SystemClock.uptimeMillis()
        finger(MotionEvent.ACTION_DOWN, x, y, t)
        for (i in 1..8) finger(MotionEvent.ACTION_MOVE, x + s.dp(12f) * i / 8, y + s.dp(40f) * i / 8, t)
        finger(MotionEvent.ACTION_UP, x + s.dp(12f), y + s.dp(40f), t)
        settle()
        assertEquals(before, s.value, 0.0001f)
        assertEquals(before, savedSettings().scale, 0.0001f)
        for (c in fake.calls("setView")) assertEquals("setView with another scale: $c", before, viewOf(c).scale, 0.0001f)
    }

    @Test
    fun sliderDraggedSidewaysFollowsTheFingerAndPeeksUntilItLifts() {
        running()
        viewTab()
        val s = sizeSlider()
        val y = midY(s)
        val x0 = xOf(s, 1f)
        val x1 = xOf(s, 1.3f)
        fake.clearCalls()
        val t = SystemClock.uptimeMillis()
        finger(MotionEvent.ACTION_DOWN, x0, y, t)
        val steps = 12
        for (i in 1..steps) {
            finger(MotionEvent.ACTION_MOVE, x0 + (x1 - x0) * i / steps, y, t)
            looper.idle()
        }
        assertEquals("the value follows the finger", 1.3f, s.value, 0.02f)
        assertEquals("while held: the picture sharp", listOf(call("setBackdrop", false, false)), fake.calls("setBackdrop"))
        finger(MotionEvent.ACTION_UP, x1, y, t)
        settle()
        assertEquals(1.3f, s.value, 0.02f)
        assertEquals(1.3f, viewOf(fake.last("setView")).scale, 0.02f)
        assertEquals(1.3f, savedSettings().scale, 0.02f)
        assertEquals(listOf(call("setBackdrop", false, false), call("setBackdrop", true, false)), fake.calls("setBackdrop"))
    }

    /** The preview tapped (its click, as a tap does) while a slider is held: no picture in a preview without a menu. */
    @Test
    fun closeMenuDuringAPeekLeavesThePictureSharpAndTheMenuGone() {
        running()
        viewTab()
        val s = sizeSlider()
        val y = midY(s)
        val x0 = xOf(s, 1f)
        val x1 = xOf(s, 1.2f)
        val t = SystemClock.uptimeMillis()
        finger(MotionEvent.ACTION_DOWN, x0, y, t)
        for (i in 1..8) finger(MotionEvent.ACTION_MOVE, x0 + (x1 - x0) * i / 8, y, t)
        assertEquals(call("setBackdrop", false, false), lastBackdrop())
        fake.clearCalls()
        preview().performClick()
        settle()
        finger(MotionEvent.ACTION_UP, x1, y, t)   // the first finger lifts
        settle()
        fades()
        assertEquals(fake.calls("setBackdrop").toString(), call("setBackdrop", false, false), lastBackdrop())
        assertFalse("the menu is gone", menuShowing)
    }

    /**
     * The same with a real second finger on the preview: the commit makes other fingers go nowhere during a peek, so
     * the menu stays; either way the backdrop must follow the menu.
     */
    @Test
    fun secondFingerOnCloseMenuDuringAPeekIsIgnoredAndTheBackdropFollowsTheMenu() {
        running()
        viewTab()
        val s = sizeSlider()
        val y = midY(s)
        val x0 = xOf(s, 1f)
        val x1 = xOf(s, 1.2f)
        val close = at(preview())
        val t = SystemClock.uptimeMillis()
        finger(MotionEvent.ACTION_DOWN, x0, y, t)
        for (i in 1..8) finger(MotionEvent.ACTION_MOVE, x0 + (x1 - x0) * i / 8, y, t)
        assertEquals(call("setBackdrop", false, false), lastBackdrop())
        twoFingers(pointer1(MotionEvent.ACTION_POINTER_DOWN), t, x1, y, close[0], close[1])
        twoFingers(MotionEvent.ACTION_MOVE, t, x1, y, close[0], close[1])
        twoFingers(pointer1(MotionEvent.ACTION_POINTER_UP), t, x1, y, close[0], close[1])
        settle()
        finger(MotionEvent.ACTION_UP, x1, y, t)
        settle()
        fades()
        assertTrue("the second finger went nowhere: the menu is still there", menuShowing)
        val last = lastBackdrop()!!
        assertEquals("the backdrop follows the menu: $last, calls ${fake.calls("setBackdrop")}", menuShowing, last.args[0])
        assertEquals(1.2f, s.value, 0.02f)
    }

    /** The control for the test above: the same two-finger events, with no peek, do tap the preview (closing the menu). */
    @Test
    fun secondFingerOnCloseMenuWithNothingPeekingClosesIt() {
        running()
        viewTab()
        val s = sizeSlider()
        val y = midY(s)
        val x0 = xOf(s, 1f)
        val close = at(preview())
        val t = SystemClock.uptimeMillis()
        finger(MotionEvent.ACTION_DOWN, x0, y, t)   // resting on the slider, not dragging it
        twoFingers(pointer1(MotionEvent.ACTION_POINTER_DOWN), t, x0, y, close[0], close[1])
        twoFingers(pointer1(MotionEvent.ACTION_POINTER_UP), t, x0, y, close[0], close[1])
        settle()
        finger(MotionEvent.ACTION_UP, x0, y, t)
        settle()
        fades()
        assertFalse("the preview tapped by the second finger closes the menu", menuShowing)
        assertEquals(call("setBackdrop", false, false), lastBackdrop())
    }

    @Test
    fun manualGainTapOnItsOwnValueDoesNotRetuneAndADragRetunesOnceOnLift() {
        running()
        showTab(R.string.tab_signal)
        pick(control(R.string.gain) as Segmented, 1, 2)   // Manual
        assertFalse(savedSettings().gainAuto)
        scrolls()   // the row comes into view
        val g = control(R.string.manual_gain) as Slider
        assertTrue(g.isShown)
        assertEquals(30f, g.value, 0.001f)
        val y = midY(g)
        val x30 = xOf(g, 30f)

        fake.clearCalls()
        var t = SystemClock.uptimeMillis()
        finger(MotionEvent.ACTION_DOWN, x30, y, t)
        finger(MotionEvent.ACTION_UP, x30, y, t)
        settle()
        assertEquals("a tap on the value it has: no retune", 0, fake.count("watch"))
        assertEquals(0, fake.count("setGain"))

        val x38 = xOf(g, 37.7f)
        fake.clearCalls()
        t = SystemClock.uptimeMillis()
        finger(MotionEvent.ACTION_DOWN, x30, y, t)
        for (i in 1..10) {
            finger(MotionEvent.ACTION_MOVE, x30 + (x38 - x30) * i / 10, y, t)
            looper.idle()
        }
        assertEquals("nothing retunes while the finger is down", 0, fake.count("watch"))
        finger(MotionEvent.ACTION_UP, x38, y, t)
        settle()
        assertEquals("once, on lift", listOf(call("watch", f2, false)), fake.calls("watch"))
        assertEquals(call("setGain", 38.0), fake.last("setGain"))
        assertEquals(38f, savedSettings().gainDb, 0.001f)
    }

    // ------------------------------------------------------------------------------------------ switches and choices
    @Test
    fun toggleLiftedFarAwayDoesNotFlip() {
        running()
        viewTab()
        val goggles = control(R.string.goggles) as Toggle
        assertFalse(goggles.isOn)
        val p = at(goggles)
        fake.clearCalls()
        val t = SystemClock.uptimeMillis()
        finger(MotionEvent.ACTION_DOWN, p[0], p[1], t)
        finger(MotionEvent.ACTION_UP, p[0] - goggles.dp(200f), p[1], t)
        settle()
        assertFalse(goggles.isOn)
        assertFalse(savedSettings().goggles)
        assertEquals(0, fake.count("setView"))
        // the same touch lifted where it landed does flip it (so the one above did reach the switch)
        val t2 = SystemClock.uptimeMillis()
        finger(MotionEvent.ACTION_DOWN, p[0], p[1], t2)
        finger(MotionEvent.ACTION_UP, p[0], p[1], t2)
        settle()
        assertTrue(goggles.isOn)
        assertEquals(1, fake.count("setView"))
    }

    @Test
    fun tapOnTheRowTitleFlipsTheSwitch() {
        running()
        viewTab()
        val goggles = control(R.string.goggles) as Toggle
        val title = views(menu).filterIsInstance<TextView>().first { it.text.toString() == "Goggles" }
        fake.clearCalls()
        tapOn(title)
        assertTrue(goggles.isOn)
        assertTrue(savedSettings().goggles)
        assertNotNull("goggles", viewOf(fake.last("setView")).goggles)
    }

    @Test
    fun segmentedActsOnlyWhenLiftedOnTheSegmentItWentDownOn() {
        running()
        viewTab()
        val seg = control(R.string.scaling) as Segmented
        assertEquals(Settings.FIT, seg.selected)
        val y = midY(seg)
        val left = at(seg, 0f, 0f)[0]
        val fitX = left + seg.width * 0.5f / 3
        val cropX = left + seg.width * 2.5f / 3
        fake.clearCalls()
        var t = SystemClock.uptimeMillis()
        finger(MotionEvent.ACTION_DOWN, cropX, y, t)
        finger(MotionEvent.ACTION_UP, fitX, y, t)
        settle()
        assertEquals("down on Crop, up on Fit: nothing", Settings.FIT, seg.selected)
        assertEquals(0, fake.count("setView"))

        t = SystemClock.uptimeMillis()
        finger(MotionEvent.ACTION_DOWN, cropX, y, t)
        finger(MotionEvent.ACTION_UP, cropX, y, t)
        settle()
        assertEquals(Settings.CROP, seg.selected)
        assertEquals(1, fake.count("setView"))
        assertEquals(Settings.CROP, viewOf(fake.last("setView")).fit)
        assertEquals(Settings.CROP, savedSettings().fit)
    }

    @Test
    fun segmentedClickWithoutATouchMovesToTheNextChoiceAndRound() {
        running()
        viewTab()
        val seg = control(R.string.scaling) as Segmented
        fake.clearCalls()
        val seen = ArrayList<Int>()
        repeat(3) {
            seg.performClick()
            settle()
            seen += seg.selected
        }
        assertEquals(listOf(Settings.STRETCH, Settings.CROP, Settings.FIT), seen)
        assertEquals(listOf(Settings.STRETCH, Settings.CROP, Settings.FIT), fake.calls("setView").map { viewOf(it).fit })
    }

    // ------------------------------------------------------------------------------------------ rows that come and go
    /** Analog's and HDZero's settings are each under a heading of their own, closed until it is tapped. */
    @Test
    fun pictureSectionsOpenAndCloseEachByItself() {
        running()
        showTab(R.string.tab_picture)
        val analog = listOf(R.string.comb_filter, R.string.smooth_lines, R.string.hold_torn, R.string.auto_levels,
            R.string.noise_filter, R.string.weak_signal)
        val hdzero = listOf(R.string.hdzero_osd, R.string.hdzero_hide)
        fun assertShown(analogOpen: Boolean, hdzeroOpen: Boolean) {
            for (row in analog) assertEquals(str(row), analogOpen, control(row).isShown)
            for (row in hdzero) assertEquals(str(row), hdzeroOpen, control(row).isShown)
            for (row in listOf(R.string.max_screen_hz, R.string.vsync)) assertTrue(str(row), control(row).isShown)
        }
        fake.clearCalls()
        assertShown(analogOpen = false, hdzeroOpen = false)
        click(control(R.string.system_analog).parent as View)   // anywhere on the heading's row
        assertShown(analogOpen = true, hdzeroOpen = false)
        click(control(R.string.system_hdzero))
        assertShown(analogOpen = true, hdzeroOpen = true)
        click(control(R.string.system_analog))
        assertShown(analogOpen = false, hdzeroOpen = true)
        assertChanges()   // looking at the settings changes none
    }

    /**
     * Rows that appear under a setting are scrolled to, but only as far as leaves the setting itself in view: whichever
     * page it is on, and however many the rows are.
     */
    @Test
    fun rowsThatAppearAreScrolledToWithTheRowAboveThemStillInView() {
        running()
        fun opened(tab: Int, control: () -> View) {
            showTab(tab)
            val row = control().parent as View
            val page = row.parent as ViewGroup
            val scroller = page.parent as ScrollView
            val before = page.children().filter { it.isShown }
            click(control())
            scrolls()
            val name = str(tab)
            val last = page.children().last { it.isShown && it !in before }
            assertTrue("$name: the page has moved", scroller.scrollY > 0)
            val top = row.top - scroller.scrollY
            assertTrue("$name: the row tapped is clear of the fade at the top: $top", top >= scroller.verticalFadingEdgeLength)
            // all of the rows, or where they are too many as much of them as fits under the row tapped
            assertTrue("$name: the last row", last.bottom <= scroller.scrollY + scroller.height || top == scroller.verticalFadingEdgeLength)
        }
        opened(R.string.tab_picture) { control(R.string.system_hdzero) }
        opened(R.string.tab_picture) { control(R.string.system_analog) }
        opened(R.string.tab_view) { control(R.string.goggles) }
        opened(R.string.tab_signal) { pill(R.string.dev_options) }
    }

    private fun ViewGroup.children() = (0 until childCount).map { getChildAt(it) }

    /** Let a page's scroll finish: it moves on only as the page is drawn. */
    private fun scrolls() {
        val screen = Canvas(Bitmap.createBitmap(decor.width, decor.height, Bitmap.Config.ARGB_8888))
        repeat(2) {
            looper.idleFor(Duration.ofMillis(300))
            decor.draw(screen)
        }
    }

    // ------------------------------------------------------------------------------------------ accessibility
    @Test
    fun controlsSayWhatTheyAreToAScreenReader() {
        running()
        viewTab()
        val goggles = control(R.string.goggles) as Toggle
        var n = goggles.createAccessibilityNodeInfo()
        assertEquals("android.widget.Switch", n.className.toString())
        assertTrue(n.isCheckable)
        assertFalse(n.isChecked)
        assertEquals("Goggles", n.contentDescription?.toString())
        goggles.performClick()
        settle()
        n = goggles.createAccessibilityNodeInfo()
        assertTrue("checked once on", n.isChecked)

        val seg = control(R.string.scaling) as Segmented
        assertEquals("Scaling: Fit", seg.createAccessibilityNodeInfo().contentDescription?.toString())
        pick(seg, 2, 3)
        assertEquals(Settings.CROP, seg.selected)
        assertEquals("Scaling: Crop", seg.createAccessibilityNodeInfo().contentDescription?.toString())

        val s = sizeSlider()
        val r = s.createAccessibilityNodeInfo().rangeInfo
        assertNotNull("the slider has a range", r)
        assertEquals(0.2f, r.min, 0.0001f)
        assertEquals(1.5f, r.max, 0.0001f)
        assertEquals(1f, r.current, 0.0001f)
        fake.clearCalls()
        assertTrue(s.performAccessibilityAction(AccessibilityNodeInfo.ACTION_SCROLL_FORWARD, null))
        settle()
        assertTrue("raised: ${s.value}", s.value > 1f)
        assertEquals(s.value, viewOf(fake.last("setView")).scale, 0.0001f)
        assertEquals(s.value, s.createAccessibilityNodeInfo().rangeInfo.current, 0.0001f)

        showTab(R.string.tab_picture)
        val section = control(R.string.system_analog)
        assertEquals("Analog", section.createAccessibilityNodeInfo().contentDescription?.toString())
        assertEquals("Collapsed", section.createAccessibilityNodeInfo().stateDescription?.toString())
        click(section)
        assertEquals("Expanded", section.createAccessibilityNodeInfo().stateDescription?.toString())
    }
}
