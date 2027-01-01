package com.fpvdroid.app

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35], qualifiers = AppHarness.PHONE, shadows = [RecordingUsbManager::class])
class HdzeroModeScenariosTest : ReceiverSteps() {
    private val detail get() = QuestFlightInfo({ InfoDetail.FULL }) { "R4" }.update(0, status)

    /** An HDZero picture says which of the VTX's modes it is, as the radio learned it from the frames. */
    @Test
    fun anHdzeroPictureSaysTheVtxsMode() {
        running()
        fake.watchHdz = true
        fake.locked = true
        advance(500)
        assertTrue(detail, detail.contains("HDZero 720p60"))
        fake.hdzStd = FakeEngine.Std("HDZero 540p90 crop", 90.0)
        advance(500)
        assertTrue(detail, detail.contains("HDZero 540p90 crop"))
    }

    /**
     * An HDZero picture takes the shape its VTX says its camera is (a 16:9 camera squeezes its picture into the frame
     * a 4:3 one fills), and keeps it for that system until the VTX says otherwise.
     * analog picture keeps the View setting's, which the VTX's word does not touch.
     */
    @Test
    fun anHdzeroPictureTakesTheShapeItsVtxSays() {
        savedSettings().hdzero = true
        running()
        assertTrue(fake.watchHdz)
        val aspect = { (fake.last("setView")!!.args[0] as ViewOpts).aspect }
        assertEquals("nothing said yet", 4f / 3f, aspect(), 1e-4f)

        fake.locked = true
        fake.hdzAspect = "16:9"
        advance(500)
        assertEquals(16f / 9f, aspect(), 1e-4f)
        assertTrue(savedSettings().hdzWide)
        assertFalse("the analog camera's is its own", savedSettings().wide)

        // no picture, so no word: the shape stays, and the view is not given again
        fake.clearCalls()
        fake.locked = false
        fake.hdzAspect = null
        advance(500)
        assertEquals(0, fake.count("setView"))

        // analog: the View setting's; back to HDZero: the VTX's last word, before it says it again
        settings.hdzero = false
        tune()
        advance(500)
        assertFalse(fake.watchHdz)
        assertEquals(4f / 3f, aspect(), 1e-4f)
        settings.hdzero = true
        tune()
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
        assertEquals(null, status?.undecodedMode)

        // the front end locks; the data link says 1080p24
        fake.locked = true
        fake.hdzUndecoded = "1080p24"
        advance(500)
        assertEquals("1080p24", status?.undecodedMode)

        // the VTX set to a mode the decoder takes: its picture
        fake.hdzUndecoded = null
        advance(500)
        assertTrue(detail, detail.contains("HDZero 720p60"))
        assertEquals(null, status?.undecodedMode)
    }
}
