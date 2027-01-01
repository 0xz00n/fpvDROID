package com.fpvdroid.app

import android.os.SystemClock
import com.fpvdroid.app.UsbLink.State
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import java.time.Duration

/**
 * Real UsbLink with a fake radio polled every 250 ms.
 * UsbLink acts on it. Time is the main looper's clock; the worker thread is waited for by [settle].
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35], qualifiers = AppHarness.PHONE, shadows = [RecordingUsbManager::class])
class UsbLinkScenariosTest : AppHarness() {
    private val f2 = 5760e6

    /** F2 saved, adapter plugged in with permission, radio up and watching. */
    private fun running(): android.hardware.usb.UsbDevice {
        saveChannel(5760, 'F')
        val d = adapter()
        plug(d, broadcast = false)
        launch()
        assertEquals(State.RUNNING, link.state)
        assertEquals(FakeEngine.Call("watch", listOf(f2, true)), fake.last("watch"))
        return d
    }

    /** Let two polls pass before injecting the receiver failure. */
    private fun flying(): android.hardware.usb.UsbDevice {
        val d = running()
        advance(500)
        return d
    }

    // ------------------------------------------------------------------------------------------ 4. open fails
    @Test
    fun openFailureWaitsRetriesAfter2_5Then5SecondsAndTunesOnceItWorks() {
        saveChannel(5760, 'F')
        fake.openResults += listOf("boom", "boom")
        plug(adapter(), broadcast = false)
        launch()
        val failedAt = SystemClock.elapsedRealtime()

        assertEquals(State.WAITING, link.state)
        assertEquals("The radio didn't start.", link.message)
        assertEquals("boom", link.cause)
        assertEquals("Trying again", StatusWords(app).link(link).headline)
        advance(300)
        assertEquals(1, fake.count("open"))
        assertEquals(1, fake.count("close"))
        assertEquals(listOf("open", "close"), fake.radioCalls().map { it.name }.filter { it == "open" || it == "close" })
        assertEquals(0, fake.count("watch"))

        advanceUntil("the first retry", 6000) { fake.count("open") == 2 }
        val first = SystemClock.elapsedRealtime() - failedAt
        val secondFailedAt = SystemClock.elapsedRealtime()
        assertTrue("first retry after $first ms, expected about 2500", first in 2450..2600)
        assertEquals(State.WAITING, link.state)
        assertEquals(2, fake.count("close"))

        advanceUntil("the second retry", 10000) { fake.count("open") == 3 }
        val second = SystemClock.elapsedRealtime() - secondFailedAt
        assertTrue("second retry after $second ms, expected about 5000", second in 4950..5100)
        assertEquals(State.RUNNING, link.state)
        assertEquals(listOf(FakeEngine.Call("watch", listOf(f2, true))), fake.calls("watch"))
    }

    @Test
    fun delayedAttachAfterOpenFailureLeavesTheRetryTimerAlone() {
        launch()
        fake.openResults += "busy"
        plug(adapter(), broadcast = false)
        link.reconcileDevices()
        settle()
        assertEquals(State.WAITING, link.state)

        link.onAttachedIntent()
        advance(UsbLink.FIRST_RETRY_MS - 250)
        assertEquals(State.WAITING, link.state)
        assertEquals(1, fake.count("open"))
        advance(500)
        assertEquals(State.RUNNING, link.state)
        assertEquals(2, fake.count("open"))
    }

    @Test
    fun unplugWhileWaitingCancelsTheRetry() {
        val d = adapter()
        fake.openResults += "boom"
        plug(d, broadcast = false)
        launch()
        assertEquals(State.WAITING, link.state)
        unplug(d)
        settle()
        assertEquals(State.NO_ADAPTER, link.state)
        advance(10000)
        assertEquals(1, fake.count("open"))
        assertEquals(State.NO_ADAPTER, link.state)
        assertTrue("a failed first open had no running receiver", interruptions().isEmpty())
    }

    // ------------------------------------------------------------------------------------------ 5. the radio dies
    /** Check the plain-language message [says] and, when given, the separate diagnostic [cause]. */
    private fun assertReopensAndTunesAgain(maxDetectMs: Long, says: String = "The radio stopped.", cause: String? = null) {
        val detect = advanceUntil("the app to close the dead radio", maxDetectMs) { fake.count("close") == 1 }
        assertEquals(State.WAITING, link.state)
        assertEquals(says, link.message)
        if (cause != null) assertEquals(cause, link.cause)
        assertTerminalClose()
        fake.freezeBanks = false
        advanceUntil("the reopen", 3000) { fake.count("open") == 2 }
        assertEquals(State.RUNNING, link.state)
        assertEquals("", link.cause)
        assertEquals(List(2) { FakeEngine.Call("watch", listOf(f2, true)) }, fake.calls("watch"))
        lastDetect = detect
    }
    private var lastDetect = 0L

    @Test
    fun deadRadioIsClosedReopenedAndTunedAgain() {
        running()
        fake.dead = true
        assertReopensAndTunesAgain(maxDetectMs = 500)
    }

    private fun interruptions() = fake.calls("receiverInterrupted").map { it.args.single() }

    private fun receiverCalls() = fake.radioCalls().map { it.name }
        .filter { it == "open" || it == "close" || it == "receiverInterrupted" }

    private fun assertTerminalClose() {
        assertEquals(listOf("open", "receiverInterrupted", "close", "receiverInterrupted"), receiverCalls())
        assertEquals(listOf(true, false), interruptions())
    }

    private fun assertInterruptedBeforeClose() {
        assertEquals(listOf("open", "receiverInterrupted", "close", "open"), receiverCalls())
        // Opening USB again must leave the interruption for the first new video post to clear.
        assertEquals(listOf(true), interruptions())
    }

    @Test
    fun wedgedRadioIsReopenedAtOnceQuietlyAndTunedAgain() {
        running()
        advance(500)
        fake.wedged = true
        val at = SystemClock.elapsedRealtime()
        // no wait as after a failure: closed and opened again within a status poll or two
        advanceUntil("the reopen", 1000) { fake.count("open") == 2 }
        assertTrue("reopened after ${SystemClock.elapsedRealtime() - at} ms", SystemClock.elapsedRealtime() - at <= 600)
        assertInterruptedBeforeClose()
        assertEquals(State.RUNNING, link.state)
        assertEquals(List(2) { FakeEngine.Call("watch", listOf(f2, true)) }, fake.calls("watch"))
    }

    /** The radio wedges with the next open held: one status poll later the worker sits inside that open. */
    private fun wedgeIntoHeldOpen() = faultIntoHeldOpen { fake.wedged = true }

    /** The same for any [fault] that is cured by opening the adapter again at once. */
    private fun faultIntoHeldOpen(fault: () -> Unit) {
        fake.hold()
        fault()
        looper.idleFor(Duration.ofMillis(300))   // a status poll (no settle: the worker is about to be held)
        waitUntil("the worker inside the reopen") { fake.insideOpen == 1 }
    }

    private fun releaseUntilRunning() {
        fake.release()
        waitUntil("running again") { link.state == State.RUNNING }
        settle()
    }

    @Test
    fun wedgeDiscardsTheHdzeroAspectUntilTheReopenedRadioReportsIt() {
        savedSettings().hdzero = true
        saveChannel(5760, 'F')
        plug(adapter(), broadcast = false)
        launch()
        assertTrue(fake.watchHdz)
        fake.locked = true
        fake.hdzAspect = "16:9"
        wedgeIntoHeldOpen()
        assertEquals(State.REOPENING, link.state)
        assertFalse(savedSettings().hdzWide)

        releaseUntilRunning()
        advance(300)
        assertTrue(savedSettings().hdzWide)
    }

    @Test
    fun wedgeWhileOpeningSaysSoAndKeepsHappeningSaysWhatToTry() {
        running()
        wedgeIntoHeldOpen()
        assertEquals(State.REOPENING, link.state)
        assertEquals("The adapter's USB link froze.", link.message)
        releaseUntilRunning()
        assertEquals("", link.message)
        // once more a few seconds later (not held), and then a third time within two minutes: the note says what to try
        advance(5000)
        fake.wedged = true
        advanceUntil("the second reopen", 1000) { fake.count("open") == 3 }
        assertEquals(State.RUNNING, link.state)
        advance(5000)
        wedgeIntoHeldOpen()
        assertEquals(4, fake.count("open"))
        assertEquals(State.REOPENING, link.state)
        assertTrue(link.message, link.message.startsWith("The USB link froze 3 times in 2 minutes"))
        releaseUntilRunning()
        assertEquals("", link.message)
        advance(UsbLink.SLOW_RETRY_MS)
        assertEquals("no delayed retry after a successful reopen", 4, fake.count("open"))
    }

    @Test
    fun lostAdapterStillPluggedInIsReopenedAtOnceQuietlyAndTunedAgain() {
        flying()
        fake.rxState = "lost"
        fake.rxError = "adapter lost: framing: bank 5834 part 4"
        val at = SystemClock.elapsedRealtime()
        // As after a wedge, signal loss before closing and reopen without waiting.
        advanceUntil("the reopen", 1000) { fake.count("open") == 2 }
        assertTrue("reopened after ${SystemClock.elapsedRealtime() - at} ms", SystemClock.elapsedRealtime() - at <= 600)
        assertInterruptedBeforeClose()
        assertEquals(State.RUNNING, link.state)
        assertEquals(List(2) { FakeEngine.Call("watch", listOf(f2, true)) }, fake.calls("watch"))
        assertEquals("", link.cause)

        // The link reports why it is reopening.
        advance(5000)
        faultIntoHeldOpen { fake.rxState = "lost" }
        assertEquals(State.REOPENING, link.state)
        assertEquals("The adapter stopped answering.", link.message)
        releaseUntilRunning()
        assertEquals("", link.message)
    }

    @Test
    fun lostAdapterNoLongerListedIsAFailureAndTheRetryOpensItOnceItIsBack() {
        val d = flying()
        unplug(d, broadcast = false)   // off the bus as Android lists it; its detach broadcast has not come yet
        fake.rxState = "lost"
        fake.rxError = "bulk transfer: no device"
        advanceUntil("the app to close the lost radio", 500) { fake.count("close") == 1 }
        val closedAt = SystemClock.elapsedRealtime()
        assertEquals(State.WAITING, link.state)
        assertEquals("The adapter stopped answering.", link.message)
        assertEquals("bulk transfer: no device", link.cause)
        assertTerminalClose()
        // a plug that lost contact for a moment: back on the bus by the retry, which opens it and tunes again
        plug(adapter(), broadcast = false)
        advanceUntil("the retry", 3000) { fake.count("open") == 2 }
        val waited = SystemClock.elapsedRealtime() - closedAt
        assertTrue("retried after $waited ms, expected about 2500", waited in 2400..2600)
        assertEquals(State.RUNNING, link.state)
        assertEquals("", link.cause)
        assertEquals(List(2) { FakeEngine.Call("watch", listOf(f2, true)) }, fake.calls("watch"))
    }

    @Test
    fun lostAdapterThatStaysGoneEndsAsNoAdapter() {
        val d = flying()
        unplug(d, broadcast = false)
        fake.rxState = "lost"
        advanceUntil("the app to close the lost radio", 500) { fake.count("close") == 1 }
        assertEquals(State.WAITING, link.state)
        advance(3000)   // the retry finds nothing to open
        assertEquals(State.NO_ADAPTER, link.state)
        assertEquals(1, fake.count("open"))
    }

    /** A failed immediate reopen clears the interruption and schedules a retry. */
    private fun assertFailedReopenClearsInterruption(fault: () -> Unit) {
        flying()
        fake.openResults += "rtw_read: adapter not responding"
        fault()
        advanceUntil("the failed reopen", 1000) { link.state == State.WAITING }
        assertEquals("The radio didn't start.", link.message)
        assertEquals("rtw_read: adapter not responding", link.cause)
        assertEquals(listOf(true, false), interruptions())
        advanceUntil("the retry", 3000) { link.state == State.RUNNING }
        assertEquals(listOf(true, false), interruptions())
        assertEquals(3, fake.count("open"))
        advance(500)
        assertEquals(List(2) { FakeEngine.Call("watch", listOf(f2, true)) }, fake.calls("watch"))
    }

    @Test
    fun wedgeReopenThatFailsClearsInterruption() = assertFailedReopenClearsInterruption { fake.wedged = true }

    @Test
    fun lossReopenThatFailsClearsInterruption() = assertFailedReopenClearsInterruption { fake.rxState = "lost" }

    @Test
    fun wedgeWithAdapterAlreadyGoneClearsInterruptionBeforeAnyOpen() {
        val d = flying()
        unplug(d, broadcast = false)
        fake.wedged = true
        advanceUntil("the wedge to close the radio", 500) { fake.count("close") == 1 }
        assertEquals(State.NO_ADAPTER, link.state)
        assertEquals(1, fake.count("open"))
        assertEquals(listOf(true, false), interruptions())
    }

    @Test
    fun unplugWhileReopeningClearsInterruption() {
        val d = flying()
        wedgeIntoHeldOpen()
        assertEquals(State.REOPENING, link.state)
        unplug(d)
        assertEquals(State.NO_ADAPTER, link.state)
        assertEquals(listOf(true, false), interruptions())
        fake.release()   // the open in flight lands, and stands down
        waitUntil("the close queued behind it") { fake.count("close") == 2 }
        settle()
        advance(4000)
        assertEquals(State.NO_ADAPTER, link.state)
        assertEquals(listOf(true, false), interruptions())
        assertEquals(1, fake.count("watch"))
    }

    @Test
    fun stopWhileReopeningClearsInterruptionOnce() {
        flying()
        wedgeIntoHeldOpen()
        assertEquals(State.REOPENING, link.state)
        assertEquals(listOf(true), interruptions())
        link.stop()
        assertEquals(listOf(true, false), interruptions())
        fake.release()
        waitUntil("the close queued behind the reopen") { fake.count("close") == 2 }
        settle()
        assertEquals(State.NO_ADAPTER, link.state)
        assertEquals(listOf(true, false), interruptions())
        assertEquals(1, fake.count("watch"))
    }

    @Test
    fun adapterThatKeepsDroppingOutIsNotReopenedAtOnceForEver() {
        flying()
        // within two minutes it is opened again at once a few times, quietly, each after a healthy spell
        repeat(UsbLink.LOSS_REOPENS) { i ->
            fake.rxState = "lost"
            advanceUntil("reopen ${i + 1}", 1000) { fake.count("open") == i + 2 && link.state == State.RUNNING }
            advance(UsbLink.HEALTHY_MS + 1000)
        }
        assertEquals(UsbLink.LOSS_REOPENS + 1, fake.count("open"))
        // the next time it is a failure: the advice for a bad plug, and the slow retry
        fake.rxState = "lost"
        advanceUntil("the app to close the radio", 500) { link.state == State.WAITING }
        val failedAt = SystemClock.elapsedRealtime()
        assertEquals("The adapter stopped answering. ${str(R.string.link_replug)}", link.message)
        val throughFailure = List(UsbLink.LOSS_REOPENS) { true } + listOf(true, false)
        assertEquals("the final close ends the interruption", throughFailure, interruptions())
        assertEquals("the next loss waits for the slow retry", UsbLink.LOSS_REOPENS + 1, fake.count("open"))
        advanceUntil("the retry", UsbLink.SLOW_RETRY_MS + 1000) { link.state == State.RUNNING }
        val waited = SystemClock.elapsedRealtime() - failedAt
        assertTrue("retried after $waited ms, expected about ${UsbLink.SLOW_RETRY_MS}", waited >= UsbLink.SLOW_RETRY_MS - 100)
        advance(500)
        // two minutes on, a drop-out is once more a gap that fixes itself
        advance(UsbLink.WEDGE_WINDOW_MS, step = 250)
        val opens = fake.count("open")
        fake.rxState = "lost"
        advanceUntil("the reopen at once", 1000) { fake.count("open") == opens + 1 && link.state == State.RUNNING }
        assertEquals(throughFailure + true, interruptions())
    }

    @Test
    fun receiverInErrorForAMomentIsLeftAlone() {
        // the receiver reads "error" for a fifth of a second before it tries a failed retune again by itself
        running()
        fake.rxState = "error"
        advance(600)
        fake.rxState = null
        advance(8000)
        assertEquals(State.RUNNING, link.state)
        assertEquals(0, fake.count("close"))
        assertEquals(1, fake.count("open"))
    }

    @Test
    fun receiverStuckInErrorWithNoSamplesIsEndedByTheStallRule() {
        running()
        advance(1000)
        fake.rxState = "error"
        fake.freezeBanks = true
        val detect = advanceUntil("the app to close the radio", 6000) { fake.count("close") == 1 }
        assertTrue("ended after $detect ms, expected just over 4000", detect in 4000..4600)
        fake.rxState = null
        fake.freezeBanks = false
        advanceUntil("the reopen", 3000) { fake.count("open") == 2 }
        assertEquals(State.RUNNING, link.state)
    }

    @Test
    fun receiverStillClosedAtTheFirstPollAfterOpenIsNotTornDown() {
        // between open() returning and the receiver's own thread first running, its state still reads "closed"
        saveChannel(5760, 'F')
        plug(adapter(), broadcast = false)
        fake.rxState = "closed"
        launch()
        assertEquals(State.RUNNING, link.state)
        advance(500)
        fake.rxState = null
        advance(8000)
        assertEquals(State.RUNNING, link.state)
        assertEquals(0, fake.count("close"))
        assertEquals(1, fake.count("open"))
    }

    @Test
    fun radioClosedUnderTheAppIsReopenedAtOnceNotAfterAStall() {
        running()
        fake.isOpen = false   // closed by someone else: the status says "open": false, and nothing more will come
        assertReopensAndTunesAgain(maxDetectMs = 500)
    }

    @Test
    fun radioThatOpensButNeverStreamsIsRetriedLessOftenAndSaysWhatToDo() {
        running()
        fake.freezeBanks = true
        // open -> no samples for 4 s -> close -> wait -> open ..., with no healthy spell in between
        advanceUntil("the fourth failure in a row", 60000) { fake.count("close") >= UsbLink.PERSISTENT_FAILURES }
        assertEquals(State.WAITING, link.state)
        assertEquals("The adapter stopped sending data. ${str(R.string.link_replug)}", link.message)
        val closes = fake.count("close")
        // and it still recovers by itself once the stream comes back
        fake.freezeBanks = false
        advanceUntil("the reopen", UsbLink.SLOW_RETRY_MS + 1000) { link.state == State.RUNNING }
        advance(UsbLink.HEALTHY_MS + 2000)
        assertEquals(State.RUNNING, link.state)
        assertEquals("no more closes once it streams", closes, fake.count("close"))
    }

    @Test
    fun establishedStreamReopensAtTheStallDeadlineAndRetunesOnce() {
        running()
        advance(1000)
        fake.freezeBanks = true
        val detect = advanceUntil("first stall", 6000) { fake.count("close") == 1 }
        assertTrue("stall declared after $detect ms", detect in 4000..4600)
        assertInterruptedBeforeClose()
        assertEquals(State.RUNNING, link.state)
        assertEquals(List(2) { FakeEngine.Call("watch", listOf(f2, true)) }, fake.calls("watch"))
        fake.freezeBanks = false
        advance(8000)
        assertEquals(2, fake.count("open"))
        assertEquals(1, fake.count("close"))
    }

    @Test
    fun anotherSilentStallBeforeAHealthyRunKeepsTheNormalBackoff() {
        running()
        advance(1000)
        fake.freezeBanks = true
        advanceUntil("first restart", 4800) { fake.count("open") == 2 }
        fake.freezeBanks = false
        // The following silence crosses HEALTHY_MS with no further progress.
        advance(7000)
        fake.freezeBanks = true
        advanceUntil("second stall", 4800) { fake.count("close") == 2 }
        assertEquals(State.WAITING, link.state)
        advance(UsbLink.RETRY_MS - 250)
        assertEquals(2, fake.count("open"))
        fake.freezeBanks = false
        advanceUntil("delayed recovery", 750) { fake.count("open") == 3 }
        assertEquals(State.RUNNING, link.state)
        assertEquals(3, fake.count("watch"))
    }

    @Test
    fun failedImmediateRestartStopsTheReconnectingNoticeAndBacksOff() {
        flying()
        fake.openResults += "receiver busy"
        fake.freezeBanks = true
        advanceUntil("failed immediate restart", 4800) { link.state == State.WAITING }
        assertEquals("receiver busy", link.cause)
        assertEquals(listOf(true, false), interruptions())
        advance(UsbLink.RETRY_MS - 250)
        assertEquals(2, fake.count("open"))
        fake.freezeBanks = false
        advanceUntil("next retry", 750) { link.state == State.RUNNING }
        assertEquals(3, fake.count("open"))
        assertEquals(2, fake.count("watch"))
    }

    @Test
    fun replacementAtTheSameAddressDoesNotQualifyForSilentRestart() {
        val old = flying()
        fake.freezeBanks = true
        plug(AppHarness.newUsbDevice(old.deviceName, old.vendorId, 0x0116), broadcast = false)
        advanceUntil("original radio closed", 4800) { fake.count("close") == 1 }
        assertTerminalClose()
        assertEquals(State.WAITING, link.state)
        assertEquals(1, fake.count("open"))
        link.reconcileDevices()
        settle()
        assertEquals(2, fake.count("open"))
        assertEquals(State.RUNNING, link.state)
    }

    @Test
    fun silentStallDoesNotBypassLostPermission() {
        val old = flying()
        plug(old, permission = false, broadcast = false)
        fake.freezeBanks = true
        advanceUntil("permission lost", 4800) { fake.count("close") == 1 }
        assertTerminalClose()
        assertEquals(State.WAITING, link.state)
        assertEquals(1, fake.count("open"))
        advance(UsbLink.FIRST_RETRY_MS + 250)
        assertEquals(State.PERMISSION, link.state)
        assertEquals(1, permissionRequests.size)
    }

    @Test
    fun noReceiverAtTheStallDeadlineKeepsTheRetryDelay() {
        val d = flying()
        unplug(d, broadcast = false)
        fake.freezeBanks = true
        advanceUntil("close", 4800) { fake.count("close") == 1 }
        assertTerminalClose()
        assertEquals(State.WAITING, link.state)
        advance(1000)
        assertEquals(1, fake.count("open"))
    }

    @Test
    fun stalledBankCounterInErrorIsClosedReopenedAndTunedAgainAfterFourSeconds() {
        running()
        advance(1000)
        fake.rxState = "error"
        fake.freezeBanks = true
        assertReopensAndTunesAgain(maxDetectMs = 6000, says = "The adapter stopped sending data.")
        assertTrue("stall declared after $lastDetect ms, expected just over 4000", lastDetect in 4000..4600)
    }

    @Test
    fun banksFrozenForThreeSecondsThenMovingAgainIsNotAStall() {
        running()
        fake.freezeBanks = true
        advance(3000)
        fake.freezeBanks = false
        advance(10000)
        assertEquals(State.RUNNING, link.state)
        assertEquals(0, fake.count("close"))
        assertEquals(1, fake.count("open"))
    }

    @Test
    fun pauseInPollingIsNotMistakenForAStall() {
        running()
        advance(1000)
        pausePolling()
        settle()
        advance(10000)
        // the first second back the counter has not moved yet (as when nothing was polled meanwhile)
        fake.freezeBanks = true
        resumePolling()
        settle()
        advance(1000)
        fake.freezeBanks = false
        advance(6000)
        assertEquals(State.RUNNING, link.state)
        assertEquals(0, fake.count("close"))
        assertEquals(1, fake.count("open"))
    }

    // ------------------------------------------------------------------------------------------ 6. USB 3 switch
    private fun detachBeforeSwitchResult(result: String, afterDetach: () -> Unit = {}) {
        saveChannel(5760, 'F')
        fake.switchResults += result
        val d = adapter()
        plug(d, broadcast = false)
        // FakeEngine.usb3Switch needs this monitor. Deliver DETACHED on the
        // main looper before the worker can return its answer.
        synchronized(fake) {
            launch(holdOpen = true)
            assertEquals(State.OPENING, link.state)
            unplug(d)
            afterDetach()
            fake.release()
        }
        settle()
        assertEquals(1, fake.count("usb3Switch"))
    }

    @Test
    fun detachBeforeSuccessfulSwitchResultStillWaitsForTheNewAddress() {
        detachBeforeSwitchResult("requested")
        assertEquals(State.SWITCHING, link.state)
        link.reconcileDevices()
        advance(1100)
        assertEquals(State.SWITCHING, link.state)
        assertEquals(0, fake.count("open"))

        plug(adapter(), broadcast = false)
        advance(1100)   // the switch watch alone sees the new address
        assertEquals(State.RUNNING, link.state)
        assertEquals(1, fake.count("open"))
        assertEquals(listOf(FakeEngine.Call("watch", listOf(f2, true))), fake.calls("watch"))
    }

    @Test
    fun detachBeforeFailedSwitchResultStaysUnplugged() {
        fake.openResults += "no device"
        detachBeforeSwitchResult("failed: LIBUSB_ERROR_NO_DEVICE")
        assertEquals(State.NO_ADAPTER, link.state)
        advance(15000)
        assertEquals(State.NO_ADAPTER, link.state)
        assertFalse(fake.isOpen)
        assertEquals(0, fake.count("watch"))
        assertEquals(1, fake.count("usb3Switch"))
    }

    @Test
    fun lateSwitchResultCannotWakeAStoppedLink() {
        detachBeforeSwitchResult("requested") { link.stop() }
        assertFalse(link.started)
        assertEquals(State.NO_ADAPTER, link.state)
        plug(adapter(), broadcast = false)
        advance(15000)
        assertEquals(State.NO_ADAPTER, link.state)
        assertEquals(1, fake.count("usb3Switch"))
        assertEquals(0, fake.count("open"))
    }

    @Test
    fun lateSwitchResultCannotStartAWaitInANewLifecycle() {
        detachBeforeSwitchResult("requested") {
            link.stop()
            link.start()   // started again, still no adapter, but the answer belongs to the old start
        }
        assertEquals(State.NO_ADAPTER, link.state)
        advance(15000)
        assertEquals(State.NO_ADAPTER, link.state)
        assertEquals(0, fake.count("open"))
        plug(adapter())
        assertEquals(State.RUNNING, link.state)
        assertEquals(1, fake.count("open"))
    }

    @Test
    fun duplicateAttachesAndSwitchPollsDoNotSwitchTheSameListedAddressAgain() {
        val d = adapter()
        plug(d, broadcast = false)
        fake.switchResult = "requested"
        launch()
        assertEquals(State.SWITCHING, link.state)
        link.onAttachedIntent()
        plug(d)   // Android still lists the address that was asked to switch
        link.reconcileDevices()
        assertEquals(State.SWITCHING, link.state)
        assertEquals(0, fake.count("open"))
        advance(2200)
        assertEquals(1, fake.count("usb3Switch"))
        assertTrue(fake.count("open") <= 1)
    }

    @Test
    fun switchWatchAcceptsAReusedAddressAfterSeeingItDisappear() {
        val d = adapter()
        plug(d, broadcast = false)
        fake.switchResults += "requested"
        launch()
        unplug(d, broadcast = false)
        advance(1100)
        assertEquals(State.SWITCHING, link.state)
        plug(d, broadcast = false)
        advance(1100)
        assertEquals(State.RUNNING, link.state)
        assertEquals(1, fake.count("open"))
    }

    @Test
    fun switchTimeoutSurvivesInventoryPollsUntilTheAdapterReturns() {
        saveChannel(5760, 'F')
        fake.switchResults += "requested"
        val d = adapter()
        plug(d, broadcast = false)
        launch()
        unplug(d)
        advance(14500)
        assertEquals(State.FAILED, link.state)
        val failure = link.message
        repeat(2) {
            link.reconcileDevices()
            settle()
            assertEquals(State.FAILED, link.state)
            assertEquals(failure, link.message)
        }
        assertEquals(0, fake.count("open"))

        plug(adapter(), broadcast = false)
        link.reconcileDevices()
        settle()
        assertEquals(State.RUNNING, link.state)
        assertEquals(1, fake.count("open"))
        assertEquals(1, fake.count("watch"))
    }

    @Test
    fun usb3SwitchWaitsForTheAdapterToComeBackAndOpensIt() {
        saveChannel(5760, 'F')
        fake.switchResults += "requested"
        val d = adapter()
        plug(d, broadcast = false)
        launch()
        assertEquals(State.SWITCHING, link.state)
        advance(300)
        assertEquals(0, fake.count("open"))

        unplug(d)   // re-enumeration: off the bus ...
        settle()
        assertEquals(State.SWITCHING, link.state)
        advance(1500)
        assertEquals(State.SWITCHING, link.state)

        val back = adapter()   // ... and back as a new (SuperSpeed) device, which needs permission again
        plug(back, permission = false)
        assertEquals(State.PERMISSION, link.state)
        answerPermission(true)
        assertEquals(State.RUNNING, link.state)
        assertEquals(1, fake.count("open"))
        assertEquals(2, fake.count("usb3Switch"))
        assertEquals(FakeEngine.Call("watch", listOf(f2, true)), fake.last("watch"))
    }

    @Test
    fun usb3SwitchWhoseAdapterNeverComesBackFailsAfter14SecondsAndCanBeRetried() {
        saveChannel(5760, 'F')
        fake.switchResults += "requested"
        val d = adapter()
        plug(d, broadcast = false)
        launch()
        unplug(d)
        settle()
        advance(13500)
        assertEquals(State.SWITCHING, link.state)
        advance(1000)
        assertEquals(State.FAILED, link.state)
        assertEquals("Adapter problem", StatusWords(app).link(link).headline)
        assertTrue(link.message, link.message.startsWith("No adapter after the switch to USB 3"))

        // The receiver returned without a broadcast. Selecting Retry finds it.
        plug(adapter(), broadcast = false)
        link.retryNow()
        settle()
        assertEquals(State.RUNNING, link.state)
        assertEquals(1, fake.count("open"))
        assertEquals(FakeEngine.Call("watch", listOf(f2, true)), fake.last("watch"))
    }

    @Test
    fun adapterBackAfterSwitchIsAskedForPermissionOnlyOnce() {
        fake.switchResults += "requested"
        val d = adapter()
        plug(d, broadcast = false)
        launch()
        unplug(d)
        settle()
        // the new device is on the bus a moment before Android's ATTACHED broadcast reaches the app, and the
        // switch watch (once a second) sees it first
        val back = adapter()
        plug(back, permission = false, broadcast = false)
        advance(1000)
        assertEquals(State.PERMISSION, link.state)
        assertEquals(1, permissionRequests.size)
        app.sendBroadcast(android.content.Intent(android.hardware.usb.UsbManager.ACTION_USB_DEVICE_ATTACHED)
            .putExtra(android.hardware.usb.UsbManager.EXTRA_DEVICE, back))
        settle()
        assertEquals("permission requests (one dialog per request)", 1, permissionRequests.size)
    }

    @Test
    fun usb3SwitchAdapterBackWithoutPermissionThenGoneAgainEndsAndIsNotSwitchingForEver() {
        saveChannel(5760, 'F')
        fake.switchResults += "requested"
        val d = adapter()
        plug(d, broadcast = false)
        launch()
        assertEquals(State.SWITCHING, link.state)
        unplug(d)   // re-enumeration
        settle()
        assertEquals(State.SWITCHING, link.state)
        val back = adapter()
        plug(back, permission = false)
        assertEquals(State.PERMISSION, link.state)
        advance(2000)
        unplug(back)   // gone again, well within the 14 s
        settle()
        advance(20_000)
        assertTrue("ended, not still switching: ${link.state}", link.state == State.NO_ADAPTER || link.state == State.FAILED)
        assertNotEquals(State.SWITCHING, link.state)
    }

    /**
     * Asked for USB 3, and the adapter is back as a USB 3 device (with or without [permission]) while Android has
     * yet to report the old USB 2 device's departure. Return that device so [unplug] can deliver
     * the late detach.
     */
    private fun backAtUsb3BeforeTheOldDetachIsTold(permission: Boolean = true): android.hardware.usb.UsbDevice {
        saveChannel(5760, 'F')
        fake.switchResults += "requested"
        val old = adapter()
        plug(old, broadcast = false)
        launch()
        assertEquals(State.SWITCHING, link.state)
        unplug(old, broadcast = false)
        plug(adapter(), permission)
        return old
    }

    @Test
    fun usb3SwitchOldDetachToldOnceTheNewDeviceIsWatchingChangesNothing() {
        val old = backAtUsb3BeforeTheOldDetachIsTold()
        assertEquals(State.RUNNING, link.state)
        advance(500)
        unplug(old)
        advance(500)
        assertEquals(State.RUNNING, link.state)
        assertEquals(0, fake.count("close"))
        assertTrue(interruptions().isEmpty())
    }

    @Test
    fun usb3SwitchOldDetachToldWhileTheNewDeviceAwaitsPermissionChangesNothing() {
        val old = backAtUsb3BeforeTheOldDetachIsTold(permission = false)
        assertEquals(State.PERMISSION, link.state)
        unplug(old)
        settle()
        assertEquals(State.PERMISSION, link.state)
        answerPermission(true)
        assertEquals(State.RUNNING, link.state)
        assertEquals(FakeEngine.Call("watch", listOf(f2, true)), fake.last("watch"))
    }

    @Test
    fun usb3SwitchOldDetachToldWhileTheNewDeviceWaitsToBeTriedAgainLeavesTheRetry() {
        fake.openResults += "boom"
        val old = backAtUsb3BeforeTheOldDetachIsTold()
        assertEquals(State.WAITING, link.state)
        unplug(old)
        settle()
        assertEquals(State.WAITING, link.state)
        advanceUntil("the retry", 3000) { link.state == State.RUNNING }
        assertEquals(FakeEngine.Call("watch", listOf(f2, true)), fake.last("watch"))
    }

    /** In flight: the detach of an address the adapter has left changes nothing, and its own still takes it away. */
    @Test
    fun detachOfAnAddressTheAdapterHasLeftChangesNothingAndItsOwnStillTakesItAway() {
        val old = adapter()
        val active = flying()
        val closes = fake.count("close")
        plug(old, broadcast = false)
        unplug(old)
        advance(500)
        assertEquals(State.RUNNING, link.state)
        assertEquals(closes, fake.count("close"))
        unplug(active)
        advance(500)
        assertEquals(State.NO_ADAPTER, link.state)
    }

    @Test
    fun adapterPluggedInAgainWhileTheAppWasAwayIsStillAskedForUsb3TheThirdTime() {
        saveChannel(5760, 'F')
        var d = adapter()
        plug(d, broadcast = false)
        fake.switchResults += "requested"
        launch()
        // each round: asked for USB 3, back as a USB 3 device and watching; then 30 s in the background, where the
        // adapter is let go and no broadcast is heard, and there it is unplugged and plugged in again (at USB 2)
        for (round in 1..3) {
            assertEquals("plug-in $round", State.SWITCHING, link.state)
            unplug(d)
            settle()
            d = adapter()
            plug(d)
            assertEquals("plug-in $round", State.RUNNING, link.state)
            link.stop()
            advance(30_000)
            assertFalse(link.started)
            unplug(d, broadcast = false)
            d = adapter()
            plug(d, broadcast = false)
            fake.switchResults += "requested"
            link.start()
            settle()
        }
        assertEquals("the fourth plug-in is asked like the first", State.SWITCHING, link.state)
    }

    // ------------------------------------------------------------------------------------------ 7. USB 2
    /** A switch request can still leave the adapter on USB 2 if the host, cable or hub lacks USB 3 lanes. */
    private fun backAtUsb2AfterTheSwitch(channel: Int = 5760, hdzero: Boolean = false): android.hardware.usb.UsbDevice {
        if (channel > 0) saveChannel(channel, 'F')
        Settings(app).hdzero = hdzero
        fake.superspeed = false
        fake.switchResults += "requested"
        fake.switchResult = "already_tried"
        val d = adapter()
        plug(d, broadcast = false)
        launch()
        assertEquals("USB 3 first", State.SWITCHING, link.state)
        unplug(d)   // re-enumeration
        settle()
        val back = adapter()
        plug(back)
        assertEquals(State.RUNNING, link.state)
        assertTrue(link.usb2)
        advance(300)
        return back
    }

    @Test
    fun backAtUsb2TheRadioWatchesThere() {
        backAtUsb2AfterTheSwitch()
        assertEquals(FakeEngine.Call("watch", listOf(f2, true)), fake.last("watch"))
        advance(10000)   // and it stays up, on what the chip will not try again
        assertEquals(State.RUNNING, link.state)
        assertEquals(1, fake.count("open"))
        assertEquals(2, fake.count("usb3Switch"))
    }

    @Test
    fun backAtUsb2OnTheFirstRunItScansAsOnUsb3() {
        backAtUsb2AfterTheSwitch(channel = 0)
        assertEquals(1, fake.count("scan"))
    }

    /** A late attachment notification cannot restart a link already found too slow. Retry and replug still can. */
    @Test
    fun aUsb2LinkTooSlowForVideoSaysSoAndIsLeftUntilAskedOrPluggedInAgain() {
        val d = backAtUsb2AfterTheSwitch()
        val says = str(R.string.link_usb2_too_slow, 6)
        fun fails(opens: Int) {
            fake.usb2TooSlowMBs = 6.2
            fake.rxError = "stream keeps failing: framing: bank 185: 31 banks lost in a row"
            advance(1000)
            assertEquals(State.FAILED, link.state)
            assertEquals(says, link.message)
            assertEquals(fake.rxError, link.cause)
            assertEquals(List(opens) { listOf(true, false) }.flatten(), interruptions())
            link.onAttachedIntent()
            advance(60000)
            assertEquals("left alone", listOf(opens, opens), listOf(fake.count("open"), fake.count("close")))
            assertEquals(State.FAILED, link.state)
        }
        fails(opens = 1)
        link.retryNow()
        settle()
        assertEquals(State.RUNNING, link.state)
        fails(opens = 2)
        unplug(d)
        settle()
        assertEquals(State.NO_ADAPTER, link.state)
        plug(adapter())
        settle()
        assertEquals("plugged in again, it is tried again", State.RUNNING, link.state)
        assertEquals(3, fake.count("open"))
    }

    /** USB 2 cannot carry HDZero, even on a channel with analog video. */
    @Test
    fun anHdzeroChannelOnUsb2ShowsNoAnalogPicture() {
        fake.locked = true   // an analog VTX on that very channel
        backAtUsb2AfterTheSwitch(hdzero = true)
        assertEquals(FakeEngine.Call("watch", listOf(f2, true, "hdzero")), fake.last("watch"))
        assertEquals("nothing is watched", "idle", fake.mode)
        advance(3000)
        assertEquals("idle", fake.mode)
    }

    @Test
    fun backAtUsb2ItsOwnAttachBroadcastComingLateChangesNothing() {
        // the switch watch can find the adapter back on the bus before Android's broadcast says so
        val back = backAtUsb2AfterTheSwitch()
        app.sendBroadcast(android.content.Intent(android.hardware.usb.UsbManager.ACTION_USB_DEVICE_ATTACHED)
            .putExtra(android.hardware.usb.UsbManager.EXTRA_DEVICE, back))
        settle()
        assertEquals(State.RUNNING, link.state)
        assertEquals("not asked again", 2, fake.count("usb3Switch"))
        assertEquals(1, fake.count("open"))
    }

    /** A new plug-in on lines that carry USB 3 is asked for it again, and comes back fast. */
    private fun plugIntoAGoodCable() {
        fake.superspeed = true
        fake.switchResults += "requested"
        fake.switchResult = "not_needed"
        val e = adapter()
        plug(e)
        advance(300)   // (where the unplugging was not seen, the radio's end is what tells)
        assertEquals(State.SWITCHING, link.state)
        unplug(e)
        settle()
        plug(adapter())
        advance(300)
        assertEquals(State.RUNNING, link.state)
        assertFalse(link.usb2)
        assertEquals(FakeEngine.Call("watch", listOf(f2, true)), fake.last("watch"))
    }

    @Test
    fun usb2ThenPluggedIntoAGoodCableSwitchesAndWatches() {
        val d = backAtUsb2AfterTheSwitch()
        unplug(d)
        settle()
        assertEquals(State.NO_ADAPTER, link.state)
        plugIntoAGoodCable()
    }

    @Test
    fun usb2ThenPluggedIntoAGoodCableSwitchesEvenIfTheUnpluggingWasNeverSeen() {
        val d = backAtUsb2AfterTheSwitch()
        unplug(d, broadcast = false)   // no detach broadcast comes: the radio dies
        fake.rxState = "lost"
        plugIntoAGoodCable()
    }

    @Test
    fun usb2IsFoundAgainAfterTheBackgroundWithoutAnotherSwitch() {
        backAtUsb2AfterTheSwitch()
        link.stop()
        advance(30_000)
        assertFalse(link.started)
        link.start()
        settle()
        assertEquals(State.RUNNING, link.state)
        assertTrue(link.usb2)
        assertEquals("opened, closed in the background, opened again", listOf(2, 1), listOf(fake.count("open"), fake.count("close")))
    }

    // ------------------------------------------------------------------------------------------ 8. unplug
    @Test
    fun unplugWhileRunningClosesAndPlugInReopensAndTunes() {
        val d = running()
        // FakeEngine.close() needs this monitor. Loss must already be visible on the UI thread
        // and a duplicate notification must neither repeat it nor clear it before close returns.
        synchronized(fake) {
            unplug(d)
            unplug(d)
            assertEquals(listOf(true), interruptions())
            assertEquals(0, fake.count("close"))
        }
        settle()
        assertEquals(State.NO_ADAPTER, link.state)
        assertEquals(1, fake.count("close"))
        assertTerminalClose()
        advance(300)

        advance(10000)   // nothing retries on its own with nothing plugged in
        assertEquals(1, fake.count("open"))

        plug(adapter())
        assertEquals(State.RUNNING, link.state)
        assertEquals(2, fake.count("open"))
        assertEquals(listOf(true, false), interruptions())
        assertEquals(List(2) { FakeEngine.Call("watch", listOf(f2, true)) }, fake.calls("watch"))
    }

    @Test
    fun replacementBetweenPollsEndsInterruptionBeforeOpeningTheNewReceiver() {
        unplug(running(), broadcast = false)
        plug(adapter(), broadcast = false)
        link.reconcileDevices()
        settle()
        assertEquals(State.RUNNING, link.state)
        assertEquals(listOf("open", "receiverInterrupted", "close", "receiverInterrupted", "open"), receiverCalls())
        assertEquals(listOf(true, false), interruptions())
        assertEquals(2, fake.count("watch"))
    }

    @Test
    fun oldLinkCannotInterruptAnotherLinksOpen() {
        running()
        val newer = UsbLink(app, fake, object : UsbLink.Events {
            override fun onLinkChanged() {}
            override fun onRadioUp() {}
        })
        fake.hold()
        try {
            newer.start()
            waitUntil("the newer link inside open") { fake.insideOpen == 1 }
            link.reconcileDevices { emptyMap() }
            assertEquals(State.NO_ADAPTER, link.state)
            assertTrue(interruptions().isEmpty())
            fake.release()
            settle()
            assertEquals(State.RUNNING, newer.state)
            assertEquals(listOf("open", "open"), receiverCalls())
        } finally {
            fake.release()
            newer.stop()
            settle()
        }
    }

    /** Each adapter res/xml/device_filter.xml lists is opened and watched; another chip is left alone. */
    @Test
    fun everyAdapterAndroidStartsTheAppForIsOpenedAndNoOther() {
        val ids = usbFilterIds(app.resources)
        assertTrue("the harness's adapter() is one of them: $ids", 0x2357 to 0x0115 in ids)
        saveChannel(5760, 'F')
        launch()
        assertEquals(State.NO_ADAPTER, link.state)
        ids.forEachIndexed { n, (vid, pid) ->
            val id = "%04x:%04x".format(vid, pid)
            val d = adapter(vid, pid)
            plug(d)
            assertEquals("$id plugged in", State.RUNNING, link.state)
            assertEquals("$id watches", List(n + 1) { FakeEngine.Call("watch", listOf(f2, true)) }, fake.calls("watch"))
            unplug(d)
            settle()
            assertEquals("$id unplugged", State.NO_ADAPTER, link.state)
        }
        assertEquals(ids.size, fake.count("open"))
        // an 8812AU (Realtek's own id): another chip, which the radio cannot stream from, is left alone
        plug(adapter(0x0bda, 0x8812))
        advance(1000)
        assertEquals(State.NO_ADAPTER, link.state)
        assertEquals(ids.size, fake.count("open"))
    }

    @Test
    fun unplugDuringOpeningStandsDownWhenTheOpenReturns() {
        saveChannel(5760, 'F')
        val d = adapter()
        plug(d, broadcast = false)
        launch(holdOpen = true)
        waitUntil("the worker inside open") { fake.insideOpen == 1 }
        assertEquals(State.OPENING, link.state)

        unplug(d)
        assertEquals(State.NO_ADAPTER, link.state)
        fake.release()   // the open in flight now succeeds ...
        waitUntil("the close queued behind it") { fake.count("close") == 1 }
        settle()
        advance(1000)
        assertEquals(State.NO_ADAPTER, link.state)   // ... and must not bring the link up
        assertEquals(0, fake.count("watch"))
        assertEquals(0, fake.count("scan"))
        assertTrue("opening never reached RUNNING", interruptions().isEmpty())
        assertEquals(listOf("open", "close"), fake.radioCalls().map { it.name }.filter { it == "open" || it == "close" })
    }

    @Test
    fun openThatDragsOnSaysSoAfter25Seconds() {
        plug(adapter(), broadcast = false)
        launch(holdOpen = true)
        waitUntil("the worker inside open") { fake.insideOpen == 1 }
        looper.idleFor(Duration.ofMillis(24000))
        assertEquals(State.OPENING, link.state)
        assertEquals("A few seconds.", StatusWords(app).link(link).detail)
        looper.idleFor(Duration.ofMillis(1500))
        assertEquals(State.OPENING, link.state)
        assertTrue(link.message, link.message.contains("Unplug the adapter"))
        fake.release()
        waitUntil("the open to land") { link.state == State.RUNNING }
    }

    // ------------------------------------------------------------------------------------------ 9. permission
    @Test
    fun lateAttachAfterDenialDoesNotAskAgainUntilReplugged() {
        launch()
        val d = adapter()
        plug(d, permission = false, broadcast = false)
        link.reconcileDevices()   // the foreground poll sees the adapter before ATTACHED
        assertEquals(1, permissionRequests.size)
        answerPermission(false)
        assertEquals(State.DENIED, link.state)

        app.sendBroadcast(android.content.Intent(android.hardware.usb.UsbManager.ACTION_USB_DEVICE_ATTACHED)
            .putExtra(android.hardware.usb.UsbManager.EXTRA_DEVICE, d))
        settle()
        assertEquals("a late attach is not a retry", 1, permissionRequests.size)
        assertEquals(State.DENIED, link.state)

        unplug(d)
        assertEquals(State.NO_ADAPTER, link.state)
        plug(d, permission = false)   // even if Android reuses the address
        assertEquals(State.PERMISSION, link.state)
        assertEquals(2, permissionRequests.size)
    }

    @Test
    fun permissionDeniedThenAskedAgainThenGranted() {
        val d = adapter()
        plug(d, permission = false, broadcast = false)
        launch()
        assertEquals(State.PERMISSION, link.state)
        assertEquals(1, permissionRequests.size)
        assertEquals(d, permissionRequests[0].first)
        advance(300)

        answerPermission(false)
        assertEquals(State.DENIED, link.state)
        advance(300)
        advance(10000)
        assertEquals("a denial is not asked again by itself", 1, permissionRequests.size)

        link.retryNow()
        settle()
        assertEquals(State.PERMISSION, link.state)
        assertEquals(2, permissionRequests.size)

        answerPermission(true)
        assertEquals(State.RUNNING, link.state)
        assertEquals(1, fake.count("open"))
        assertEquals(FakeEngine.Call("scan", listOf(0.0)), fake.last("scan"))
    }
}
