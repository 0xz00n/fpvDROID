package com.fpvdroid.app

import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Rect
import org.junit.Assert.*
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode
import java.io.File

/** A disabled tile can still be the selected row. Neither a tap nor a controller press may activate it. */
@RunWith(RobolectricTestRunner::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [35])
class QuestOptionsTest {
    private val quick = listOf("Raceband", "R1  5658", "Analog", "4:3", "Large", "120 Hz", "Combine", "On")
    private val prefs by lazy { RuntimeEnvironment.getApplication().getSharedPreferences("xr-tests", 0) }
    private val o by lazy { QuestOptions(questSettings(prefs)) }
    private val firstControl = 1 + Section.entries.size // Back, then the tabs
    private fun page(tab: Section, options: QuestOptions = o, st: RadioStatus? = null,
                     recording: String = "", now: Long = 50): OptionsPage {
        options.section = tab
        val stats = st?.let { StatusWords(RuntimeEnvironment.getApplication()).figures(it, null) }.orEmpty()
        val resources = RuntimeEnvironment.getApplication().resources
        val storage = DvrFolder.PATH + (options.clips?.let { "    /    " + it.summary(resources) } ?: "") +
            (options.free?.let { "    /    " + sizeWords(resources, it) + " free" } ?: "")
        return options.page(st, now, quick, recording, stats, storage)!!
    }

    @Test
    fun launcherAndPermissionMessagesNameTheSameViewer() {
        val app = RuntimeEnvironment.getApplication()
        assertEquals("com.fpvdroid.app.quest", BuildConfig.APPLICATION_ID)
        assertEquals("fpvDROID XR", app.applicationInfo.loadLabel(app.packageManager).toString())
        assertEquals("fpvDROID XR", app.getString(R.string.app_name))
    }

    @Test
    fun savingDisablesOnlyTheRecorderTileAndCancelsItsPinch() {
        o.section = Section.DVR
        fun panel(label: String): PanelState {
            val page = checkNotNull(o.page(null, 50, quick, label, "", ""))
            return PanelState(menu = true, page = page, recording = label,
                row = page.tiles.indexOfFirst { it.action == Option.RECORD })
        }
        val idle = panel("")
        val saving = panel("Saving clip")
        val rec = panel(recordingTime(1000))
        val i = saving.row
        val tile = checkNotNull(saving.page).tiles[i]
        val x = tile.left + 10
        val y = tile.top + 10
        assertEquals("Record", checkNotNull(idle.page).tiles[i].value)
        assertEquals("Stop", checkNotNull(rec.page).tiles[i].value)
        assertEquals("Saving", tile.value)
        assertFalse(tile.enabled)
        val press = QuestPress()
        assertFalse(press.update(false, true, x, y, saving, saving))
        assertFalse(press.update(true, false, x, y, saving, saving))
        assertFalse(press.update(false, true, x, y, idle, idle))
        assertFalse(idle.sameControl(saving, x, y))
        assertTrue(rec.sameControl(panel(recordingTime(2000)), x, y))
        assertFalse(saving.controllerAccepts(1, saving, i, saving))
        assertFalse(rec.controllerAccepts(1, rec, i, saving))
        assertTrue(saving.controllerAccepts(2, saving, i, idle))
        assertTrue(saving.controllerAccepts(256, saving, i, saving))
    }

    @Test
    fun navigationAndShortcutsSurvivePeakUpdatesButCannotCrossPagesOrEditors() {
        o.s.spectrumSystem = ChannelSystem.ANALOG
        o.spectrumBand = 'R'
        fun peak(db: Float): PanelState {
            val carrier = Carrier(5659.5, 17.0, db, SignalKind.HDZERO_NARROW)
            o.spectrum = Spectrum(5635.0, 1.0, FloatArray(321), listOf(carrier))
            val view = page(Section.SPECTRUM)
            val row = view.tiles.indexOfFirst { it.action == Option.PEAK }
            check(row >= 0)
            return PanelState(menu = true, page = view, row = row, action = "Scan")
        }
        val shown = peak(17f)
        val press = peak(21f)
        val current = peak(24f)
        // Back, up, down, X and Y do not act on the peak itself.
        val pageKeys = listOf(2, 128, 256, 4, 8)
        for (key in pageKeys) assertTrue(press.controllerAccepts(key, shown, press.row, current))
        for (key in listOf(1, 32, 64, 4 or 1)) {
            assertFalse(press.controllerAccepts(key, shown, press.row, press))
            assertFalse(press.controllerAccepts(key, press, press.row, current))
        }
        assertFalse(press.controllerAccepts(4, shown, press.row, current.copy(action = "Retry")))
        assertFalse(press.controllerAccepts(8, shown, press.row, current.copy(recording = "Saving clip")))
        val view = checkNotNull(press.page)
        for (other in listOf(view.copy(editing = true), page(Section.VIEW))) {
            val changed = press.copy(page = other)
            for (key in pageKeys) {
                assertFalse(press.controllerAccepts(key, changed, press.row, current))
                assertFalse(press.controllerAccepts(key, shown, press.row, changed))
            }
        }
    }

