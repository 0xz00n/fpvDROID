package com.fpvdroid.app

import android.content.SharedPreferences
import kotlin.math.abs
import kotlin.math.roundToInt

/** The settings tabs in the order shown above the controls. */
internal enum class Section(val title: String) {
    CHANNEL("Channel"), SPECTRUM("Spectrum"), VIEW("View"), PICTURE("Picture"),
    SIGNAL("Signal"), DVR("DVR"), HAND_TRACKING("Hand tracking")
}

/** What selecting a [Tile] does. Several tiles can share an action, e.g. the channels of a band. */
internal enum class Option {
    BACK, TAB, BAND, SYSTEM, SCAN, CHANNEL, RESULT, RESULTS, PLAN, SPAN, SWEEP, GRAPH, PEAK,
    ASPECT, FIT, ZOOM, INFO, BRIGHTNESS, SIZE, RATE, ROOM, HAND, VSYNC,
    HAND_MODE, HAND_HEIGHT, HAND_DELAY, HAND_MARGIN, HAND_PLANE, HAND_CALIBRATE, HAND_DISCARD, HAND_RESET,
    COMB, SMOOTH, HOLD, LEVELS, NOISE, WEAK, FRAME_PACING, OSD, HIDE,
    SAMPLE, DIVERSITY, OFFSET, REPAIR, GAIN, DB, USB_MODE,
    DEVELOPER, USB_CHECK, CAPTURE, LENGTH, REPEAT, OVERLAY, LOGS, FILES,
    AUTO, RECORD_OSD, MIC, QUALITY, BITRATE, KEEP, FOLDER, RECORD,
    DIGIT, ERASE, CANCEL, ACCEPT
}

/**
 * One control in [QuestPanel] coordinates. [index] tells the activity which item the tile stands for,
 * such as a channel or a scan result. [stepper] marks a control with arrows at either end.
 */
internal data class Tile(
    val action: Option,
    val title: String,
    val value: String,
    val left: Int,
    val top: Int,
    val width: Int,
    val height: Int,
    val index: Int = 0,
    val stepper: Boolean = false,
    val selected: Boolean = false,
    val warning: Boolean = false,
    val help: String = "",
    val enabled: Boolean = true
) {
    fun contains(x: Int, y: Int) = x in left until left + width && y in top until top + height
}

// The plotted frequency range excludes both margins of the graph tile.
private const val GRAPH_INSET = 24
internal val Tile.graphLeft get() = left + GRAPH_INSET
internal val Tile.graphWidth get() = width - 2 * GRAPH_INSET

/**
 * One settings page as drawn. The controller moves through [tiles] in list order. A tap uses the
 * bounds on that same list. While [editing], the keypad or confirmation takes the place of the tabs.
 */
internal data class OptionsPage(
    val section: Section,
    val tiles: List<Tile>,
    val caption: String,
    val description: String,
    val graph: Spectrum? = null,
    val plan: Plan? = null,
    val peaks: List<Spot> = emptyList(),
    val editing: Boolean = false
) {
    fun target(x: Int, y: Int): Int {
        // XR reports a negative coordinate when the hand is off the panel.
        if (x < 0 || y < 0) return -1
        for (i in tiles.indices) if (tiles[i].enabled && tiles[i].contains(x, y)) return i
        return -1
    }

    /**
     * The pressed tile must still be there when the activity handles the press. In the editor the caption
     * also matters, as it holds the value the pilot is about to accept.
     */
    fun matches(other: OptionsPage?, index: Int): Boolean {
        if (other == null || section != other.section || editing != other.editing) return false
        val tile = tiles.getOrNull(index) ?: return false
        if (tile != other.tiles.getOrNull(index) || (editing && caption != other.caption)) return false
        // A new sweep can refresh the readings. A change of plan can give the same point a different channel.
        return when (tile.action) {
            Option.GRAPH -> plan == other.plan && (graph == null || other.graph != null)
            Option.PEAK -> plan == other.plan
            else -> true
        }
    }
}

/**
 * The settings and the menu's own choices, kept on the activity thread. [page] gives [QuestHud] a
 * snapshot to draw. Browsing the Channel tab leaves the receiver alone until a channel is chosen.
 */
internal class QuestOptions(val s: Settings, private val prefs: SharedPreferences? = null) {
    val tuning = QuestTuning(s)
    val activation = HandActivation(prefs)

    var section: Section? = null
        set(value) {
            if (field != value) {
                browseBand = null
                browseHd = null
            }
            field = value
        }

