package com.fpvdroid.app

import android.view.SurfaceView
import android.view.View
import android.view.WindowManager
import android.widget.TextView
import com.fpvdroid.app.FakeEngine.Call
import com.fpvdroid.app.UsbLink.State
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Assert.fail
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import java.time.Duration
import kotlin.math.abs

/** The one screen, against the fake native side: what it shows, and what it asks of the engine. */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35], qualifiers = AppHarness.PHONE, shadows = [RecordingUsbManager::class])
class MainActivityScenariosTest : AppHarness() {
    private val f2 = 5760e6

    private fun running() {
        saveChannel(5760, 'F')
        plug(adapter(), broadcast = false)
        launch()
        assertEquals(State.RUNNING, link.state)
        advance(300)
    }

    /** The engine calls that change something, since the last [FakeEngine.clearCalls]. */
    private fun changes() = fake.radioCalls().filter { it.name !in setOf("setSurface", "redraw", "superspeed", "setPreview") }

    private fun assertChanges(vararg expected: Call) = assertEquals(expected.toList(), changes())

    private fun call(name: String, vararg args: Any?) = Call(name, args.toList())

    // ------------------------------------------------------------------------------------------ 1. no adapter
    @Test
    fun launchWithNoAdapterShowsTheMenuAndAppliesTheDefaults() {
        launch()
        advance(300)
        assertTrue(menu.isOpen)
        assertEquals("No adapter", headline)
        assertEquals(State.NO_ADAPTER, link.state)
        val c = changes()
        assertTrue(c.toString(), call("setBackdrop", true, true) in c)
        // comb filter, smooth lines, strips
        assertTrue(c.toString(), call("setPicture", true, true, true) in c)
        assertTrue(c.toString(), call("setView", ViewOpts(4f / 3f, Settings.FIT, 1f)) in c)
        assertTrue(c.toString(), call("setWatchRate", 1) in c)
        assertTrue(c.toString(), call("setDiversity", Diversity.COMBINE.code) in c)
        assertTrue(c.toString(), call("setBlindSpotRepair", true) in c)
        assertTrue(c.toString(), call("setOffsetTuning", true) in c)
        assertTrue(c.toString(), call("setGain", -1.0) in c)   // automatic
        assertEquals(0, fake.count("usb3Switch"))
        assertEquals(0, fake.count("open"))
        assertEquals(0, fake.count("watch"))
        assertEquals(0, fake.count("scan"))
    }

    // ------------------------------------------------------------------------------------------ 2. first run
    @Test
    fun firstRunScansAndAdoptsTheChannelTheScanEndsOn() {
        plug(adapter(), broadcast = false)
        launch()
        assertEquals(State.RUNNING, link.state)
        assertEquals(1, fake.count("open"))
        assertEquals(listOf(call("scan", 0.0)), fake.calls("scan"))
        assertEquals(0, fake.count("watch"))
        assertEquals("no channel yet: the card says NO SIGNAL", call("setCardLabel", ""), fake.last("setCardLabel"))
        advance(300)
        assertEquals("Scanning", headline)

        fake.finishScan(listOf(FakeEngine.Pilot(5769.2, "R4", 31.0)))
        advance(300)
        val s = savedSettings()
        assertEquals(5769, s.channelMhz)
        assertEquals('R', s.band)
        assertTrue(headline, headline.contains("R4") && headline.contains("5769"))
        assertTrue(tile("R4").chosen)
        assertEquals("the card names the channel the scan chose", call("setCardLabel", "R4"), fake.last("setCardLabel"))
    }

    @Test
    fun firstRunScanThatFindsNothingSaysSo() {
        plug(adapter(), broadcast = false)
        launch()
        fake.finishScan(emptyList())
        advance(300)
        assertEquals("Ready", headline)
        assertTrue(detail, detail.contains("found no video"))
        assertEquals(0, savedSettings().channelMhz)
        advance(10000)   // an idle radio still streams: nothing to recover from
        assertEquals(1, fake.count("open"))
    }

    // ------------------------------------------------------------------------------------------ 3. saved channel
    @Test
    fun savedChannelIsWatchedAtOnceWithoutAScan() {
        running()
        assertEquals("the card names the saved channel", listOf(call("setCardLabel", "F2")), fake.calls("setCardLabel"))
        assertEquals(listOf(call("watch", f2, true)), fake.calls("watch"))
        assertEquals(0, fake.count("scan"))
        assertTrue(headline, headline.contains("F2") && headline.contains("5760"))
    }

    // ------------------------------------------------------------------------------------------ 10. menu and hint
    @Test
    fun closeMenuTapForHintHintFadesHintReopensMenuAndBack() {
        launch()
        advance(300)
        fake.clearCalls()
        click(preview())
        assertTrue(changes().toString(), call("setBackdrop", false, false) in changes())
        looper.idleFor(Duration.ofMillis(300))
        assertFalse(menu.isOpen)

        tap(root, 300f, 300f)
        assertEquals(View.VISIBLE, hint.visibility)
        looper.idleFor(Duration.ofMillis(2800))
        assertEquals(View.VISIBLE, hint.visibility)
        assertEquals(1f, hint.alpha, 0.01f)
        looper.idleFor(Duration.ofMillis(800))
        assertEquals(View.GONE, hint.visibility)

        tap(root, 300f, 300f)
        assertEquals(View.VISIBLE, hint.visibility)
        fake.clearCalls()
        click(hint)
        assertTrue(changes().toString(), call("setBackdrop", true, false) in changes())
        assertTrue(menu.isOpen)
        assertEquals(View.GONE, hint.visibility)
        looper.idleFor(Duration.ofMillis(300))
        assertEquals(1f, menu.body.alpha, 0.01f)

        // Back from the picture: the menu
        click(preview())
        looper.idleFor(Duration.ofMillis(300))
        @Suppress("DEPRECATION") activity.onBackPressed()
        settle()
        assertTrue(menu.isOpen)
        assertFalse(activity.isFinishing)
        // Back from the menu: out of the app
        @Suppress("DEPRECATION") activity.onBackPressed()
        settle()
        assertTrue("Back with the menu open should finish the activity", activity.isFinishing)
    }

