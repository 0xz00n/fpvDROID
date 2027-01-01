package com.fpvdroid.app

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotSame
import org.junit.Assert.assertSame
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import java.time.Duration

@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35], shadows = [RecordingUsbManager::class])
class AutoDvrSignalTest : ReceiverSteps() {
    private fun recording(): (String) -> Unit {
        savedSettings().autoRecord = true
        running()
        fake.locked = true
        advance(1500)
        assertTrue(dvr.state is RecordState.Recording)
        return checkNotNull(fake.clipDone)
    }

    @Test
    fun silentUsbRestartSavesTheOldClipAndWaitsForNewVideoAndLock() {
        val first = recording()
        fake.freezeBanks = true
        fake.screenGeneration++ // Stale picture retired.
        advanceUntil("USB restart", 4800) { fake.count("open") == 2 }
        assertTrue(fake.clipStopped)
        first("Saved test clip")
        fake.freezeBanks = false
        advance(1500)
        assertEquals(RecordState.Off, dvr.state)
        fake.screenGeneration++
        fake.signalAbsent = true
        advance(1500)
        assertEquals(RecordState.Off, dvr.state)
        fake.signalAbsent = false
        fake.locked = true
        advance(750)
        assertFalse(dvr.state is RecordState.Recording)
        advance(750)
        assertTrue(dvr.state is RecordState.Recording)
        assertNotSame(first, fake.clipDone)
        assertEquals(2, fake.count("open"))
    }

    // With the periodic poll paused, sample the receiver and screen at irregular intervals.
    private fun pollAfter(ms: Long) {
        looper.idleFor(Duration.ofMillis(ms))
        val current = RadioStatus.parse(fake.status())
        dvr.update(current.video, current.mode == RadioStatus.Mode.WATCH)
    }

    @Test
    fun oneUnlockedLivePollAfterFiveSecondsOfSnowAndTheCardResetsTheOutage() {
        val first = recording()
        fake.locked = false
        fake.signalAbsent = true
        advance(5000)
        fake.screenGeneration++ // No Signal
        advance(3000)
        fake.screenGeneration++ // The first rows arrive before the next decoder report.
        advance(250)
        fake.signalAbsent = false
        advance(250) // One live poll without lock.
        fake.signalAbsent = true
        advance(2500) // A second dropout crosses the original deadline.
        assertFalse(fake.clipStopped)
        fake.signalAbsent = false
        fake.locked = true
        advance(1500)
        assertFalse(fake.clipStopped)
        assertSame(first, fake.clipDone)
    }

    @Test
    fun staleLockAndScreenJitterDoNotMoveTheOutageDeadline() {
        val first = recording()
        pausePolling()
        // Even a different standard with a stale lock bit and positive FPS is ineligible in snow.
        fake.videoStd = FakeEngine.Std("PAL", 50.0)
        fake.signalAbsent = true
        pollAfter(250) // First observed loss, t = 0.
        pollAfter(4930)
        assertFalse(fake.clipStopped)
        fake.screenGeneration++
        fake.signalAbsent = false // Decoder says locked, but the card is still up.
        pollAfter(280)
        fake.screenGeneration++
        fake.signalAbsent = true // Brief live snow again.
        pollAfter(310)
        fake.screenGeneration++
        pollAfter(4479) // t = 9999 ms
        assertFalse(fake.clipStopped)
        assertSame(first, fake.clipDone)
        pollAfter(1)
        assertEquals(RecordState.Saving(VideoStd.NTSC), dvr.state)
    }

    @Test
    fun reacquisitionNeedsOneSecondOfLockOnOneUnbrokenLiveFeed() {
        val first = recording()
        fake.signalAbsent = true
        advance(5000)
        fake.screenGeneration++
        advance(5500)
        assertTrue(fake.clipStopped)
        first("Saved test clip")
        fake.signalAbsent = false
        advance(1500) // Stale lock behind the card.
        assertEquals(RecordState.Off, dvr.state)
        fake.screenGeneration++
        fake.signalAbsent = true
        advance(1500) // Live snow with the previous lock, standard and FPS.
        assertEquals(RecordState.Off, dvr.state)
        pausePolling()
        fake.signalAbsent = false
        pollAfter(250)
        pollAfter(780)
        fake.screenGeneration += 2 // Card and picture both passed between polls.
        pollAfter(270)
        pollAfter(999)
        assertSame(first, fake.clipDone)
        assertEquals(RecordState.Ready(VideoStd.NTSC), dvr.state)
        pollAfter(1)
        assertNotSame(first, fake.clipDone)
        assertTrue(dvr.state is RecordState.Recording)
    }

    @Test
    fun stalledUsbEndsTheClipBeforeTheRfOutageDeadline() {
        val first = recording()
        fake.screenGeneration++ // No fresh pixels, even though the last status still says locked.
        fake.freezeBanks = true
        advance(3000)
        assertFalse(fake.clipStopped)
        advanceUntil("the stalled receiver to close", 2000) { fake.count("close") == 1 }
        assertTrue(fake.clipStopped)
        first("Saved test clip")
        fake.freezeBanks = false
        advanceUntil("the receiver to reopen", 3000) { fake.count("open") == 2 }
        advance(1500)
        assertSame(first, fake.clipDone)
        fake.screenGeneration++
        advance(1500)
        assertNotSame(first, fake.clipDone)
        assertTrue(dvr.state is RecordState.Recording)
    }
}
