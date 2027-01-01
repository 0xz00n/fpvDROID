package com.fpvdroid.app

import android.content.SharedPreferences
import org.junit.Assert.*
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment
import org.robolectric.annotation.Config

/** The settings page and the calls it makes on the radio, with [FakeEngine] in place of the receiver. */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35])
class QuestTuningTest {
    private lateinit var settings: SharedPreferences
    private lateinit var xr: SharedPreferences
    private lateinit var o: QuestOptions
    private val tuning get() = o.tuning

    @Before
    fun setup() {
        val app = RuntimeEnvironment.getApplication()
        settings = app.getSharedPreferences("tuning-test", 0)
        xr = app.getSharedPreferences("tuning-test-xr", 0)
        settings.edit().clear().apply()
        xr.edit().clear().apply()
        o = QuestOptions(questSettings(settings), xr)
    }

    private fun page(tab: Section, status: RadioStatus? = null): OptionsPage {
        o.section = tab
        return o.page(status, 1000, List(8) { "" }, "", "", "")!!
    }

    private fun OptionsPage.tile(action: Option) = tiles.single { it.action == action }

    @Test
    fun prepareOnlyKnownAnalogFieldsWithVsync() {
        o.s.vsync = true
        o.s.hdzero = false
        assertTrue(tuning.picture.prepareAnalog)
        assertFalse(tuning.picture.strips)
        assertTrue(tuning.beginScan(RecordState.Off))
        assertFalse(tuning.picture.prepareAnalog)
        tuning.cancelScan()
        o.s.hdzero = true
        assertFalse(tuning.picture.prepareAnalog)
        o.s.hdzero = false
        o.s.vsync = false
        assertFalse(tuning.picture.prepareAnalog)
        assertTrue(tuning.picture.strips)
    }

    private fun scan(mode: String = "watch", hz: Double = 5769.2e6, pilots: String = """
        {"mhz":5769.2,"name":"R4","snr":31},
        {"mhz":5760.4,"name":"F2","snr":12},
        {"mhz":5760,"kind":"hdzero","name":"F2","snr":42}
    """) = RadioStatus.parse("""{"mode":"$mode","watch_hz":$hz,"pilots":[$pilots]}""")

    @Test
    fun liveVideoFrequencyIsSeparateFromTheAdapterCenter() {
        fun status(centre: Long, hz: Long = 5658000000L, mode: String = "watch") =
            RadioStatus.parse("""{"mode":"$mode","centre_hz":$centre,"watch_hz":$hz}""")
        assertEquals("USB 3   /   Video 5658 MHz   /   RF center 5660 MHz",
            receiverLine(false, status(5660000000L)))
        assertEquals("USB 3   /   Video 5658 MHz   /   RF center 5665 MHz",
            receiverLine(false, status(5665000000L)))
        assertEquals("USB 3   /   Video 5769.2 MHz", receiverLine(false, scan()))
        assertEquals("USB 3   /   Video 5760 MHz", receiverLine(false, status(5760000000L, 5760000000L)))
        assertEquals("USB 2   /   Limited bandwidth   /   Video 5658 MHz",
            receiverLine(true, status(5660000000L)))
        assertEquals("USB 3", receiverLine(false, status(5660000000L, mode = "scan")))
        assertEquals("USB 3", receiverLine(false, status(5660000000L, 0)))
        assertEquals("USB 3", receiverLine(false, null))
    }