    @Test
    fun menuReopenedWhileItIsStillClosingStaysOpen() {
        launch()
        click(preview())
        looper.idleFor(Duration.ofMillis(50))   // the 200 ms fade is under way
        @Suppress("DEPRECATION") activity.onBackPressed()
        looper.idleFor(Duration.ofMillis(600))
        assertTrue(menu.isOpen)
        assertEquals(1f, menu.body.alpha, 0.01f)
    }

    /** The picture goes where the preview is: its place on the Surface, told to the native screen as it is laid out. */
    @Test
    fun thePreviewTellsTheScreenWhereThePictureGoes() {
        launch()
        advance(300)
        layOut()
        val tile = preview()
        val video = views().filterIsInstance<SurfaceView>().single()
        val t = IntArray(2).also { tile.getLocationInWindow(it) }
        val v = IntArray(2).also { video.getLocationInWindow(it) }
        val told = fake.last("setPreview") ?: return fail("the screen was never told where the preview is: ${fake.radioCalls()}")
        assertEquals(listOf(t[0] - v[0], t[1] - v[1], t[0] - v[0] + tile.width, t[1] - v[1] + tile.height), told.args.take(4))
        assertEquals(tile.radius, told.args[4] as Float, 0.01f)
        assertTrue("a preview to see: ${tile.width} x ${tile.height}",
            tile.width > 0 && tile.height >= tile.dpi(MenuView.PREVIEW_MIN_DP))

        // a 16:9 camera: the preview is never taller than that shape, and the screen hears where it is now
        showTab("View")
        pick(control("Aspect ratio") as Segmented, 1, 2)
        layOut()
        assertTrue("${tile.width} x ${tile.height}", tile.height <= tile.width * 9 / 16 + 1)
        tile.getLocationInWindow(t)
        assertEquals(t[1] - v[1] + tile.height, fake.last("setPreview")!!.args[3])
    }

    /** Over the preview the dot and the headline; once the picture locks, only the dot (the words stay at the foot). */
    @Test
    fun theHeadlineGivesWayToALockedPicture() {
        running()
        assertTrue(headline, headline.contains("F2") && headline.contains("5760"))
        fake.locked = true
        advance(500)
        assertEquals("locked: nothing over the picture but the dot", "", headline)
        assertTrue(detail, detail.contains("fps"))
        fake.locked = false
        advance(500)
        assertTrue("the picture lost: the headline is back ($headline)", headline.contains("F2"))
    }

    /**
     * With the menu closed its status line stays where it was, over the picture, while it has something to say: not
     * the figures of a picture that is fine. A tap on it is a tap on the picture.
     */
    @Test
    fun theStatusLineStaysInItsPlaceOverThePictureWithTheMenuClosed() {
        running()
        layOut()
        val row = menu.statusLine
        fun where() = IntArray(2).also { row.getLocationInWindow(it) }.toList()
        val open = where()
        assertEquals("Looking for a picture…", line)

        click(preview())
        looper.idleFor(Duration.ofMillis(300))
        assertFalse(menu.isOpen)
        assertEquals(View.INVISIBLE, menu.body.visibility)
        assertEquals("Looking for a picture…", line)
        layOut()
        assertEquals("in the same place", open, where())

        // a locked picture that is fine: nothing over it
        fake.locked = true
        advance(500)
        assertEquals("", line)
        assertEquals(View.INVISIBLE, row.visibility)
        // the phone falling behind: said over it
        fake.lateBusy = KeepingUp.LATE_BLOCKS.toLong()
        advance(500)
        assertEquals(MainActivity.OVERLOAD_ADVICE, line)

        // a tap on the line is a tap on the picture: the MENU button
        layOut()
        val r = IntArray(2).also { root.getLocationInWindow(it) }
        val at = where()
        tap(root, at[0] - r[0] + row.width / 2f, at[1] - r[1] + row.height / 2f)
        assertEquals(View.VISIBLE, hint.visibility)
        assertFalse(menu.isOpen)

        // open again: the menu's figures are back on the line
        fake.lateBusy = 0
        click(hint)
        advance(500)
        assertTrue(menu.isOpen)
        assertTrue(line, line.contains("fps"))
    }

    /** Closed with something to do ("Ask again"), the line's action still does it. */
    @Test
    fun theLinesActionWorksWithTheMenuClosed() {
        plug(adapter(), permission = false, broadcast = false)
        launch()
        answerPermission(false)
        advance(300)
        assertEquals("Ask again", action)
        click(preview())
        looper.idleFor(Duration.ofMillis(300))
        assertFalse(menu.isOpen)
        assertEquals("fpvDROID can't use the adapter without it. Ask again", line)
        layOut()
        val r = IntArray(2).also { root.getLocationInWindow(it) }
        val a = IntArray(2).also { menu.statusLine.action.getLocationInWindow(it) }
        tap(root, a[0] - r[0] + menu.statusLine.action.width / 2f, a[1] - r[1] + menu.statusLine.action.height / 2f)
        assertEquals(State.PERMISSION, link.state)
        assertEquals(2, permissionRequests.size)
        assertEquals("a tap on the action is not a tap on the picture", View.GONE, hint.visibility)
    }

