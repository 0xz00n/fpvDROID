package com.fpvdroid.app

import org.junit.Assert.assertEquals
import org.junit.Test
import com.fpvdroid.app.UsbLink.State
import java.util.concurrent.CountDownLatch
import java.util.concurrent.ExecutorService
import java.util.concurrent.TimeUnit
import java.util.concurrent.Executors

/** Press and release can see different panels. Only the control the pilot saw at both ends may take the press. */
class QuestPanelTest {
    @Test
    fun onlyTheBareVideoHintCanReplaceAHudLayer() {
        val live = PanelState(locked = true)
        check(live.hintOnHandle(true, false))
        check(!live.hintOnHandle(false, false))
        check(!live.hintOnHandle(true, true))
        for (s in listOf(live.copy(menu = true), live.copy(stalled = true),
                live.copy(disconnected = true), live.copy(reconnecting = true),
                live.copy(recording = "REC 0:15"), live.copy(flight = "R5"),
                live.copy(capture = "Capture"), live.copy(notice = "Saved"))) {
            check(!s.hintOnHandle(true, false))
            check(s.hudVisible(true))
        }
    }

    @Test
    fun equalPollSnapshotsCompareTilesOnceAndHiddenTelemetryDoesNotRepaintSettings() {
        val tile = Tile(Option.GAIN, "Auto gain", "On", 60, 236, 730, 114)
        var reads = 0
        val tiles = object : AbstractList<Tile>() {
            override val size = 1
            override fun get(index: Int): Tile {
                check(index == 0)
                reads++
                return tile
            }
        }
        val page = OptionsPage(Section.SIGNAL, tiles, "40 MS/s", "Signal")
        val initial = PanelState(menu = true, page = page, locked = true, status = "LOCKED   NTSC")
        val worker = Executors.newSingleThreadExecutor()
        val drawn = mutableListOf<PanelState>()
        val hud = QuestHud<Unit>({ _, state, _, _, _ -> drawn.add(state) }, worker)
        fun tick(state: PanelState, hover: Int = -1, hz: Float = 120f) =
            hud.update(Unit, state, hz, hover, false)
        try {
            tick(initial)
            worker.submit {}.get()
            val poll = initial.copy(page = page.copy(tiles = listOf(tile)))
            assertEquals(-1, page.target(-1, -1))
            assertEquals(0, reads)
            assertEquals(true, tick(poll))
            val first = reads
            org.junit.Assert.assertTrue(first > 0)
            repeat(120) { assertEquals(true, tick(poll)) }
            assertEquals(first, reads)
            val telemetry = poll.copy(snr = "19 dB", fps = "59 fps", message = "USB 3")
            tick(telemetry)
            worker.submit {}.get()
            assertEquals(listOf(initial), drawn)
            assertEquals(initial, hud.visibleModel)

            fun repaint(state: PanelState, hover: Int = -1, hz: Float = 120f) {
                val count = drawn.size
                tick(state, hover, hz)
                worker.submit {}.get()
                assertEquals(count + 1, drawn.size)
                assertEquals(state, drawn.last())
            }
            val stats = telemetry.copy(page = page.copy(caption = "20 MS/s"))
            repaint(stats)
            repaint(stats.copy(notice = "Saved"))
            repaint(stats.copy(notice = "Saved", recording = "REC  00:01"))
            repaint(stats.copy(status = "NO SIGNAL", locked = false))
            repaint(stats)
            repaint(stats, hover = 0)
            repaint(stats, hover = 0, hz = 90f)
            val quick = stats.copy(page = null)
            repaint(quick, hover = 0, hz = 90f)
            repaint(quick.copy(snr = "20 dB"), hover = 0, hz = 90f)
            val dot = PanelState(recording = RECORDING_DOT)
            repaint(dot)
            repaint(dot.copy(wide = true))
            repaint(dot.copy(recording = "Saving clip"))
        } finally {
            hud.close()
        }
    }

