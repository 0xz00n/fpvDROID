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

/** Auto-record: one clip of a reception, through each loss of the picture shorter than 10 s. Against the fake native side. */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35], qualifiers = AppHarness.PHONE, shadows = [RecordingUsbManager::class])
class AutoRecordScenariosTest : ReceiverSteps() {
    private fun pictureGoes() {
        check(fake.screenGeneration % 2 == 1L) { "there is no picture" }
        fake.locked = false
        fake.screenGeneration++
    }

    /** The picture is back on the screen; [locked]: and the decoder says what it is. */
    private fun pictureComes(locked: Boolean = true) {
        check(fake.screenGeneration % 2 == 0L) { "there is a picture" }
        fake.locked = locked
        fake.screenGeneration++
    }

    /** Auto-record's clip of the channel's picture under way: what says that it has been saved. */
    private fun recording(): (String) -> Unit {
        savedSettings().autoRecord = true
        running()
        fake.locked = true
        advance(1500)
        assertFalse(fake.clipStopped)
        return checkNotNull(fake.clipDone) { "no clip was started" }
    }

    /** The Record button's, with Auto-record off. */
    private fun recordingByHand(): (String) -> Unit {
        running()
        fake.locked = true
        advance(300)
        toggleRecording()
        return checkNotNull(fake.clipDone)
    }

    private fun turnAutoRecordOn() {
        settings.autoRecord = true
        assertTrue(savedSettings().autoRecord)
    }

    /** The clip has ended and is saved. */
    private fun saved(clip: (String) -> Unit) {
        assertTrue("the clip should have ended", fake.clipStopped)
        assertSame(clip, fake.clipDone)
        clip("Saved test clip")
        settle()
    }

    private fun assertGoesOn(clip: (String) -> Unit) {
        assertFalse("the clip should go on", fake.clipStopped)
        assertSame("no other clip", clip, fake.clipDone)
    }

    @Test
    fun signalLossAndTheNoSignalCardShareOneTenSecondOutage() {
        val clip = recording()
        // Receiver still reports the previous format during coast.
        fake.signalAbsent = true
        advance(5000)
        assertGoesOn(clip)
        pictureGoes()
        advance(4500)
        assertGoesOn(clip)
        advance(1000)
        saved(clip)
        advance(1500)
        assertSame(clip, fake.clipDone)
        fake.signalAbsent = false
        pictureComes()
        advance(700)
        assertSame(clip, fake.clipDone)
        advance(800)
        assertNotSame(clip, fake.clipDone)
        assertFalse(fake.clipStopped)
    }

    @Test
    fun unlockedVideoEndsTheSnowWaitButBarsAndSnowShareOneOutage() {
        val clip = recording()
        fake.locked = false
        fake.signalAbsent = true
        advance(9000)
        fake.signalAbsent = false
        advance(3000)
        assertGoesOn(clip)
        pictureGoes()
        advance(6000)
        pictureComes(locked = false)
        fake.signalAbsent = true
        advance(4500)
        saved(clip)
    }

    @Test
    fun aManualStopSuppressesAutoRecordThroughShortSnowUntilOneLongOutage() {
        val clip = recording()
        fake.locked = false
        fake.signalAbsent = true
        advance(1000)
        toggleRecording()
        saved(clip)
        fake.signalAbsent = false
        fake.locked = true
        advance(1500)
        assertSame(clip, fake.clipDone)
        fake.locked = false
        fake.signalAbsent = true
        advance(10500)
        fake.signalAbsent = false
        fake.locked = true
        advance(1500)
        assertNotSame(clip, fake.clipDone)
        assertFalse(fake.clipStopped)
    }

    @Test
    fun snowKeepsAManualClipRunningButCannotStartOne() {
        val clip = recordingByHand()
        fake.locked = false
        fake.signalAbsent = true
        advance(11000)
        assertGoesOn(clip)
        toggleRecording()
        saved(clip)
        toggleRecording()
        assertSame(clip, fake.clipDone)
    }

    @Test
    fun aPictureBackWithinTheWaitGoesOnInTheSameClip() {
        val clip = recording()
        // each loss has the whole wait to itself
        repeat(3) {
            pictureGoes()
            advance(9000)
            assertGoesOn(clip)
            pictureComes()
            advance(1500)
            assertGoesOn(clip)
        }
    }

    /** The wait is for a picture: one that takes its time to lock again is back all the same. */
    @Test
    fun aPictureBackButNotYetLockedEndsTheWait() {
        val clip = recording()
        pictureGoes()
        advance(9000)
        pictureComes(locked = false)
        advance(5000)
        assertGoesOn(clip)
        fake.locked = true
        advance(1500)
        assertGoesOn(clip)
    }