    @Test
    fun unpickedResultsUseTheFirstStrongestMatchingPilotInsideTheChannel() {
        o.s.channelMhz = 5769
        assertTrue(tuning.beginScan(RecordState.Off))
        assertTrue(tuning.finishScan(scan(mode = "idle", pilots = """
            {"mhz":5769.1,"snr":12},{"mhz":5769.4,"snr":31},{"mhz":5769.2,"snr":31},
            {"mhz":5773,"snr":42},{"mhz":5769,"kind":"hdzero","snr":48}
        """)))
        o.results = true
        fun selected() = page(Section.CHANNEL).tiles.single { it.action == Option.RESULT && it.selected }.index
        assertEquals(5769.4e6, tuning.watchHz, 0.001)
        assertEquals(1, selected())
        o.s.hdzero = true
        assertEquals(5769e6, tuning.watchHz, 0.001)
        assertEquals(4, selected())
        o.s.hdzero = false
        assertTrue(tuning.selectResult(0))
        assertEquals(0, selected())
    }

    @Test
    fun scanTilesDistinguishTwoCarriersThatRoundToTheSameChannel() {
        assertTrue(tuning.beginScan(RecordState.Off))
        assertTrue(tuning.finishScan(scan(pilots = """
            {"mhz":5769.2,"snr":31},{"mhz":5769.4,"snr":22}
        """)))
        o.results = true
        val tiles = page(Section.CHANNEL).tiles.filter { it.action == Option.RESULT }
        assertEquals(2, tiles.size)
        assertTrue(tiles[0].title.endsWith("5769.2 MHz"))
        assertTrue(tiles[1].title.endsWith("5769.4 MHz"))
        assertTrue(tiles[1].help.contains("5769.4 MHz"))
        assertTrue(tuning.selectResult(tiles[1].index))
        assertEquals(5769.4e6, tuning.watchHz, 0.001)
        assertEquals(5769, o.s.channelMhz)
    }

    @Test
    fun reusedBandsAndResultLabelsFollowThePreferredBandAndNewScans() {
        o.s.spectrumSystem = ChannelSystem.ANALOG
        o.s.band = 'R'
        val race = o.channels
        val plan = o.plan
        assertSame(race, o.channels)
        assertSame(plan, o.plan)
        assertTrue(tuning.beginScan(RecordState.Off))
        assertTrue(tuning.finishScan(scan(mode = "idle", pilots = """{"mhz":5880,"snr":19}""")))
        o.results = true
        fun title() = page(Section.CHANNEL).tile(Option.RESULT).title
        assertEquals("R7   5880 MHz", title())
        o.s.band = 'F'
        assertEquals("F8   5880 MHz", title())
        assertEquals(Channels.of('F'), o.channels)
        assertEquals(Plans.analog('F'), o.plan)
        o.s.band = 'R'
        assertSame(race, o.channels)
        assertSame(plan, o.plan)
        assertEquals("R7   5880 MHz", title())
        assertTrue(tuning.beginScan(RecordState.Off))
        assertTrue(tuning.finishScan(scan(mode = "idle", pilots = """{"mhz":5658,"snr":21}""")))
        assertEquals("R1   5658 MHz", title())
    }

    @Test
    fun reselectingR1KeepsTheClipButChangingReceiverAtR1Retunes() {
        val engine = FakeEngine()
        engine.open(1)
        assertTrue(o.selectChannel(0))
        engine.watch(5658e6, fresh = true, hdzero = false)
        engine.locked = true
        engine.clipDone = {}

        assertTrue(o.selectChannel(0))
        tuning.tune(engine, force = false) { fail("Reset DVR on the active channel") }
        assertEquals(1, engine.count("watch"))
        assertFalse(engine.clipStopped)

        o.browse(Option.SYSTEM, 1)
        assertTrue(o.selectChannel(0))
        var resets = 0
        tuning.tune(engine, force = false) { resets++ }
        assertEquals(1, resets)
        assertEquals(2, engine.count("watch"))
        assertEquals(listOf(5658e6, true, "hdzero"), engine.last("watch")!!.args)
        assertTrue(engine.clipStopped)

        assertTrue(o.selectChannel(0))
        tuning.tune(engine, force = false) { fail("Restarted HDZero on the same channel") }
        assertEquals(2, engine.count("watch"))
    }