    @Test
    fun controllerCannotApplyStorageLimitThroughAnOldHighlight() {
        val page = OptionsPage(Section.DVR, listOf(
            Tile(Option.CANCEL, "Cancel", "", 1070, 410, 360, 118),
            Tile(Option.ACCEPT, "Apply limit", "", 510, 555, 360, 118, warning = true)
        ), "Recording storage limit    5 GB", "", editing = true)
        val cancel = PanelState(menu = true, page = page)
        val apply = cancel.copy(row = 1)
        val worker = Executors.newSingleThreadExecutor()
        val hud = QuestHud<Unit>({ _, _, _, _, _ -> }, worker)
        val release = CountDownLatch(1)
        fun submit(state: PanelState) = hud.update(Unit, state, 120f, state.row, false)
        fun accepts(keys: Int) = apply.controllerAccepts(keys, hud.visibleModel, hud.visibleHover, apply)
        try {
            submit(cancel)
            worker.submit {}.get()
            submit(cancel)
            assertEquals(true, cancel.controllerAccepts(256, hud.visibleModel, hud.visibleHover, cancel))
            worker.execute { release.await(3, TimeUnit.SECONDS) }
            submit(apply)
            assertEquals(false, accepts(1))
            release.countDown()
            worker.submit {}.get()
            assertEquals(false, accepts(1))
            submit(apply)
            assertEquals(true, accepts(1))
            assertEquals(false, accepts(32))
            assertEquals(false, accepts(64))
            assertEquals(false, apply.controllerAccepts(1, apply, 0, apply))
            assertEquals(false, apply.controllerAccepts(1, apply, 1, cancel))
            assertEquals(false, apply.controllerAccepts(1, apply, 1,
                apply.copy(page = page.copy(caption = "Recording storage limit    2 GB"))))
        } finally {
            release.countDown()
            hud.close()
        }
    }

    @Test
    fun controllerChecksTheActualQuickControlAndFullscreenTransition() {
        val room = PanelState(menu = true, row = 8)
        assertEquals(true, room.controllerAccepts(1, room, 11, room))
        assertEquals(false, room.controllerAccepts(1, room, 8, room))
        assertEquals(false, room.controllerAccepts(1, room, 11, room.copy(requestRoom = true)))
        val channel = room.copy(row = 1, values = listOf("Race", "R1"))
        assertEquals(true, channel.controllerAccepts(32, channel, 1, channel.copy(snr = "20 dB")))
        assertEquals(false, channel.controllerAccepts(32, channel, 1, channel.copy(values = listOf("Race", "R2"))))
        val full = PanelState()
        assertEquals(true, full.controllerAccepts(1, null, -1, full))
        assertEquals(false, full.controllerAccepts(1, null, -1, room))
    }

    @Test
    fun fingerContactRequiresTheControlOnTheSubmittedPanel() {
        val press = QuestPress()
        val panel = PanelState(menu = true, values = listOf("Race", "R1"), action = "Scan")
        fun tap(x: Int, y: Int, current: PanelState, painted: PanelState? = panel) =
            press.update(false, true, x, y, current, painted)
        assertEquals(false, tap(200, 240, panel.copy(values = listOf("Race", "R2"))))
        assertEquals(false, tap(200, 240, panel, null))
        assertEquals(true, tap(200, 240, panel.copy(snr = "19 dB")))
        assertEquals(false, tap(1100, 60, panel.copy(vsync = true)))
        assertEquals(false, tap(1400, 830, panel.copy(requestRoom = true)))
        assertEquals(false, tap(200, 830, panel.copy(action = "Test pattern")))
        val full = PanelState()
        val capture = full.copy(capture = "Capture")
        assertEquals(false, tap(300, 810, full, capture))
        assertEquals(false, tap(300, 810, capture, null))
        assertEquals(true, tap(300, 810, capture, capture))
        assertEquals(true, tap(300, 810, full, null))
    }

    @Test
    fun hiddenOrJustPaintedHudCannotSupplyAControl() {
        val worker = Executors.newSingleThreadExecutor()
        val hud = QuestHud<Unit>({ _, _, _, _, _ -> }, worker)
        val capture = PanelState(capture = "Capture")
        val release = CountDownLatch(1)
        try {
            worker.execute { release.await(3, TimeUnit.SECONDS) }
            assertEquals(false, hud.update(Unit, capture, 120f, -1, false))
            release.countDown()
            worker.submit {}.get()
            assertEquals(null, hud.visibleModel)
            assertEquals(true, hud.update(Unit, capture, 120f, -1, false))
            assertEquals(capture, hud.visibleModel)
            assertEquals(false, hud.update(Unit, PanelState(), 120f, -1, false))
            assertEquals(null, hud.visibleModel)
        } finally {
            release.countDown()
            hud.close()
        }
    }

    // Block the worker while ticks runs, then wait for any queued draw to finish.
    private fun withBlockedWorker(worker: ExecutorService, ticks: () -> Unit) {
        val release = CountDownLatch(1)
        val blocker = worker.submit { check(release.await(3, TimeUnit.SECONDS)) }
        try {
            ticks()
        } finally {
            release.countDown()
        }
        blocker.get()
        worker.submit {}.get()
    }