    @Test
    fun queuedScanChecksTheActionInQuickControlsSettingsAndFullscreen() {
        val scan = PanelState(menu = true, action = "Scan")
        val full = scan.copy(menu = false)
        val settings = scan.copy(page = page(Section.VIEW))
        for (action in listOf("Retry", "Test pattern", "Stop pattern", "")) {
            val changed = scan.copy(action = action)
            assertFalse(scan.controllerAccepts(4, changed, -1, scan))
            assertFalse(scan.controllerAccepts(4, scan, -1, changed))
            assertFalse(changed.controllerAccepts(4, changed, -1, scan))
            assertFalse(full.controllerAccepts(4, null, -1, full.copy(action = action)))
            assertFalse(settings.controllerAccepts(4, settings, -1, settings.copy(action = action)))
        }
        assertTrue(scan.controllerAccepts(4, scan, -1, scan))
        assertTrue(full.controllerAccepts(4, null, -1, full))
        assertTrue(full.controllerAccepts(4, full.copy(action = "Retry"), -1, full))
        val retry = full.copy(action = "Retry")
        assertTrue(retry.controllerAccepts(4, null, -1, retry))
        assertFalse(retry.controllerAccepts(4, null, -1, full))
        val disabled = full.copy(action = "")
        assertFalse(disabled.controllerAccepts(4, null, -1, disabled))

        // Back wins over X, settings navigation wins over X, and X wins over Y and quick adjustments.
        assertTrue(scan.controllerAccepts(2 or 4, scan, -1, scan.copy(action = "Retry")))
        assertTrue(settings.controllerAccepts(256 or 4, settings, -1, settings.copy(action = "Retry")))
        assertTrue(scan.controllerAccepts(4 or 8, scan, -1, scan.copy(recording = "Saving clip")))
        assertFalse(scan.controllerAccepts(4 or 8, scan, -1, scan.copy(action = "Retry")))
        assertTrue(scan.controllerAccepts(4 or 32, scan, -1, scan))
    }

    @Test
    fun recenterConfirmationSurvivesMenuTransitions() {
        val full = PanelState()
        val quick = PanelState(menu = true)
        assertTrue(full.controllerAccepts(16, full, -1, quick))
        assertTrue(quick.controllerAccepts(16, full, -1, quick))
    }

    @Test
    fun onlySelectAloneCanApproveDeletion() {
        val apply = Tile(Option.ACCEPT, "Apply limit", "", 510, 555, 360, 118, warning = true)
        val view = OptionsPage(Section.DVR, listOf(apply), "Recording storage limit    5 GB", "", editing = true)
        val editor = PanelState(menu = true, page = view)
        assertTrue(editor.controllerAccepts(1, editor, 0, editor))
        assertFalse(editor.controllerAccepts(1 or 32, editor, 0, editor))
    }

    @Test
    fun handSelectionIsIndependentOfTheRefreshIndexAndMenu() {
        val right = page(Section.HAND_TRACKING)
        val tile = right.tiles.single { it.action == Option.HAND }
        assertEquals("Right", tile.value)
        assertNull(o.handTrackers(right = true, left = true))
        assertEquals(right, page(Section.HAND_TRACKING))
        assertEquals("Left hand active", o.switchHand())
        val left = page(Section.HAND_TRACKING)
        val i = left.target(tile.left + 10, tile.top + 10)
        assertEquals("Left", left.tiles[i].value)
        assertFalse(right.matches(left, i))
        for (menu in listOf(false, true)) {
            val base = PanelState(menu = menu, rateIndex = 4)
            val options = base.options(false)
            assertEquals(0, options and (1 shl 23))
            assertEquals(options or (1 shl 23), base.copy(leftHand = true).options(false))
        }
    }

    @Test
    fun viewAndHandTrackingHaveSeparateGridsAndRejectStalePresses() {
        val view = page(Section.VIEW)
        val hands = page(Section.HAND_TRACKING)
        assertEquals(listOf(Option.ASPECT, Option.FIT, Option.ZOOM, Option.INFO, Option.BRIGHTNESS,
            Option.SIZE, Option.RATE, Option.ROOM), view.tiles.drop(firstControl).map { it.action })
        assertEquals(listOf(Option.HAND, Option.HAND_MODE, Option.HAND_HEIGHT, Option.HAND_PLANE,
            Option.HAND_DELAY, Option.HAND_MARGIN, Option.HAND_CALIBRATE, Option.HAND_RESET),
            hands.tiles.drop(firstControl).map { it.action })
        for (page in listOf(view, hands)) {
            page.tiles.drop(firstControl).forEachIndexed { i, tile ->
                assertEquals(60 + i % 2 * 750, tile.left)
                assertEquals(236 + i / 2 * 130, tile.top)
                assertEquals(730, tile.width)
                assertEquals(114, tile.height)
                assertTrue(tile.help.isNotBlank())
            }
        }
        assertEquals(listOf(Option.HAND_MODE, Option.HAND_HEIGHT, Option.HAND_DELAY, Option.HAND_MARGIN),
            hands.tiles.filter { it.stepper }.map { it.action })
        assertEquals("Active hand", hands.tile(Option.HAND).title)
        assertEquals("Filter scope", hands.tile(Option.HAND_MODE).title)
        assertEquals(o.activation.mode.label, hands.tile(Option.HAND_MODE).value)
        assertEquals("35 cm down", hands.tile(Option.HAND_HEIGHT).value)
        assertEquals("150 ms", hands.tile(Option.HAND_DELAY).value)
        assertEquals("5 cm", hands.tile(Option.HAND_MARGIN).value)

        val before = PanelState(menu = true, page = view, row = firstControl)
        val after = before.copy(page = hands)
        for (key in listOf(1, 2, 256)) {
            assertFalse(before.controllerAccepts(key, before, firstControl, after))
            assertFalse(after.controllerAccepts(key, before, firstControl, after))
            assertTrue(after.controllerAccepts(key, after, firstControl, after))
        }
        val hand = hands.tile(Option.HAND)
        assertFalse(QuestPress().update(false, true, hand.left, hand.top, after, before))
        assertFalse(before.sameControl(after, hand.left, hand.top))
        o.activation.plane = !o.activation.plane
        assertEquals(o.activation.plane, page(Section.HAND_TRACKING).tile(Option.HAND_PLANE).selected)
        o.section = null
        assertNull(o.page(null, 50, quick, "", "", ""))
        assertEquals(view, page(Section.VIEW))
    }