    /** Keep the saved preference even if only the other hand has a tracker this session. */
    private var preferredLeft = prefs?.getBoolean("leftHand", false) ?: false
    private var rightAvailable = true
    private var leftAvailable = true

    /** Use the sole tracker if there is one. Losing sight of a hand never changes the choice. */
    val leftHand get() = if (rightAvailable == leftAvailable) preferredLeft else leftAvailable
    private val handRestriction get() = when {
        !rightAvailable && !leftAvailable -> "Hand tracking is unavailable this session."
        !rightAvailable -> "Right hand tracker unavailable. Left only this session."
        !leftAvailable -> "Left hand tracker unavailable. Right only this session."
        else -> null
    }

    fun handTrackers(right: Boolean, left: Boolean): String? {
        rightAvailable = right
        leftAvailable = left
        val preferredAvailable = if (preferredLeft) left else right
        return if (preferredAvailable) null else handRestriction
    }

    fun switchHand(): String {
        handRestriction?.let { return it }
        activation.cancel()
        preferredLeft = !preferredLeft
        prefs?.edit()?.putBoolean("leftHand", preferredLeft)?.apply()
        return if (leftHand) "Left hand active" else "Right hand active"
    }

    var editing: Option? = null
    var digits = ""
    var confirming = false
    var results = false
    var resultOffset = 0
    var sweep = false
    var developer = false

    private var lengthIndex = 1
    val seconds get() = DevOptions.LENGTHS_S[lengthIndex].toInt()

    fun stepLength(step: Int) {
        lengthIndex = Math.floorMod(lengthIndex + step, DevOptions.LENGTHS_S.size)
    }

    var repeatCapture = false
    lateinit var dev: DevState
    lateinit var usb: UsbCheckState

    init {
        if (BuildConfig.QUEST_TOOLS) {
            dev = DevState()
            usb = UsbCheckState.Idle
        }
    }

    var spectrum: Spectrum? = null
    private var savedSpectrumBand = Channels.savedBand(prefs?.getString("spectrumBand", null))

    var spectrumBand: Char
        get() = savedSpectrumBand ?: s.band
        set(value) {
            savedSpectrumBand = value
            prefs?.edit()?.putString("spectrumBand", value.toString())?.apply()
        }

    val lastSweep = LastSweep()

    var formats: Map<DvrFormat, List<DvrEncoder>>? = null
    var clips: DvrClips? = null
    /** Free space in bytes at the last check, null while unknown. */
    var free: Long? = null

    // Build the fixed channel and marker tables once for each analog band visited.
    private val analogPlans = mutableMapOf<Char, Plan>()
    private val analogChannels = mutableMapOf<Char, List<Channel>>()

    val plan get() = when (s.spectrumSystem) {
        ChannelSystem.DJI -> Plans.dji[s.djiModel.coerceIn(Plans.dji.indices)]
        ChannelSystem.ANALOG -> spectrumBand.let { band -> analogPlans.getOrPut(band) { Plans.analog(band) } }
        ChannelSystem.HDZERO -> HdzBand.of(spectrumBand).plan
    }

    private fun channelsFor(band: Char, hd: Boolean) =
        if (hd) HdzBand.of(band).channels else analogChannels.getOrPut(band) { Channels.of(band) }

    private fun bandTitle(band: Char, hd: Boolean) =
        if (hd) HdzBand.of(band).title else Channels.bands[Channels.indexOf(band)].second

    private fun nextBand(band: Char, hd: Boolean, step: Int) =
        if (hd) {
            if (band == 'L') 'R' else 'L'
        } else Channels.bands[Math.floorMod(Channels.indexOf(band) + step, Channels.bands.size)].first

    /** The quick controls follow the tuned band, even while the Channel tab shows another one. */
    val channels get() = channelsFor(s.band, s.hdzero)
    val bandName get() = bandTitle(s.band, s.hdzero)
    val bandChannel get() = channels.firstOrNull { it.mhz == s.channelMhz }

    fun stepBand(step: Int) {
        s.band = nextBand(s.band, s.hdzero, step)
    }

    fun quickChannel(row: Int, step: Int) {
        val ch = if (row == 2) {
            s.hdzero = !s.hdzero
            bandChannel ?: channels.first()
        } else {
            // A band change keeps the slot, a channel change advances it. Start off-grid watches at slot one.
            val index = channels.indexOfFirst { it.mhz == s.channelMhz }
            if (row == 0) stepBand(step)
            val list = channels
            val slot = if (index < 0) 0 else if (row == 1) index + step else index
            list[Math.floorMod(slot, list.size)]
        }
        s.choose(ch, ch.mhz.toDouble(), s.hdzero)
    }