    @Test
    fun hiddenHudReusesMatchingPaintButCannotBridgeToDifferentContent() {
        val worker = Executors.newSingleThreadExecutor()
        val drawn = mutableListOf<PanelState>()
        val hud = QuestHud<Unit>({ _, state, _, _, _ -> drawn.add(state) }, worker)
        val live = PanelState()
        fun tick(state: PanelState, hover: Int) = hud.update(Unit, state, 120f, hover, false)
        fun replace(old: PanelState, next: PanelState, hover: Int) {
            tick(old, hover)
            worker.submit {}.get()
            assertEquals(true, tick(old, hover))
            val count = drawn.size
            // Both bare video and the hint on the handle leave the HUD hint off.
            assertEquals(false, tick(live, -1))
            assertEquals(true, tick(old.copy(), hover))
            worker.submit {}.get()
            assertEquals(count, drawn.size)
            assertEquals(false, tick(live, -1))
            withBlockedWorker(worker) {
                repeat(2) {
                    assertEquals(false, tick(next, hover))
                    assertEquals(null, hud.visibleModel)
                    assertEquals(-1, hud.visibleHover)
                }
            }
            assertEquals(count + 1, drawn.size)
            assertEquals(true, tick(next, hover))
            assertEquals(next, hud.visibleModel)
            assertEquals(hover, hud.visibleHover)
        }
        try {
            replace(PanelState(notice = "Saved"), PanelState(recording = "REC  00:01"), -1)
            val menu = PanelState(menu = true, action = "Scan")
            replace(menu, menu.copy(action = "Test pattern"), 8)
        } finally {
            hud.close()
        }
    }

    @Test
    fun repaintFinishingAfterHideCannotReviveAnExpiredNotice() {
        val worker = Executors.newSingleThreadExecutor()
        val drawn = mutableListOf<PanelState>()
        val hud = QuestHud<Unit>({ _, state, _, _, _ -> drawn.add(state) }, worker)
        val first = PanelState(notice = "Screen centered")
        val late = PanelState(notice = "Saved")
        val recording = PanelState(recording = "REC  00:01")
        fun tick(state: PanelState) = hud.update(Unit, state, 120f, -1, false)
        try {
            tick(first)
            worker.submit {}.get()
            assertEquals(true, tick(first))
            withBlockedWorker(worker) {
                assertEquals(true, tick(late))
                assertEquals(false, tick(PanelState()))
                assertEquals(false, tick(recording))
                assertEquals(null, hud.visibleModel)
            }
            assertEquals(listOf(first, late), drawn)
            withBlockedWorker(worker) {
                assertEquals(false, tick(recording))
                assertEquals(null, hud.visibleModel)
            }
            assertEquals(listOf(first, late, recording), drawn)
            assertEquals(true, tick(recording))
            assertEquals(recording, hud.visibleModel)
        } finally {
            hud.close()
        }
    }

    @Test
    fun completedRepaintDoesNotReplaceTheSubmittedControlUntilNextFrame() {
        val worker = Executors.newSingleThreadExecutor()
        val hud = QuestHud<Unit>({ _, _, _, _, _ -> }, worker)
        val scan = PanelState(menu = true, action = "Scan")
        val pattern = scan.copy(action = "Test pattern")
        val press = QuestPress()
        val release = CountDownLatch(1)
        try {
            hud.update(Unit, scan, 120f, -1, false)
            worker.submit {}.get()
            assertEquals(true, hud.update(Unit, scan, 120f, -1, false))
            worker.execute { release.await(3, TimeUnit.SECONDS) }
            assertEquals(true, hud.update(Unit, pattern, 120f, -1, false))
            release.countDown()
            worker.submit {}.get()
            assertEquals(scan, hud.visibleModel)
            assertEquals(false, press.update(false, true, 150, 830, pattern, hud.visibleModel))
            assertEquals(true, hud.update(Unit, pattern, 120f, -1, false))
            assertEquals(true, press.update(false, true, 150, 830, pattern, hud.visibleModel))
            hud.detach()
            assertEquals(null, hud.visibleModel)
        } finally {
            release.countDown()
            hud.close()
        }
    }

    @Test
    fun queuedTapsMustStillMatchTheControlWhenApplied() {
        val press = QuestPress()
        val menu = PanelState(menu = true, values = listOf("Race", "R1"))
        assertEquals(true, press.update(false, true, 1100, 60, menu, menu))
        assertEquals(true, press.update(false, true, 1100, 60, menu, menu))
        val afterFirstTap = menu.copy(vsync = true)
        assertEquals(false, menu.sameControl(afterFirstTap, 1100, 60))
        assertEquals(true, menu.sameControl(afterFirstTap, 200, 240))
        assertEquals(false, menu.sameControl(menu.copy(values = listOf("Race", "R2")), 200, 240))
        assertEquals(false, menu.sameControl(menu.copy(requestRoom = true), 1400, 830))
        val full = PanelState()
        assertEquals(true, press.update(false, true, 300, 810, full, null))
        assertEquals(false, full.sameControl(full.copy(capture = "Capture"), 300, 810))
    }

