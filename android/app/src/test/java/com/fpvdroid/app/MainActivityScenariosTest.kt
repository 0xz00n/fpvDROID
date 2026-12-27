package com.fpvdroid.app

import android.os.PowerManager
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
import org.robolectric.Shadows.shadowOf
import org.robolectric.annotation.Config
import java.time.Duration
import kotlin.math.abs
import kotlin.math.roundToInt

/** The one screen, against the fake native side: what it shows, and what it asks of the engine. */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35], qualifiers = AppHarness.PHONE, shadows = [RecordingUsbManager::class])
class MainActivityScenariosTest : AppHarness() {
    private val f2 = 5760e6

    /** The picture switches of a fresh install: all of them on, and the picture in strips (Vsync off). */
    private val asInstalled =
        PictureOpts(comb = true, smoothLines = true, holdFrames = 2, strips = true, autoLevels = true,
            noiseFilter = true, weakSignal = true)

    private fun running() {
        saveChannel(5760, 'F')
        plug(adapter(), broadcast = false)
        launch()
        assertEquals(State.RUNNING, link.state)
        advance(300)
    }

    /** A tablet (the Lenovo TB336FU's 1280 x 800 dp) shows the whole app 1.2 times larger, the menu over its whole height. */
    @Test @Config(qualifiers = MenuScreenshotTest.TABLET)
    fun aTabletDrawsTheWholeAppLarger() {
        launch()
        assertEquals((320 * 1.2f).roundToInt(), activity.resources.configuration.densityDpi)
        assertEquals(activity.resources.displayMetrics.density, menu.resources.displayMetrics.density)
        assertEquals("the menu's height, of the screen's 1600 px", 1600, menu.getChildAt(0).height)
        assertEquals("the words too", 13.5f * 2f * 1.2f, menu.statusTitle.textSize, 0.1f)
    }

    /**
     * On a tablet the rail's tabs take what the preview leaves them of its height, their words with them, but are no
     * larger than in a phone's menu drawn to fill that screen ([tabScale]); the preview keeps the picture's shape.
     */
    @Test @Config(qualifiers = MenuScreenshotTest.TABLET)
    fun aTabletsTabsFillTheRailAboveThePreview() {
        launch()
        val tabs = Tab.entries.map { tab(it.title) }
        fun bottom(v: View) = IntArray(2).also(v::getLocationOnScreen)[1] + v.height
        /** From the last tab to the preview, less the least there is between them. */
        fun spare() = bottom(preview()) - preview().height - bottom(tabs.last()) - menu.dpi(MenuView.PREVIEW_GAP_DP)
        showTab(R.string.tab_view)
        layOut(2560, 1600)
        assertEquals("4:3", preview().width * 3 / 4f, preview().height.toFloat(), 1f)
        assertTrue("filled: ${spare()} px to spare", spare() in 0..tabs.size)
        val larger = tabs[0].height / (42f * 2f)
        assertTrue("$larger times a phone's", larger in 1.45f..768 / 470f)
        assertEquals("the words with them", 15f * 2f * larger, tabs[0].textSize, 0.3f)

        pick(control(R.string.aspect_ratio) as Segmented, 1, 2)
        layOut(2560, 1600)
        assertEquals("16:9", preview().width * 9 / 16f, preview().height.toFloat(), 1f)
        for (t in tabs) assertEquals("the most a tab takes", 42f * 2f * 768 / 470, t.height.toFloat(), 1f)
        for (t in tabs) assertEquals("the words with it", 15f * 2f * 768 / 470, t.textSize, 0.3f)
        assertTrue("${spare()} px to spare", spare() > 0)
    }

    /** ... and a phone nothing but its own sizes. */
    @Test
    fun aPhoneKeepsItsOwnDensity() {
        launch()
        assertEquals(app.resources.displayMetrics.density, activity.resources.displayMetrics.density)
    }