    // Calibration started at 1000 ms. Hold the palm 50 cm down for the full sampling second.
    private fun finishCalibration(): OptionsPage {
        for (now in 6000L..7000L step 100L) o.activation.sample(now, 500)
        return page(Section.HAND_TRACKING, now = 7000)
    }

    @Test
    fun calibrationCountdownKeepsTheSameTargetsUntilTheActionChanges() {
        val idle = page(Section.HAND_TRACKING)
        val row = idle.tiles.indexOfFirst { it.action == Option.HAND_CALIBRATE }
        assertEquals("Start", idle.tiles[row].value)
        o.activation.start(1000)
        val first = page(Section.HAND_TRACKING, now = 1000)
        val later = page(Section.HAND_TRACKING, now = 3000)
        assertEquals("Stop", first.tiles[row].value)
        assertFalse(idle.matches(first, row))
        assertEquals(o.activation.status(3000), later.caption)
        assertNotEquals(first.caption, later.caption)
        for (i in first.tiles.indices) assertTrue(first.matches(later, i))
        val shown = PanelState(menu = true, page = first, row = row)
        val current = shown.copy(page = later)
        val stop = first.tiles[row]
        assertTrue(shown.controllerAccepts(1, shown, row, current))
        assertTrue(QuestPress().update(false, true, stop.left, stop.top, current, shown))

        val result = finishCalibration()
        val suggestion = checkNotNull(o.activation.suggestionCm)
        assertEquals("Apply $suggestion cm", result.tiles[row].value)
        val discard = result.tiles.last()
        assertEquals(Option.HAND_DISCARD, discard.action)
        assertEquals("Calibration", discard.title)
        assertEquals("Discard", discard.value)
        assertEquals(result.tiles.lastIndex, result.target(discard.left, discard.top))
        val reset = shown.copy(row = result.tiles.lastIndex)
        val suggested = reset.copy(page = result)
        assertFalse(reset.controllerAccepts(1, reset, reset.row, suggested))
        assertTrue(suggested.controllerAccepts(1, suggested, suggested.row, suggested))
        val press = QuestPress()
        assertFalse(press.update(true, false, discard.left, discard.top, suggested, suggested))
        assertFalse(press.update(false, true, discard.left, discard.top, reset, reset))
        assertEquals(idle.tile(Option.HAND_HEIGHT), result.tile(Option.HAND_HEIGHT))
        assertFalse(first.matches(result, row))
        assertFalse(shown.controllerAccepts(1, shown, row, shown.copy(page = result)))
        o.activation.cancel()
        assertEquals(idle.tiles, page(Section.HAND_TRACKING).tiles)
    }

    @Test
    fun singleTrackerOverridesOnlyThisSessionAndRejectsSwitches() {
        val xr = RuntimeEnvironment.getApplication().getSharedPreferences("xr-hand", 0)
        for (preferred in listOf(false, true)) for (left in listOf(false, true)) {
            xr.edit().putBoolean("leftHand", preferred).apply()
            val options = QuestOptions(o.s, xr)
            val before = page(Section.HAND_TRACKING, options)
            val reason = options.handTrackers(right = !left, left = left)
            val view = page(Section.HAND_TRACKING, options)
            val hand = view.tiles.single { it.action == Option.HAND }
            assertEquals(if (left) "Left only" else "Right only", hand.value)
            assertTrue(hand.warning)
            val missing = if (left) "Right" else "Left"
            assertTrue(hand.help.contains("$missing hand tracker unavailable"))
            assertEquals(if (preferred == left) null else hand.help, reason)
            // Even if the side stayed the same, the old HUD still offered a switch.
            val shown = PanelState(menu = true, page = before, leftHand = preferred)
            val current = shown.copy(page = view, leftHand = options.leftHand)
            assertFalse(QuestPress().update(false, true, hand.left, hand.top, current, shown))
            assertEquals(hand.help, options.switchHand())
            assertEquals(left, options.leftHand)
            assertEquals(view, page(Section.HAND_TRACKING, options))
            for (menu in listOf(false, true)) {
                val panel = PanelState(menu = menu, leftHand = options.leftHand)
                assertEquals(left, (panel.options(false) and (1 shl 23)) != 0)
            }
            assertEquals(preferred, xr.getBoolean("leftHand", !preferred))
            val next = QuestOptions(o.s, xr)
            assertNull(next.handTrackers(right = true, left = true))
            assertEquals(before, page(Section.HAND_TRACKING, next))
        }
    }

    @Test
    fun noTrackersShowUnavailableWithoutRewritingThePreference() {
        val xr = RuntimeEnvironment.getApplication().getSharedPreferences("xr-no-hands", 0)
        for (preferred in listOf(false, true)) {
            xr.edit().putBoolean("leftHand", preferred).apply()
            val options = QuestOptions(o.s, xr)
            val reason = options.handTrackers(right = false, left = false)
            val hand = page(Section.HAND_TRACKING, options).tiles.single { it.action == Option.HAND }
            assertEquals("Unavailable", hand.value)
            assertTrue(hand.warning)
            assertTrue(hand.help.contains("unavailable"))
            assertEquals(hand.help, reason)
            assertEquals(reason, options.switchHand())
            assertEquals(preferred, options.leftHand)
            assertEquals(preferred, xr.getBoolean("leftHand", !preferred))
        }
    }

