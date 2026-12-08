package com.fpvdroid.app

import android.graphics.SurfaceTexture
import android.hardware.display.DisplayManager
import android.view.Display
import android.view.Surface
import android.view.SurfaceHolder
import android.view.SurfaceView
import com.fpvdroid.app.FakeEngine.Call
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import org.robolectric.annotation.Implementation
import org.robolectric.annotation.Implements
import org.robolectric.shadows.ShadowDisplayManager
import org.robolectric.shadows.ShadowSurfaceView

/**
 * The display's refresh rate: what the app asks of it (with Max screen Hz its fastest mode, held; without, the
 * picture's own rate, as the radio's status says it) and what it says of it. Against the fake native side, with a
 * SurfaceView that has a Surface ([SurfaceViewWithSurface]).
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35], qualifiers = AppHarness.PHONE, shadows = [RecordingUsbManager::class, SurfaceViewWithSurface::class])
class DisplayScenariosTest : MenuScenarioSteps() {
    @Test
    fun maxScreenHzIsKeptAndSaysTheScreensRate() {
        running()
        showTab("Picture")
        assertTrue("on unless it was set", savedSettings().maxScreenHz)
        val said = { views(menu).filterIsInstance<SettingRow>().first { it.control === control("Max screen Hz") }.detailView.text.toString() }
        assertTrue(said(), said().endsWith("\nScreen now 60 Hz"))
        click(control("Max screen Hz"))
        assertFalse(savedSettings().maxScreenHz)
        click(control("Max screen Hz"))
        assertTrue(savedSettings().maxScreenHz)
        // an open menu can hold the screen at a faster rate than it has with the picture alone: both are said
        menu.showScreenHz(120f, 59.94f)
        assertTrue(said(), said().endsWith("\nScreen now 120 Hz, 59.94 Hz with the menu closed"))
        menu.showScreenHz(120f, 120f)
        assertTrue(said(), said().endsWith("\nScreen now 120 Hz"))
    }

    @Test
    fun maxScreenHzHoldsTheDisplaysFastestModeAtItsSize() {
        val now = app.getSystemService(DisplayManager::class.java).getDisplay(Display.DEFAULT_DISPLAY).mode
        fun mode(id: Int, w: Int, h: Int, hz: Float) =
            ShadowDisplayManager.ModeBuilder.modeBuilder(id).setWidth(w).setHeight(h).setRefreshRate(hz).build()
        val w = now.physicalWidth
        val h = now.physicalHeight
        val fast = now.modeId + 1
        ShadowDisplayManager.setSupportedModes(Display.DEFAULT_DISPLAY,
            mode(now.modeId, w, h, 60f), mode(fast, w, h, 120f), mode(fast + 1, w / 2, h / 2, 144f))
        val held = { activity.window.attributes.preferredDisplayModeId }
        running()
        assertEquals("before any picture: the fastest at the screen's own size", fast, held())
        showTab("Picture")
        click(control("Max screen Hz"))
        assertEquals("none without Max screen Hz", 0, held())
        click(control("Max screen Hz"))
        assertEquals(fast, held())
    }

    @Test
    fun theDisplaysRefreshRateReachesTheEngine() {
        // (Robolectric cannot change a display's mode, so a change of refresh rate itself is not tried here)
        running()
        assertEquals("told at the start", listOf(call("setDisplayRefresh", 60f)), fake.calls("setDisplayRefresh"))
        fake.clearCalls()
        ShadowDisplayManager.changeDisplay(Display.DEFAULT_DISPLAY, "w400dp-h800dp")
        advance(100)
        controller.pause().stop()
        controller.restart().resume()
        advance(100)
        assertEquals("not again while it is the same", emptyList<Call>(), fake.calls("setDisplayRefresh"))
    }

    /**
     * Without Max screen Hz the display is asked for the picture's own rate, as the radio's status says it ("rate":
     * the analog standard's fields a second, the VTX's mode's frames), to the hundredth. Nothing is asked without a
     * picture. The log says each request, with the Float as it was asked.
     */
    @Test
    fun withoutMaxScreenHzTheDisplayIsAskedForThePicturesRate() {
        val asked = { fake.calls("log").map { it.args[0] as String }.filter { it.startsWith("display: asked") } }
        running()
        showTab("Picture")
        click(control("Max screen Hz"))
        fake.clearCalls()
        advance(500)
        assertEquals("no picture, no rate", emptyList<String>(), asked())
        fake.locked = true
        advance(500)
        fake.videoStd = FakeEngine.Std("PAL", 50.0)
        advance(500)
        fake.watchHdz = true   // (720p60: 59.9991 frames a second)
        advance(500)
        for (m in listOf(FakeEngine.Std("HDZero 540p90 crop", 90.0), FakeEngine.Std("HDZero 1080p30", 30.0008))) {
            fake.hdzStd = m
            advance(500)
        }
        fake.locked = false
        advance(500)
        assertEquals(listOf(
            "display: asked for 59.94 Hz (NTSC picture)",
            "display: asked for 50.0 Hz (PAL picture)",
            "display: asked for 60.0 Hz (HDZero 720p60 picture)",
            "display: asked for 90.0 Hz (HDZero 540p90 crop picture)",
            "display: asked for 30.0 Hz (HDZero 1080p30 picture)",
        ), asked())
    }
}

/**
 * Robolectric's SurfaceView shadow, with a Surface. Its own holder has none, so the app gives up before it asks the
 * display for a refresh rate; with this one it asks (Robolectric lets Surface.setFrameRate through), and says so in
 * the log.
 */
@Implements(SurfaceView::class)
class SurfaceViewWithSurface : ShadowSurfaceView() {
    private val valid = Surface(SurfaceTexture(0))
    private val withSurface: SurfaceHolder = object : SurfaceHolder by getFakeSurfaceHolder() {
        override fun getSurface(): Surface = valid
    }

    @Implementation
    override fun getHolder(): SurfaceHolder = withSurface
}