    @Test
    fun aTapWhileTheMenuIsOpenShowsNoHint() {
        launch()
        tap(root, 300f, 300f)
        assertEquals(View.GONE, hint.visibility)
    }

    // ------------------------------------------------------------------------------------------ 11. settings
    @Test
    fun pictureSwitchesReachTheEngine() {
        running()
        showTab("Picture")
        assertTrue("on unless it was set", savedSettings().comb)
        fake.clearCalls()
        click(control("Comb filter"))    // off
        assertChanges(call("setPicture", false, true, true))
        assertFalse(savedSettings().comb)

        fake.clearCalls()
        click(control("Smooth lines"))   // off
        assertChanges(call("setPicture", false, false, true))
        assertFalse(savedSettings().smoothLines)

        fake.clearCalls()
        click(control("Comb filter"))    // on again
        assertChanges(call("setPicture", true, false, true))
    }

    @Test
    fun vsyncShowsWholePicturesAndWithoutItStripsGoUp() {
        running()
        showTab("Picture")
        assertFalse("off unless it was set", savedSettings().vsync)
        fake.clearCalls()
        click(control("Vsync"))
        assertChanges(call("setPicture", true, true, false))   // no strips
        assertTrue(savedSettings().vsync)
        fake.clearCalls()
        click(control("Vsync"))
        assertChanges(call("setPicture", true, true, true))
        assertFalse(savedSettings().vsync)
    }

    @Test
    fun theHdzeroOsdSwitchReachesTheEngine() {
        running()
        assertEquals("on unless it was set", true, fake.osdShown)
        showTab("Picture")
        click(control("HDZero OSD"))
        assertEquals(false, fake.osdShown)
        assertFalse(savedSettings().osd)
        click(control("HDZero OSD"))
        assertEquals(true, fake.osdShown)
        assertTrue(savedSettings().osd)
    }

    @Test
    fun theHdzeroHideSwitchReachesTheEngine() {
        running()
        assertEquals("on unless it was set", true, fake.hdzHide)
        showTab("Picture")
        click(control("HDZero hide bad blocks"))
        assertEquals(false, fake.hdzHide)
        assertFalse(savedSettings().hdzHide)
        click(control("HDZero hide bad blocks"))
        assertEquals(true, fake.hdzHide)
        assertTrue(savedSettings().hdzHide)
    }

    @Test
    fun signalSettingsReachTheEngine() {
        running()
        showTab("Signal")
        val auto = call("setGain", -1.0)
        val at40 = call("setWatchRate", 1)
        val at20 = call("setWatchRate", 2)
        val repair = call("setBlindSpotRepair", true)
        val combine = call("setDiversity", Diversity.COMBINE.code)
        val best = call("setDiversity", Diversity.BEST.code)
        val off = call("setDiversity", Diversity.OFF.code)

        fake.clearCalls()
        pick(control("Sample rate") as Segmented, 1, 2)   // 20 MS/s
        assertChanges(at20, auto, combine, repair, call("setOffsetTuning", true), call("watch", f2, false))
        assertFalse(savedSettings().rate40)

        fake.clearCalls()
        pick(control("Diversity") as Segmented, 1, 3)   // Best
        assertChanges(at20, auto, best, repair, call("setOffsetTuning", true))   // at once: no re-watch
        assertEquals(Diversity.BEST, savedSettings().diversity)

        fake.clearCalls()
        pick(control("Diversity") as Segmented, 0, 3)   // Off
        assertChanges(at20, auto, off, repair, call("setOffsetTuning", true))
        assertEquals(Diversity.OFF, savedSettings().diversity)

        fake.clearCalls()
        pick(control("Sample rate") as Segmented, 0, 2)   // back to 40
        assertChanges(at40, auto, off, repair, call("setOffsetTuning", true), call("watch", f2, false))

        fake.clearCalls()
        click(control("Tune beside the channel"))
        assertChanges(at40, auto, off, repair, call("setOffsetTuning", false), call("watch", f2, false))
        assertFalse(savedSettings().offsetTune)

        fake.clearCalls()
        click(control("Blind spot repair"))   // off, for a phone short of processing: at once, no re-watch
        assertChanges(at40, auto, off, call("setBlindSpotRepair", false), call("setOffsetTuning", false))
        assertFalse(savedSettings().blindSpotRepair)

        fake.clearCalls()
        pick(control("Diversity") as Segmented, 2, 3)   // Combine again
        assertChanges(at40, auto, combine, call("setBlindSpotRepair", false), call("setOffsetTuning", false))
        assertEquals(Diversity.COMBINE, savedSettings().diversity)
    }

    /**
     * The Signal tab's line for the antennas: on Combine each and the two together (HDZero combines in its decoder, with
     * no figure for the two), on Best each and the one in use, on Off none.
     */
    @Test
    fun theSignalTabSaysWhatDiversityMakesOfTheAntennas() {
        running()
        showTab("Signal")
        fun antennas() = views(menu).filterIsInstance<TextView>().flatMap { it.text.lines() }.firstOrNull { it.startsWith("Antenna") }
        fake.diversity = "combine"
        advance(500)
        assertEquals("Antenna A 24 dB · B 19 dB · together 26 dB", antennas())
        fake.watchHdz = true
        advance(500)
        assertEquals("Antenna A 24 dB · B 19 dB · combined", antennas())
        fake.watchHdz = false
        fake.diversity = "best"
        fake.activeAntenna = 1
        advance(500)
        assertEquals("Antenna A 24 dB · B 19 dB · using B", antennas())
        fake.diversity = "off"
        advance(500)
        assertNull(antennas())
    }