    @Test
    fun scanResultUsesTheMeasuredFrequencyEvenWhenBothChoicesShowR4() {
        val engine = FakeEngine()
        engine.open(1)
        assertTrue(tuning.beginScan(RecordState.Off))
        assertTrue(tuning.finishScan(scan(pilots = """
            {"mhz":5769.2,"snr":31},{"mhz":5769.4,"snr":22}
        """)))
        engine.watch(5769.2e6, fresh = true, hdzero = false)
        engine.clipDone = {}
        assertTrue(tuning.selectResult(0))
        tuning.tune(engine, force = false) { fail("Reset DVR on the same scan result") }
        assertEquals(1, engine.count("watch"))
        assertFalse(engine.clipStopped)

        // Switch away and back before the next activity poll.
        for (index in listOf(1, 0)) {
            assertTrue(tuning.selectResult(index))
            tuning.tune(engine, force = false) {}
        }
        assertEquals(listOf(5769.2e6, 5769.4e6, 5769.2e6), engine.calls("watch").map { it.args.first() })
    }

    @Test
    fun channelSelectionLeavesScanEvenIfThePreviousWatchMatches() {
        val engine = FakeEngine()
        engine.open(1)
        engine.watch(5658e6, fresh = true, hdzero = false)
        assertTrue(tuning.beginScan(RecordState.Off))
        engine.scan(5658e6, false)
        assertTrue(o.selectChannel(0))
        tuning.tune(engine, force = false) {}
        assertFalse(tuning.scanning)
        assertEquals("watch", engine.mode)
        assertEquals(2, engine.count("watch"))

        // The radio can also finish first. The next poll must not apply that scan again.
        assertTrue(tuning.beginScan(RecordState.Off))
        engine.scan(5658e6, false)
        engine.finishScan(listOf(FakeEngine.Pilot(5658.0, "R1", 31.0)))
        assertTrue(o.selectChannel(0))
        tuning.tune(engine, force = false) { fail("Restarted the radio's matching pick") }
        assertFalse(tuning.scanning)
        assertFalse(tuning.finishScan(RadioStatus.parse(engine.status())))
        assertEquals(2, engine.count("watch"))
    }

    @Test
    fun forcedTuneOrMissingActiveWatchStillStartsAFreshWatch() {
        val engine = FakeEngine()
        engine.open(1)
        assertTrue(o.selectChannel(0))
        engine.watch(5658e6, fresh = true, hdzero = false)
        var resets = 0
        tuning.tune(engine, force = true) { resets++ }
        assertEquals(0, engine.count("status"))
        engine.idle() // status retains the last frequency
        tuning.tune(engine, force = false) { resets++ }
        assertEquals("watch", engine.mode)
        engine.rawStatus.addLast("{")
        tuning.tune(engine, force = false) { resets++ }
        assertEquals(3, resets)
        assertEquals(4, engine.count("watch"))
        assertEquals(listOf(5658e6, true), engine.last("watch")!!.args)
    }

    @Test
    fun rateChangesBeforeFirstPollRetuneOncePerChangeWithoutEndingTheClip() {
        val engine = FakeEngine()
        o.s.channelMhz = 5769
        o.s.offsetTune = true
        o.s.sampleRate = SampleRate.R20
        engine.open(1)
        tuning.applySignal(engine)
        assertEquals(0, engine.count("watch"))
        engine.watch(tuning.watchHz, fresh = true, hdzero = false)
        engine.clipDone = {}
        var retunes = 0
        for (rate in listOf(SampleRate.AUTO, SampleRate.R20, SampleRate.AUTO)) {
            o.s.sampleRate = rate
            tuning.applySignal(engine) { retunes++ }
            assertEquals(listOf(rate.rateSel, rate.fallsBack), engine.last("setWatchRate")!!.args)
            assertEquals(listOf(5769e6, false), engine.last("watch")!!.args)
        }
        tuning.applySignal(engine) { fail("Unchanged settings restarted the watch") }
        assertEquals(3, retunes)
        assertEquals(4, engine.count("watch"))
        assertFalse(engine.clipStopped)
        assertTrue(Settings(settings).offsetTune)
        assertEquals(SampleRate.AUTO, Settings(settings).sampleRate)
    }