    @Test
    fun onlyAnExplicitSwitchChangesTheSavedSideWhenBothTrackersExist() {
        val xr = RuntimeEnvironment.getApplication().getSharedPreferences("xr-both-hands", 0)
        xr.edit().clear().apply()
        val options = QuestOptions(o.s, xr)
        assertNull(options.handTrackers(right = true, left = true))
        assertFalse(xr.contains("leftHand"))
        options.switchHand()
        assertTrue(QuestOptions(o.s, xr).leftHand)
        val view = page(Section.HAND_TRACKING, options)
        val hand = view.tiles.single { it.action == Option.HAND }
        val panel = PanelState(menu = true, page = view, leftHand = options.leftHand)
        val press = QuestPress()
        assertFalse(press.update(true, false, hand.left, hand.top, panel, panel))
        // Tracking disappears mid-pinch. Reacquiring the pointer alone is not a selection.
        assertFalse(press.update(false, false, -1, -1, panel, null))
        assertFalse(press.update(false, false, hand.left, hand.top, panel, panel))
        assertTrue(options.leftHand)
        assertEquals("Left", hand.value)
        assertEquals("Right hand active", options.switchHand())
        assertFalse(QuestOptions(o.s, xr).leftHand)
    }

    @Test
    fun unreadableMenuChoicesFallBackWithoutOverwritingSavedValues() {
        prefs.edit().putString("band", "").putString("spectrumBand", "Z")
            .putInt("fit", -1).putInt("hold_frames", 3).apply()
        val settings = questSettings(prefs)
        assertEquals('R', settings.band)
        assertEquals(settings.band, QuestOptions(settings, prefs).spectrumBand)
        assertEquals(Settings.FIT, settings.fit)
        assertEquals(0, settings.holdFrames)
        assertEquals(3, prefs.getInt("hold_frames", 0))
    }

    @Test
    fun defaultsDoNotWriteOverThePilotsFirstChoice() {
        val settings = questSettings(prefs)
        assertEquals(InfoDetail.NONE, settings.infoDetail)
        assertEquals(0, settings.holdFrames)
        assertFalse(prefs.contains("info_detail"))
        assertFalse(prefs.contains("hold_frames"))
        settings.infoDetail = InfoDetail.FULL
        settings.vsync = true
        settings.fit = Settings.STRETCH
        val restored = questSettings(prefs)
        assertTrue(restored.vsync)
        assertEquals(InfoDetail.FULL, restored.infoDetail)
        assertEquals(Settings.STRETCH, restored.fit)
    }

    @Test
    fun liveStaticByDefaultWithEitherVsyncSetting() {
        val prefs = RuntimeEnvironment.getApplication().getSharedPreferences("dropout", 0)
        assertEquals(0, Settings(prefs).picture.holdFrames)
        for (vsync in listOf(false, true)) {
            prefs.edit().clear().putBoolean("quest_vsync_selectable", true).putBoolean("vsync", vsync).apply()
            val settings = questSettings(prefs)
            assertEquals(0, settings.picture.holdFrames)
            assertEquals(!vsync, settings.picture.strips)
            assertTrue(settings.picture.weakSignal)
            for (frames in listOf(1, 2, 0)) {
                settings.holdFrames = frames
                assertEquals(frames, questSettings(prefs).picture.holdFrames)
            }
        }
        for (old in listOf(true, false)) {
            prefs.edit().clear().putBoolean("hold_torn", old).apply()
            assertEquals(if (old) 2 else 0, questSettings(prefs).picture.holdFrames)
        }
    }

    @Test
    fun allTargetsAreReachableAndDoNotOverlap() {
        assertEquals(13, pinchTarget(true, 550, 65))
        assertEquals(11, pinchTarget(false, 550, 65))
        assertEquals(13, QuestFocus().target(true, 10, -1, -1, 256))
        assertEquals(InfoDetail.NONE, o.s.infoDetail)
        val titles = listOf("Channel", "Spectrum", "View", "Picture", "Signal", "DVR", "Hand tracking")
        for (section in Section.entries) {
            val p = page(section)
            assertEquals(Option.BACK, p.tiles.first().action)
            val tabs = p.tiles.filter { it.action == Option.TAB }
            assertEquals(titles, tabs.map { it.title })
            assertEquals(titles.indices.toList(), tabs.map { it.index })
            assertEquals(section.ordinal, tabs.single { it.selected }.index)
            assertEquals(60, tabs.first().left)
            assertEquals(1540, tabs.last().left + tabs.last().width)
            assertTrue(tabs.zipWithNext().all { (a, b) -> a.top == b.top && a.left + a.width < b.left })
            p.tiles.forEachIndexed { i, t ->
                assertTrue(t.left >= 0 && t.top >= 0 && t.left + t.width <= 1600 && t.top + t.height <= 900)
                for (x in listOf(t.left, t.left + t.width - 1)) for (y in listOf(t.top, t.top + t.height - 1))
                    assertEquals(i, p.target(x, y))
                assertEquals(i, QuestFocus().target(true, i, -1, 0, 256, p))
            }
        }
    }

    @Test
    fun hdZeroAndDigitalMarkersKeepUpstreamTuningRules() {
        o.s.hdzero = true
        assertEquals(12, o.channels.size)
        assertEquals("F4", o.channels.last().name)
        o.stepBand(1)
        assertEquals(8, o.channels.size)
        assertEquals('L', o.channels.first().band)
        o.s.spectrumSystem = ChannelSystem.HDZERO
        o.spectrumBand = 'R'
        val r = o.plan.markers.first { it.name == "R7" }
        assertTrue(o.selectSpot(o.plan.spot(r)))
        assertEquals("R7", o.bandChannel?.name)
        o.s.spectrumSystem = ChannelSystem.DJI
        assertFalse(o.selectSpot(o.plan.spot(o.plan.markers.first())))
        assertEquals("R7", o.bandChannel?.name)
        o.s.spectrumSystem = ChannelSystem.ANALOG
        val p = page(Section.SPECTRUM)
        val t = p.tiles.single { it.action == Option.GRAPH }
        // R1 is drawn at x=187 for the 5635–5955 MHz span.
        assertTrue(o.selectSpot(o.graphSpot(187, t, p)))
        assertEquals(5658, o.s.channelMhz)
        assertFalse(o.s.hdzero)
    }