    // Discard both choices on leaving the tab. A null choice follows the tuned channel.
    private var browseBand: Char? = null
    private var browseHd: Boolean? = null
    private val gridBand get() = browseBand ?: s.band
    private val gridHd get() = browseHd ?: s.hdzero

    fun browse(action: Option, step: Int) {
        results = false
        resultOffset = 0
        browseBand = if (action == Option.BAND) nextBand(gridBand, gridHd, step) else gridBand
        browseHd = if (action == Option.SYSTEM) !gridHd else gridHd
    }

    fun selectChannel(index: Int): Boolean {
        val ch = channelsFor(gridBand, gridHd).getOrNull(index) ?: return false
        s.choose(ch, ch.mhz.toDouble(), gridHd)
        return true
    }

    fun stepPlan(action: Option, step: Int) {
        when {
            action == Option.PLAN -> s.spectrumSystem = s.spectrumSystem.next(step)
            s.spectrumSystem == ChannelSystem.DJI -> s.djiModel = Math.floorMod(s.djiModel + step, Plans.dji.size)
            else -> spectrumBand = nextBand(spectrumBand, s.spectrumSystem == ChannelSystem.HDZERO, step)
        }
    }

    /** Use a digital peak only if it can be matched to an HDZero channel. */
    fun selectSpot(spot: Spot): Boolean {
        val hd = spot.kind?.hdzero ?: (spot.digital && s.spectrumSystem == ChannelSystem.HDZERO)
        val ch = if (hd) HdzBand.channelAt(spot.mhz, HdzBand.SNAP_MHZ) else null
        when {
            ch != null -> s.choose(ch, ch.mhz.toDouble(), true)
            spot.digital -> return false
            else -> s.choose(spot.channel, spot.mhz, false)
        }
        return true
    }

    // A graph tap and its peak button must preserve the same signal kind and channel.
    private fun Plan.spot(carrier: Carrier) =
        spot(carrier.mhz, carrier.widthMhz, spectrumBand).copy(kind = carrier.kind)

    /**
     * Read [x] in panel pixels on the scale drawn for [page]. Within 5 MHz, prefer a measured carrier to
     * a channel marker. Elsewhere keep the frequency under the finger.
     */
    fun graphSpot(x: Int, tile: Tile, page: OptionsPage): Spot {
        val p = requireNotNull(page.plan)
        val (lo, hi) = p.span
        val mhz = lo + (hi - lo) * ((x - tile.graphLeft).toDouble() / tile.graphWidth).coerceIn(0.0, 1.0)
        val peak = page.graph?.carriers?.minByOrNull { abs(it.mhz - mhz) }
        if (peak != null && abs(peak.mhz - mhz) < 5) return p.spot(peak)
        val marker = p.markers.minByOrNull { abs(it.mhz - mhz) }
        if (marker != null && abs(marker.mhz - mhz) < 5) return p.spot(marker)
        return p.spot(mhz, 0.0, spectrumBand)
    }

    /** With no recorder standard, check the choice against every standard of the selected video system. */
    fun supports(policy: DvrBitrate, standard: VideoStd?): Boolean {
        val encoders = formats ?: return false
        val standards = standard?.let { listOf(it) } ?: VideoStd.of(s.hdzero)
        return standards.all { DvrEncoders.supports(encoders, it, s.wideFor(it), policy) }
    }

    fun edit(action: Option?) {
        editing = action
        confirming = false
        digits = ""
    }

    /**
     * The radio's rate for this watch in MS/s. USB 2 uses 5, HDZero uses 40 and an analog watch on USB 3
     * can stay at 20 after a fallback even with Auto selected.
     */
    private fun watchRate(st: RadioStatus?): Int? {
        if (st?.mode != RadioStatus.Mode.WATCH || !st.open || st.stopped != null) return null
        if (st.watchMsps > 0) return st.watchMsps.roundToInt()
        return if (s.sampleRate == SampleRate.AUTO && st.fallback && !st.hdzero) SampleRate.R20.msps else null
    }

    private fun offsetRequirement(st: RadioStatus?): String? = when {
        s.hdzero || (st?.mode == RadioStatus.Mode.WATCH && st.hdzero) -> "Analog only"
        !s.sampleRate.tunesBeside || (watchRate(st) ?: s.sampleRate.msps) < SampleRate.R40.msps -> "Needs 40 MS/s"
        else -> null
    }

    fun toggleOffset(st: RadioStatus?): Boolean {
        if (offsetRequirement(st) != null) return false
        s.offsetTune = !s.offsetTune
        return true
    }

