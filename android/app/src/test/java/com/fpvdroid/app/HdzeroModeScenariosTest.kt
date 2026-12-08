package com.fpvdroid.app

import org.junit.Assert.assertEquals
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