    @Test
    fun refreshedSweepCannotRetargetAPinchToAnotherReceiver() {
        o.s.spectrumSystem = ChannelSystem.ANALOG
        o.spectrumBand = 'R'
        o.spectrum = Spectrum(5635.0, 1.0, FloatArray(321), emptyList())
        val first = page(Section.SPECTRUM)
        val graph = first.tile(Option.GRAPH)
        val before = PanelState(menu = true, page = first)
        val press = QuestPress()
        val y = graph.top + 40
        assertFalse(press.update(true, false, 187, y, before, before))
        val carrier = Carrier(5659.5, 17.0, 21f, SignalKind.HDZERO_NARROW)
        o.spectrum = Spectrum(5635.0, 1.0, FloatArray(321), listOf(carrier))
        val refreshed = page(Section.SPECTRUM)
        val current = before.copy(page = refreshed)
        val pressed = checkNotNull(press.pressedPage(current))
        assertTrue(press.update(false, true, 190, y, current, current))
        assertEquals(5658.0, o.graphSpot(press.startX, graph, pressed).mhz, 0.001)
        assertEquals(carrier.mhz, o.graphSpot(187, graph, refreshed).mhz, 0.001)
        assertEquals(refreshed, press.pressedPage(current))
        // The old graph is no longer actionable after a receiver disconnect.
        val offline = current.copy(page = refreshed.copy(graph = null))
        assertFalse(press.update(true, false, 187, y, current, current))
        assertFalse(press.update(true, false, 187, y, offline, current))
        assertFalse(press.update(false, true, 187, y, current, current))
    }

    @Test
    fun graphAndPeakButtonUseTheSameMeasuredCarrierOverAChannelMarker() {
        o.s.spectrumSystem = ChannelSystem.ANALOG
        o.spectrumBand = 'R'
        val carrier = Carrier(5659.5, 17.0, 21f, SignalKind.HDZERO_NARROW)
        o.spectrum = Spectrum(5635.0, 1.0, FloatArray(321), listOf(carrier))
        val spectrum = page(Section.SPECTRUM)
        val graph = spectrum.tile(Option.GRAPH)
        val peak = spectrum.peaks.single()
        assertEquals(carrier.kind, peak.kind)
        assertEquals(carrier.mhz, peak.mhz, 0.001)
        assertEquals(peak, o.graphSpot(187, graph, spectrum)) // R1 marker, within 5 MHz of the carrier.
        assertEquals(5635.0, o.graphSpot(graph.left, graph, spectrum).mhz, 0.001)
        assertEquals(5955.0, o.graphSpot(graph.left + graph.width - 1, graph, spectrum).mhz, 0.001)
        val view = page(Section.VIEW)
        assertNull(view.plan)
        assertNull(view.graph)
        assertTrue(view.peaks.isEmpty())
    }

    @Test
    fun numberPadAndDestructiveConfirmationUseDistinctTargets() {
        o.edit(Option.BITRATE)
        assertEquals(11, page(Section.DVR).tiles.count { it.action == Option.DIGIT })
        o.edit(Option.KEEP)
        val input = page(Section.DVR)
        assertEquals(10, input.tiles.count { it.action == Option.DIGIT })
        assertTrue(input.matches(page(Section.DVR), input.tiles.lastIndex))
        o.confirming = true
        val p = page(Section.DVR)
        assertEquals(listOf(Option.CANCEL, Option.ACCEPT), p.tiles.map { it.action })
        assertTrue(p.tiles.last().warning)
        assertFalse(p.matches(input, p.tiles.lastIndex))
        assertFalse(p.tiles.last().contains(input.tiles.last().left, input.tiles.last().top))
        o.edit(null)
        assertFalse(o.confirming)
    }

    private fun signal(st: RadioStatus? = null) =
        page(Section.SIGNAL, st = st)

    private fun OptionsPage.tile(action: Option) = tiles.single { it.action == action }

    private fun watch(msps: Int, fallback: Boolean = false) =
        RadioStatus.parse("""{"mode":"watch","usb3":${msps != 5},"watch_msps":$msps,"fallback":$fallback}""")

    @Test
    fun fixed20KeepsEitherPreferenceUntil40Returns() {
        for (saved in listOf(true, false)) {
            o.s.offsetTune = saved
            o.s.sampleRate = SampleRate.R20
            val page = signal()
            assertEquals("20 MS/s", page.tile(Option.SAMPLE).value)
            assertEquals("Needs 40 MS/s", page.tile(Option.OFFSET).value)
            assertFalse(page.tile(Option.OFFSET).selected)
            // The previous rate may still be in the last poll just after selecting 20.
            assertFalse(signal(watch(40)).tile(Option.OFFSET).selected)
            assertFalse(o.toggleOffset(null))
            assertEquals(saved, questSettings(prefs).offsetTune)

            o.s.sampleRate = SampleRate.R40
            val offset = signal().tile(Option.OFFSET)
            assertEquals(if (saved) "On" else "Off", offset.value)
            assertEquals(saved, offset.selected)
            assertTrue(o.toggleOffset(null))
            assertEquals(!saved, questSettings(prefs).offsetTune)
        }
    }