    @Test
    fun rateChangeAcrossScanCompletionKeepsTheNativePickUntilPoll() {
        val engine = FakeEngine()
        engine.open(1)
        assertTrue(tuning.beginScan(RecordState.Off))
        engine.scan(0.0, false)
        o.s.sampleRate = SampleRate.R20
        tuning.applySignal(engine) { fail("Interrupted scan") }
        engine.finishScan(listOf(FakeEngine.Pilot(5769.2, "R4", 31.0)))
        o.s.sampleRate = SampleRate.AUTO
        tuning.applySignal(engine) {}
        assertEquals(1, engine.count("watch"))
        assertEquals(listOf(5769.2e6, false), engine.last("watch")!!.args)
        assertTrue(tuning.finishScan(RadioStatus.parse(engine.status())))
        assertEquals(5769.2e6, tuning.watchHz, 0.001)
    }

    @Test
    fun offGridWatchKeepsItsOwnFrequencyEvenWhenThePilotIsNamedR1() {
        assertTrue(tuning.beginScan(RecordState.Off))
        assertTrue(tuning.finishScan(scan(hz = 5653e6, pilots = """{"mhz":5653,"name":"R1","snr":30}""")))
        assertEquals(5653, Settings(settings).channelMhz)
        assertEquals(5653e6, tuning.watchHz, 0.001)
        assertNull(o.bandChannel)
        assertFalse(page(Section.CHANNEL).tiles.any { it.action == Option.CHANNEL && it.selected })
        o.results = true
        val result = page(Section.CHANNEL).tile(Option.RESULT)
        assertFalse(result.title.contains("R1"))
        assertTrue(tuning.selectResult(result.index))
        assertEquals(5653e6, QuestTuning(Settings(settings)).watchHz, 0.001)
    }

    @Test
    fun chosenOffsetsSurviveResumeAndRetuningUntilTheNextScan() {
        assertTrue(tuning.beginScan(RecordState.Ready(VideoStd.NTSC)))
        assertTrue(tuning.finishScan(scan()))
        assertEquals(5769, Settings(settings).channelMhz)
        assertEquals(5769.2e6, tuning.watchHz, 0.001)
        tuning.cancelScan() // onStop / link down
        assertEquals(5769.2e6, tuning.watchHz, 0.001)
        o.quickChannel(1, 1)
        assertEquals(5806e6, tuning.watchHz, 0.001)
        o.quickChannel(1, -1)
        assertEquals(5769.2e6, tuning.watchHz, 0.001)
        o.browse(Option.BAND, 1)
        assertTrue(o.selectChannel(1)) // F2, analog despite a stronger HDZero pilot
        assertEquals(5760.4e6, tuning.watchHz, 0.001)
        assertTrue(tuning.selectResult(2))
        assertTrue(o.s.hdzero)
        assertEquals(5760e6, tuning.watchHz, 0.001)
        assertTrue(tuning.selectResult(1))
        assertFalse(o.s.hdzero)
        tuning.cancelScan()
        assertEquals(5760.4e6, tuning.watchHz, 0.001)
        assertEquals(5760e6, QuestTuning(Settings(settings)).watchHz, 0.001)
    }

    @Test
    fun systemSwitchKeepsEachReceiversFrequencyOnTheSameChannel() {
        assertTrue(tuning.beginScan(RecordState.Off))
        assertTrue(tuning.finishScan(scan(hz = 5769.2e6, pilots = """
            {"mhz":5769.2,"snr":12},{"mhz":5769.4,"snr":31},{"mhz":5769,"kind":"hdzero","snr":32}
        """)))
        o.quickChannel(2, 1)
        assertTrue(o.s.hdzero)
        assertEquals(5769e6, tuning.watchHz, 0.001)
        o.quickChannel(2, -1)
        assertFalse(o.s.hdzero)
        assertEquals(5769.2e6, tuning.watchHz, 0.001)
    }