    private fun diagnosticStatus(): String {
        val check = when (val u = usb) {
            is UsbCheckState.Measuring -> {
                val pass = if (u.msps == 40) 1 else 2
                val remaining = (RateRun.SECONDS - u.doneS).coerceAtLeast(0)
                return "USB check    ·    Pass $pass of 2    ·    ${u.msps} MS/s    ·    " +
                    if (remaining > 0) "$remaining s left in this pass" else "Finishing this pass"
            }
            is UsbCheckState.Waiting -> return "USB check    ·    Waiting for receiver at ${u.msps} MS/s"
            UsbCheckState.Saving -> return "USB check    ·    Saving results"
            is UsbCheckState.Saved -> "USB check complete    ·    Point at USB check for details    ·    " + u.name
            else -> ""
        }
        // Only one line fits. Name every failure before a long reason can hide the next one.
        val failures = listOfNotNull(
            (dev.capture as? CaptureState.Failed)?.let { "IQ capture" to it.why },
            (dev.logs as? LogsState.Failed)?.let { "App logs" to it.why },
            (usb as? UsbCheckState.Failed)?.let { "USB check" to it.why }
        )
        val error = if (failures.isEmpty()) "" else {
            val names = failures.joinToString(" / ") { it.first }
            "Failed    ·    $names    ·    " + failures.joinToString("    /    ") { it.second }
        }
        val logs = (dev.logs as? LogsState.Saved)?.name.orEmpty()
        val capture = when (val c = dev.capture) {
            is CaptureState.Saved -> "${c.name}    ${c.bytes/1000000} MB    ${c.leftOutPercent}% omitted" +
                if (c.whole) "" else "    Partial"
            is CaptureState.Capturing -> "IQ    ${c.doneS.toInt()} / ${c.totalS.toInt()} seconds"
            is CaptureState.WritingOut -> "Writing    ${(c.share*100).roundToInt()}%"
            is CaptureState.Waiting -> "Waiting for samples"
            else -> ""
        }
        return listOf(error, check, capture, logs).filter { it.isNotEmpty() }.joinToString("    /    ")
    }