    @Test
    fun autoTracksTheWatchThroughFallbackAndRecovery() {
        o.s.sampleRate = SampleRate.AUTO
        o.s.offsetTune = true
        val fast = signal(watch(40))
        assertEquals("Auto · 40 MS/s", fast.tile(Option.SAMPLE).value)
        assertTrue(fast.tile(Option.OFFSET).selected)
        val slow = watch(20, fallback = true)
        val page = signal(slow)
        assertEquals("Auto · 20 MS/s", page.tile(Option.SAMPLE).value)
        assertEquals("Needs 40 MS/s", page.tile(Option.OFFSET).value)
        assertFalse(page.tile(Option.OFFSET).selected)
        assertFalse(fast.matches(page, fast.tiles.indexOf(fast.tile(Option.OFFSET))))
        assertFalse(o.toggleOffset(slow))
        assertEquals(SampleRate.AUTO, questSettings(prefs).sampleRate)
        assertTrue(questSettings(prefs).offsetTune)
        assertEquals(page.tiles, signal(watch(20)).tiles)
        assertEquals(fast, signal(watch(40)))
    }

    @Test
    fun autoDoesNotInventALiveRateOrReuseAnOldOne() {
        o.s.sampleRate = SampleRate.AUTO
        o.s.offsetTune = true
        val idle = RadioStatus.parse("""{"mode":"idle","watch_msps":20}""")
        for (st in listOf(null, idle, watch(0))) {
            val page = signal(st)
            assertEquals("Auto", page.tile(Option.SAMPLE).value)
            assertEquals("On at 40 MS/s", page.tile(Option.OFFSET).value)
            assertFalse(page.tile(Option.OFFSET).selected)
        }
        assertEquals("Auto · 20 MS/s", signal(watch(0, fallback = true)).tile(Option.SAMPLE).value)
        assertEquals("Auto · 5 MS/s", signal(watch(5)).tile(Option.SAMPLE).value)
    }

    @Test
    fun liveRateAndReceiverCanOverrideTheSelectedRate() {
        o.s.sampleRate = SampleRate.R40
        o.s.offsetTune = true
        val usb2 = signal(watch(5))
        assertEquals("40 → 5 MS/s", usb2.tile(Option.SAMPLE).value)
        assertEquals("Needs 40 MS/s", usb2.tile(Option.OFFSET).value)
        assertFalse(o.toggleOffset(watch(5)))
        val hd = RadioStatus.parse("""{"mode":"watch","kind":"hdzero","watch_msps":40}""")
        assertEquals("Analog only", signal(hd).tile(Option.OFFSET).value)
        assertFalse(o.toggleOffset(hd))
        assertTrue(o.s.offsetTune)
    }

    @Test
    fun signalPanelKeepsTheUsbChoiceSeparateFromSamplingAndGain() {
        o.s.sampleRate = SampleRate.R40
        assertEquals("Auto", page(Section.SIGNAL).tile(Option.USB_MODE).value)
        for (mode in UsbMode.entries) {
            o.s.usbMode = mode
            val restored = QuestOptions(questSettings(prefs))
            val signal = page(Section.SIGNAL, restored)
            assertEquals(mode.title, signal.tile(Option.USB_MODE).value)
            assertEquals("40 MS/s", signal.tile(Option.SAMPLE).value)
            val row = listOf(Option.GAIN, Option.DB, Option.USB_MODE).map { signal.tile(it) }
            assertTrue(row.zipWithNext().all { (a, b) -> a.left + a.width < b.left })
            assertTrue(row.all { it.top + it.height <= 625 })
            assertTrue(row.last().stepper)
        }
    }

    @Test
    fun developerControlsAreOptInAndReflectRunningChecks() {
        val signal = page(Section.SIGNAL)
        assertEquals(BuildConfig.QUEST_TOOLS, signal.tiles.any { it.action == Option.DEVELOPER })
        assertFalse(signal.tiles.any { it.action == Option.USB_CHECK })
        assertFalse(o.s.captureButton)
        o.developer = true
        val developer = page(Section.SIGNAL)
        if (!BuildConfig.QUEST_TOOLS) {
            // A capture preference from a developer build must leave Signal usable.
            o.s.captureButton = true
            assertEquals(signal.tiles, page(Section.SIGNAL).tiles)
            assertEquals(signal.tiles, developer.tiles)
            return
        }
        assertFalse(signal.matches(developer, firstControl))
        assertEquals("Start", developer.tile(Option.USB_CHECK).value)
        o.dev = DevState(capture = CaptureState.Saved("flight.zip", 2000000, true))
        assertTrue(page(Section.SIGNAL).caption.startsWith("flight.zip "))
        o.dev = DevState()
        assertEquals(5, o.seconds)
        o.stepLength(1)
        assertEquals(10, o.seconds)
        o.stepLength(1)
        assertEquals(2, o.seconds)
        o.usb = UsbCheckState.Measuring(40, 2)
        val first = page(Section.SIGNAL)
        assertTrue(first.tile(Option.USB_CHECK).value.endsWith("Stop"))
        assertTrue(first.caption.contains("Pass 1 of 2") && first.caption.contains("58 s left"))
        o.usb = UsbCheckState.Measuring(20, 0)
        val second = page(Section.SIGNAL)
        assertTrue(second.tile(Option.USB_CHECK).value.contains("20 MS/s"))
        assertTrue(second.caption.contains("Pass 2 of 2"))
        o.usb = UsbCheckState.Measuring(20, 61)
        assertTrue(page(Section.SIGNAL).caption.contains("Finishing"))
        o.usb = UsbCheckState.Saving
        assertTrue(page(Section.SIGNAL).caption.contains("Saving"))
        o.usb = UsbCheckState.Saved("Both rates passed", "report.txt")
        assertTrue(page(Section.SIGNAL).caption.startsWith("USB check complete"))
        val model = PanelState(capture = DevState().captureLabel())
        assertTrue(model.hudVisible(false))
        assertTrue(model.captureAt(302, 800))
        assertFalse(model.captureAt(800, 800))
        assertFalse(model.copy(menu = true).captureAt(302, 800))
        assertFalse(PanelState().captureAt(302, 800))
    }