    /** Diversity was a switch: a phone that had it saved keeps what it chose, on as Combine and off as Off. */
    @Test
    fun aSavedDiversitySwitchBecomesCombineOrOff() {
        fun saved(on: Boolean?): Diversity {
            val p = app.getSharedPreferences("settings", android.content.Context.MODE_PRIVATE)
            p.edit().clear().apply { if (on != null) putBoolean("diversity", on) }.commit()
            return Settings(app).diversity
        }
        assertEquals(Diversity.COMBINE, saved(null))   // nothing saved: the default, Combine
        assertEquals(Diversity.COMBINE, saved(true))
        assertEquals(Diversity.OFF, saved(false))
        Settings(app).diversity = Diversity.BEST   // and once chosen, the choice is what is read
        assertEquals(Diversity.BEST, Settings(app).diversity)
    }

    @Test
    fun tuningBesideTheChannelIsOnlyOfferedAtSampleRate40() {
        running()
        showTab("Signal")
        val toggle = control("Tune beside the channel")
        val row = toggle.parent as SettingRow
        assertTrue("offered at 40", toggle.isEnabled)

        pick(control("Sample rate") as Segmented, 1, 2)   // 20 MS/s: the radio stays on the channel whatever it says
        assertFalse("not at 20", toggle.isEnabled)
        fake.clearCalls()
        row.performClick()   // the row itself, which works its switch
        toggle.performClick()
        settle()
        assertTrue("a dead control changes nothing: ${fake.calls}", fake.calls.none { it.name == "setOffsetTuning" })
        assertTrue(savedSettings().offsetTune)

        pick(control("Sample rate") as Segmented, 0, 2)
        assertTrue("offered again at 40", toggle.isEnabled)
    }

    @Test
    fun tuningBesideTheChannelIsGreyedOutFromTheStartWhenTheSavedRateIs20() {
        Settings(app).rate40 = false
        running()
        showTab("Signal")
        val toggle = control("Tune beside the channel")
        val row = toggle.parent as SettingRow
        assertFalse("not offered at 20", toggle.isEnabled)
        assertFalse("nor is the row that works it", row.isEnabled)
        val words = views(row).filterIsInstance<android.widget.TextView>()
        assertTrue("it says why", words.any { it.text.toString().endsWith("Needs sample rate 40") })
        assertTrue("greyed out", words.isNotEmpty() && words.all { it.alpha == 0.4f })

        pick(control("Sample rate") as Segmented, 0, 2)
        assertTrue("offered at 40", toggle.isEnabled)
        assertTrue(row.isEnabled)
    }

    @Test
    fun gainByHandIsAppliedWhenTheSliderIsLetGoAndAutomaticAgainAfter() {
        running()
        showTab("Signal")
        val gainRow = control("Manual gain")
        assertFalse(gainRow.isShown)

        fake.clearCalls()
        pick(control("Gain") as Segmented, 1, 2)   // Manual
        val rest = arrayOf(call("setDiversity", Diversity.COMBINE.code), call("setBlindSpotRepair", true), call("setOffsetTuning", true), call("watch", f2, false))
        assertChanges(call("setWatchRate", 1), call("setGain", 30.0), *rest)
        assertFalse(savedSettings().gainAuto)
        layOut()
        assertTrue(gainRow.isShown)

        fake.clearCalls()
        slide(gainRow as Slider, 40f)
        assertChanges(call("setWatchRate", 1), call("setGain", 40.0), *rest)
        assertEquals(40f, savedSettings().gainDb, 0.01f)

        fake.clearCalls()
        pick(control("Gain") as Segmented, 0, 2)   // Auto
        assertChanges(call("setWatchRate", 1), call("setGain", -1.0), *rest)
        assertTrue(savedSettings().gainAuto)
    }

    @Test
    fun savedManualGainIsAppliedWhenTheRadioOpens() {
        val s = Settings(app)
        s.gainAuto = false
        s.gainDb = 20f
        running()
        val opened = fake.calls.indexOfFirst { it.name == "open" }
        assertTrue(fake.calls.drop(opened).contains(call("setGain", 20.0)))
    }

    /** [c] is a view call for about this view (sliders land near a value, not on it); [goggles] null: none. */
    private fun assertView(c: Call?, aspect: Float, fit: Int, scale: Float, goggles: Goggles? = null) {
        val v = viewOf(c)
        assertEquals("aspect", aspect, v.aspect, 0.001f)
        assertEquals("fit", fit, v.fit)
        assertEquals("scale", scale, v.scale, 0.02f)
        if (goggles == null) return assertNull("goggles", v.goggles)
        val g = v.goggles ?: return fail("expected goggles: $v")
        assertEquals("eyeShift", goggles.eyeShift, g.eyeShift, 0.003f)
        assertEquals("offsetX", goggles.offsetX, g.offsetX, 0.003f)
        assertEquals("offsetY", goggles.offsetY, g.offsetY, 0.003f)
    }

