package com.fpvdroid.app

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

/**
 * The HDZero VTX's mode on the status line: a picture says which of the modes the decoder takes it is, and a VTX in
 * one it does not take (1080p24, 720p50 and the rest: native/dsp/hdz/mode.h) is named instead of looked for. The
 * radio learns the first from the frames and the second from the VTX's own status packet, whose frames it then keeps
 * back (native/dsp/hdz/frontend.h). Against the fake native side.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35], qualifiers = AppHarness.PHONE, shadows = [RecordingUsbManager::class])
class HdzeroModeScenariosTest : MenuScenarioSteps() {
    /** An HDZero picture says which of the VTX's modes it is, as the radio learned it from the frames. */
    @Test
    fun anHdzeroPictureSaysTheVtxsMode() {
        running()
        fake.watchHdz = true
        fake.locked = true
        advance(500)
        assertTrue(detail, detail.startsWith("HDZero 720p60 ·"))
        fake.hdzStd = FakeEngine.Std("HDZero 540p90 crop", 90.0)
        advance(500)
        assertTrue(detail, detail.startsWith("HDZero 540p90 crop ·"))
    }

    /**
     * An HDZero picture takes the shape its VTX says its camera is (a 16:9 camera squeezes its picture into the frame
     * a 4:3 one fills), the menu's preview with it, and keeps it for that system until the VTX says otherwise; an
     * analog picture keeps the View setting's, which the VTX's word does not touch.
     */
    @Test
    fun anHdzeroPictureTakesTheShapeItsVtxSays() {
        savedSettings().hdzero = true
        running()
        assertTrue(fake.watchHdz)
        val aspect = { viewOf(fake.last("setView")).aspect }
        assertEquals("nothing said yet", 4f / 3f, aspect(), 1e-4f)

        fake.locked = true
        fake.hdzAspect = "16:9"
        advance(500)
        assertEquals(16f / 9f, aspect(), 1e-4f)
        assertTrue(savedSettings().hdzWide)
        assertFalse("the analog camera's is its own", savedSettings().wide)
        layOut()
        val tile = preview()
        assertTrue("${tile.width} x ${tile.height}", tile.height <= tile.width * 9 / 16 + 1)

        // no picture, so no word: the shape stays, and the view is not given again
        fake.clearCalls()
        fake.locked = false
        fake.hdzAspect = null
        advance(500)
        assertEquals(0, fake.count("setView"))

        // analog: the View setting's; back to HDZero: the VTX's last word, before it says it again
        val system = views(menu).filterIsInstance<Segmented>().first { it.label == "System" }
        pick(system, 0, 2)
        advance(500)
        assertFalse(fake.watchHdz)
        assertEquals(4f / 3f, aspect(), 1e-4f)
        pick(system, 1, 2)
        advance(500)
        assertEquals(16f / 9f, aspect(), 1e-4f)

        // the VTX's camera set to 4:3
        fake.locked = true
        fake.hdzAspect = "4:3"
        advance(500)
        assertEquals(4f / 3f, aspect(), 1e-4f)
        assertFalse(savedSettings().hdzWide)
    }

    @Test
    fun aVtxInAModeNotDecodedIsNamedInsteadOfLookedFor() {
        running()
        fake.watchHdz = true
        advance(500)
        assertEquals("Looking for a picture…", detail)

        // the front end locks; the data link says 1080p24
        fake.locked = true
        fake.hdzUndecoded = "1080p24"
        advance(500)
        val advice = MainActivity.undecodedModeAdvice("1080p24")
        assertEquals(advice, detail)
        assertTrue(advice, advice.contains("1080p24") && advice.contains("can't show"))
        assertTrue("no picture: the headline stays ($headline)", headline.contains("HDZero") && headline.contains("F2"))
        assertTrue("again on the Signal tab: ${statsText()}", statsText().startsWith("$advice\n"))

        // the VTX set to a mode the decoder takes: its picture
        fake.hdzUndecoded = null
        advance(500)
        assertTrue(detail, detail.startsWith("HDZero 720p60 ·"))
        assertTrue(statsText(), !statsText().contains(advice))
    }
}