    @Test
    fun pinchKeepsTheOriginalStepperSideAndDirectTapsUseTheirOwnPoint() {
        val press = QuestPress()
        val menu = PanelState(menu = true, values = listOf("Race", "R1"))
        check(!press.update(true, false, 341, 240, menu, menu))
        check(!press.update(true, false, 343, 245, menu, menu))
        check(press.update(false, true, 345, 246, menu, menu))
        assertEquals(341, press.startX)
        assertEquals(240, press.startY)

        val tile = Tile(Option.RATE, "Refresh", "120 Hz", 60, 236, 730, 114, stepper = true)
        val settings = menu.copy(page = OptionsPage(Section.VIEW, listOf(tile), "", ""))
        check(!press.update(true, false, 426, 285, settings, settings))
        check(press.update(false, true, 422, 284, settings, settings))
        assertEquals(426, press.startX)
        assertEquals(285, press.startY)
        check(press.update(false, true, 422, 284, settings, settings))
        assertEquals(422, press.startX)
        assertEquals(284, press.startY)
    }

    @Test
    fun liveHoverCannotTransferAPinchOrHideAChangeAtItsOrigin() {
        val press = QuestPress()
        val menu = PanelState(menu = true, values = listOf("Race", "R1"))
        val changed = menu.copy(values = listOf("Race", "R2"))
        val focus = QuestFocus()
        check(!press.update(true, false, 200, 212, menu, menu))
        assertEquals(0, focus.target(true, 1, 200, 200, 0))
        check(!press.update(false, true, 200, 200, menu, menu))
        // Drift into the unchanged Band row while Channel changes, then return to Channel.
        for ((current, shown) in listOf(changed to menu, menu to changed)) {
            check(!press.update(true, false, 200, 212, menu, menu))
            check(!press.update(true, false, 200, 200, current, shown))
            check(!press.update(false, true, 200, 212, menu, menu))
        }
        check(!press.update(true, false, 200, 212, menu, menu))
        check(!press.update(true, false, -1, 212, menu, menu))
        check(!press.update(false, true, 200, 212, menu, menu))
    }

    @Test
    fun graphPinchPreservesTheFrequencyPointAndCannotTransferToAPeak() {
        val graph = Tile(Option.GRAPH, "", "", 60, 366, 1480, 240)
        val peak = Tile(Option.PEAK, "R1", "5658 MHz", 60, 622, 355, 102)
        val page = OptionsPage(Section.SPECTRUM, listOf(graph, peak), "", "")
        val menu = PanelState(menu = true, page = page)
        val press = QuestPress()
        check(!press.update(true, false, 187, 600, menu, menu))
        check(press.update(false, true, 210, 604, menu, menu))
        assertEquals(187, press.startX)
        check(!press.update(true, false, 187, 600, menu, menu))
        check(!press.update(false, true, 187, 623, menu, menu))
    }

    @Test
    fun releaseChecksTheCaptureBoundaryOnBothPanelsAndThePictureCrop() {
        val press = QuestPress()
        val video = PanelState()
        val capture = video.copy(capture = "Capture")
        check(!capture.controlsHintAt(519, 820))
        check(capture.controlsHintAt(520, 820))
        for ((current, shown) in listOf(capture to capture, capture to video, video to capture)) {
            check(!press.update(true, false, 520, 820, video, null))
            check(!press.update(false, true, 519, 820, current, shown))
        }
        check(!press.update(true, false, 519, 820, capture, capture))
        check(!press.update(false, true, 520, 820, capture, capture))
        check(!press.update(true, false, 200, 450, video, null))
        check(!press.update(false, true, 199, 450, video, null))
    }

    @Test
    fun pinchCannotSelectAReplacementControl() {
        val press = QuestPress()
        val live = PanelState(menu = true, action = "Scan")
        val disconnected = live.copy(action = "Test pattern")
        fun pinch(state: PanelState, painted: PanelState? = state, release: Boolean = false) =
            press.update(!release, release, 150, 830, state, painted)
        assertEquals(false, pinch(live))
        // Both snapshots have caught up by release. A release-only check
        // would incorrectly allow Test pattern.
        assertEquals(true, disconnected.accepts(8, disconnected))
        assertEquals(false, pinch(disconnected, release = true))
        assertEquals(false, pinch(live))
        assertEquals(false, pinch(disconnected, live))
        assertEquals(false, pinch(live, release = true))
        assertEquals(false, pinch(live, null))
        assertEquals(false, pinch(live, release = true))
        assertEquals(false, pinch(live))
        assertEquals(true, pinch(live.copy(snr = "25 dB"), release = true))
        assertEquals(false, press.update(false, false, -1, 0, live, null))
        assertEquals(true, press.update(false, true, 150, 830, live, live))
    }