    @Test
    fun viewSettingsReachTheEngine() {
        running()
        showTab("View")

        fake.clearCalls()
        pick(control("Aspect ratio") as Segmented, 1, 2)   // 16:9
        assertEquals(1, changes().size)
        assertView(fake.last("setView"), 16f / 9f, Settings.FIT, 1f)
        assertTrue(savedSettings().wide)

        fake.clearCalls()
        pick(control("Scaling") as Segmented, 2, 3)   // crop
        assertView(fake.last("setView"), 16f / 9f, Settings.CROP, 1f)
        assertEquals(Settings.CROP, savedSettings().fit)

        fake.clearCalls()
        slide(control("Size") as Slider, 0.75f)
        assertView(fake.last("setView"), 16f / 9f, Settings.CROP, 0.75f)
        // the picture is shown sharp while the slider is held, the backdrop back when it is let go
        val backdrops = fake.calls("setBackdrop")
        assertEquals(listOf(call("setBackdrop", false, false), call("setBackdrop", true, false)), backdrops)
        assertTrue(abs(savedSettings().scale - 0.75f) < 0.02f)
        assertEquals(0, fake.count("watch"))

        // goggles have their own size (100 % at first), and their own Size row in place of the screen's
        val screenSize = shownRow("Size")
        fake.clearCalls()
        click(control("Goggles"))
        assertView(fake.last("setView"), 16f / 9f, Settings.CROP, 1f, Goggles(0f, 0f, 0f))
        assertTrue(savedSettings().goggles)
        assertEquals(View.GONE, screenSize.visibility)

        layOut()
        fake.clearCalls()
        slide(shownRow("Size").control as Slider, 0.9f)
        assertView(fake.last("setView"), 16f / 9f, Settings.CROP, 0.9f, Goggles(0f, 0f, 0f))
        assertEquals(0.9f, savedSettings().gogglesScale, 0.02f)
        assertEquals(0.75f, savedSettings().scale, 0.02f)

        // the three that line the pictures up with the lenses: each -1..1, a fraction of the screen as far as its max
        fake.clearCalls()
        slide(control("Eye spacing") as Slider, 0.5f)
        val shift = 0.5f * Settings.EYE_SHIFT_MAX
        assertView(fake.last("setView"), 16f / 9f, Settings.CROP, 0.9f, Goggles(shift, 0f, 0f))
        assertEquals(0.5f, savedSettings().eyeSpacing, 0.03f)

        fake.clearCalls()
        slide(control("Horizontal offset") as Slider, 0.5f)
        val x = 0.5f * Settings.EYE_OFFSET_X_MAX
        assertView(fake.last("setView"), 16f / 9f, Settings.CROP, 0.9f, Goggles(shift, x, 0f))
        assertEquals(0.5f, savedSettings().eyeOffsetX, 0.03f)

        fake.clearCalls()
        slide(control("Vertical offset") as Slider, -0.5f)
        val y = -0.5f * Settings.EYE_OFFSET_Y_MAX
        assertView(fake.last("setView"), 16f / 9f, Settings.CROP, 0.9f, Goggles(shift, x, y))
        assertEquals(-0.5f, savedSettings().eyeOffsetY, 0.03f)

        // goggles off: the screen's own size, the picture once, and the screen's Size row back
        fake.clearCalls()
        click(control("Goggles"))
        assertView(fake.last("setView"), 16f / 9f, Settings.CROP, 0.75f)
        assertEquals(View.VISIBLE, screenSize.visibility)
        assertTrue(shownRow("Size") === screenSize)
    }

    @Test
    fun pictureBrightnessIsTheScreensOnlyWhileThePictureFillsIt() {
        val phones = WindowManager.LayoutParams.BRIGHTNESS_OVERRIDE_NONE
        fun screen() = activity.window.attributes.screenBrightness
        running()
        showTab("View")
        val slider = control("Brightness value") as Slider
        assertFalse("no slider while the phone's own is chosen", slider.isShown)

        pick(control("Screen brightness") as Segmented, 1, 2)   // Set
        assertTrue(savedSettings().brightnessSet)
        assertEquals("the menu keeps the phone's", phones, screen(), 0f)
        layOut()
        assertTrue(slider.isShown)

        // held, the menu steps aside and the screen shows it; let go, the menu is back and so is the phone's
        val lift = hold(slider, 0.9f, 0.6f)
        assertEquals(0.6f, savedSettings().brightness, 0.02f)
        assertEquals("while held", savedSettings().pictureBrightness, screen(), 0.0001f)
        lift()
        assertEquals("let go", phones, screen(), 0f)

        click(preview())   // the menu closed: the picture's
        assertEquals(Settings.screenBrightness(0.6f), screen(), 0.005f)
        @Suppress("DEPRECATION") activity.onBackPressed()   // open again: the phone's
        settle()
        assertEquals(phones, screen(), 0f)

        showTab("View")
        pick(control("Screen brightness") as Segmented, 0, 2)   // Auto
        assertFalse(savedSettings().brightnessSet)
        click(preview())
        assertEquals("the phone's, menu or not", phones, screen(), 0f)
    }

    /** A setting saved earlier is the screen's from the first time the menu closes. */
    @Test
    fun savedPictureBrightnessIsTheScreensWhenTheMenuFirstCloses() {
        Settings(app).apply { brightnessSet = true; brightness = 1f }
        running()
        assertEquals(WindowManager.LayoutParams.BRIGHTNESS_OVERRIDE_NONE, activity.window.attributes.screenBrightness, 0f)
        click(preview())
        assertEquals(1f, activity.window.attributes.screenBrightness, 0.001f)
    }