    @Test
    fun repaintingOverOldContentMatchesFreshLayersAndClearsTheSpectrumPath() {
        val panel = QuestPanel()
        val reused = Bitmap.createBitmap(1600, 900, Bitmap.Config.ARGB_8888)
        val fresh = Bitmap.createBitmap(1600, 900, Bitmap.Config.ARGB_8888)
        val canvas = Canvas(reused)
        fun compare(state: PanelState) {
            val hover = if (state.page == null) 7 else firstControl
            panel.draw(canvas, state, 120f, hover = hover)
            fresh.eraseColor(Color.TRANSPARENT)
            QuestPanel().draw(Canvas(fresh), state, 120f, hover = hover)
            assertTrue(fresh.sameAs(reused))
        }
        fun spectrum(level: Float): PanelState {
            o.spectrum = Spectrum(5635.0, 1.0, FloatArray(321) { if (it == 100) Float.NaN else level }, emptyList())
            return PanelState(menu = true, page = page(Section.SPECTRUM))
        }
        reused.eraseColor(Color.MAGENTA)
        compare(spectrum(40f))
        compare(spectrum(5f))
        val quickMenu = PanelState(menu = true, values = quick, action = "Scan")
        compare(quickMenu)
        compare(quickMenu.copy(wide = true, recording = "REC  00:01"))
        compare(PanelState(flight = "R1    5658 MHz"))
        compare(PanelState())
    }

    @Test
    fun recorderAndControlsRemainLegible() {
        val panel = QuestPanel()
        val drawn = mutableListOf<Pair<String, Rect>>()
        val canvas = object : Canvas(Bitmap.createBitmap(1600, 900, Bitmap.Config.ARGB_8888)) {
            override fun drawText(text: String, x: Float, y: Float, paint: Paint) {
                val bounds = Rect()
                paint.getTextBounds(text, 0, text.length, bounds)
                val shift = if (paint.textAlign == Paint.Align.RIGHT) paint.measureText(text) else 0f
                bounds.offset((x - shift).toInt(), y.toInt())
                if (!bounds.isEmpty) drawn += text to bounds
                super.drawText(text, x, y, paint)
            }
        }
        val issues = mutableSetOf<String>()
        fun verify(state: PanelState, hz: Float, hover: Int = -1) {
            drawn.clear()
            panel.draw(canvas, state, hz, hover, showHint = true)
            val inset = if (state.menu || state.wide) 0 else 200
            val screen = Rect(inset, 0, 1600 - inset, 900)
            if (state.menu && drawn.none { (text, rect) -> rect.top < 110 && text.endsWith(rateLabel(hz)) })
                issues += "Missing display rate $hz"
            if (state.recording.isNotEmpty()) {
                val bounds = drawn.find { it.first == state.recording }?.second
                if (bounds == null) issues += "Missing ${state.recording}"
                else if (state.menu || state.flight.isEmpty()) {
                    val center = if (!state.menu) 800 else if (state.page == null) 825 else 816
                    assertEquals(center.toFloat(), bounds.exactCenterX(), 1f)
                    assertEquals(70f, bounds.exactCenterY(), 1f)
                }
            }
            for ((i, entry) in drawn.withIndex()) {
                val (text, rect) = entry
                if (!screen.contains(rect)) issues += "Clipped $text $rect"
                if ('…' in text) issues += "Shortened $text"
                for (j in 0 until i) if (Rect.intersects(rect, drawn[j].second))
                    issues += "$text $rect overlaps ${drawn[j]}"
                if (state.menu && state.page == null && text.endsWith(" Hz") && rect.top < 110 && rect.left < 1256)
                    issues += "Display over Vsync $text $rect"
            }
        }
        for (recording in listOf("", recordingTime(124000), recordingTime(3661000), "Saving clip")) {
            val live = PanelState(menu = true, values = quick, status = "LOCKED   NTSC", locked = true,
                recording = recording, action = "Scan", snr = "21 dB", fps = "60 fps")
            for (hz in listOf(120f, 119.8784f, 119.99999f)) {
                verify(live, hz)
                verify(live.copy(page = page(Section.DVR, recording = recording)), hz)
            }
            verify(live.copy(menu = false, flight = "R1    5658 MHz", capture = "Capture IQ"), 120f)
            verify(live.copy(menu = false, disconnected = true), 120f)
        }
        for (capture in listOf("", "Capture IQ")) {
            val saved = PanelState(notice = "Saved flight.mp4", capture = capture)
            verify(saved, 120f)
            val bounds = drawn.single { it.first == saved.notice }.second
            assertEquals(if (capture.isEmpty()) 800f else 907f, bounds.exactCenterX(), 1f)
            assertEquals(838.5f, bounds.exactCenterY(), 1f)
        }
        fun verifyHelp(page: OptionsPage) {
            val grid = page.section == Section.VIEW || page.section == Section.HAND_TRACKING
            for ((hover, tile) in page.tiles.withIndex()) {
                verify(PanelState(menu = true, page = page, locked = true,
                    status = "LOCKED   HDZero 540p90 crop"), 120f, hover)
                if (grid) {
                    val help = tile.help.ifEmpty { page.description }
                    assertTrue(help, drawn.any { it.first == help })
                }
            }
            assertTrue(drawn.any { it.first == "Settings" && it.second.top < 110 })
            for (tile in page.tiles) {
                if (!grid && tile.action != Option.TAB) continue
                val bounds = Rect(tile.left, tile.top, tile.left + tile.width, tile.top + tile.height)
                for (text in listOf(tile.title, tile.value)) {
                    if (text.isNotEmpty() && drawn.none { it.first == text && bounds.contains(it.second) })
                        issues += "Missing or clipped $text in $bounds"
                }
            }
        }
        for (tab in Section.entries) verifyHelp(page(tab))
        o.handTrackers(right = false, left = false)
        val longValues = quick.toMutableList()
        longValues[5] = rateLabel(119.99999f)
        longValues[7] = "Recovering"
        o.section = Section.VIEW
        verifyHelp(checkNotNull(o.page(null, 50, longValues, "", "", "")))
        verifyHelp(page(Section.HAND_TRACKING))
        o.activation.start(1000)
        verifyHelp(page(Section.HAND_TRACKING, now = 1000))
        val result = finishCalibration()
        verifyHelp(result)
        assertTrue(drawn.any { it.first == result.caption })
        o.activation.cancel()
        o.developer = true
        verifyHelp(page(Section.SIGNAL))
        if (BuildConfig.QUEST_TOOLS) {
            val advice = RuntimeEnvironment.getApplication().getString(R.string.usb_check_neither)
            val verdict = "40 MS/s: too slow, 34% of the blocks had old data. " +
                "20 MS/s: too slow, 7% of the blocks had old data. $advice"
            o.usb = UsbCheckState.Saved(verdict, "results.txt")
            val signal = page(Section.SIGNAL)
            val usb = signal.tiles.indexOfFirst { it.action == Option.USB_CHECK }
            val idle = PanelState(menu = true, page = signal, row = usb, action = "Scan")
            val busy = idle.copy(checkingUsb = true)
            for (key in listOf(4, 8)) {
                assertFalse(busy.controllerAccepts(key, busy, usb, idle))
                assertFalse(idle.controllerAccepts(key, busy, usb, idle))
                assertTrue(idle.controllerAccepts(key, idle, usb, idle))
            }
            verify(PanelState(menu = true, page = signal), 120f, usb)
            assertEquals(verdict, drawn.filter { it.second.top >= 780 }.joinToString(" ") { it.first })
            verify(idle.copy(page = signal.copy(caption = "Failed    ·    App logs")), 120f, usb)
            assertTrue(drawn.any { it.first.contains("App logs") && it.first.startsWith("Failed") })
        }
        assertTrue(issues.joinToString("\n"), issues.isEmpty())
    }