    @Test
    fun pinchSurvivesTimerUpdatesButNotARecorderOrPageChange() {
        val press = QuestPress()
        val rec = PanelState(menu = true, recording = "REC  00:12")
        fun pinch(s: PanelState, release: Boolean = false) = press.update(!release, release, 500, 830, s, s)
        assertEquals(false, pinch(rec))
        assertEquals(true, pinch(rec.copy(recording = "REC  00:13"), true))
        assertEquals(false, pinch(rec))
        assertEquals(false, pinch(rec.copy(recording = ""), true))
        val tile = Tile(Option.HAND, "Active hand", "Right", 420, 790, 300, 80)
        val page = OptionsPage(Section.HAND_TRACKING, listOf(tile), "Palm not tracked", "")
        val settings = rec.copy(page = page)
        assertEquals(false, pinch(rec))
        assertEquals(false, pinch(settings, true))
        assertEquals(false, pinch(settings))
        assertEquals(false, pinch(settings.copy(page = page.copy(tiles = listOf(tile.copy(value = "Left")))), true))
        assertEquals(false, pinch(settings))
        assertEquals(true, pinch(settings, true))
    }

    @Test
    fun savingCannotBecomeAQuickRecordTapOrQueuedShortcut() {
        val idle = PanelState(menu = true)
        val saving = idle.copy(recording = "Saving clip")
        val rec = idle.copy(recording = recordingTime(1000))
        val press = QuestPress()
        assertEquals("Saving", saving.recording.recorderAction.quick)
        assertEquals(false, saving.accepts(9, saving))
        assertEquals(false, press.update(true, false, 500, 830, saving, saving))
        assertEquals(false, press.update(false, true, 500, 830, idle, idle))
        assertEquals(false, press.update(false, true, 500, 830, idle, saving))
        // The UI callback compares the snapshot at release to the latest model.
        assertEquals(false, idle.sameControl(saving, 500, 830))
        assertEquals(false, saving.sameControl(idle, 500, 830))
        assertEquals(false, rec.controllerAccepts(8, rec, -1, idle))
        assertEquals(false, idle.controllerAccepts(8, saving, -1, idle))
        assertEquals(true, rec.controllerAccepts(8, rec, -1, rec.copy(recording = recordingTime(2000))))
        val full = idle.copy(menu = false)
        assertEquals(true, full.controllerAccepts(8, null, -1, full))
        assertEquals(false, full.controllerAccepts(8, null, -1, saving.copy(menu = false)))
        assertEquals(true, full.sameControl(saving.copy(menu = false), 800, 450))
    }

    @Test
    fun fullscreenPinchDoesNotRequireAnOverlayOrTransferToCapture() {
        val press = QuestPress()
        val full = PanelState()
        val capture = full.copy(capture = "Capture")
        assertEquals(false, press.update(true, false, 300, 800, full, null))
        assertEquals(true, press.update(false, true, 300, 800, full, null))
        assertEquals(false, press.update(true, false, 300, 800, full, null))
        assertEquals(false, press.update(false, true, 300, 800, capture, capture))
        assertEquals(false, press.update(true, false, 300, 800, capture, capture))
        assertEquals(false, press.update(false, true, 300, 800, full, null))
        assertEquals(false, press.update(true, false, 300, 800, capture, capture))
        assertEquals(false, press.update(false, false, -1, 800, full, null))
        assertEquals(true, press.update(false, true, 300, 800, full, null))
    }

    @Test
    fun liveDisconnectKeepsTheWindowThroughUsbSwitchAndOpen() {
        val recovery = FlightRecovery()
        assertEquals(false, recovery.keepFullscreen(State.NO_ADAPTER, false, 0))
        assertEquals(true, recovery.keepFullscreen(State.NO_ADAPTER, true, 100))
        assertEquals(false, recovery.expired(4099))
        assertEquals(true, recovery.keepFullscreen(State.SWITCHING, false, 4000))
        assertEquals(true, recovery.keepFullscreen(State.OPENING, false, 5200))
        assertEquals(true, recovery.finishReconnect(hdzero = false, channelMhz = 5658, usb2 = false))
        assertEquals(false, recovery.expired(20000))
    }

    @Test
    fun unplugTimeoutAndRecoverableErrorsExposeControls() {
        val recovery = FlightRecovery()
        assertEquals(true, recovery.keepFullscreen(State.NO_ADAPTER, true, 0))
        assertEquals(true, recovery.expired(4000))
        recovery.clear()
        assertEquals(true, recovery.keepFullscreen(State.REOPENING, false, 5000))
        assertEquals(true, recovery.keepFullscreen(State.OPENING, false, 14999))
        assertEquals(false, recovery.keepFullscreen(State.SWITCHING, false, 15000))
        for (state in listOf(State.PERMISSION, State.DENIED, State.WAITING, State.FAILED)) {
            recovery.clear()
            assertEquals(true, recovery.keepFullscreen(State.NO_ADAPTER, true, 0))
            assertEquals(false, recovery.keepFullscreen(state, false, 1))
        }
        recovery.clear()
        assertEquals(false, recovery.expired(20000))
    }