    /** Android's own slider curve: the ends are off and full, the middle a twelfth of the light. */
    @Test
    fun brightnessSliderFollowsAndroidsCurve() {
        assertEquals(0f, Settings.screenBrightness(0f), 0f)
        assertEquals(1f / 12, Settings.screenBrightness(0.5f), 0.001f)
        assertEquals(1f, Settings.screenBrightness(1f), 0.001f)
        var last = -1f
        for (i in 0..100) Settings.screenBrightness(i / 100f).let { assertTrue("rises at ${i}%", it > last); last = it }
    }

    @Test
    fun channelTileWatchesItAndScanScansFromTheCurrentChannel() {
        running()
        layOut()
        fake.clearCalls()
        click(tile("F4"))
        assertChanges(call("setCardLabel", "F4"), call("watch", 5800e6, true))   // the card names it before the picture goes
        assertEquals(5800, savedSettings().channelMhz)
        assertEquals('F', savedSettings().band)
        assertTrue(tile("F4").chosen)
        assertFalse(tile("F2").chosen)

        fake.clearCalls()
        click(pill("Scan"))
        assertChanges(call("scan", 5800e6))
        advance(300)
        assertEquals("Scanning", headline)
        assertFalse("Scan is not pressable again while scanning", views(menu).filterIsInstance<PillButton>()
            .first { it.text.toString() == "Scanning" }.isEnabled)
    }

    @Test
    fun channelPickedBeforeTheRadioIsUpIsWatchedOnceItIs() {
        val d = adapter()
        launch()
        layOut()
        click(tile("R1"))
        assertEquals(0, fake.count("watch"))
        assertEquals(5658, savedSettings().channelMhz)
        plug(d)
        assertEquals(State.RUNNING, link.state)
        assertEquals(listOf(call("watch", 5658e6, true)), fake.calls("watch"))
        assertEquals(0, fake.count("scan"))
    }

    // ------------------------------------------------------------------------------------------ 11b. HDZero
    // (what the status line says of the VTX's mode: HdzeroModeScenariosTest)
    private fun systemPicker() = views(menu).filterIsInstance<Segmented>().first { it.label == "System" }

    @Test
    fun theSystemPickerWatchesTheChannelAsHdzeroAndBack() {
        running()
        layOut()
        fake.clearCalls()
        pick(systemPicker(), 1, 2)
        assertChanges(call("setCardLabel", "HDZero F2"), call("watch", f2, true, "hdzero"))
        assertTrue(savedSettings().hdzero)
        fake.clearCalls()
        click(tile("F4"))   // a channel tile keeps the system
        assertChanges(call("setCardLabel", "HDZero F4"), call("watch", 5800e6, true, "hdzero"))
        fake.clearCalls()
        click(pill("Scan"))
        assertChanges(call("scan", 5800e6, "hdzero"))
        fake.finishScan(emptyList())
        advance(300)
        fake.clearCalls()
        pick(systemPicker(), 0, 2)
        assertChanges(call("setCardLabel", "F4"), call("watch", 5800e6, true))
        assertFalse(savedSettings().hdzero)
    }

    /** The channels the tiles offer, in their order. */
    private fun tilesShown(): List<String> =
        views(menu).filterIsInstance<ChannelTile>().filter { it.isShown }.mapNotNull { it.channel?.name }

    private fun hdzBandPicker() = views(menu).filterIsInstance<Segmented>().first { it.label == "HDZero band" }

    /**
     * With HDZero, the Channel tab offers only what its VTX can send on, in the two bands its goggles pick between:
     * Raceband (R1-R8, E1, F1, F2, F4: three rows of tiles) and Lowband (L1-L8). Picking a band tunes nothing, a tile
     * does, as HDZero; back on Analog the tab shows the analog band that channel is in.
     */
    @Test
    fun withHdzeroTheChannelTabOffersItsTwoBandsAlone() {
        running()
        layOut()
        assertEquals((1..8).map { "F$it" }, tilesShown())
        assertFalse(hdzBandPicker().isShown)
        fake.clearCalls()
        pick(systemPicker(), 1, 2)   // F2 is on HDZero's Raceband
        layOut()
        assertChanges(call("setCardLabel", "HDZero F2"), call("watch", f2, true, "hdzero"))
        assertEquals((1..8).map { "R$it" } + listOf("E1", "F1", "F2", "F4"), tilesShown())
        assertTrue(hdzBandPicker().isShown)
        assertTrue(tile("F2").chosen)
        val rows = tilesShown().groupBy { tile(it).parent }.values.map { it.size }
        assertEquals(listOf(4, 4, 4), rows)   // four to a row, as an analog band's
        val tileHeight = tile("R1").height
        assertTrue("$tileHeight", tileHeight >= menu.dpi(MenuView.TILE_MIN_DP) - 1)

        fake.clearCalls()
        pick(hdzBandPicker(), 1, 2)   // Lowband
        layOut()
        assertChanges()
        assertEquals((1..8).map { "L$it" }, tilesShown())
        assertEquals('L', savedSettings().band)
        click(tile("L3"))
        assertChanges(call("setCardLabel", "HDZero L3"), call("watch", 5436e6, true, "hdzero"))
        assertEquals(5436, savedSettings().channelMhz)

        fake.clearCalls()
        pick(hdzBandPicker(), 0, 2)   // Raceband: from the low band, R
        layOut()
        assertChanges()
        assertEquals('R', savedSettings().band)
        click(tile("E1"))
        assertChanges(call("setCardLabel", "HDZero E1"), call("watch", 5705e6, true, "hdzero"))
        assertEquals('E', savedSettings().band)

        fake.clearCalls()
        pick(systemPicker(), 0, 2)
        layOut()
        assertChanges(call("setCardLabel", "E1"), call("watch", 5705e6, true))
        assertEquals((1..8).map { "E$it" }, tilesShown())
        assertTrue(tile("E1").chosen)
    }