    @Test
    fun newScanCannotRepublishOldResultsOrReuseAnObsoleteOffset() {
        assertTrue(tuning.beginScan(RecordState.Off))
        assertTrue(tuning.finishScan(scan()))
        o.results = true
        assertEquals(3, page(Section.CHANNEL).tiles.count { it.action == Option.RESULT })
        assertTrue(tuning.beginScan(RecordState.Off))
        val early = scan(mode = "scan")
        assertFalse(tuning.finishScan(early))
        assertTrue(tuning.scanning)
        assertFalse(page(Section.CHANNEL, early).tiles.any { it.action == Option.RESULT })
        assertFalse(tuning.selectResult(0))
        assertTrue(tuning.finishScan(scan(hz = 5769e6, pilots = "")))
        assertEquals(5769e6, tuning.watchHz, 0.001)
        assertTrue(tuning.pilots.isEmpty())
        assertTrue(tuning.beginScan(RecordState.Off))
        tuning.cancelScan()
        assertFalse(tuning.finishScan(scan()))
        assertEquals(5769e6, tuning.watchHz, 0.001)
    }

    @Test
    fun scanGateRefusesRecordingSavingAndDuplicateRequestsWithoutLosingTheWatch() {
        assertTrue(tuning.beginScan(RecordState.Off))
        assertFalse(tuning.beginScan(RecordState.Off))
        assertTrue(tuning.finishScan(scan()))
        for (state in listOf(RecordState.Recording(VideoStd.NTSC, 0L), RecordState.Saving(VideoStd.NTSC))) {
            assertFalse(tuning.beginScan(state))
            assertFalse(tuning.scanning)
            assertEquals(3, tuning.pilots.size)
            assertEquals(5769.2e6, tuning.watchHz, 0.001)
        }
    }

    @Test
    fun settingsBrowseWithoutChangingTheFeedWhileQuickControlsStillTune() {
        o.s.channelMhz = 5658
        val analog = page(Section.CHANNEL)
        val first = analog.tiles.indexOfFirst { it.action == Option.CHANNEL }
        val before = o.s.all()
        o.browse(Option.SYSTEM, 1)
        val hd = page(Section.CHANNEL)
        assertEquals("HDZero", hd.tile(Option.SYSTEM).value)
        assertFalse(analog.matches(hd, first)) // R1 in both grids, different receiver
        o.browse(Option.BAND, 1)
        assertEquals("Lowband", page(Section.CHANNEL).tile(Option.BAND).value)
        assertEquals(before, Settings(settings).all())
        assertEquals(5658e6, tuning.watchHz, 0.001)
        o.section = null
        assertEquals("Raceband", page(Section.CHANNEL).tile(Option.BAND).value)
        o.browse(Option.SYSTEM, 1)
        o.browse(Option.BAND, 1)
        assertTrue(o.selectChannel(1))
        assertEquals(5399, Settings(settings).channelMhz)
        assertTrue(o.s.hdzero)
        o.section = null
        o.quickChannel(0, 1)
        assertEquals(5695, o.s.channelMhz)
        o.quickChannel(2, 1)
        assertFalse(o.s.hdzero)
        o.quickChannel(0, 1)
        assertEquals(5760, o.s.channelMhz)
    }