    @Test
    fun aPictureNotBackWithinTheWaitSavesTheClipAndAutoRecordIsArmedAgain() {
        val clip = recording()
        pictureGoes()
        advance(9500)
        assertGoesOn(clip)
        advance(1000)
        saved(clip)
        advance(3000)
        assertSame("nothing to record", clip, fake.clipDone)
        pictureComes()
        advance(700)
        assertSame("a second of lock comes first", clip, fake.clipDone)
        advance(800)
        assertNotSame(clip, fake.clipDone)
        assertFalse(fake.clipStopped)
    }

    @Test
    fun anotherChannelDuringTheWaitEndsTheClipAtOnce() {
        val clip = recording()
        pictureGoes()
        advance(3000)
        assertGoesOn(clip)
        settings.channelMhz = 5800
        tune()
        saved(clip)
        pictureComes()
        advance(1500)
        assertNotSame(clip, fake.clipDone)
    }

    /** The same channel tuned again, for a setting, is no other channel. */
    @Test
    fun aRetuneOfTheSameChannelDuringTheWaitKeepsTheClip() {
        val clip = recording()
        pictureGoes()
        advance(3000)
        val watches = fake.calls("watch").size
        pickRate(SampleRate.R20)
        assertEquals(watches + 1, fake.calls("watch").size)
        advance(3000)
        pictureComes()
        advance(1500)
        assertGoesOn(clip)
    }

    /** The native DVR checks dimensions. Only the status poll distinguishes 540p90 from 540p60 at the same size. */
    @Test
    fun anotherHdzeroModeDuringTheWaitEndsTheClipAtOnce() {
        savedSettings().hdzero = true
        fake.hdzStd = FakeEngine.Std("HDZero 540p90", 90.0)
        val clip = recording()
        assertEquals(VideoStd.HDZERO_540P90, fake.clipStd)
        pictureGoes()
        advance(3000)
        assertGoesOn(clip)
        fake.hdzStd = FakeEngine.Std("HDZero 540p60", 60.0)
        pictureComes()
        advance(300)
        saved(clip)
        advance(1500)
        assertNotSame(clip, fake.clipDone)
        assertEquals(VideoStd.HDZERO_540P60, fake.clipStd)
    }

    @Test
    fun anotherStandardDuringTheWaitEndsTheClipAtOnce() {
        val clip = recording()
        assertEquals(VideoStd.NTSC, fake.clipStd)
        pictureGoes()
        advance(3000)
        fake.videoStd = FakeEngine.Std("PAL", 50.0)
        pictureComes()
        advance(300)
        saved(clip)
        advance(1500)
        assertNotSame(clip, fake.clipDone)
        assertEquals(VideoStd.PAL, fake.clipStd)
    }

    /** Stopped while it waited, the clip ends at once and none follows it when the picture is back in time. */
    @Test
    fun aClipStoppedByHandDuringTheWaitIsNotStartedAgain() {
        val clip = recording()
        pictureGoes()
        advance(3000)
        assertGoesOn(clip)
        toggleRecording()
        saved(clip)
        pictureComes()
        advance(3000)
        assertSame("stopped by hand", clip, fake.clipDone)
        // a loss that would have ended the clip arms it again
        pictureGoes()
        advance(10_500)
        pictureComes()
        advance(1500)
        assertNotSame(clip, fake.clipDone)
    }

    @Test
    fun aClipStoppedByHandIsFollowedByOneOnAnotherChannel() {
        val clip = recording()
        toggleRecording()
        saved(clip)
        advance(3000)
        assertSame("stopped by hand", clip, fake.clipDone)
        settings.channelMhz = 5800
        tune()
        advance(1500)
        assertNotSame(clip, fake.clipDone)
    }

    /** One found for a moment in the noise, say: the clip ends, and the picture's next one is not held back. */
    @Test
    fun aMomentOfAnotherStandardIsFollowedByAClipOfTheFirst() {
        val clip = recording()
        pictureGoes()
        advance(3000)
        fake.videoStd = FakeEngine.Std("PAL", 50.0)
        pictureComes()
        advance(500)
        saved(clip)
        fake.videoStd = FakeEngine.Std("NTSC", 59.94)
        advance(1500)
        assertNotSame(clip, fake.clipDone)
        assertEquals(VideoStd.NTSC, fake.clipStd)
    }

    // Native input saw a PAL-sized field between two NTSC polls. No status poll sees PAL.
    private fun missedFormatChange(saveMs: Long) {
        val clip = recording()
        fake.clipFormatChanged = true
        fake.clipStopped = true
        if (saveMs > 0) advance(saveMs)
        assertSame(clip, fake.clipDone)
        saved(clip)
        advance(750)
        assertSame("require fresh lock before restarting", clip, fake.clipDone)
        advance(750)
        assertNotSame(clip, fake.clipDone)
        assertEquals(VideoStd.NTSC, fake.clipStd)
        assertFalse(fake.clipStopped)
    }

