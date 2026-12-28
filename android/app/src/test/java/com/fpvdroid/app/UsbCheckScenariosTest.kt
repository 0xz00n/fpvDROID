package com.fpvdroid.app

import android.view.View
import com.fpvdroid.app.UsbLink.State
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import java.time.Duration

/**
 * The USB check of the Signal tab's Developer options ([UsbCheck]): what it says and saves of a phone that keeps up, and
 * of those that do not, whatever the adapter does meanwhile. Against the fake native side (the radio's own count:
 * kp_stream_test_tests; the words for any figures: UsbVerdictTest).
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35], qualifiers = AppHarness.PHONE, shadows = [RecordingUsbManager::class])
class UsbCheckScenariosTest : MenuScenarioSteps() {
    private val row get() = control(R.string.usb_check).parent as SettingRow
    private val button get() = control(R.string.usb_check) as PillButton
    private val words get() = row.detailView.text.toString()

    private fun openDevOptions() {
        showTab(R.string.tab_signal)
        click(pill(R.string.dev_options))
        layOut()
    }

    private fun start() {
        click(button)
        advance(300)
    }

    /** The report, once it is saved; the words said of it must be its second line, too. */
    private fun report(): String {
        waitUntil("the report saved") { advance(50); words.contains("\nSaved ") }
        val (name, saved) = folder.files.entries.single { it.key.startsWith("fpvdroid-usb-check-") }.toPair()
        assertTrue(name, name.matches(Regex("fpvdroid-usb-check-\\d{8}-\\d{6}\\.txt")))
        assertEquals("text/plain", saved.mime)
        assertEquals("Saved $name in Download/fpvDROID", words.substringAfter('\n'))
        val text = saved.bytes.decodeToString()
        assertTrue(text, text.startsWith("fpvDROID USB check, "))
        assertEquals(said, text.lines()[1])
        assertTrue("the logs after it", text.contains("\nsettings: ") && text.contains("\n==== fpvdroid.log ====\n"))
        assertEquals(str(R.string.usb_check_start), button.text.toString())
        assertTrue(button.isEnabled)
        return text
    }

    /** What came of it, without where it was saved. */
    private val said get() = words.substringBefore('\n')

    /** A line of the report's table: what it says for each rate. */
    private fun figures(text: String, what: String): List<String> =
        text.lines().single { it.startsWith("$what  ") }.removePrefix(what).trim().split(Regex("\\s{2,}"))

    private fun rates() = fake.calls("streamTest").map { it.args[0] }
    private fun parts(text: String) = text.lines().count { it.startsWith("{\"rate_msps\":") }

    /** Begun, and the first rate [seconds] in with nothing lost. */
    private fun at40(seconds: Int) {
        openDevOptions()
        start()
        fake.streamTestRuns(40.0, 0.3)
        advance(300)
        advance(seconds * 1000L - 300)
        fake.streamTestRuns(40.0, seconds.toDouble())
        advance(300)
    }

    /** The radio goes ([fault]) and takes [ms] to be opened again. */
    private fun reopened(ms: Long, fault: () -> Unit) {
        fake.hold()
        fault()
        looper.idleFor(Duration.ofMillis(500))   // (not advance: the worker is held in the open)
        waitUntil("the worker inside the reopen") { fake.insideOpen == 1 }
        assertEquals(State.REOPENING, link.state)
        looper.idleFor(Duration.ofMillis(ms))
        assertTrue(words, words.endsWith(" MS/s: waiting for the adapter"))
        assertEquals(str(R.string.dev_capture_stop), button.text.toString())
        fake.release()
        waitUntil("running again") { link.state == State.RUNNING }
        settle()
    }

    // ------------------------------------------------------------------------------------------ the adapter stays
    @Test
    fun aLinkThatCarries40() {
        running()
        openDevOptions()
        assertEquals(str(R.string.usb_check_detail), words)
        val watches = fake.count("watch")
        start()
        assertEquals(listOf(call("streamTest", 1, 60.0)), fake.calls("streamTest"))
        assertEquals("40 MS/s: 0 of 60 s", words)
        assertEquals(str(R.string.dev_capture_stop), button.text.toString())
        assertEquals("USB check", headline)
        fake.streamTestRuns(40.0, 23.4)
        advance(300)
        assertEquals("40 MS/s: 23 of 60 s", words)
        fake.finishStreamTest(40.0)
        advance(300)
        assertEquals("20 MS/s: 0 of 60 s", words)
        assertEquals(listOf(call("streamTest", 1, 60.0), call("streamTest", 2, 60.0)), fake.calls("streamTest"))
        advance(2000)
        assertEquals("no channel meanwhile", watches, fake.count("watch"))
        fake.finishStreamTest(20.0)
        advance(300)
        // the channel is back at once, and the report is saved meanwhile
        assertEquals(watches + 1, fake.count("watch"))
        val text = report()
        assertEquals("40 MS/s: no drops in 60 s. 20 MS/s: no drops in 60 s. The USB link carries 40 MS/s.", said)
        assertEquals(listOf("40 MS/s", "20 MS/s"), text.lines().single { it.trim().startsWith("40 MS/s   ") }.trim().split(Regex("\\s{2,}")))
        assertEquals(listOf("60.0 s", "60.0 s"), figures(text, "Measured"))
        assertEquals(listOf("100%", "100%"), figures(text, "Data received"))
        assertEquals(listOf("0 of 292968", "0 of 146484"), figures(text, "Blocks lost"))
        assertEquals(listOf("0", "0"), figures(text, "Adapter opened again"))
        assertTrue(text, text.contains("\nPlugged in: 2357:0115") && text.contains("\n(Android does not list a hub.)\n"))
        assertTrue(text, text.contains("\nUSB interrupts: on core 1\n") && text.contains(", security patch "))
        assertEquals("the phone as each rate began, and at the end", 3, Regex("\n +\\d+\\.\\d s  phone: .*clocks").findAll(text).count())
        assertEquals("the radio's own words", 2, parts(text))
        // and again
        folder.files.clear()
        start()
        assertEquals(3, fake.count("streamTest"))
    }

    // A capture would load the phone that is being measured.
    @Test
    fun noCaptureBesideIt() {
        running()
        openDevOptions()
        val capture = control(R.string.dev_capture) as PillButton
        assertTrue(capture.isEnabled)
        start()
        assertFalse(capture.isEnabled)
        click(button)   // Stop
        advance(300)
        assertTrue(capture.isEnabled)
        click(capture)
        advance(300)
        assertFalse(button.isEnabled)
        assertEquals(str(R.string.usb_check_start), button.text.toString())
    }

    // ------------------------------------------------------------------------------------------ it goes, and comes back
    // The USB data path wedges 20 s in, and the app opens the adapter again: the check goes on for what is left of the
    // minute, the time without the adapter is lost, and that the stream froze is held against the rate.
    @Test
    fun theLinkFreezesInTheMiddle() {
        running()
        at40(20)
        reopened(3000) {
            fake.streamTestRuns(40.0, 20.2) { put("restarts", 2).put("longest_ms", 480) }
            fake.wedged = true
        }
        assertEquals(listOf(1, 1), rates())
        val left = fake.last("streamTest")!!.args[1] as Double
        assertTrue("$left s left of 60", left in 35.0..37.5)
        fake.streamTestRuns(40.0, 1.0)
        advance(300)
        assertTrue(words, words.startsWith("40 MS/s: 2"))
        advance(34_000)
        fake.streamTestRuns(40.0, 35.3)
        advance(2_500)
        // (the radio's clock began again with its first block: the minute is over before it says so)
        assertEquals(listOf(1, 1, 2), rates())
        fake.finishStreamTest(20.0)
        val text = report()
        assertTrue(said, said.matches(Regex("40 MS/s: drops in [4-7] of 60 s\\. 20 MS/s: no drops in 60 s\\. Set SDR sample rate to 20\\..*")))
        assertEquals(listOf("60.0 s", "60.0 s"), figures(text, "Measured"))
        assertEquals(listOf("1", "0"), figures(text, "USB froze or stream failed"))
        assertEquals(listOf("1", "0"), figures(text, "Adapter opened again"))
        assertEquals(listOf("0", "0"), figures(text, "Adapter gone"))
        // what the radio said last before it was closed: that is the fault itself
        assertEquals(listOf("2", "0"), figures(text, "Stream started again"))
        assertEquals(listOf("480 ms", "2 ms"), figures(text, "Longest wait for a block"))
        val away = figures(text, "Time without the adapter").map { it.removeSuffix(" s").toDouble() }
        assertTrue("$away", away[0] in 3.0..7.0 && away[1] == 0.0)
        assertTrue(text, Regex("\n +20\\.\\d s  the adapter: reopening; .*\n(.*phone: .*\n)* +2[34]\\.\\d s  the adapter is open again\n").containsMatchIn(text))
        assertEquals("a line of the radio's for each open", 3, parts(text))
    }

    // It no longer answers, or was pulled: that says nothing of the rate. And the first rate is 40 again.
    @Test
    fun theAdapterStopsAnswering() {
        running()
        at40(20)
        reopened(1000) { fake.rxState = "lost" }
        fake.rxState = null
        fake.streamTestRuns(40.0, 1.0)
        advance(37_000)
        assertEquals(listOf(1, 1), rates())
        fake.streamTestRuns(40.0, 37.0)
        advance(2_000)
        fake.finishStreamTest(20.0)
        val text = report()
        assertEquals(listOf("1", "0"), figures(text, "Adapter gone"))
        assertEquals(listOf("0", "0"), figures(text, "USB froze or stream failed"))
        assertTrue(said, said.endsWith("20 MS/s: no drops in 60 s. " + app.resources.getQuantityString(R.plurals.usb_check_breaks, 1, 1)))
    }

    // 20 MS/s streamed for a moment only, then the adapter was gone: that is no reason to go to 20.
    @Test
    fun theAdapterGoneAsTheSecondRateBegan() {
        val d = running()
        openDevOptions()
        start()
        fake.finishStreamTest(40.0, badSeconds = 9, lost = 100) { put("auto_leaves_s", 12.0) }
        advance(300)
        fake.streamTestRuns(20.0, 0.3)
        advance(300)
        advance(1700)
        fake.streamTestRuns(20.0, 2.0)
        advance(300)
        unplug(d)
        settle()
        advance(UsbCheck.GONE_MS + 500)
        report()
        assertTrue(said, said.matches(Regex("40 MS/s: drops in 9 of 60 s\\. 20 MS/s: .* " +
            Regex.escape(app.resources.getQuantityString(R.plurals.usb_check_breaks, 1, 1) + " " + str(R.string.usb_check_gone)))))
    }

    // The radio is up only as the time for a first block is over: it still gets a moment for one.
    @Test
    fun aRadioThatIsUpLate() {
        launch()
        plug(adapter(), permission = false)
        settle()
        assertEquals(State.PERMISSION, link.state)
        openDevOptions()
        start()
        advance(RateRun.NO_DATA_MS - 1000)
        answerPermission(true)
        settle()
        assertEquals(State.RUNNING, link.state)
        advance(2000)
        assertEquals("40 MS/s: 0 of 60 s", words)
        fake.finishStreamTest(40.0)
        advance(300)
        assertEquals(listOf(1, 2), rates())
    }

    @Test
    fun theAdapterPluggedInAgainInTime() {
        val d = running()
        at40(20)
        unplug(d)
        settle()
        advance(5000)
        plug(adapter())
        settle()
        assertEquals(State.RUNNING, link.state)
        assertEquals(listOf(1, 1), rates())
        assertTrue(folder.files.isEmpty())
    }

    // Lost in the last seconds of the last rate, and back in time: waited for, and no word of its not coming back.
    @Test
    fun theAdapterGoneForAMomentAtTheEnd() {
        val d = running()
        openDevOptions()
        start()
        fake.finishStreamTest(40.0)
        advance(300)
        fake.streamTestRuns(20.0, 0.3)
        advance(300)
        advance(57_000)
        fake.streamTestRuns(20.0, 57.3)
        advance(300)
        unplug(d)
        settle()
        advance(6000)
        assertEquals("20 MS/s: waiting for the adapter", words)
        plug(adapter())
        settle()
        report()
        assertTrue(said, said.matches(Regex("40 MS/s: no drops in 60 s\\. 20 MS/s: drops in [23] of 60 s\\. " +
            Regex.escape(app.resources.getQuantityString(R.plurals.usb_check_breaks, 1, 1)))))
        assertEquals(State.RUNNING, link.state)
    }

    // At 40 MS/s nothing ever comes (a Galaxy Z Fold8's): the adapter is opened again and again, and 20 has its turn.
    @Test
    fun aRateWithNoData() {
        running()
        openDevOptions()
        start()
        for (n in 1..3) {
            advance(9_000)
            fake.wedged = true
            advanceUntil("the reopen", 1000) { fake.count("streamTest") == n + 1 }
        }
        advanceUntil("the next rate", RateRun.NO_DATA_MS) { rates().last() == 2 }
        fake.finishStreamTest(20.0)
        val text = report()
        assertEquals("40 MS/s: no data. 20 MS/s: no drops in 60 s. " + str(R.string.usb_check_use_20), said)
        assertEquals(listOf("3", "0"), figures(text, "Adapter opened again"))
        assertEquals(listOf("none", "100%"), figures(text, "Data received"))
    }

    // ... or it dies before it gets to 20 at all: then nothing is known of that.
    @Test
    fun aRateNeverGotTo() {
        running()
        openDevOptions()
        start()
        advance(RateRun.NO_DATA_MS)
        assertEquals(listOf(1, 2), rates())
        fake.streamTestRuns(20.0, 0.0) { put("tuned", false) }
        advance(RateRun.NO_DATA_MS)
        report()
        assertEquals("40 MS/s: no data. 20 MS/s: not tried.", said)
    }

    @Test
    fun aStreamThatStopsForGoodEndsItsRateToo() {
        running()
        at40(40)
        advance(26_000)
        assertEquals(listOf(1, 2), rates())
        fake.finishStreamTest(20.0)
        report()
        assertTrue(said, said.startsWith("40 MS/s: drops in 20 of 60 s. 20 MS/s: no drops in 60 s."))
    }

    // ------------------------------------------------------------------------------------------ it does not come back
    // A phone that turns its USB port off (Samsung's Exynos ones have been seen to): the adapter is gone for good.
    @Test
    fun theAdapterGoneForGood() {
        val d = running()
        at40(12)
        unplug(d)
        settle()
        assertEquals(State.NO_ADAPTER, link.state)
        advance(300)
        assertEquals("40 MS/s: waiting for the adapter", words)
        advance(UsbCheck.GONE_MS)
        val text = report()
        assertEquals("one rate begun, one spoken of", listOf(1), rates())
        assertEquals("40 MS/s: drops in 1 of 13 s. " + app.resources.getQuantityString(R.plurals.usb_check_breaks, 1, 1) + " " +
            str(R.string.usb_check_gone), said)
        assertEquals(1, figures(text, "Data received").size)
        assertTrue(text, text.contains("\nPlugged in: nothing\n") && text.contains("  the adapter: no adapter\n"))
    }

    // It comes back, but on USB 2, or Android asks again and nobody answers: that is what the report says.
    @Test
    fun theAdapterBackButOfNoUse() {
        val d = running()
        at40(12)
        unplug(d)
        fake.superspeed = false
        plug(adapter())
        settle()
        assertTrue(link.usb2)
        advance(300)
        report()
        assertTrue(said, said.endsWith(" " + str(R.string.usb_check_usb2)))
    }

    @Test
    fun theAdapterBackAndNobodyAllowsIt() {
        val d = running()
        at40(12)
        unplug(d)
        plug(adapter(), permission = false)
        settle()
        assertEquals(State.PERMISSION, link.state)
        advance(48_000 + RateRun.NO_DATA_MS)
        report()
        assertTrue(said, said.endsWith(" 20 MS/s: not tried. " + app.resources.getQuantityString(R.plurals.usb_check_breaks, 1, 1) + " " +
            str(R.string.status_permission_detail)))
    }

    // ------------------------------------------------------------------------------------------ no radio to begin with
    @Test
    fun withUsbModeSetToUsb2ItSaysThatIsWhy() {
        Settings(app).usbMode = UsbMode.USB2
        fake.superspeed = false
        launch()
        plug(adapter())
        settle()
        openDevOptions()
        start()
        report()
        assertEquals(str(R.string.usb_check_usb2_set), said)
    }

    // On USB 2 there is no stream to measure: the report says so at once, for whoever is to find out why.
    @Test
    fun withoutARadioItSaysWhyAtOnce() {
        fake.superspeed = false
        val d = adapter()
        launch()
        plug(d)
        settle()
        assertTrue(link.usb2)
        openDevOptions()
        start()
        val text = report()
        assertEquals(0, fake.count("streamTest"))
        assertEquals(str(R.string.usb_check_usb2), said)
        assertTrue(text, text.contains("\nPlugged in: 2357:0115") && text.contains("  the adapter: on USB 2\n"))
        assertFalse(text, text.contains("Data received"))
        unplug(d)
        settle()
        folder.files.clear()
        start()
        report()
        assertEquals(str(R.string.status_no_adapter_detail), said)
    }

    @Test
    fun anAdapterTheAppDoesNotKnow() {
        launch()
        plug(adapter(0x2357, 0x9999))
        settle()
        assertEquals(State.NO_ADAPTER, link.state)
        openDevOptions()
        start()
        val text = report()
        assertTrue(said, said.startsWith("fpvDROID doesn't know the USB device that is plugged in (2357:9999"))
        assertTrue(text, text.contains(" (not an adapter fpvDROID knows)\n"))
    }

    // An adapter that never opens is tried for a while; the reason is said, even where the check ends within another try.
    @Test
    fun anAdapterThatDoesNotOpen() {
        fake.openResult = "no answer from the chip"
        launch()
        plug(adapter())
        settle()
        assertEquals(State.WAITING, link.state)
        openDevOptions()
        start()
        assertEquals("40 MS/s: waiting for the adapter", words)
        advance(RateRun.NO_DATA_MS - 6000)
        fake.hold()
        advanceHeld(12_000)
        assertEquals(State.OPENING, link.state)
        assertFalse("that try is waited for", words.contains("\nSaved "))
        advanceHeld(RateRun.OPEN_MS)
        waitUntil("the report saved") { looper.idleFor(Duration.ofMillis(50)); words.contains("\nSaved ") }
        assertTrue(said, said.startsWith(str(R.string.link_no_start)))
        fake.release()
        settle()
    }

    /** [advance] with the worker held in an open. */
    private fun advanceHeld(ms: Long) = repeat((ms / 250).toInt()) { looper.idleFor(Duration.ofMillis(250)) }

    // Begun while the adapter is still being opened: that it goes for a moment is waited out as later on.
    @Test
    fun theAdapterGoneForAMomentBeforeItEverOpened() {
        fake.openResults += "no answer from the chip"
        val d = adapter()
        launch()
        plug(d)
        settle()
        assertEquals(State.WAITING, link.state)
        openDevOptions()
        start()
        unplug(d)
        settle()
        advance(2000)
        assertEquals("40 MS/s: waiting for the adapter", words)
        plug(adapter())
        settle()
        assertEquals(listOf(1), rates())
        assertTrue(folder.files.isEmpty())
    }

    // ------------------------------------------------------------------------------------------ ended from outside
    @Test
    fun stoppedByHand() {
        running()
        openDevOptions()
        val watches = fake.count("watch")
        start()
        fake.streamTestRuns(40.0, 5.0)
        advance(300)
        click(button)
        advance(300)
        assertEquals(watches + 1, fake.count("watch"))
        assertEquals(str(R.string.usb_check_detail), words)
        assertEquals(str(R.string.usb_check_start), button.text.toString())
        advance(70_000)
        assertTrue(folder.files.isEmpty())
        assertEquals(1, fake.count("streamTest"))
    }

    // Android slows an app down that is not on the screen: no figures of that.
    @Test
    fun leavingTheAppEndsIt() {
        running()
        openDevOptions()
        start()
        controller.pause().stop()
        assertEquals("idle", fake.mode)
        controller.start().resume()
        advance(300)
        assertEquals(str(R.string.usb_check_left), words)
        assertEquals("watch", fake.mode)
        assertTrue(folder.files.isEmpty())
        assertTrue(button.isEnabled)
    }

    // The debug extra that begins one, while one waits for the adapter: that one goes on.
    @Test
    fun askedForAgainWhileItWaits() {
        running()
        at40(20)
        reopened(1000) {
            fake.wedged = true
            looper.idleFor(Duration.ofMillis(300))
            controller.newIntent(android.content.Intent(app, MainActivity::class.java).putExtra("mode", "usbtest"))
        }
        assertEquals(listOf(1, 1), rates())
        assertTrue((fake.last("streamTest")!!.args[1] as Double) < 40)
    }

    // The "soak" debug extra's test is none of the check's: it goes on with the app away, and then the radio is the app's.
    @Test
    fun aSoakGoesOnWithTheAppAway() {
        saveChannel(5760, 'F')
        val soak = android.content.Intent(app, MainActivity::class.java)
        launch(soak.putExtra("soak", true))
        try {
            plug(adapter())
            settle()
            assertEquals(listOf(1), rates())
            controller.pause().stop()
            assertEquals("test", fake.mode)
            controller.start().resume()
            openDevOptions()
            assertEquals(str(R.string.usb_check_detail), words)
            assertEquals(0, fake.count("watch"))
            fake.finishStreamTest(40.0, MainActivity.SOAK_S)
            advance(300)
            assertEquals(1, fake.count("watch"))
        } finally {
            controller.newIntent(soak.putExtra("soak", false))   // (the switch is the process's)
        }
    }

    @Test
    fun aReportThatCannotBeSavedSaysWhyWithTheResult() {
        running()
        openDevOptions()
        folder.failOn = "fpvdroid-usb-check-"
        start()
        fake.finishStreamTest(40.0)
        advance(300)
        fake.finishStreamTest(20.0)
        waitUntil("the failure said") { advance(50); words.contains("Not saved") }
        assertTrue(words, words.startsWith("40 MS/s: no drops in 60 s. 20 MS/s: no drops in 60 s. The USB link carries 40 MS/s. " +
            "Not saved: no room for fpvdroid-usb-check-"))
        assertTrue(button.isEnabled)
    }

    /** Its row is there with the other Developer options only. */
    @Test
    fun itsRowIsAmongTheDeveloperOptions() {
        running()
        showTab(R.string.tab_signal)
        assertEquals(View.GONE, row.visibility)
        openDevOptions()
        assertTrue(row.isShown)
    }
}