    @Test
    fun staleReceiverWarningsCannotReturnOnARecoveredFrame() {
        val worker = Executors.newSingleThreadExecutor()
        val hud = QuestHud<Unit>({ _, _, _, _, _ -> }, worker)
        val live = PanelState(flight = "R1")
        try {
            for (state in listOf(PanelState(disconnected = true), PanelState(reconnecting = true), live)) {
                val release = CountDownLatch(1)
                worker.execute { release.await(3, TimeUnit.SECONDS) }
                try {
                    assertEquals(false, hud.update(Unit, state, 120f, -1, false))
                } finally {
                    release.countDown()
                }
                worker.submit {}.get()
                assertEquals(true, hud.update(Unit, state, 120f, -1, false))
                assertEquals(state, hud.visibleModel)
            }
        } finally {
            hud.close()
        }
    }

    @Test
    fun reconnectWarningBridgesTheRepaintOnlyUntilFreshVideo() {
        val worker = Executors.newSingleThreadExecutor()
        val hud = QuestHud<Unit>({ _, _, _, _, _ -> }, worker)
        val opening = PanelState(reconnecting = true)
        val watching = PanelState(flight = "R1")
        val release = CountDownLatch(1)
        try {
            hud.update(Unit, opening, 120f, -1, false, stalled = true)
            worker.submit {}.get()
            assertEquals(true, hud.update(Unit, opening, 120f, -1, false, stalled = true))
            assertEquals(opening.copy(stalled = true), hud.visibleModel)

            val saving = opening.copy(recording = "Saving clip")
            hud.update(Unit, saving, 120f, -1, false, stalled = true)
            worker.submit {}.get()

            worker.execute { release.await(3, TimeUnit.SECONDS) }
            // RUNNING precedes the first new picture. The latest paint still warns.
            repeat(3) {
                assertEquals(true, hud.update(Unit, watching, 120f, -1, false, stalled = true))
                assertEquals(saving.copy(stalled = true), hud.visibleModel)
            }
            // Even unlocked snow is live. The pending VIDEO STALLED paint must never cover it.
            assertEquals(false, hud.update(Unit, watching, 120f, -1, false, stalled = false))
            assertEquals(null, hud.visibleModel)
            // A separate stall cannot revive the old RECONNECTING label.
            assertEquals(false, hud.update(Unit, watching, 120f, -1, false, stalled = true))
            release.countDown()
            worker.submit {}.get()
            hud.update(Unit, watching, 120f, -1, false, stalled = false)
            assertEquals(false, hud.visibleModel?.stalled == true)
            worker.submit {}.get()
            assertEquals(true, hud.update(Unit, watching, 120f, -1, false, stalled = false))
            assertEquals(watching, hud.visibleModel)
        } finally {
            release.countDown()
            hud.close()
        }
    }

    @Test
    fun stalledPreviewOverridesCachedLockWithoutRepaintingEveryTick() {
        val worker = Executors.newSingleThreadExecutor()
        val drawn = mutableListOf<PanelState>()
        val hud = QuestHud<Unit>({ _, state, _, _, _ -> drawn.add(state) }, worker)
        val live = PanelState(menu = true, locked = true, status = "LOCKED   NTSC", fps = "60 fps")
        val warning = live.copy(status = "VIDEO STALLED", locked = false, fps = "—", stalled = true)
        fun tick(stalled: Boolean) = hud.update(Unit, live, 120f, -1, false, stalled)
        try {
            tick(false)
            worker.submit {}.get()
            assertEquals(true, tick(false))
            tick(true)
            worker.submit {}.get()
            repeat(10) {
                assertEquals(true, tick(true))
                assertEquals(warning, hud.visibleModel)
            }
            worker.submit {}.get()
            assertEquals(listOf(live, warning), drawn)
            tick(false)
            worker.submit {}.get()
            assertEquals(true, tick(false))
            assertEquals(live, hud.visibleModel)
            assertEquals(listOf(live, warning, live), drawn)
        } finally {
            hud.close()
        }
    }

    @Test
    fun onlyAnIdleHdZeroChannelOnUsb2NeedsUsb3Advice() {
        assertEquals(true, hdZeroNeedsUsb3(true, 5760, true, RadioStatus.Mode.IDLE))
        assertEquals(true, hdZeroNeedsUsb3(true, 5760, true, null))
        assertEquals(false, hdZeroNeedsUsb3(false, 5760, true, RadioStatus.Mode.IDLE))
        assertEquals(false, hdZeroNeedsUsb3(true, 0, true, RadioStatus.Mode.IDLE))
        assertEquals(false, hdZeroNeedsUsb3(true, 5760, false, RadioStatus.Mode.IDLE))
        for (mode in RadioStatus.Mode.entries.filter { it != RadioStatus.Mode.IDLE })
            assertEquals(false, hdZeroNeedsUsb3(true, 5760, true, mode))
    }