    @Test
    fun aScanThatEndsOnHdzeroAdoptsItAndAnHdzeroChipWatchesIt() {
        running()
        layOut()
        click(pill("Scan"))
        fake.finishScan(listOf(FakeEngine.Pilot(5806.0, "R5", 20.0, "HDZero", hdz = true),
            FakeEngine.Pilot(5732.0, "R3", 31.0)))
        advance(300)   // the scan asked for F2, which it did not see: the strongest, R3 (analog)
        assertFalse(savedSettings().hdzero)
        assertEquals(5732, savedSettings().channelMhz)
        fake.clearCalls()
        val chip = views(menu).filterIsInstance<FoundChip>().first { it.contentDescription == "HDZ R5" }
        click(chip)
        assertChanges(call("setCardLabel", "HDZero R5"), call("watch", 5806e6, true, "hdzero"))
        assertTrue(savedSettings().hdzero)
        assertEquals(5806, savedSettings().channelMhz)
        // a scan from there that sees it again stays on it, as HDZero; the headline says so
        fake.clearCalls()
        click(pill("Scan"))
        assertChanges(call("scan", 5806e6, "hdzero"))
        fake.finishScan(listOf(FakeEngine.Pilot(5806.0, "R5", 20.0, "HDZero", hdz = true)))
        advance(300)
        assertTrue(savedSettings().hdzero)
        assertTrue(headline, headline.contains("HDZero") && headline.contains("R5"))
    }

    /** HDZero found on its Lowband (an unlocked VTX on L3): the scan ends on it, and the Channel tab shows the Lowband. */
    @Test
    fun aScanThatEndsOnHdzeroOnTheLowbandAdoptsItThere() {
        running()
        layOut()
        click(pill("Scan"))
        fake.finishScan(listOf(FakeEngine.Pilot(5436.0, "L3", 22.0, "HDZero", hdz = true)))
        advance(300)
        assertTrue(savedSettings().hdzero)
        assertEquals(5436, savedSettings().channelMhz)
        assertEquals('L', savedSettings().band)
        assertTrue(headline, headline.contains("HDZero") && headline.contains("L3"))
        assertTrue(views(menu).filterIsInstance<FoundChip>().any { it.contentDescription == "HDZ L3" })
    }

    // ------------------------------------------------------------------------------------------ 12. lifecycle
    @Test
    fun stopIdlesAndStopsPollingStartWatchesAgainDestroyCloses() {
        running()
        fake.clearCalls()
        controller.pause().stop()
        settle()
        assertEquals(listOf(call("idle")), changes())
        val polls = fake.statusCalls
        advance(2000)
        assertEquals("no status polls while stopped", polls, fake.statusCalls)

        controller.restart().resume()
        settle()
        assertEquals(listOf(call("idle"), call("watch", f2, true)), changes())
        advance(1000)
        assertTrue("polling again", fake.statusCalls > polls)

        controller.pause().stop().destroy()
        settle()
        assertEquals(1, fake.count("close"))
    }

    @Test
    fun aLongStayInTheBackgroundLetsTheAdapterGoAndReturningOpensAndWatchesAgain() {
        running()
        controller.pause().stop()
        settle()
        advance(MainActivity.BACKGROUND_CLOSE_MS - 2000)
        assertEquals("still open just before the limit", 0, fake.count("close"))
        advance(4000)
        assertEquals("closed once the limit has passed", 1, fake.count("close"))

        fake.clearCalls()
        controller.restart().resume()
        waitUntil("the radio up again") { link.state == State.RUNNING }
        settle()
        assertEquals(1, fake.count("open"))
        assertEquals(listOf(call("watch", f2, true)), fake.calls("watch"))
        advance(1000)
        assertEquals(State.RUNNING, link.state)
    }

    @Test
    fun scanCutShortByTheBackgroundStartsOverOnReturn() {
        running()
        click(pill("Scan"))
        settle()
        assertEquals(listOf(call("scan", f2)), fake.calls("scan"))
        controller.pause().stop()
        settle()
        fake.clearCalls()
        controller.restart().resume()
        settle()
        assertEquals("the scan is run again, not silently dropped", listOf(call("scan", f2)), fake.calls("scan"))
    }

    @Test
    fun firstRunRadioThatCameUpInTheBackgroundStillScansOnReturn() {
        plug(adapter(), broadcast = false)
        launch(holdOpen = true)
        controller.pause().stop()
        fake.release()
        waitUntil("the radio up") { link.state == State.RUNNING }
        settle()
        assertEquals(listOf(call("idle")), fake.calls("idle"))
        controller.restart().resume()
        settle()
        assertEquals("first run (no saved channel), back in the foreground: something to show",
            listOf(call("scan", 0.0)), fake.calls("scan"))
    }

    @Test
    fun aFinishedInstanceDestroyedLateDoesNotCloseTheNewInstancesRadio() {
        running()
        val old = controller
        @Suppress("DEPRECATION") activity.onBackPressed()   // menu open: Back leaves the app
        old.pause().stop()
        settle()
        // started again before Android got round to destroying the old instance
        launch()
        assertEquals(State.RUNNING, link.state)
        assertTrue(fake.isOpen)
        old.destroy()
        settle()
        advance(300)
        assertTrue("the new instance's radio was closed by the old one's onDestroy: ${changes()}", fake.isOpen)
    }