    @Test
    fun aSizeChangeBetweenPollsRearmsAutoRecord() = missedFormatChange(0)

    @Test
    fun aSizeChangeBetweenPollsRearmsAfterSlowSaving() = missedFormatChange(2500)

    @Test
    fun stoppingByHandAsTheFormatChangesStillSuppressesAutoRecord() {
        val clip = recording()
        toggleRecording()
        fake.clipFormatChanged = true
        saved(clip)
        advance(2500)
        assertSame(clip, fake.clipDone)
    }

    @Test
    fun aFormatChangeCannotTurnOnAutoRecordForAManualClip() {
        val clip = recordingByHand()
        fake.clipFormatChanged = true
        fake.clipStopped = true
        saved(clip)
        advance(2500)
        assertSame(clip, fake.clipDone)
    }

    /** The encoder, say, or the storage: no other is tried at once, nor after a loss a clip goes on through. */
    @Test
    fun aClipThatFailsIsNotStartedAgainUntilThePictureHasBeenLostForLong() {
        val clip = recording()
        pictureGoes()
        advance(2000)
        pictureComes()
        advance(1500)
        assertGoesOn(clip)
        clip("Recording failed")
        settle()
        advance(3000)
        assertSame("failed", clip, fake.clipDone)
        pictureGoes()
        advance(2000)
        pictureComes()
        advance(1500)
        assertSame("failed", clip, fake.clipDone)
        pictureGoes()
        advance(10_500)
        pictureComes()
        advance(1500)
        assertNotSame(clip, fake.clipDone)
    }

    @Test
    fun reconnectBeforeTheNextPollWaitsForTheOldClipToSave() {
        savedSettings().autoRecord = true
        val receiver = running()
        fake.locked = true
        advance(1500)
        val first = checkNotNull(fake.clipDone)

        // No intervening poll to tell the recorder that the old watch ended.
        // close() needs the fake's monitor. The interruption itself must
        // end input even if the USB worker cannot run yet.
        synchronized(fake) {
            unplug(receiver)
            assertEquals(0, fake.count("close"))
            assertTrue(fake.clipStopped)
            assertTrue(dvr.state is RecordState.Saving)
        }
        settle()
        assertTrue(fake.clipStopped)
        plug(adapter())
        assertEquals(UsbLink.State.RUNNING, link.state)
        assertEquals("watch", fake.mode)
        fake.locked = true
        advance(1500)
        assertSame("still saving the first clip", first, fake.clipDone)
        saved(first)
        advance(250)
        val next = checkNotNull(fake.clipDone)
        assertNotSame(first, next)
        advance(1500)
        assertGoesOn(next)
    }

    /** Nothing polls once the app has left the screen: the wait does not run on there. */
    @Test
    fun leavingTheAppDuringTheWaitEndsTheClip() {
        val clip = recording()
        pictureGoes()
        advance(3000)
        assertGoesOn(clip)
        link.stop()
        settle()
        saved(clip)
    }

    /** With Auto-record off a clip waits for as long as it takes. */
    @Test
    fun aClipFromTheRecordButtonHasNoWait() {
        val clip = recordingByHand()
        pictureGoes()
        advance(30_000, step = 250)
        assertGoesOn(clip)
        pictureComes()
        advance(1500)
        assertGoesOn(clip)
    }

    @Test
    fun turnedOnAfterAClipByHandItStartsOne() {
        val clip = recordingByHand()
        toggleRecording()
        saved(clip)
        // The switch can change before a status poll observes the completed manual clip.
        turnAutoRecordOn()
        advance(1500)
        assertNotSame(clip, fake.clipDone)
    }

    @Test
    fun autoRecordStartsOnTheNewChannelAfterTheOldManualClipSaves() {
        val clip = recordingByHand()
        assertEquals(VideoStd.NTSC, fake.clipStd)
        settings.channelMhz = 5800
        tune()
        advance(300)   // poll the new NTSC feed with Auto-record still off
        turnAutoRecordOn()
        advance(1500)
        saved(clip)
        advance(250)
        assertNotSame(clip, fake.clipDone)
        assertEquals(VideoStd.NTSC, fake.clipStd)
        assertFalse(fake.clipStopped)
    }

    @Test
    fun enablingAutoRecordDuringSavingHonoursAManualStopOnTheSameChannel() {
        val clip = recordingByHand()
        toggleRecording()
        advance(300)
        turnAutoRecordOn()
        saved(clip)
        advance(1500)
        assertSame(clip, fake.clipDone)
    }

    @Test
    fun turnedOnDuringAClipByHandItTakesThatOneOver() {
        val clip = recordingByHand()
        turnAutoRecordOn()
        advance(1500)
        assertGoesOn(clip)
        toggleRecording()
        saved(clip)
        advance(3000)
        assertSame("stopped by hand", clip, fake.clipDone)
    }
}