    @Test
    fun timeAndTransientNotices() {
        assertEquals("REC  00:00", recordingTime(-1))
        assertEquals("REC  02:08", recordingTime(128999))
        assertEquals("REC  1:00:00", recordingTime(3600000))
        assertEquals(true, PanelState(notice = "Screen centered").hudVisible(false))
    }

    @Test
    fun receiverAndRecordingActionsFollowTheDisplayedButton() {
        val live = PanelState(menu = true, action = "Scan")
        assertEquals(false, live.copy(action = "Test pattern").accepts(8, live))
        assertEquals(false, live.copy(action = "").accepts(8, live))
        assertEquals(true, live.accepts(8, live))
        val rec = live.copy(recording = "REC  12s")
        assertEquals(false, rec.accepts(9, live))
        assertEquals(true, rec.copy(recording = "REC  13s").accepts(9, rec))
        assertEquals(true, rec.copy(recording = RECORDING_DOT).accepts(9, rec))
        assertEquals(false, live.copy(room = RoomView.UNAVAILABLE).accepts(11, live))
        assertEquals(true, PanelState(reconnecting = true).hudVisible(false))
    }

    @Test
    fun stalledVideoWarnsWithoutAnyOtherOverlayAndRecovers() {
        val worker = Executors.newSingleThreadExecutor()
        val drawn = mutableListOf<Boolean>()
        val hud = QuestHud<Unit>({ _, model, _, _, _ -> drawn.add(model.stalled) }, worker)
        val full = PanelState()
        try {
            assertEquals(false, hud.update(Unit, full, 120f, -1, false))
            hud.update(Unit, full, 120f, -1, false, true)
            worker.submit {}.get()
            assertEquals(true, hud.update(Unit, full, 120f, -1, false, true))
            assertEquals(false, hud.update(Unit, full, 120f, -1, false, false))
            val recording = full.copy(recording = "REC")
            hud.update(Unit, recording, 120f, -1, false, true)
            worker.submit {}.get()
            hud.update(Unit, recording, 120f, -1, false, false)
            worker.submit {}.get()
            assertEquals(listOf(true, true, false), drawn)
        } finally {
            hud.close()
        }
    }

    @Test
    fun busyCanvasDoesNotBlockFramesOrAccumulateObsoleteUpdates() {
        val worker = Executors.newSingleThreadExecutor()
        val release = CountDownLatch(1)
        val drawn = mutableListOf<Int>()
        val hud = QuestHud<Unit>({ _, _, _, hover, _ ->
            check(release.await(3, TimeUnit.SECONDS))
            drawn.add(hover)
        }, worker)
        val menu = PanelState(menu = true)
        val full = PanelState(menu = false)
        try {
            assertEquals(false, hud.update(Unit, menu, 120f, 0, false))
            repeat(100) { assertEquals(false, hud.update(Unit, menu, 120f, 1, false)) }
            release.countDown()
            worker.submit {}.get()
            assertEquals(true, hud.update(Unit, menu, 120f, 2, false))
            worker.submit {}.get()
            assertEquals(listOf(0, 2), drawn)
            assertEquals(false, hud.update(Unit, full, 120f, -1, false))
            hud.update(Unit, full, 120f, -1, true)
            worker.submit {}.get()
            assertEquals(true, hud.update(Unit, full.copy(snr = "15 dB"), 120f, -1, true))
            hud.detach()
            assertEquals(listOf(0, 2, -1), drawn)
        } finally {
            release.countDown()
            hud.close()
        }
    }

    @Test
    fun fullscreenHintFollowsTheVisiblePictureAndSkipsTheHandleAndCaptureButton() {
        val fitted = PanelState()
        val wide = fitted.copy(wide = true)
        for (x in listOf(-1, 0, 199, 200, 800, 1399, 1400, 1599, 1600)) {
            assertEquals(x in 200..1399, fitted.controlsHintAt(x, 450))
            assertEquals(x in 0..1599, wide.controlsHintAt(x, 450))
        }
        for (y in listOf(-1, 0, 899, 900, 972))
            assertEquals(y in 0..899, fitted.controlsHintAt(800, y))
        val capture = fitted.copy(capture = "Capture IQ")
        check(!capture.controlsHintAt(300, 820))
        check(capture.controlsHintAt(800, 820))
        val press = QuestPress()
        check(!press.update(false, true, 100, 450, fitted, wide))
        check(!press.update(false, true, 100, 450, wide, fitted))
        check(!press.update(false, true, 100, 450, fitted, null))
        check(press.update(false, true, 100, 450, wide, null))
        check(press.update(false, true, 800, 450, fitted, wide))
    }