    @Test
    fun renderSettings() {
        val panel = QuestPanel()
        val bitmap = Bitmap.createBitmap(1600, 900, Bitmap.Config.ARGB_8888)
        val canvas = Canvas(bitmap)
        val dir = File(System.getProperty("fpvdroid.shots") ?: "build/menu-shots")
        dir.mkdirs()
        o.s.channelMhz = 5658
        o.clips = DvrClips(3, 940_000_000L, 360_000L)
        o.free = 15_000_000_000L
        o.spectrum = Spectrum(5635.0, 1.0,
            FloatArray(321) { 4f + (20 - kotlin.math.abs(it - 23)).coerceAtLeast(0) * 2 },
            listOf(Carrier(5658.0, 16.0, 35f)), 5790.0, sweeps = 2)
        for (tab in Section.entries) {
            val recording = if (tab == Section.DVR) recordingTime(124000) else ""
            val p = if (tab == Section.SIGNAL) signal(watch(20, fallback = true)) else page(tab, recording = recording)
            panel.draw(canvas, PanelState(menu = true, page = p, recording = recording,
                locked = true, status = "LOCKED   NTSC"), 120f, firstControl)
            assertEquals(255, Color.alpha(bitmap.getPixel(840, 345)))
            dir.resolve("quest-" + tab.name + ".png").outputStream().use {
                bitmap.compress(Bitmap.CompressFormat.PNG, 100, it)
            }
        }
        val saving = PanelState(menu = true, values = quick, recording = "Saving clip",
            locked = true, status = "LOCKED   NTSC", action = "Scan")
        for (settings in listOf(false, true)) {
            val p = if (settings) page(Section.DVR, recording = saving.recording) else null
            panel.draw(canvas, saving.copy(page = p), 120f, p?.tiles?.indexOfFirst { it.action == Option.RECORD } ?: 9)
            val name = if (settings) "quest-DVR-saving.png" else "quest-saving.png"
            dir.resolve(name).outputStream().use { bitmap.compress(Bitmap.CompressFormat.PNG, 100, it) }
        }
        if (BuildConfig.QUEST_TOOLS) {
            o.developer = true
            panel.draw(canvas, PanelState(menu = true, page = page(Section.SIGNAL)), 120f, firstControl)
            dir.resolve("quest-developer.png").outputStream().use { bitmap.compress(Bitmap.CompressFormat.PNG, 100, it) }
            o.usb = UsbCheckState.Measuring(20, 8)
            panel.draw(canvas, PanelState(menu = true, page = page(Section.SIGNAL)), 120f, firstControl)
            dir.resolve("quest-usb.png").outputStream().use { bitmap.compress(Bitmap.CompressFormat.PNG, 100, it) }
        }
        panel.draw(canvas, PanelState(flight = "R1    5658 MHz"), 120f)
        assertTrue(Color.alpha(bitmap.getPixel(801, 49)) > 0)
        assertEquals(0, Color.alpha(bitmap.getPixel(801, 450)))
        panel.draw(canvas, PanelState(stalled = true, capture = "Capture IQ", recording = recordingTime(12000)),
            120f, showHint = true)
        assertTrue(Color.alpha(bitmap.getPixel(800, 831)) > 0)
        assertEquals(0, Color.alpha(bitmap.getPixel(800, 450)))
        dir.resolve("quest-stalled.png").outputStream().use { bitmap.compress(Bitmap.CompressFormat.PNG, 100, it) }
    }
}