    @Test
    fun spectrumPressCannotFollowAChangeOfBandOrSystem() {
        o.s.spectrumSystem = ChannelSystem.ANALOG
        o.spectrumBand = 'R'
        val race = page(Section.SPECTRUM)
        val graph = race.tile(Option.GRAPH)
        val x = graph.left + graph.width / 2
        val y = graph.top + graph.height / 2
        val shown = PanelState(menu = true, page = race)
        val press = QuestPress()
        assertFalse(press.update(true, false, x, y, shown, shown))

        o.spectrumBand = 'L'
        val low = page(Section.SPECTRUM)
        assertEquals(graph, low.tile(Option.GRAPH))
        assertNotEquals(o.graphSpot(x, graph, race).mhz, o.graphSpot(x, graph, low).mhz, 1.0)
        val changed = shown.copy(page = low)
        assertFalse(press.update(false, true, x, y, changed, changed))
        assertFalse(shown.sameControl(changed, x, y))  // change while the UI callback was queued

        o.spectrumBand = 'R'
        o.s.spectrumSystem = ChannelSystem.HDZERO
        val hd = page(Section.SPECTRUM)
        assertEquals(race.plan?.span, hd.plan?.span)
        assertFalse(shown.sameControl(shown.copy(page = hd), x, y))
        assertTrue(shown.sameControl(shown.copy(page = race.copy(caption = "Sweeping")), x, y))
    }

    @Test
    fun spectrumBandPersistsSeparatelyFromTheWatchAndChannelBrowser() {
        o.s.channelMhz = 5658
        o.section = Section.SPECTRUM
        o.stepPlan(Option.SPAN, -1)
        assertEquals(Plans.LOW_SPAN, o.plan.span)
        o.section = Section.CHANNEL
        o.browse(Option.BAND, 1)
        o.section = Section.SPECTRUM
        assertEquals('L', o.spectrumBand)
        val reopened = QuestOptions(questSettings(settings), xr)
        assertEquals('L', reopened.spectrumBand)
        assertEquals('R', reopened.s.band)
        assertEquals(5658, reopened.s.channelMhz)
        reopened.s.spectrumSystem = ChannelSystem.HDZERO
        reopened.stepPlan(Option.SPAN, 1)
        assertEquals('R', QuestOptions(questSettings(settings), xr).spectrumBand)
    }

    @Test
    fun pacingIsOptInAndUsesTheActiveRateWithoutChangingVsyncOrRefresh() {
        val engine = FakeEngine()
        xr.edit().putFloat("rate", 120f).apply()
        val off = page(Section.PICTURE)
        val tile = off.tile(Option.FRAME_PACING)
        assertEquals("Off", tile.value)
        assertFalse(tile.selected)
        assertFalse(tile.stepper)
        assertTrue(tile.help.contains("one refresh"))
        assertFalse(o.s.framePacing)
        tuning.toggleFramePacing(engine)
        val saved = page(Section.PICTURE)
        assertFalse(off.matches(saved, off.target(tile.left, tile.top)))
        assertTrue(saved.tile(Option.FRAME_PACING).value.contains("Needs Vsync"))
        assertTrue(o.s.picture.strips)
        assertEquals(false, engine.last("setFramePacing")!!.args.single())

        o.s.vsync = true
        o = QuestOptions(questSettings(settings), xr)
        assertTrue(o.s.framePacing)
        for (hz in listOf(0f, 90f, 120f, 100f, 144f, 120f)) {
            tuning.displayHz = hz
            tuning.applyFramePacing(engine)
            val current = page(Section.PICTURE, watchVideo()).tile(Option.FRAME_PACING)
            assertEquals(hz == 120f, engine.last("setFramePacing")!!.args.single())
            assertEquals(hz == 120f, current.selected)
            if (!current.selected) assertTrue(current.value.contains("Needs 120 Hz"))
        }
        tuning.toggleFramePacing(engine)
        assertEquals(false, engine.last("setFramePacing")!!.args.single())
        assertTrue(o.s.vsync)
        tuning.toggleFramePacing(engine)
        assertEquals(true, engine.last("setFramePacing")!!.args.single())
        o.s.vsync = false
        tuning.applyFramePacing(engine)
        assertEquals(false, engine.last("setFramePacing")!!.args.single())
        assertTrue(o.s.framePacing)
        tuning.toggleFramePacing(engine)
        assertFalse(questSettings(settings).framePacing)
        assertFalse(o.s.vsync)
        assertEquals(120f, xr.getFloat("rate", 0f), 0f)
        assertEquals(0, engine.count("setDisplayRefresh"))
        assertEquals(0, engine.count("setPicture"))
        assertEquals(0, engine.count("watch"))
    }