    // ------------------------------------------------------------------------------------------ 13. bad status
    /** The scenario as specified: a number the native side printed as nan. */
    @Test
    fun statusWithNanDoesNotCrashAndTheNextGoodOneIsUsed() {
        running()
        fake.rawStatus += """{"open":true,"banks":nan}"""
        advance(500)
        assertEquals(State.RUNNING, link.state)
        assertTrue(fake.rawStatus.isEmpty())
        advance(500)
        assertTrue(headline, headline.contains("F2") && headline.contains("5760"))
        assertEquals(1, fake.count("open"))
        assertEquals(0, fake.count("close"))
    }

    /** Text that org.json cannot read at all (cut short, not JSON): skipped, the next status is used. */
    @Test
    fun unreadableStatusIsSkippedAndTheNextGoodOneIsUsed() {
        running()
        fake.rawStatus += """{"open":true,"banks":"""
        fake.rawStatus += "not json"
        advance(250 * 3)
        assertEquals(State.RUNNING, link.state)
        assertTrue(fake.rawStatus.isEmpty())
        advance(500)
        assertTrue(headline, headline.contains("F2") && headline.contains("5760"))
        assertEquals(0, fake.count("close"))
    }

    /** A complete status with C++'s nan / -inf in the measurements (an idle antenna's dB, a load): shown, no crash. */
    @Test
    fun nanAndInfInTheMeasurementsOfAFullStatusDoNotCrash() {
        running()
        fake.locked = true
        val good = fake.status()
        val bad = good.replace(Regex("\"dsp_load\":[^,]*"), "\"dsp_load\":nan")
            .replace(Regex("\"snr_db\":[^,]*"), "\"snr_db\":-nan")
            .replace(Regex("\"snr_a\":[^,]*"), "\"snr_a\":-inf")
            .replace(Regex("\"fps\":[^,]*"), "\"fps\":inf")
        assertTrue(bad, bad.contains("dsp_load\":nan") && bad.contains("snr_db\":-nan"))
        repeat(3) { fake.rawStatus += bad }
        advance(1000)
        assertEquals(State.RUNNING, link.state)
        assertTrue(detail, detail.contains("fps"))
    }

    /** A pilot whose frequency came out as nan (the scan's measurement, not the app's): no crash. */
    @Test
    fun pilotWithNanFrequencyDoesNotCrashTheMenu() {
        running()
        val good = fake.status()
        val bad = good.replace(Regex("\"pilots\":\\[\\]"), "\"pilots\":[{\"mhz\":nan,\"name\":\"\",\"std\":\"NTSC\",\"snr\":20,\"age_s\":0}]")
        assertTrue(bad, bad.contains("mhz\":nan"))
        repeat(3) { fake.rawStatus += bad }
        advance(1000)
        assertEquals(State.RUNNING, link.state)
    }

    // ------------------------------------------------------------------------------------------ more
    @Test
    fun usbTestRunsBothRatesThenWatchesTheChannel() {
        saveChannel(5760, 'F')
        plug(adapter(), broadcast = false)
        launch(android.content.Intent(app, MainActivity::class.java).putExtra("mode", "usbtest"))
        assertEquals(listOf(call("streamTest", 1, 60.0)), fake.calls("streamTest"))
        assertEquals(0, fake.count("watch"))
        advance(500)
        assertEquals("USB test", headline)
        fake.finishStreamTest(40.0)
        advance(500)
        assertEquals(listOf(call("streamTest", 1, 60.0), call("streamTest", 2, 60.0)), fake.calls("streamTest"))
        advance(2000)
        assertEquals("the second test must not be counted done by the first one's result", 2, fake.count("streamTest"))
        fake.finishStreamTest(20.0)
        advance(500)
        assertEquals(2, fake.count("streamTest"))
        assertEquals(listOf(call("watch", f2, true)), fake.calls("watch"))
    }

    @Test
    fun attachedIntentWhileRunningDoesNothingAndWithNothingOpenOpens() {
        saveChannel(5760, 'F')
        val d = adapter()
        launch()
        plug(d, broadcast = false)   // Android starts the app for the adapter instead of broadcasting first
        controller.newIntent(android.content.Intent(android.hardware.usb.UsbManager.ACTION_USB_DEVICE_ATTACHED)
            .putExtra(android.hardware.usb.UsbManager.EXTRA_DEVICE, d))
        settle()
        assertEquals(State.RUNNING, link.state)
        assertEquals(1, fake.count("open"))
        controller.newIntent(android.content.Intent(android.hardware.usb.UsbManager.ACTION_USB_DEVICE_ATTACHED)
            .putExtra(android.hardware.usb.UsbManager.EXTRA_DEVICE, d))
        settle()
        assertEquals(1, fake.count("open"))
        assertEquals(State.RUNNING, link.state)
    }

    @Test
    fun theLogGoesToThePrivateFolderWhenSharedStorageIsNotThere() {
        // Android answers null for the shared folder while its volume is not mounted (the first seconds after a
        // boot, for one): the app used to stop on that at launch
        val noStorage = object : android.content.ContextWrapper(app) {
            override fun getExternalFilesDir(type: String?): java.io.File? = null
        }
        assertEquals(app.filesDir, noStorage.dataDir())
        assertEquals(app.getExternalFilesDir(null), app.dataDir())
        assertNotEquals(app.filesDir, app.dataDir())
    }
}
