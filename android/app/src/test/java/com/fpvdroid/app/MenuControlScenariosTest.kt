package com.fpvdroid.app

import android.os.SystemClock
import android.view.MotionEvent
import android.view.accessibility.AccessibilityNodeInfo
import android.widget.TextView
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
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
        assertFalse(pill("Record").isShown)
        closeTheMenu()
        tapOn(pill("Record"))
        assertFalse(menuShowing)
        fake.locked = false
        fake.screenGeneration = 2
        advance(300)
        assertFalse(fake.clipStopped)
        assertTrue(pill("Stop recording").isEnabled)
        activity.onBackPressed()
        fades()
        click(pill("Scan"))
        assertTrue(fake.clipStopped)
        checkNotNull(fake.clipDone).invoke("Saved test clip")
        assertFalse(pill("Record").isShown)
    }

    @Test
    fun autoRecordIsOneSwitchOffByDefaultAndItsStopUsesTheRenderer() {
        assertFalse(savedSettings().autoRecord)
        running()
        showTab("DVR")
        assertTrue(views(menu).none { it is TextView && it.text.toString() == "Auto-stop" })
        click(control("Auto-record"))
        assertTrue(savedSettings().autoRecord)
        fake.locked = true
        advance(1500)
        checkNotNull(fake.clipDone)
        fake.locked = false
        advance(500)
        assertFalse(fake.clipStopped)
        // A fade and a new picture can both happen before Android polls. Both transitions still count.
        fake.screenGeneration += 2
        fake.locked = true
        advance(300)
        assertTrue(fake.clipStopped)
    }

    @Test
    fun autoRecordWaitsForLockAndHonoursManualStopUntilTheNextFeed() {
        running()
        showTab("DVR")
        click(control("Auto-record"))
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
        tapOn(pill("Stop recording"))
        first("Saved test clip")
        advance(1500)
        assertTrue(fake.clipDone === first)
        fake.screenGeneration += 2
        advance(1500)
        assertTrue(fake.clipDone !== first)
    }

    @Test
    fun reacquisitionWaitsForThePreviousClipToFinishSaving() {
        running()
        showTab("DVR")
        click(control("Auto-record"))
        fake.locked = true
        advance(1500)
        val first = checkNotNull(fake.clipDone)
        fake.screenGeneration = 2
        advance(300)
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
        val recordingTab = tab("DVR")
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
        fake.clips = DvrClips(3, 412_300_000, 552_400)
        running()
        showTab("DVR")
        val row = control("Recordings").parent as SettingRow
        waitUntil("the clips counted") { row.detailView.text.toString() != DvrFolder.PATH }
        assertEquals("3 clips · 412 MB · 9 min 12 s in Movies/fpvDROID", row.detailView.text.toString())
        click(control("Recordings"))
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
        tapOn(pill("Record"))
        fake.clips = DvrClips(4, 1_412_300_000, 3_752_400)
        checkNotNull(fake.clipDone).invoke("Saved test clip")
        waitUntil("the new clip counted") { row.detailView.text.startsWith("4 clips") }
        assertEquals("4 clips · 1.4 GB · 1 h 2 min in Movies/fpvDROID", row.detailView.text.toString())
        assertEquals("1 clip · 800 kB · 42 s", DvrClips(1, 800_000, 42_000).summary())
        assertEquals("No clips", DvrClips(0, 0, 0).summary())
    }

    @Test
    fun bitrateEditorValidatesTheEncoderRangeAndOnlyChangesSubsequentClips() {
        running()
        fake.locked = true
        advance(300)
        showTab("DVR")
        fun editor(): android.app.AlertDialog {
            click(control("Quality"))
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
        assertEquals(8_750_000, DvrFormat.sizes(AnalogStd.NTSC, false).first().mediaFormat("video/hevc", 8_750_000)
            .getInteger(android.media.MediaFormat.KEY_BIT_RATE))
        closeTheMenu()
        tapOn(pill("Record"))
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
        val output = DvrFormat.sizes(AnalogStd.PAL, false).single()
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
        input.join()
        assertEquals(listOf("open video/hevc", "close video/hevc on owner=true", "open video/avc",
            "feed video/avc on owner=true", "close video/avc on owner=true"), events)
    }

    @Test
    fun squareRasterAndCodecFallbackRespectTheRequestedRate() {
        val (ntsc, cropped) = DvrFormat.sizes(AnalogStd.NTSC, false)
        val pal = DvrFormat.sizes(AnalogStd.PAL, false).single()
        val avc = DvrEncoder("avc", 1..20_000_000, "video/avc")
        val hevc = DvrEncoder("hevc", 1..10_000_000, "video/hevc")
        val formats = mapOf(ntsc to listOf(avc, hevc), cropped to listOf(hevc), pal to listOf(avc))
        val balanced = DvrBitrate(DvrQuality.BALANCED, DEFAULT_DVR_BITRATE)
        assertEquals(listOf(DvrCandidate(ntsc, hevc, 7_000_000), DvrCandidate(cropped, hevc, 7_000_000),
            DvrCandidate(ntsc, avc, 8_000_000)), DvrEncoders.candidates(formats, AnalogStd.NTSC, false, balanced))
        val best = balanced.copy(quality = DvrQuality.BEST)
        assertEquals(10_000_000, DvrEncoders.candidates(formats, AnalogStd.NTSC, false, best).first().bitrate)
        val custom = DvrBitrate(DvrQuality.CUSTOM, 12_000_000)
        assertEquals(listOf(DvrCandidate(ntsc, avc, custom.custom)),
            DvrEncoders.candidates(formats, AnalogStd.NTSC, false, custom))
        assertTrue(DvrEncoders.supports(formats, null, false, custom))
        assertFalse(DvrEncoders.supports(formats, null, false, custom.copy(custom = 21_000_000)))
        assertEquals(9_000_000, balanced.target(DvrFormat(720, 536, 90), hevc))
        // A 16:9 camera's clip is a raster of its own: no encoder for it, no recording offered.
        assertTrue(DvrEncoders.candidates(formats, AnalogStd.NTSC, true, balanced).isEmpty())
        assertFalse(DvrEncoders.supports(formats, AnalogStd.NTSC, true, balanced))

        // Square pixels: every raster is the camera's shape (the decoder's picture over the rows it keeps), the
        // decoder's own rows within 0.2 %, the 480-line crop within 1 %; each has its bitrates.
        val any = DvrEncoder("any", 1..100_000_000, "video/hevc")
        for (std in AnalogStd.entries) for (wide in listOf(false, true)) {
            val lines = std.lines
            DvrFormat.sizes(std, wide).forEachIndexed { i, size ->
                val shape = (if (wide) 16.0 / 9 else 4.0 / 3) * lines / size.height
                assertEquals("$size", shape, size.width.toDouble() / size.height, shape * if (i == 0) 0.002 else 0.01)
                assertEquals("$size", if (i == 0) lines else lines - 4, size.height)
                assertEquals("$size", 0, size.width % 2)
                assertTrue("$size", balanced.target(size, any) != null)
                assertTrue("$size", size in DvrFormat.all)
            }
        }
    }

    @Test
    fun bitrateChooserShowsEachStandardsRateBeforeALock() {
        running()
        showTab("DVR")
        assertEquals("Balanced · NTSC 7, PAL 8 Mb/s", (control("Quality") as PillButton).text.toString())
        click(control("Quality"))
        val chooser = org.robolectric.shadows.ShadowAlertDialog.getLatestAlertDialog()
        val options = chooser.listView.adapter
        assertEquals(listOf("Low · NTSC/PAL 4 Mb/s", "Balanced · NTSC 7, PAL 8 Mb/s", "Best · NTSC 13, PAL 14 Mb/s",
            "Custom bitrate..."),
            (0 until options.count).map { options.getItem(it).toString() })
        chooser.dismiss()
        fake.locked = true
        advance(300)
        assertEquals("Balanced · NTSC 7 Mb/s", (control("Quality") as PillButton).text.toString())
    }

    @Test
    fun bitrateChooserShowsEachPresetsRate() {
        assertEquals(DvrQuality.BALANCED, savedSettings().dvrQuality)
        running()
        fake.locked = true
        advance(300)
        showTab("DVR")
        click(control("Quality"))
        val chooser = org.robolectric.shadows.ShadowAlertDialog.getLatestAlertDialog()
        val options = chooser.listView.adapter
        assertEquals(listOf("Low · NTSC 4 Mb/s", "Balanced · NTSC 7 Mb/s", "Best · NTSC 13 Mb/s", "Custom bitrate..."),
            (0 until options.count).map { options.getItem(it).toString() })
        chooser.listView.performItemClick(null, 0, 0)
        assertTrue((control("Quality") as PillButton).text.contains("4 Mb/s"))
        closeTheMenu()
        tapOn(pill("Record"))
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
        showTab("Signal")
        pick(control("Gain") as Segmented, 1, 2)   // Manual
        assertFalse(savedSettings().gainAuto)
        looper.idleFor(Duration.ofMillis(500))   // the row is scrolled into view
        layOut()
        val g = control("Manual gain") as Slider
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
        val goggles = control("Goggles") as Toggle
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
        val goggles = control("Goggles") as Toggle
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
        val seg = control("Scaling") as Segmented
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
        val seg = control("Scaling") as Segmented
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

    // ------------------------------------------------------------------------------------------ accessibility
    @Test
    fun controlsSayWhatTheyAreToAScreenReader() {
        running()
        viewTab()
        val goggles = control("Goggles") as Toggle
        var n = goggles.createAccessibilityNodeInfo()
        assertEquals("android.widget.Switch", n.className.toString())
        assertTrue(n.isCheckable)
        assertFalse(n.isChecked)
        assertEquals("Goggles", n.contentDescription?.toString())
        goggles.performClick()
        settle()
        n = goggles.createAccessibilityNodeInfo()
        assertTrue("checked once on", n.isChecked)

        val seg = control("Scaling") as Segmented
        assertEquals("Scaling: Fit", seg.createAccessibilityNodeInfo().contentDescription?.toString())
        pick(seg, 2, 3)
        assertEquals(Settings.CROP, seg.selected)
        assertEquals("Scaling: Crop", seg.createAccessibilityNodeInfo().contentDescription?.toString())

        val s = sizeSlider()
        val r = s.createAccessibilityNodeInfo().rangeInfo
        assertNotNull("the slider has a range", r)
        assertEquals(0.5f, r.min, 0.0001f)
        assertEquals(1.5f, r.max, 0.0001f)
        assertEquals(1f, r.current, 0.0001f)
        fake.clearCalls()
        assertTrue(s.performAccessibilityAction(AccessibilityNodeInfo.ACTION_SCROLL_FORWARD, null))
        settle()
        assertTrue("raised: ${s.value}", s.value > 1f)
        assertEquals(s.value, viewOf(fake.last("setView")).scale, 0.0001f)
        assertEquals(s.value, s.createAccessibilityNodeInfo().rangeInfo.current, 0.0001f)
    }
}
