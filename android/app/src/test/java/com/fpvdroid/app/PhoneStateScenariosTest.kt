package com.fpvdroid.app

import android.content.Intent
import com.fpvdroid.app.UsbLink.State
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

/**
 * The phone's state in the app's log ([PhoneState]): a line at the start, and one every five seconds while the radio
 * is watching, or running a USB stream test, and the app is in front. Against the fake native side; what a line says
 * is PhoneStateTest's.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35], qualifiers = AppHarness.PHONE, shadows = [RecordingUsbManager::class])
class PhoneStateScenariosTest : MenuScenarioSteps() {
    private fun phoneLines(): Int {
        drainPhoneState()
        val lines = fake.calls("log").map { it.args[0] as String }.filter { it.startsWith("app: phone: ") }
        // each a reading, with what any phone tells (the clocks are the test machine's own, where it has such files)
        assertTrue(lines.toString(), lines.all { it.contains("thermal status 0, ") && it.contains("battery saver off, clocks ") })
        return lines.size
    }

    @Test
    fun theLogHasThePhonesStateAtTheStartAndEveryFiveSecondsOfAWatch() {
        saveChannel(5760, 'F')
        launch()
        assertEquals(State.NO_ADAPTER, link.state)
        assertEquals("the start's", 1, phoneLines())
        advance(12000)
        assertEquals("nothing is watched: no more", 1, phoneLines())

        plug(adapter())
        assertEquals(State.RUNNING, link.state)
        assertEquals(call("watch", f2, true), fake.last("watch"))
        advance(300)
        assertEquals("with the watch's first status", 2, phoneLines())
        advance(5300)
        assertEquals(3, phoneLines())
        advance(5300)
        assertEquals(4, phoneLines())

        // in the background the radio idles and nothing is polled
        controller.pause().stop()
        settle()
        advance(12000)
        assertEquals(4, phoneLines())
    }

    @Test
    fun aScanOrAnIdleRadioGetsNoLines() {
        launch()   // no channel saved: the radio scans when it comes up, and idles when the scan finds nothing
        plug(adapter())
        assertEquals(State.RUNNING, link.state)
        advance(6000)
        assertEquals("scanning", 1, phoneLines())
        fake.finishScan(emptyList())
        advance(6000)
        assertEquals("idle", 1, phoneLines())
    }

    @Test
    fun aStreamTestGetsALineEveryFiveSecondsAsAWatchDoes() {
        saveChannel(5760, 'F')
        launch(Intent(app, MainActivity::class.java).putExtra("mode", "usbtest"))
        assertEquals("the start's", 1, phoneLines())
        advance(12000)
        assertEquals("no adapter yet: no more", 1, phoneLines())

        plug(adapter())
        assertEquals(State.RUNNING, link.state)
        assertEquals(listOf(call("streamTest", 1, 60.0)), fake.calls("streamTest"))
        advance(300)
        assertEquals("with the test's first status", 2, phoneLines())
        advance(5300)
        assertEquals(3, phoneLines())
        // on through the second rate ...
        fake.finishStreamTest(40.0)
        advance(5300)
        assertEquals(listOf(call("streamTest", 1, 60.0), call("streamTest", 2, 60.0)), fake.calls("streamTest"))
        assertEquals(4, phoneLines())
        // ... and into the watch that follows the test, at the same pace
        fake.finishStreamTest(20.0)
        advance(5300)
        assertEquals(listOf(call("watch", f2, true)), fake.calls("watch"))
        assertEquals(5, phoneLines())
    }

    @Test
    fun aSoakGetsALineEveryFiveSeconds() {
        launch(Intent(app, MainActivity::class.java).putExtra("soak", true))
        try {
            advance(12000)
            assertEquals("the start's", 1, phoneLines())
            plug(adapter())
            assertEquals(State.RUNNING, link.state)
            assertEquals(listOf(call("streamTest", 1, MainActivity.SOAK_S)), fake.calls("streamTest"))
            assertEquals(0, fake.count("watch"))
            advance(300)
            assertEquals("with the soak's first status", 2, phoneLines())
            advance(5300)
            assertEquals(3, phoneLines())
            advance(5300)
            assertEquals(4, phoneLines())
        } finally {
            // (the switch is the process's, not this activity's: off again for the tests that follow)
            controller.newIntent(Intent(app, MainActivity::class.java).putExtra("soak", false))
        }
    }
}