    private fun watchVideo(std: String = "NTSC", locked: Boolean = true, mode: String = "watch") =
        RadioStatus.parse("""{"mode":"$mode","video":{"std":"$std","locked":$locked}}""")

    @Test
    fun framePacingShowsWhenTheLiveSignalCannotUseIt() {
        o.s.vsync = true
        o.s.framePacing = true
        tuning.displayHz = 120f
        fun pacing(status: RadioStatus?) = page(Section.PICTURE, status).tile(Option.FRAME_PACING)
        for (status in listOf(null, watchVideo("PAL"), watchVideo(locked = false), watchVideo(mode = "test"))) {
            val pending = pacing(status)
            assertFalse(pending.selected)
            assertEquals("On · Needs NTSC", pending.value)
            assertTrue(pacing(watchVideo()).selected)
            assertTrue(questSettings(settings).framePacing)
        }
        o.s.framePacing = false
        assertEquals("Off", pacing(watchVideo("PAL")).value)
    }

    @Test
    fun pacingFollowsTheTunedSystemAcrossScansSwitchesAndReopens() {
        val engine = FakeEngine()
        engine.open(1)
        o.s.vsync = true
        o.s.framePacing = true
        tuning.displayHz = 120f
        assertTrue(o.selectChannel(0))
        tuning.tune(engine, force = true) {}
        o.browse(Option.SYSTEM, 1)
        assertTrue(page(Section.PICTURE, watchVideo()).tile(Option.FRAME_PACING).selected)
        o.quickChannel(2, 1)
        tuning.tune(engine, force = false) {}
        assertTrue(page(Section.PICTURE).tile(Option.FRAME_PACING).value.contains("Analog only"))
        o.quickChannel(2, 1)
        tuning.tune(engine, force = false) {}
        assertTrue(tuning.beginScan(RecordState.Off))
        tuning.applyFramePacing(engine)
        assertTrue(tuning.finishScan(scan()))
        tuning.applyFramePacing(engine)
        engine.close()
        engine.open(2)
        tuning.tune(engine, force = true) {}
        assertEquals(listOf(true, false, true, false, true, true),
            engine.calls("setFramePacing").map { it.args.single() })
        assertTrue(questSettings(settings).framePacing)
    }

    @Test
    fun dependentTogglesExplainInactiveChoicesAndKeepPreferences() {
        o.s.comb = false
        o.s.osd = false
        val noise = page(Section.PICTURE).tile(Option.NOISE)
        val record = page(Section.DVR).tile(Option.RECORD_OSD)
        assertEquals("Needs comb", noise.value)
        assertEquals("Needs OSD", record.value)
        assertFalse(noise.selected)
        assertFalse(record.selected)
        assertTrue(record.help.contains("Picture"))
        assertTrue(page(Section.PICTURE).tile(Option.OSD).help.contains("recordings"))
        o.s.comb = true
        o.s.osd = true
        assertTrue(page(Section.PICTURE).tile(Option.NOISE).selected)
        assertTrue(page(Section.DVR).tile(Option.RECORD_OSD).selected)
        o.s.noiseFilter = false
        o.s.dvrOsd = false
        assertEquals("Off", page(Section.PICTURE).tile(Option.NOISE).value)
        assertEquals("Off", page(Section.DVR).tile(Option.RECORD_OSD).value)
    }
}