    /**
     * The page to draw, or null when the settings are closed. [now] is in ms since boot, for the age of
     * the last sweep and hand calibration. [quick] holds the same values as the quick controls.
     */
    fun page(
        st: RadioStatus?,
        now: Long,
        quick: List<String>,
        recording: String,
        stats: String,
        storage: String
    ): OptionsPage? {
        val tab = section ?: return null
        // The channel page has three selectors, twelve results and the grid switch below the tabs.
        val controls = if (editing == null && tab == Section.CHANNEL) 16 else 8
        val tiles = ArrayList<Tile>(1 + Section.entries.size + controls)

        fun state(v: Boolean) = if (v) "On" else "Off"

        // The usual grid takes two controls to a row. A strip has three, each with its own position.
        var slot = 0
        fun tile(
            action: Option,
            title: String,
            value: String,
            help: String,
            steps: Boolean = true,
            selected: Boolean = false,
            enabled: Boolean = true,
            warning: Boolean = false
        ) {
            tiles += Tile(
                action, title, value, 60 + slot % 2 * 750, 236 + slot / 2 * 130,
                730, 114, stepper = steps, selected = selected, help = help, enabled = enabled, warning = warning
            )
            slot++
        }

        fun toggle(action: Option, name: String, on: Boolean, help: String, needs: String? = null) =
            tile(action, name, if (on && needs != null) needs else state(on), help, false, on && needs == null)

        fun strip(
            action: Option,
            title: String,
            value: String,
            pos: Int,
            help: String,
            step: Boolean = true,
            row: Int = 0,
            selected: Boolean = false
        ) {
            tiles += Tile(
                action, title, value, 60 + pos * 500, 236 + row * 130, 480, 106,
                stepper = step, selected = selected, help = help
            )
        }

        if (editing != null) {
            val rate = editing == Option.BITRATE
            val title = if (rate) "Custom bitrate" else "Recording storage limit"
            val units = if (rate) "Mbps" else "GB"
            val desc =
                if (confirming) "Oldest clips above $digits GB will be deleted. Apply this limit?"
                else if (rate) "Enter a supported bitrate in Mbps."
                else "Enter 1 to 10000 GB, or 0 to keep all clips."
            if (!confirming) {
                ("123456789" + (if (rate) "." else " ") + "0⌫").forEachIndexed { i, key ->
                    if (key != ' ') tiles += Tile(
                        if (i == 11) Option.ERASE else Option.DIGIT,
                        key.toString(), "", 186 + (i % 3) * 284, 210 + (i / 3) * 136, 260, 116
                    )
                }
            }
            tiles += Tile(Option.CANCEL, "Cancel", "", 1070, 410, 360, 118)
            tiles += Tile(
                Option.ACCEPT, if (confirming) "Apply limit" else "Continue", "",
                if (confirming) 510 else 1070, 555, 360, 118, selected = true, warning = confirming
            )
            return OptionsPage(tab, tiles, "$title    ${digits.ifEmpty { "—" }} $units", desc, editing = true)
        }

        tiles += Tile(Option.BACK, "‹   Quick controls", "", 1210, 32, 330, 76)
        var left = 60
        for (item in Section.entries) {
            val width = if (item == Section.HAND_TRACKING) 280 else 188
            tiles += Tile(Option.TAB, item.title, "", left, 128, width, 82, item.ordinal, selected = item == tab)
            left += width + 12
        }

        val description: String
        var caption = ""
        when (tab) {
            Section.CHANNEL -> {
                val system = if (gridHd) "HDZero" else "Analog"
                strip(Option.SYSTEM, "Receiver", system, 0, "Browse analog or HDZero. Select a frequency to tune.")
                strip(Option.BAND, "Band", bandTitle(gridBand, gridHd), 1,
                    "Choose a band, then select a frequency to tune.")
                strip(Option.SCAN, "Find video", if (tuning.scanning) "Scanning…" else "Scan", 2,
                    "Scan for live video. The radio prefers the current channel.", false)

                val found = tuning.pilots
                val band = channelsFor(gridBand, gridHd)
                val signals = lastSweep.over(band, now)
                val showResults = results && found.isNotEmpty()
                val watchedHz = if (showResults) tuning.watchHz else 0.0
                val count = if (showResults) (found.size - resultOffset).coerceIn(0, 12) else band.size
                repeat(count) { i ->
                    val pilot = if (showResults) found[i + resultOffset] else null
                    val ch = if (pilot == null) band[i] else null
                    val freq = ch?.mhz ?: requireNotNull(pilot).mhz.roundToInt()
                    val shown = pilot?.let { questMHz(it.mhz) } ?: freq.toString()
                    val hd = pilot?.hdz ?: gridHd
                    val problem = InTheWay.on(freq, hd, st?.tunesBeside ?: s.tunesBeside, signals.orEmpty())
                    val rating = InTheWay.rating(problem)
                    val note = when (problem) {
                        is InTheWay.OnAir -> problem.signal.label
                        is InTheWay.ClockLine -> "Clock interference"
                        InTheWay.BlindSpot -> "Blind spot"
                        else -> if (signals != null) "No interference detected" else "Sweep for interference"
                    }
                    val name = if (pilot == null) requireNotNull(ch).name else tuning.resultName(pilot)
                    val detail =
                        if (pilot != null) "${pilot.std}  ${pilot.snrDb.roundToInt()} dB"
                        else when (rating) {
                            Rating.TAKEN -> "In use";
                            Rating.FAIR -> "Caution";
                            else -> if (signals != null) "Clear" else "No sweep"
                        }
                    tiles += Tile(
                        if (pilot == null) Option.CHANNEL else Option.RESULT, "$name   $shown MHz", detail,
                        60 + i % 4 * 375, 360 + i / 4 * 124, 355, 108, if (pilot == null) i else i + resultOffset,
                        selected = hd == s.hdzero && (if (pilot == null) freq == s.channelMhz
                            else abs(pilot.mhz * 1e6 - watchedHz) < 1),
                        warning = rating != Rating.BEST,
                        help = "${if (hd) "HDZero" else "Analog"}   $shown MHz   /   $note"
                    )
                }
                tiles += Tile(
                    Option.RESULTS,
                    if (!showResults) "Results   ${found.size}"
                    else if (resultOffset + 12 < found.size) "More results" else "Channel grid",
                    "", 1190, 775, 350, 76
                )
                description =
                    if (showResults) "Select a scan result to tune."
                    else "Choose a channel or inspect scan results."
            }

            Section.SPECTRUM -> {
                val p = plan
                val graph = spectrum
                val kind = when (s.spectrumSystem) {
                    ChannelSystem.DJI -> "DJI"
                    ChannelSystem.HDZERO -> "HDZero"
                    else -> "Analog"
                }
                strip(Option.PLAN, "Markers", kind, 0, "DJI markers show occupancy only. Tune analog and HDZero video.")
                strip(Option.SPAN, if (kind == "DJI") "Model" else "Band", p.title.removePrefix("HDZero "), 1,
                    "Select the marked channels and frequency span.")
                strip(Option.SWEEP, "Spectrum", if (sweep) "Stop sweep" else "Start sweep", 2,
                    "Sweeping interrupts video. Stop to return to the last channel.", false)
                tiles += Tile(Option.GRAPH, "", "", 60, 365, 1480, 242,
                    help = "Select a peak or channel marker to tune.")

                // The four strongest carriers, left to right as on the graph.
                val carriers = graph?.carriers.orEmpty().sortedByDescending { it.snrDb }.take(4).sortedBy { it.mhz }
                val peaks = carriers.map { p.spot(it) }
                peaks.forEachIndexed { i, spot ->
                    tiles += Tile(
                        Option.PEAK, spot.name, "${questMHz(spot.mhz)} MHz    ${carriers[i].snrDb.roundToInt()} dB",
                        60 + i * 375, 622, 355, 102, i, help = "Select a detected signal to tune where supported."
                    )
                }
                caption = graph?.signals.orEmpty().joinToString("     ") { it.label + if (it.active) "" else " (idle)" }
                description =
                    if (sweep) "Sweeping   /   ${graph?.sweeps ?: 0} passes"
                    else "Start a sweep to inspect the band. Video pauses during a sweep."
                return OptionsPage(tab, tiles, caption, description, graph, p, peaks)
            }

            Section.HAND_TRACKING -> {
                val hand = when {
                    !rightAvailable && !leftAvailable -> "Unavailable"
                    !rightAvailable -> "Left only"
                    !leftAvailable -> "Right only"
                    leftHand -> "Left"
                    else -> "Right"
                }
                tile(Option.HAND, "Active hand", hand,
                    handRestriction ?: "Switch hands for touch, pointing and grabbing the window handle.",
                    steps = false, warning = handRestriction != null)
                tile(Option.HAND_MODE, "Filter scope", activation.mode.label,
                    "Choose when to filter distant pointing by height. Direct touch stays active.")
                tile(Option.HAND_HEIGHT, "Height threshold", "${activation.thresholdCm} cm down",
                    "Measured down from the headset to your palm. A larger number lets you point lower.")
                if (activation.planeAvailable)
                    toggle(Option.HAND_PLANE, "Show height plane", activation.plane,
                        "Mint at or above the threshold, amber below and grey when your palm is out of view.")
                else tile(Option.HAND_PLANE, "Height plane", "Unavailable",
                    "Use the palm height reading to adjust the threshold.", steps = false, enabled = false)
                tile(Option.HAND_DELAY, "Activation delay", "${activation.delayMs} ms",
                    "Keep your hand open above the threshold and aim at the panel for this long.")
                tile(Option.HAND_MARGIN, "Release margin", "${activation.marginCm} cm",
                    "How far below the threshold your hand can drop before pointing stops.")
                val suggestion = activation.suggestionCm
                when {
                    activation.calibrating -> tile(Option.HAND_CALIBRATE, "Calibration", "Stop",
                        "Keep your hand at rest while sampling. Stop cancels calibration.", false)
                    suggestion != null -> tile(Option.HAND_CALIBRATE, "Calibration", "Apply $suggestion cm",
                        "Save the suggested height for pointing.", false, selected = true)
                    else -> tile(Option.HAND_CALIBRATE, "Calibration", "Start",
                        "Rest your hand in its usual flying position. Sampling starts after 5 seconds.", false)
                }
                if (suggestion == null)
                    tile(Option.HAND_RESET, "Activation settings", "Reset",
                        "Restore the default hand activation settings.", false)
                else
                    tile(Option.HAND_DISCARD, "Calibration", "Discard",
                        "Keep your current height and discard the suggestion.", false)
                caption = activation.status(now)
                description = "Hand activation filters distant pointing. You can still touch the panel directly."
            }

            Section.VIEW -> {
                tile(Option.ASPECT, "Camera", quick[3], "HDZero reports its own aspect ratio.")
                tile(Option.FIT, "Scaling", listOf("Fit", "Stretch", "Crop")[s.fit],
                    "Fit follows the camera shape. Stretch and Crop fill a wide panel.")
                tile(Option.ZOOM, "Image size", "${(s.scale*100).roundToInt()}%",
                    "Adjust the image inside the window. 100% keeps its original framing.")
                tile(Option.INFO, "Flight info", listOf("Hidden", "Minimal", "Full")[s.infoDetail.ordinal],
                    "Show live channel, signal and frame statistics in fullscreen.")
                tile(Option.BRIGHTNESS, "Video brightness",
                    if (s.brightnessSet) "${(s.brightness * 100).roundToInt()}%" else "Default",
                    "Dims the video only. Headset and room brightness stay unchanged.")
                tile(Option.SIZE, "Window size", quick[4], "Resize the whole window without changing the image scale.")

                tile(Option.RATE, "Refresh", quick[5], "Choose a display refresh rate reported by OpenXR.")
                tile(Option.ROOM, "Passthrough", quick.last(), "Keep the room visible around the video.",
                    steps = false, selected = quick.last() == "On")
                description = "Tap or pinch the left or right side to adjust."
            }

            Section.PICTURE -> {
                toggle(Option.COMB, "Comb filter", s.comb, "Reduce analog color artifacts and recover fine detail.")
                toggle(Option.SMOOTH, "Smooth lines", s.smoothLines, "Interpolate between analog scan lines.")
                tile(Option.HOLD, "Hold torn lines", listOf("Off", "1 frame", "2 frames")[s.holdFrames],
                    if (s.holdFrames == 0) "Show torn analog lines as received."
                    else "Replace torn analog lines with lines from recent frames.")
                toggle(Option.LEVELS, "Auto levels", s.autoLevels,
                    "Adjust analog black and white levels to the camera.")
                toggle(Option.NOISE, "Noise filter", s.noiseFilter,
                    "Reduces analog noise only when Comb filter is on.", if (s.comb) null else "Needs comb")
                toggle(Option.WEAK, "Weak signal", s.weakSignal, "Follow the analog carrier as reception changes.")

                val lastRow = 236 + 3 * 130
                // Status can lag a retune. It explains the setting here. The renderer checks the field it draws.
                val needs = if (!s.framePacing) null else tuning.pacingRequirement ?: when {
                    st?.mode != RadioStatus.Mode.WATCH || st.video?.locked != true ||
                        st.video.videoStd != VideoStd.NTSC -> "Needs NTSC"
                    else -> null
                }
                tiles += Tile(Option.FRAME_PACING, "Frame pacing", needs?.let { "On · $it" } ?: state(s.framePacing),
                    60, lastRow, 480, 114, selected = s.framePacing && needs == null,
                    help = "NTSC at 120 Hz with Vsync on. Can delay a field by one refresh.")
                tiles += Tile(Option.OSD, "HDZero OSD", state(s.osd), 560, lastRow, 480, 114, selected = s.osd,
                    help = "Turning this off also hides HDZero flight data in recordings.")
                tiles += Tile(Option.HIDE, "Hide bad blocks", state(s.hdzHide), 1060, lastRow, 480, 114,
                    selected = s.hdzHide,
                    help = "Conceal damaged picture blocks in HDZero video.")
                description = "The first seven controls affect analog video. The last two affect HDZero."
            }

            Section.SIGNAL -> if (BuildConfig.QUEST_TOOLS && developer) {
                val mb = DevTools.captureBytes(seconds.toDouble(), dev.msps) / 1000000
                val check = when (val state = usb) {
                    is UsbCheckState.Measuring -> "${state.msps} MS/s   /   Stop"
                    is UsbCheckState.Waiting -> "Waiting    /    Stop"
                    is UsbCheckState.Saving -> "Saving"
                    else -> "Start"
                }
                val checkHelp = when (val state = usb) {
                    is UsbCheckState.Saved -> state.words.replace('\n', ' ')
                    is UsbCheckState.Failed -> state.verdict ?: state.why
                    else -> "USB 3, one minute each at 40 and 20 MS/s. Stay here. No transmitter needed."
                }
                tile(Option.USB_CHECK, "USB check", check, checkHelp, false, enabled = usb != UsbCheckState.Saving)
                tile(
                    Option.LOGS, "App logs", if (dev.logs == LogsState.Saving) "Saving" else "Save",
                    (dev.logs as? LogsState.Failed)?.why
                        ?: "Save settings, Android app messages and any earlier receiver log. Live logging is off.",
                    false, enabled = dev.logs != LogsState.Saving
                )
                tile(Option.LENGTH, "IQ duration", "$seconds s", "About $mb MB per capture before compression.")
                toggle(Option.REPEAT, "Repeat captures", repeatCapture,
                    "Start a series with IQ capture. Stop the series to finish after this file.")
                tile(Option.CAPTURE, "IQ capture", dev.captureLabel(),
                    (dev.capture as? CaptureState.Failed)?.why
                        ?: "Save samples from both antennas. File size depends on the active sample rate.", false)
                toggle(Option.OVERLAY, "Fullscreen button", s.captureButton,
                    "Show the IQ capture button in the lower left of the video.")
                tile(Option.FILES, "Developer files", "Open", "Files are in ${DevFolder.PATH}.", false)
                tile(Option.DEVELOPER, "Signal settings", "Return", "Return to receiver controls.", false)
                caption = diagnosticStatus()
                description = "Developer options    /    ${DevFolder.PATH}"
            } else {
                val rate = s.sampleRate
                val live = watchRate(st)
                val sample = when {
                    rate == SampleRate.AUTO -> if (live == null) "Auto" else "Auto · $live MS/s"
                    live != null && live != rate.msps -> "${rate.msps} → $live MS/s"
                    else -> "${rate.msps} MS/s"
                }
                tile(Option.SAMPLE, "Sample rate", sample,
                    "Auto uses 40 or 20 MS/s for analog on USB 3. USB 2 uses 5 MS/s.")
                tile(Option.DIVERSITY, "Antennas", quick[6], "Use the best antenna or combine both paths.")
                val needs = offsetRequirement(st)
                if (needs != null) {
                    tile(Option.OFFSET, "Offset tuning", needs,
                        "Offset tuning requires analog at 40 MS/s. Your setting is saved.", false)
                } else {
                    toggle(Option.OFFSET, "Offset tuning", s.offsetTune,
                        "Shift the RF center to avoid interference. Video stays on channel.",
                        if (rate == SampleRate.AUTO && live == null) "On at 40 MS/s" else null)
                }
                toggle(Option.REPAIR, "Blind spot repair", s.blindSpotRepair,
                    "Repair the adapter's blind spot in the incoming samples.")
                strip(Option.GAIN, "Auto gain", state(s.gainAuto), 0, "Let the receiver select its gain.",
                    step = false, row = 2, selected = s.gainAuto)
                strip(Option.DB, "Manual gain", "${s.gainDb.roundToInt()} dB", 1,
                    "Adjust in 1 dB steps. Selecting a value turns off auto gain.", row = 2)
                strip(Option.USB_MODE, "USB mode", s.usbMode.title, 2,
                    "Applies on reconnect. USB 2 supports monochrome analog only.", row = 2)
                caption = stats
                if (BuildConfig.QUEST_TOOLS)
                    tiles += Tile(Option.DEVELOPER, "Developer options", "", 1190, 775, 350, 76)
                description = "Signal changes can briefly interrupt reception."
            }

            Section.DVR -> {
                toggle(Option.AUTO, "Auto-record", s.autoRecord, "Start a clip after one second of stable video lock.")
                toggle(Option.RECORD_OSD, "Record HDZero OSD", s.dvrOsd,
                    "Future clips include flight data only while Picture → HDZero OSD is on.",
                    if (s.osd) null else "Needs OSD")
                toggle(Option.MIC, "Microphone", s.dvrMic,
                    "Record the headset microphone in future clips. Requires microphone permission.")
                tile(Option.QUALITY, "Quality", listOf("Compact", "Balanced", "Best", "Custom")[s.dvrQuality.ordinal],
                    "Cycle through the recording presets supported by the encoder.")
                tile(Option.BITRATE, "Custom bitrate", "${bitrateMbps(s.dvrBitrate)} Mbps",
                    "Enter an exact bitrate for future clips.", false)
                tile(Option.KEEP, "Storage limit", if (s.dvrKeepGb == 0) "Keep all" else "${s.dvrKeepGb} GB",
                    "Choose a storage budget for clips. Oldest clips are removed first.", false)
                tile(Option.FOLDER, "Recordings", "${clips?.count ?: "—"} clips",
                    "Open ${DvrFolder.PATH} in a compatible file browser.", false)

                val recorder = recording.recorderAction
                tile(Option.RECORD, "Recorder", recorder.tile,
                    "Record the received video without the room or headset menus.", false,
                    enabled = recorder != RecorderAction.SAVING)
                caption = storage
                description = "Recording quality and audio changes apply to the next clip."
            }
        }
        return OptionsPage(tab, tiles, caption, description)
    }
}

/** The IQ button cancels a wait for samples or ends a series after the current capture. */
internal fun DevState.captureLabel() = when {
    capture is CaptureState.Waiting -> "Cancel"
    more -> "Stop series"
    capturing -> "Saving IQ"
    else -> "Capture IQ"
}

internal inline fun <reified T : Enum<T>> T.next(step: Int): T {
    val items = enumValues<T>()
    return items[Math.floorMod(ordinal + step, items.size)]
}