    private fun call(name: String, vararg args: Any?) = Call(name, args.toList())
    private fun rateCall(rate: SampleRate) = call("setWatchRate", rate.rateSel, rate.fallsBack)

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
        assertTrue(c.toString(), call("setPicture", asInstalled) in c)
        assertTrue(c.toString(), call("setView", ViewOpts(4f / 3f, Settings.FIT, 1f)) in c)
        assertTrue(c.toString(), rateCall(SampleRate.AUTO) in c)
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
        showTab(R.string.tab_view)
        pick(control(R.string.aspect_ratio) as Segmented, 1, 2)
        layOut()
        assertTrue("${tile.width} x ${tile.height}", tile.height <= tile.width * 9 / 16 + 1)
        tile.getLocationInWindow(t)
        assertEquals(t[1] - v[1] + tile.height, fake.last("setPreview")!!.args[3])
    }

    /** A short screen (the LG G7's 360 dp): the tabs go low to give the preview room; a taller one's keep more of theirs. */
    @Test @Config(qualifiers = "w780dp-h360dp-land-xhdpi")
    fun theTabsAreOnlyAsLowAsThePreviewNeeds() {
        launch()
        advance(300)
        layOut(1560, 720)
        val tile = preview()
        assertEquals("no lower than a finger needs", tile.dpi(MenuView.TAB_MIN_DP), tab("Channel").height)
        assertTrue("most of a 4:3 picture's shape: ${tile.width} x ${tile.height}", tile.height >= tile.dpi(100f))

        layOut(1560, 940)   // 470 dp, the menu's full height: all of the shape, and the tabs no lower than it takes
        assertEquals(tile.width * 3 / 4f, tile.height.toFloat(), 1f)
        assertTrue("${tab("Channel").height}", tab("Channel").height > tile.dpi(MenuView.TAB_MIN_DP))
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
        assertEquals(str(R.string.overload_advice), line)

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
        showTab(R.string.tab_picture)
        assertTrue("on unless it was set", savedSettings().comb)
        assertEquals("on unless it was set", 2, savedSettings().holdFrames)
        assertTrue("on unless it was set", savedSettings().autoLevels)
        assertTrue("on unless it was set", savedSettings().noiseFilter)
        assertTrue("on unless it was set", savedSettings().weakSignal)
        click(control(R.string.system_analog))   // the section opened
        fake.clearCalls()
        click(control(R.string.comb_filter))    // off
        assertChanges(call("setPicture", asInstalled.copy(comb = false)))
        assertFalse(savedSettings().comb)

        fake.clearCalls()
        click(control(R.string.smooth_lines))   // off
        assertChanges(call("setPicture", asInstalled.copy(comb = false, smoothLines = false)))
        assertFalse(savedSettings().smoothLines)

        for (frames in listOf(1, 2, 0)) {   // one frame, two again, off
            fake.clearCalls()
            pick(control(R.string.hold_torn) as Segmented, frames, 3)
            assertChanges(call("setPicture", asInstalled.copy(comb = false, smoothLines = false, holdFrames = frames)))
            assertEquals(frames, savedSettings().holdFrames)
        }

        fake.clearCalls()
        click(control(R.string.auto_levels))    // off
        assertChanges(call("setPicture", asInstalled.copy(comb = false, smoothLines = false, holdFrames = 0,
            autoLevels = false)))
        assertFalse(savedSettings().autoLevels)

        fake.clearCalls()
        click(control(R.string.noise_filter))   // off
        assertChanges(call("setPicture", asInstalled.copy(comb = false, smoothLines = false, holdFrames = 0,
            autoLevels = false, noiseFilter = false)))
        assertFalse(savedSettings().noiseFilter)

        fake.clearCalls()
        click(control(R.string.weak_signal))    // off
        assertChanges(call("setPicture", asInstalled.copy(comb = false, smoothLines = false, holdFrames = 0,
            autoLevels = false, noiseFilter = false, weakSignal = false)))
        assertFalse(savedSettings().weakSignal)

        fake.clearCalls()
        click(control(R.string.comb_filter))    // on again
        assertChanges(call("setPicture", asInstalled.copy(smoothLines = false, holdFrames = 0, autoLevels = false,
            noiseFilter = false, weakSignal = false)))
    }

    @Test
    fun vsyncShowsWholePicturesAndWithoutItStripsGoUp() {
        running()
        showTab(R.string.tab_picture)
        assertFalse("off unless it was set", savedSettings().vsync)
        fake.clearCalls()
        click(control(R.string.vsync))
        assertChanges(call("setPicture", asInstalled.copy(strips = false)))
        assertTrue(savedSettings().vsync)
        fake.clearCalls()
        click(control(R.string.vsync))
        assertChanges(call("setPicture", asInstalled))
        assertFalse(savedSettings().vsync)
    }

    @Test
    fun theHdzeroOsdSwitchReachesTheEngine() {
        running()
        assertEquals("on unless it was set", true, fake.osdShown)
        showTab(R.string.tab_picture)
        click(control(R.string.system_hdzero))   // the section opened
        click(control(R.string.hdzero_osd))
        assertEquals(false, fake.osdShown)
        assertFalse(savedSettings().osd)
        click(control(R.string.hdzero_osd))
        assertEquals(true, fake.osdShown)
        assertTrue(savedSettings().osd)
    }

    @Test
    fun theHdzeroHideSwitchReachesTheEngine() {
        running()
        assertEquals("on unless it was set", true, fake.hdzHide)
        showTab(R.string.tab_picture)
        click(control(R.string.system_hdzero))   // the section opened
        click(control(R.string.hdzero_hide))
        assertEquals(false, fake.hdzHide)
        assertFalse(savedSettings().hdzHide)
        click(control(R.string.hdzero_hide))
        assertEquals(true, fake.hdzHide)
        assertTrue(savedSettings().hdzHide)
    }

    @Test
    fun signalSettingsReachTheEngine() {
        running()
        showTab(R.string.tab_signal)
        val auto = call("setGain", -1.0)
        val atAuto = rateCall(SampleRate.AUTO)
        val at20 = rateCall(SampleRate.R20)
        val repair = call("setBlindSpotRepair", true)
        val combine = call("setDiversity", Diversity.COMBINE.code)
        val best = call("setDiversity", Diversity.BEST.code)

        fake.clearCalls()
        pickRate(SampleRate.R20)
        assertChanges(at20, auto, combine, repair, call("setOffsetTuning", true), call("watch", f2, false))
        assertEquals(SampleRate.R20, savedSettings().sampleRate)

        fake.clearCalls()
        pick(control(R.string.diversity) as Segmented, Diversity.BEST.ordinal, Diversity.entries.size)
        assertChanges(at20, auto, best, repair, call("setOffsetTuning", true))   // at once: no re-watch
        assertEquals(Diversity.BEST, savedSettings().diversity)

        fake.clearCalls()
        pickRate(SampleRate.R40)   // 40 that never falls back
        val at40 = rateCall(SampleRate.R40)
        assertChanges(at40, auto, best, repair, call("setOffsetTuning", true), call("watch", f2, false))
        assertEquals(SampleRate.R40, savedSettings().sampleRate)

        fake.clearCalls()
        pickRate(SampleRate.AUTO)   // back to Auto: 40 with the fallback
        assertChanges(atAuto, auto, best, repair, call("setOffsetTuning", true), call("watch", f2, false))

        fake.clearCalls()
        click(control(R.string.offset_tune))
        assertChanges(atAuto, auto, best, repair, call("setOffsetTuning", false), call("watch", f2, false))
        assertFalse(savedSettings().offsetTune)

        fake.clearCalls()
        click(control(R.string.blind_spot_repair))   // off, for a phone short of processing: at once, no re-watch
        assertChanges(atAuto, auto, best, call("setBlindSpotRepair", false), call("setOffsetTuning", false))
        assertFalse(savedSettings().blindSpotRepair)

        fake.clearCalls()
        pick(control(R.string.diversity) as Segmented, Diversity.COMBINE.ordinal, Diversity.entries.size)   // again
        assertChanges(atAuto, auto, combine, call("setBlindSpotRepair", false), call("setOffsetTuning", false))
        assertEquals(Diversity.COMBINE, savedSettings().diversity)
    }

    /**
     * The Signal tab's line for the antennas: on Combine each and the two together (HDZero combines in its decoder, with
     * no figure for the two), on Best each and the one in use, with one antenna (the radio's "off") none.
     */
    @Test
    fun theSignalTabSaysWhatDiversityMakesOfTheAntennas() {
        running()
        showTab(R.string.tab_signal)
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

    /** Hide static rows was a switch: on held a row for two frames at most, which is one of its choices now. */
    @Test
    fun aSavedHoldSwitchBecomesTwoFramesOrOff() {
        fun saved(holdTorn: Boolean? = null): Int {
            val p = app.getSharedPreferences("settings", android.content.Context.MODE_PRIVATE)
            p.edit().clear().apply { if (holdTorn != null) putBoolean("hold_torn", holdTorn) }.commit()
            return Settings(app).holdFrames
        }
        assertEquals(2, saved())   // nothing saved: the default
        assertEquals(2, saved(holdTorn = true))
        assertEquals(0, saved(holdTorn = false))
        Settings(app).holdFrames = 1   // and once chosen, the choice is what is read
        assertEquals(1, Settings(app).holdFrames)
    }

    /** The sample rate was a switch, 40 or 20: 40 fell back to 20 when it kept dropping out, which is Auto now. */
    @Test
    fun aSavedRateSwitchBecomesAutoOr20() {
        fun saved(rate40: Boolean? = null): SampleRate {
            val p = app.getSharedPreferences("settings", android.content.Context.MODE_PRIVATE)
            p.edit().clear().apply { if (rate40 != null) putBoolean("rate40", rate40) }.commit()
            return Settings(app).sampleRate
        }
        assertEquals(SampleRate.AUTO, saved())   // nothing saved: the default, Auto
        assertEquals(SampleRate.AUTO, saved(rate40 = true))
        assertEquals(SampleRate.R20, saved(rate40 = false))
        Settings(app).sampleRate = SampleRate.R40   // and once chosen, the choice is what is read
        assertEquals(SampleRate.R40, Settings(app).sampleRate)
    }

    /**
     * Diversity had an Off, and before that was a switch: a phone that had Off saved, or the switch off, gets Best (the
     * cheap one); the switch on is Combine.
     */
    @Test
    fun aSavedDiversityOffBecomesBest() {
        fun saved(on: Boolean? = null, mode: String? = null): Diversity {
            val p = app.getSharedPreferences("settings", android.content.Context.MODE_PRIVATE)
            p.edit().clear().apply {
                if (on != null) putBoolean("diversity", on)
                if (mode != null) putString("diversity_mode", mode)
            }.commit()
            return Settings(app).diversity
        }
        assertEquals(Diversity.COMBINE, saved())   // nothing saved: the default, Combine
        assertEquals(Diversity.COMBINE, saved(on = true))
        assertEquals(Diversity.BEST, saved(on = false))
        assertEquals(Diversity.BEST, saved(mode = "OFF"))
        assertEquals(Diversity.BEST, saved(on = true, mode = "OFF"))
        assertEquals(Diversity.COMBINE, saved(on = false, mode = "COMBINE"))   // a mode saved is what counts
        Settings(app).diversity = Diversity.BEST   // and once chosen, the choice is what is read
        assertEquals(Diversity.BEST, Settings(app).diversity)
    }

    @Test
    fun tuningBesideTheChannelIsOnlyOfferedAtSampleRate40() {
        running()
        showTab(R.string.tab_signal)
        val toggle = control(R.string.offset_tune)
        val row = toggle.parent as SettingRow
        assertTrue("offered at 40", toggle.isEnabled)

        pickRate(SampleRate.R20)   // 20 MS/s: the radio stays on the channel whatever it says
        assertFalse("not at 20", toggle.isEnabled)
        fake.clearCalls()
        row.performClick()   // the row itself, which works its switch
        toggle.performClick()
        settle()
        assertTrue("a dead control changes nothing: ${fake.calls}", fake.calls.none { it.name == "setOffsetTuning" })
        assertTrue(savedSettings().offsetTune)

        pickRate(SampleRate.R40)
        assertTrue("offered again at 40", toggle.isEnabled)
        pickRate(SampleRate.R20)
        pickRate(SampleRate.AUTO)
        assertTrue("and at Auto", toggle.isEnabled)
    }

    @Test
    fun tuningBesideTheChannelIsGreyedOutFromTheStartWhenTheSavedRateIs20() {
        Settings(app).sampleRate = SampleRate.R20
        running()
        showTab(R.string.tab_signal)
        val toggle = control(R.string.offset_tune)
        val row = toggle.parent as SettingRow
        assertFalse("not offered at 20", toggle.isEnabled)
        assertFalse("nor is the row that works it", row.isEnabled)
        val words = views(row).filterIsInstance<android.widget.TextView>()
        assertTrue("it says why", words.any { it.text.toString().endsWith("Needs sample rate 40") })
        assertTrue("greyed out", words.isNotEmpty() && words.all { it.alpha == 0.4f })

        pickRate(SampleRate.AUTO)
        assertTrue("offered at Auto", toggle.isEnabled)
        assertTrue(row.isEnabled)
    }

    @Test
    fun gainByHandIsAppliedWhenTheSliderIsLetGoAndAutomaticAgainAfter() {
        running()
        showTab(R.string.tab_signal)
        val gainRow = control(R.string.manual_gain)
        assertFalse(gainRow.isShown)

        fake.clearCalls()
        pick(control(R.string.gain) as Segmented, 1, 2)   // Manual
        val rest = arrayOf(call("setDiversity", Diversity.COMBINE.code), call("setBlindSpotRepair", true), call("setOffsetTuning", true), call("watch", f2, false))
        assertChanges(rateCall(SampleRate.AUTO), call("setGain", 30.0), *rest)
        assertFalse(savedSettings().gainAuto)
        layOut()
        assertTrue(gainRow.isShown)

        fake.clearCalls()
        slide(gainRow as Slider, 40f)
        assertChanges(rateCall(SampleRate.AUTO), call("setGain", 40.0), *rest)
        assertEquals(40f, savedSettings().gainDb, 0.01f)

        fake.clearCalls()
        pick(control(R.string.gain) as Segmented, 0, 2)   // Auto
        assertChanges(rateCall(SampleRate.AUTO), call("setGain", -1.0), *rest)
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
        showTab(R.string.tab_view)

        fake.clearCalls()
        pick(control(R.string.aspect_ratio) as Segmented, 1, 2)   // 16:9
        assertEquals(1, changes().size)
        assertView(fake.last("setView"), 16f / 9f, Settings.FIT, 1f)
        assertTrue(savedSettings().wide)

        fake.clearCalls()
        pick(control(R.string.scaling) as Segmented, 2, 3)   // crop
        assertView(fake.last("setView"), 16f / 9f, Settings.CROP, 1f)
        assertEquals(Settings.CROP, savedSettings().fit)

        fake.clearCalls()
        slide(control(R.string.size) as Slider, 0.75f)
        assertView(fake.last("setView"), 16f / 9f, Settings.CROP, 0.75f)
        // the picture is shown sharp while the slider is held, the backdrop back when it is let go
        val backdrops = fake.calls("setBackdrop")
        assertEquals(listOf(call("setBackdrop", false, false), call("setBackdrop", true, false)), backdrops)
        assertTrue(abs(savedSettings().scale - 0.75f) < 0.02f)
        assertEquals(0, fake.count("watch"))

        // goggles have their own size (100 % at first), and their own Size row in place of the screen's
        val screenSize = shownRow(R.string.size)
        fake.clearCalls()
        click(control(R.string.goggles))
        assertView(fake.last("setView"), 16f / 9f, Settings.CROP, 1f, Goggles(0f, 0f, 0f))
        assertTrue(savedSettings().goggles)
        assertEquals(View.GONE, screenSize.visibility)

        layOut()
        fake.clearCalls()
        slide(shownRow(R.string.size).control as Slider, 0.9f)
        assertView(fake.last("setView"), 16f / 9f, Settings.CROP, 0.9f, Goggles(0f, 0f, 0f))
        assertEquals(0.9f, savedSettings().gogglesScale, 0.02f)
        assertEquals(0.75f, savedSettings().scale, 0.02f)

        // the three that line the pictures up with the lenses: each -1..1, a fraction of the screen as far as its max
        fake.clearCalls()
        slide(control(R.string.eye_spacing) as Slider, 0.5f)
        val shift = 0.5f * Settings.EYE_SHIFT_MAX
        assertView(fake.last("setView"), 16f / 9f, Settings.CROP, 0.9f, Goggles(shift, 0f, 0f))
        assertEquals(0.5f, savedSettings().eyeSpacing, 0.03f)

        fake.clearCalls()
        slide(control(R.string.horizontal_offset) as Slider, 0.5f)
        val x = 0.5f * Settings.EYE_OFFSET_X_MAX
        assertView(fake.last("setView"), 16f / 9f, Settings.CROP, 0.9f, Goggles(shift, x, 0f))
        assertEquals(0.5f, savedSettings().eyeOffsetX, 0.03f)

        fake.clearCalls()
        slide(control(R.string.vertical_offset) as Slider, -0.5f)
        val y = -0.5f * Settings.EYE_OFFSET_Y_MAX
        assertView(fake.last("setView"), 16f / 9f, Settings.CROP, 0.9f, Goggles(shift, x, y))
        assertEquals(-0.5f, savedSettings().eyeOffsetY, 0.03f)

        // goggles off: the screen's own size, the picture once, and the screen's Size row back
        fake.clearCalls()
        click(control(R.string.goggles))
        assertView(fake.last("setView"), 16f / 9f, Settings.CROP, 0.75f)
        assertEquals(View.VISIBLE, screenSize.visibility)
        assertTrue(shownRow(R.string.size) === screenSize)
    }

    @Test
    fun pictureBrightnessIsTheScreensOnlyWhileThePictureFillsIt() {
        val phones = WindowManager.LayoutParams.BRIGHTNESS_OVERRIDE_NONE
        fun screen() = activity.window.attributes.screenBrightness
        running()
        showTab(R.string.tab_view)
        val slider = control(R.string.brightness_value) as Slider
        assertFalse("no slider while the phone's own is chosen", slider.isShown)

        pick(control(R.string.screen_brightness) as Segmented, 1, 2)   // Set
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

        showTab(R.string.tab_view)
        pick(control(R.string.screen_brightness) as Segmented, 0, 2)   // Auto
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
        click(pill(R.string.scan))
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
    /** On USB 2, HDZero picked on the channel of an analog VTX: no picture, and why; Analog picked again: its picture. */
    @Test
    fun onUsb2HdzeroSaysItNeedsUsb3AndAnalogOnTheSameChannelIsWatched() {
        fake.superspeed = false
        fake.locked = true
        running()
        advance(300)
        val picture = detail
        assertTrue(picture, picture.startsWith("NTSC"))
        pick(systemPicker(), 1, 2)
        advance(300)
        assertEquals(listOf("idle", str(R.string.hdzero_needs_usb3)), listOf(fake.mode, detail))
        pick(systemPicker(), 0, 2)
        advance(300)
        assertEquals(listOf("watch", picture), listOf(fake.mode, detail))
    }

    // (what the status line says of the VTX's mode: HdzeroModeScenariosTest)
    private fun systemPicker() = views(menu).filterIsInstance<Segmented>().first { it.label == str(R.string.picker_system) }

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
        click(pill(R.string.scan))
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

    private fun hdzBandPicker() = views(menu).filterIsInstance<Segmented>().first { it.label == str(R.string.picker_hdzero_band) }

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
        assertTrue("$tileHeight", tileHeight >= menu.dpi(ChannelPage.TILE_MIN_DP) - 1)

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
        click(pill(R.string.scan))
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
        click(pill(R.string.scan))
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
        click(pill(R.string.scan))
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

    /** The screen turned off with the app in front: nobody is watching, and the adapter goes at once. */
    @Test
    fun theScreenGoingOffLetsTheAdapterGoAtOnceAndTurningItOnOpensAndWatchesAgain() {
        running()
        val power = shadowOf(activity.getSystemService(PowerManager::class.java))
        power.setIsInteractive(false)
        controller.pause().stop()
        settle()
        assertEquals("closed with the screen", 1, fake.count("close"))

        fake.clearCalls()
        power.setIsInteractive(true)
        controller.restart().resume()
        waitUntil("the radio up again") { link.state == State.RUNNING }
        settle()
        assertEquals(1, fake.count("open"))
        assertEquals(listOf(call("watch", f2, true)), fake.calls("watch"))
        advance(MainActivity.BACKGROUND_CLOSE_MS + 1000)
        assertEquals("no 30 s close left over from the stop", 0, fake.count("close"))
        assertEquals(State.RUNNING, link.state)
    }

    /** The screen is held on only while the app is on it: a window with the flag that the display sleeps under (no
     * lock screen over it) kept the window manager's wake lock in the app's name. */
    @Test
    fun theScreenIsHeldOnOnlyWhileTheAppIsOnIt() {
        running()
        val keepOn = { activity.window.attributes.flags and WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON != 0 }
        assertTrue("on screen", keepOn())
        controller.pause().stop()
        assertFalse("stopped", keepOn())
        controller.restart().resume()
        assertTrue("back", keepOn())
    }

    @Test
    fun scanCutShortByTheBackgroundStartsOverOnReturn() {
        running()
        click(pill(R.string.scan))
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
        assertEquals("USB check", headline)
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
