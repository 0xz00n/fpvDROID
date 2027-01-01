package com.fpvdroid.app

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotSame
import org.junit.Assert.assertSame
import org.junit.Test

/** Check the XR thread's hint and the activity's panel and recovery decisions. */
class QuestActivityWorkTest {
    @Test
    fun palmReadingsBelongToTheHandSampledBeforeTheFrameCallback() {
        val hand = HandActivation(null)
        for (left in listOf(false, true)) {
            val reading = palmReading(5000, left, -120)
            hand.readPalm(5010, !left, reading)
            assertEquals("Palm not tracked", hand.status(5010))
            hand.readPalm(5010, left, reading)
            assertEquals("Palm 12.0 cm up, above threshold", hand.status(5010))
            hand.readPalm(5300, left, reading)
            assertEquals("Palm not tracked", hand.status(5300))
        }
    }

    @Test
    fun unavailablePlaneDoesNotBlockCalibrationOrRetryOnReset() {
        val activation = HandActivation(null)
        activation.planeAvailable = false
        activation.reset()
        activation.start(0)
        assertEquals(0, activation.flags(menu = true, setup = true) and (1 shl 21))
        for (now in 5000L..6000L step 100L) activation.sample(now, 500)
        activation.applySuggestion()
        assertEquals(40, activation.thresholdCm)
    }

    @Test
    fun handGateUsesThePublishedPanelAndPreviewNeverLeaksIntoFlight() {
        val activation = HandActivation(null)
        val gate = 1 shl 20
        val plane = 1 shl 21
        val setup = 1 shl 22
        val defaults = 35 or (150 shl 7) or (5 shl 16)
        activation.plane = true
        assertEquals(defaults, activation.flags(menu = true, setup = false))
        assertEquals(defaults or setup or plane, activation.flags(menu = true, setup = true))
        assertEquals(defaults or gate, activation.flags(menu = false, setup = true))
        val picture = PanelState(handFlags = activation.flags(menu = false, setup = false))
        assertEquals(-1, picture.pointerX(300, unfilteredRay = true))
        assertEquals(false, picture.controlsHintAt(picture.pointerX(300, unfilteredRay = true), 720))
        assertEquals(300, picture.pointerX(300, unfilteredRay = false))
        assertEquals(300, PanelState().pointerX(300, unfilteredRay = true))
        activation.stepMode(1)
        assertEquals(defaults or gate, activation.flags(menu = true, setup = false))
        assertEquals(defaults or gate, activation.flags(menu = false, setup = false))
        activation.stepMode(1)
        assertEquals(defaults, activation.flags(menu = false, setup = false))
        assertEquals(defaults, activation.flags(menu = true, setup = false))
        activation.stepHeight(20)
        activation.stepDelay(20)
        activation.stepMargin(20)
        assertEquals(80 or (500 shl 7) or (15 shl 16), activation.flags(menu = false, setup = false))
    }

    @Test
    fun reconnectExposesControlsOnlyForAnIncompatibleWatch() {
        fun canResume(hdzero: Boolean, usb2: Boolean, channelMhz: Int = 5760): Boolean {
            val recovery = FlightRecovery()
            assertEquals(true, recovery.keepFullscreen(UsbLink.State.NO_ADAPTER, true, 100))
            assertEquals(true, recovery.keepFullscreen(UsbLink.State.OPENING, false, 1000))
            val resume = recovery.finishReconnect(hdzero, channelMhz, usb2)
            assertEquals(false, recovery.expired(20000))
            return resume
        }
        assertEquals(false, canResume(hdzero = true, usb2 = true))
        assertEquals(true, canResume(hdzero = true, usb2 = false))
        assertEquals(true, canResume(hdzero = false, usb2 = true))
        assertEquals(true, canResume(hdzero = false, usb2 = false))
        assertEquals(true, canResume(hdzero = true, usb2 = true, channelMhz = 0))
    }

    @Test
    fun aimOverWatchShowsTheHintImmediatelyOnEnteringFullscreen() {
        val menu = PanelState(menu = true)
        val picture = menu.copy(menu = false)
        val x = 300
        val y = 720
        assertEquals(7, pinchTarget(true, x, y))
        assertEquals(7, pinchTarget(true, 100, y))
        assertEquals(false, picture.controlsHintAt(100, y))
        assertEquals(true, picture.copy(wide = true).controlsHintAt(100, y))
        assertEquals(false, menu.controlsHintAt(x, y))
        assertEquals(true, picture.controlsHintAt(x, y))
        assertEquals(true, picture.hintOnHandle(picture.controlsHintAt(x, y), false))
        assertEquals(false, picture.controlsHintAt(-1, y))
        assertEquals(true, picture.controlsHintAt(x, y))
        assertEquals(false, menu.controlsHintAt(x, y))
    }

