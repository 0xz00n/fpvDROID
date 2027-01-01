package com.fpvdroid.app

import com.fpvdroid.app.FakeEngine.Pilot
import com.fpvdroid.app.UsbLink.State
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35], qualifiers = AppHarness.PHONE, shadows = [RecordingUsbManager::class])
class ScanResultScenariosTest : ReceiverSteps() {
    @Test
    fun secondScanThatSeesNothingNewTunesTheNominalFrequency() {
        plug(adapter(), broadcast = false)
        launch()
        assertEquals(listOf(call("scan", 0.0)), fake.calls("scan"))
        advance(300)
        fake.finishScan(listOf(Pilot(5769.2, "R4", 31.0), Pilot(5760.4, "F2", 12.0)))
        advance(300)
        assertEquals(5769, savedSettings().channelMhz)
        assertEquals(setOf(5769.2, 5760.4), tuning.pilots.map { it.mhz }.toSet())
        // while that scan's result stands, the channel is tuned where its transmitter was measured
        fake.clearCalls()
        tune()
        assertEquals(listOf(call("watch", 5769.2e6, true)), fake.calls("watch"))

        advance(10_000)   // the pilots age: the radio last saw them 10 s ago
        fake.clearCalls()
        scan()
        assertEquals(1, fake.count("scan"))
        advance(1000)
        fake.finishScan(emptyList())   // nothing new
        advance(300)
        assertTrue(tuning.pilots.isEmpty())

        fake.clearCalls()
        tune()
        assertEquals("the nominal frequency, not the old transmitter's", listOf(call("watch", 5769e6, true)), fake.calls("watch"))
    }

    @Test
    fun offGridTransmitterIsSavedAndTunedByItsOwnFrequency() {
        plug(adapter(), broadcast = false)
        launch()
        advance(300)
        fake.finishScan(listOf(Pilot(5653.0, "R1", 30.0)))   // 5 MHz below R1 (5658): on no channel
        advance(300)
        assertEquals(5653, savedSettings().channelMhz)
        assertEquals(null, tuning.channelAt(5653.0, false))
        shutDown()
        settle()
        fake.clearCalls()
        launch()
        assertEquals(State.RUNNING, link.state)
        assertEquals(listOf(call("watch", 5653e6, true)), fake.calls("watch"))
        assertEquals(0, fake.count("scan"))
    }
}