    @Test
    fun passthroughRecoveryRetainsTheRequestWithoutClaimingItIsOn() {
        val recovering = PanelState(room = RoomView.entries[4], requestRoom = true)
        assertEquals("Recovering", recovering.room.label(true))
        assertEquals("Off", recovering.room.label(false))
        assertEquals(16, recovering.options(false) and 16)
        assertEquals("Starting", RoomView.OFF.label(true))
        assertEquals("On", RoomView.ON.label(true))
        assertEquals("N/A", RoomView.UNAVAILABLE.label(false))
        assertEquals("Off", RoomView.FAILED.label(false))
    }

    @Test
    fun passthroughIsIndependentOfRefreshSizeAndMenu() {
        // The index comes from the runtime's list. Exercise the higher bits as well as the default (0).
        for (rate in 0..12) for (size in 0..3) {
            val menu = PanelState(menu = true, size = size, rateIndex = rate)
            val room = menu.copy(requestRoom = true)
            assertEquals(16, menu.options(false) xor room.options(false))
            assertEquals((rate shl 7) + size + 16 + 64, room.copy(menu = false).options(false))
            assertEquals((rate shl 7) + size + 16, room.copy(menu = false, wide = true).options(false))
            assertEquals(0, room.options(false) and 64)
            assertEquals(8, room.options(true) xor room.options(false))
        }
        assertEquals(11, pinchTarget(true, 1460, 830))
        assertEquals(11, QuestFocus().target(true, 8, -1, 0, 256))
    }

    @Test
    fun vsyncHasItsOwnTargetAndNeverChangesTheDisplayRate() {
        assertEquals(12, pinchTarget(true, 980, 32))
        assertEquals(12, pinchTarget(true, 1239, 107))
        assertEquals(-1, pinchTarget(true, 1240, 107))
        assertEquals(-1, pinchTarget(true, 980, 108))
        assertEquals(11, pinchTarget(false, 1150, 70))
        assertEquals(12, QuestFocus().target(true, 9, -1, 0, 256))
        for (rate in 0..12) {
            val menu = PanelState(menu = true, rateIndex = rate)
            assertEquals(menu.options(false), menu.copy(vsync = true).options(false))
            assertEquals(rate, menu.options(false) shr 7)
        }
    }

    @Test
    fun fullscreenOnlySubmitsVisibleOverlays() {
        val live = PanelState(locked = true, snr = "15 dB", requestRoom = true)
        assertEquals(0, live.options(false) and 32)
        assertEquals(32, live.options(false, showPanel = live.hudVisible(true)) and 32)
        assertEquals(0, live.copy(menu = true).options(false, showPanel = false) and 32)
        assertEquals(32, live.copy(recording = "REC  1s").options(false) and 32)
        assertEquals(32, live.copy(menu = true).options(false) and 32)
    }

    @Test
    fun movingFromScreenToRefreshDoesNotFlashTheOldRow() {
        val focus = QuestFocus()
        fun point(x: Int, y: Int, keys: Int = 0) = focus.target(true, 4, x, y, keys)
        assertEquals(-1, point(-1, 0))
        assertEquals(4, point(-1, 0, 256))
        assertEquals(4, point(500, 480))
        assertEquals(-1, point(500, 525)) // gap between Screen and Refresh
        assertEquals(5, point(500, 565))
        assertEquals(-1, point(820, 320)) // preview
        assertEquals(-1, point(-1, 0))    // pointer left the panel
        assertEquals(4, point(-1, 0, 128))
    }

    @Test
    fun targetsFollowRowsAndGaps() {
        for (row in 0..7) {
            val top = 130 + row * 80
            assertEquals(row, pinchTarget(true, 84, top))
            assertEquals(row, pinchTarget(true, 598, top + 71))
            assertEquals(-1, pinchTarget(true, 598, top + 72))
        }
        for (button in 0..3) {
            val left = 60 + button * 375
            assertEquals(8 + button, pinchTarget(true, left, 830))
            assertEquals(-1, pinchTarget(true, left + 355, 830))
        }
    }

    @Test
    fun onlyARealPinchReopensTheMenu() {
        assertEquals(-1, pinchTarget(false, -1, 0))
        assertEquals(11, pinchTarget(false, 800, 450))
        assertEquals(-1, pinchTarget(true, 800, 450))
    }

    @Test
    fun ratesKeepFractionalValues() {
        for (hz in listOf(60, 72, 80, 90, 96, 100, 120, 144, 180, 200, 207)) {
            assertEquals("$hz Hz", rateLabel(hz.toFloat()))
        }
        assertEquals("119.8784 Hz", rateLabel(119.8784f))
        assertEquals("89.5 Hz", rateLabel(89.5f))
    }
}