    @Test
    fun channelLabelTracksBandSystemAndFrequencyIncludingUnmappedChannels() {
        var calls = 0
        var found: Channel? = Channel('F', 8, 5880)
        val labels = QuestActivityLabels { calls++; found }
        assertEquals("Auto", labels.channel(0, 'F', false))
        repeat(4) { assertEquals("F8   5880", labels.channel(5880, 'F', false)) }
        assertEquals(1, calls)
        found = Channel('R', 7, 5880)
        assertEquals("R7   5880", labels.channel(5880, 'R', false))
        assertEquals("R7   5880", labels.channel(5880, 'R', true))
        assertEquals(3, calls)
        found = null
        repeat(4) { assertEquals("5500 MHz", labels.channel(5500, 'R', true)) }
        assertEquals(4, calls)
        assertEquals("Auto", labels.channel(0, 'R', true))
    }

    @Test
    fun recorderLabelReusesEachSecondAndTracksClipRestart() {
        val labels = QuestActivityLabels { null }
        for (t in listOf(-1L, 0L, 999L, 1000L, 59999L, 60000L, 3599999L, 3600000L, 0L)) {
            val shown = labels.recording(t, dvrPage = true)
            assertEquals(recordingTime(t), shown)
            assertSame(shown, labels.recording(t.coerceAtLeast(0) / 1000 * 1000 + 999, dvrPage = true))
        }
    }

    @Test
    fun recorderCollapsesAfterThreeSecondsExceptOnTheDvrPage() {
        val labels = QuestActivityLabels { null }
        assertEquals("REC  00:02", labels.recording(2999, false))
        val dot = labels.recording(3000, false)
        assertEquals(RECORDING_DOT, dot)
        assertEquals(RecorderAction.STOP, dot.recorderAction)
        assertEquals("REC  01:04", labels.recording(64000, true))
        assertSame(dot, labels.recording(64000, false))
        assertEquals("REC  00:00", labels.recording(0, false))
    }

    @Test
    fun queuedRecorderActionMustStillMatchTheLiveState() {
        val ready = RecordState.Ready(VideoStd.NTSC)
        val recording = RecordState.Recording(VideoStd.NTSC, 1000L)
        val idle = PanelState()
        val rec = idle.copy(recording = recordingTime(5000))
        assertEquals(true, idle.canToggleRecorder(ready))
        assertEquals(true, rec.canToggleRecorder(recording))
        assertEquals(false, idle.canToggleRecorder(recording))
        assertEquals(false, rec.canToggleRecorder(ready))
        assertEquals(false, rec.canToggleRecorder(RecordState.Saving(VideoStd.NTSC)))
        assertEquals(false, idle.copy(recording = "Saving clip").canToggleRecorder(ready))
    }

    @Test
    fun onlyAnUnchangedFullscreenSnapshotIsReused() {
        fun render(old: PanelState, next: PanelState) = with(next) {
            old.fullscreen(size, rateIndex, recording, room, requestRoom, wide, flight, leftHand,
                notice, capture, reconnecting, disconnected, action)
        }
        val base = PanelState()
        assertSame(base, render(base, base))
        val menu = base.copy(menu = true, row = 4, status = "LOCKED", values = listOf("Raceband"))
        assertEquals(base, render(menu, base))
        for (next in listOf(
            base.copy(size = 2), base.copy(rateIndex = 3), base.copy(recording = "Saving clip"), base.copy(action = "Scan"),
            base.copy(room = RoomView.ON), base.copy(requestRoom = true), base.copy(wide = true),
            base.copy(flight = "R7"), base.copy(leftHand = true), base.copy(notice = "Screen centered"),
            base.copy(capture = "Capture IQ"), base.copy(reconnecting = true), base.copy(disconnected = true)
        )) {
            val changed = render(base, next)
            assertNotSame(base, changed)
            assertEquals(next, changed)
            assertSame(changed, render(changed, next))
            assertEquals(base, render(changed, base))
        }
    }
}
