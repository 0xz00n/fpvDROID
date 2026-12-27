package com.fpvdroid.app

import android.content.Intent
import android.os.BatteryManager
import android.view.View
import android.widget.TextView
import com.fpvdroid.app.UsbLink.State
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertSame
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import java.time.Duration

/**
 * The info section of the full-screen picture: the channel's figures and the Record button in the bar on the picture's
 * left, the link's in the bar on its right, a line over the picture's foot where there are no bars. Against the fake
 * native side (WatchFiguresTest has the figures' arithmetic, InfoPlaceTest the places').
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35], qualifiers = AppHarness.PHONE, shadows = [RecordingUsbManager::class])
class InfoLineScenariosTest : MenuScenarioSteps() {
    private val info get() = menu.infoLine
    private val channelSide get() = listOf<TextView>(info.channel, info.mhz, info.offset, info.format, info.battery, info.heat)

    /** The figures showing (laid out on a screen of [w] x [h], with room), in their order; none while the section is away. */
    private fun shown(w: Int = 2400, h: Int = 1080): List<TextView> {
        layOut(w, h)
        return if (!info.isShown || info.alpha < 1f) emptyList()
        else info.figures.filter { it.visibility == View.VISIBLE && it.width > 0 }
    }

    private fun List<TextView>.words() = map { it.text.toString() }
    private fun figures(): List<String> = shown().words()
    /** ... the channel's, and the link's. */
    private fun channelFigures() = shown().filter { it in channelSide }.words()
    private fun linkFigures() = shown().filter { it !in channelSide }.words()

    /** F2 watched with a picture, the menu closed, for long enough that the figures are of the picture alone. */
    private fun watchingFullScreen() {
        running()
        fake.locked = true
        advance(300)
        closeTheMenu()
        advance(WatchFigures.WINDOW_MS + 300)
    }

    /** Where the picture lies on the screen as the test lays it out, by the settings the app has kept. */
    private fun picture(): Box =
        savedSettings().let { pictureBox(root.width.toFloat(), root.height.toFloat(), it.view) }

    /** [v]'s box in the window: left, top, right, bottom. */
    private fun boxOf(v: View) = at(v, 0f, 0f) + at(v, 1f, 1f)

    /** Not a pixel of the figures, nor of the Record button's disc, lies on the picture; and all of each is on the screen. */
    private fun assertOffThePicture() {
        val p = picture()
        val disc = (info.record.width - info.record.dpi(RecordButton.DISC_DP)) / 2f
        val parts = shown().map { boxOf(it) } +
            listOfNotNull(info.record.takeIf { it.isShown }?.let { boxOf(it).let { (l, t, r, b) -> floatArrayOf(l + disc, t + disc, r - disc, b - disc) } }) +
            listOfNotNull(info.capture.takeIf { it.isShown }?.let { boxOf(it) })
        for ((l, t, r, b) in parts) {
            assertTrue("$l, $t .. $r, $b is on the picture $p", r <= p.left || l >= p.right || b <= p.top || t >= p.bottom)
            assertTrue("$l, $t .. $r, $b is not all on the screen", l >= 0 && t >= 0 && r <= root.width && b <= root.height && r > l)
        }
    }

    @Test
    fun theChannelsFiguresAreLeftOfThePictureAndTheLinksRightOfIt() {
        running()
        fake.locked = true
        advance(300)
        assertEquals("the menu is open", emptyList<String>(), figures())
        closeTheMenu()
        advance(WatchFigures.WINDOW_MS + 300)
        assertEquals(listOf("F2", "5760 MHz", "NTSC"), channelFigures())
        assertEquals(listOf("A 27 dB", "Lock 95%", "USB 100%", "CPU 30%", "40 MS/s"), linkFigures())
        assertEquals("the rate as it should be", Skin.TEXT, info.rate.currentTextColor)
        assertOffThePicture()
        val p = picture()
        for (v in shown()) {
            val (l, _, r, _) = boxOf(v)
            if (v in channelSide) assertTrue("$v left of the picture", r <= p.left) else assertTrue("$v right of it", l >= p.right)
        }
        assertTrue("the Record button top right, over the link's", boxOf(info.record)[0] >= p.right &&
            at(info.record)[1] < boxOf(info.antennaA)[1] && at(info.record)[1] < root.height * 0.2f)
        assertEquals("both columns down to the same foot", boxOf(info.format)[3], boxOf(info.load)[3], root.height * 0.15f)
        val edges = shown().filter { it !in channelSide }.map { boxOf(it)[2] }
        assertEquals("the right column against the screen's edge: $edges", 1, edges.map { it.toInt() }.distinct().size)
        assertEquals("the Record button level with the status line", at(menu.statusLine, 0f, 0f)[1],
            boxOf(info.record)[1] + info.record.dpi(8f), 1.5f)
        // each column one figure under another, up from the foot
        for (side in listOf(shown().filter { it in channelSide }, shown().filter { it !in channelSide })) {
            val tops = side.map { boxOf(it)[1] }
            assertEquals(tops.sorted(), tops)
        }
        assertTrue("the last at the foot of the bar", boxOf(info.load)[3] > root.height * 0.9f)
        activity.onBackPressed()
        assertTrue(menuShowing)
        assertEquals("away at once: the menu's card comes up there", emptyList<String>(), figures())
    }

    /**
     * A figure's unit smaller than its number and a little dimmer, in the figure's own colour (amber too); in the right
     * column, its name smaller as well, in its colour.
     */
    @Test
    fun unitsAreSmallerAndDimmerThanTheirNumbers() {
        fake.carrierMhz = 5757.6
        watchingFullScreen()
        layOut()
        for (v in listOf(info.mhz, info.offset, info.antennaA, info.signal, info.usb, info.load)) {
            val t = v.text as android.text.Spanned
            val sizes = t.getSpans(0, t.length, android.text.style.RelativeSizeSpan::class.java).sortedBy { t.getSpanStart(it) }
            val size = sizes.last()
            if (v !in channelSide) {
                val name = sizes.first()
                assertTrue("$t: its name", sizes.size == 2 && t.getSpanStart(name) == 0 && name.sizeChange < 1f &&
                    t.substring(0, t.getSpanEnd(name)).trim() in listOf("A", "Lock", "USB", "CPU"))
            } else assertEquals("$t: no name", 1, sizes.size)
            val colour = t.getSpans(0, t.length, android.text.style.ForegroundColorSpan::class.java).single()
            val unit = t.substring(t.getSpanStart(size), t.getSpanEnd(size))
            assertTrue("$t: $unit", unit in listOf("MHz", "dB", "%") && t.toString().endsWith(unit))
            assertTrue(size.sizeChange < 1f)
            assertEquals("$t", v.currentTextColor and 0xFFFFFF, colour.foregroundColor and 0xFFFFFF)
            assertTrue("$t", android.graphics.Color.alpha(colour.foregroundColor) < android.graphics.Color.alpha(v.currentTextColor))
        }
        assertEquals("the offset amber, its unit too", Skin.WARN and 0xFFFFFF,
            (info.offset.text as android.text.Spanned).getSpans(0, 1000, android.text.style.ForegroundColorSpan::class.java)
                .single().foregroundColor and 0xFFFFFF)
        assertFalse("a name has no unit", info.channel.text is android.text.Spanned)
    }

    /**
     * Nothing moves as the figures change: a number that changes keeps its place and its start (in the right column its
     * end, against the screen's edge), a figure that comes (the offset, once measured) has its place held, and one that
     * goes (the format, with the picture) leaves its place, and the Record button its own.
     */
    @Test
    fun nothingMovesAsTheFiguresChange() {
        fake.diversity = "best"
        watchingFullScreen()
        layOut()
        fun places() = (shown() + info.record).filter { it.width > 0 && it.visibility == View.VISIBLE }.associateWith {
            boxOf(it)[if (it is TextView && it !in channelSide) 2 else 0] to boxOf(it)[1]   // (the right column's: its end)
        }
        val before = places()
        assertFalse("no offset measured yet", info.offset in before)
        fake.streamDropped = 50          // USB under 100 % (a number of two digits for three)
        fake.carrierMhz = 5761.3         // the offset comes
        fake.activeAntenna = 1           // the other antenna in use
        advance(600)
        val during = places()
        assertTrue(figures().toString(), "+1.3 MHz" in figures() && "USB 100%" !in figures())
        for ((v, place) in before) assertEquals("$v", place, during[v])
        assertTrue("in the place held for it", boxOf(info.offset)[1] > boxOf(info.mhz)[3] && boxOf(info.offset)[3] < boxOf(info.format)[1])
        fake.locked = false              // the picture goes: no format, the Lock falls, no Record
        advance(600)
        val after = places()
        assertFalse(info.format in after)
        assertFalse(info.record.isShown)
        for ((v, place) in after) assertEquals("$v", during[v], place)
    }

    /** Closed, a long status ends short of the Record button at the top; open, it has the whole width again. */
    @Test
    fun theStatusLineEndsShortOfTheRecordButton() {
        watchingFullScreen()
        fake.lateBusy = 3   // the phone can't keep up: a long advice along the top
        advance(500)
        layOut()
        assertEquals(str(R.string.overload_advice), line)
        val disc = boxOf(info.record)[0] + info.record.dpi(8f)
        assertTrue("cut short before the button", boxOf(menu.statusLine.detail)[2] < disc)
        assertTrue("in the right bar, the button", disc >= picture().right)
        activity.onBackPressed()
        fades()
        layOut()
        assertEquals("open: the whole width again", menu.dpi(MenuView.STATUS_PAD_DP), menu.statusLine.paddingRight)
    }

    @Test
    fun noPictureLeavesTheChannelAndWhatIsStillMeasured() {
        running()
        closeTheMenu()
        advance(300)
        // (one path and no lock: the fake has no figure for the antenna)
        assertEquals(listOf("F2", "5760 MHz"), channelFigures())
        assertEquals(listOf("Lock 0%", "USB 100%", "CPU 30%", "40 MS/s"), linkFigures())
        assertEquals("the status line says why, along the top", str(R.string.status_looking), line)
    }

    /** The radio places the VTX 1.3 MHz over F2: said under its frequency, amber once it is 2 MHz or more away. */
    @Test
    fun theVtxsMeasuredOffsetIsSaidUnderTheChannelsFrequency() {
        fake.carrierMhz = 5761.3
        watchingFullScreen()
        assertEquals(listOf("F2", "5760 MHz", "+1.3 MHz", "NTSC"), channelFigures())
        assertEquals(Skin.TEXT_2, info.offset.currentTextColor)
        fake.carrierMhz = 5757.6
        advance(WatchFigures.WINDOW_MS + 300)
        assertEquals("\u22122.4 MHz", info.offset.text.toString())
        assertEquals(Skin.WARN, info.offset.currentTextColor)
        fake.carrierMhz = null
        advance(WatchFigures.WINDOW_MS + 300)
        assertFalse("no longer measured", "\u22122.4 MHz" in figures())
    }

    /** A USB 2 link measures no offset: its place says what the link is, in red, and no other figure moves for it. */
    @Test
    fun onAUsb2LinkTheOffsetsPlaceSaysSoInRed() {
        fake.carrierMhz = 5761.3
        watchingFullScreen()
        assertEquals(listOf("F2", "5760 MHz", "+1.3 MHz", "NTSC"), channelFigures())
        val format = boxOf(info.format).toList()
        fake.superspeed = false
        advance(300)
        assertEquals(listOf("F2", "5760 MHz", "USB 2.0", "NTSC"), channelFigures())
        assertEquals(Skin.ERROR, info.offset.currentTextColor)
        assertEquals(format, boxOf(info.format).toList())
    }

    @Test
    fun twoAntennasEachHaveTheirFigureAndOnBestTheOneWaitingIsDimmed() {
        fake.diversity = "best"
        fake.activeAntenna = 1
        watchingFullScreen()
        assertEquals(listOf("A 24 dB", "B 19 dB", "Lock 95%", "USB 100%", "CPU 30%", "40 MS/s"), linkFigures())
        assertEquals(Skin.TEXT_3, info.antennaA.currentTextColor)
        assertEquals(Skin.TEXT, info.antennaB.currentTextColor)
        fake.diversity = "combine"
        advance(300)
        assertEquals(Skin.TEXT, info.antennaA.currentTextColor)
        assertEquals(Skin.TEXT, info.antennaB.currentTextColor)
    }

    /** Blocks lost on the USB link: amber at a few, red at many, for as long as the window holds them. */
    @Test
    fun blocksLostOnTheUsbLinkTurnItAmberOrRedForAsLongAsTheWindow() {
        watchingFullScreen()
        assertEquals(Skin.TEXT, info.usb.currentTextColor)
        fake.streamDropped = 2
        advance(300)
        assertEquals(Skin.WARN, info.usb.currentTextColor)
        fake.streamDropped = 200
        advance(300)
        assertEquals(Skin.ERROR, info.usb.currentTextColor)
        advance(WatchFigures.WINDOW_MS + 500)
        assertEquals("USB 100%", info.usb.text.toString())
        assertEquals(Skin.TEXT, info.usb.currentTextColor)
    }

    /**
     * The phone's battery and heat under the channel's figures; the processing's load, the gain while automatic and the
     * sample rate (amber where it fell back), the link's.
     */
    @Test
    fun thePhoneIsTheChannelsSideAndTheLoadTheGainAndAFallenBackRateTheLinks() {
        @Suppress("DEPRECATION")
        app.sendStickyBroadcast(Intent(Intent.ACTION_BATTERY_CHANGED).putExtra(BatteryManager.EXTRA_TEMPERATURE, 364)
            .putExtra(BatteryManager.EXTRA_LEVEL, 54).putExtra(BatteryManager.EXTRA_SCALE, 100))
        fake.gainAuto = true
        fake.fallback = true
        fake.dspLoad = 0.88
        watchingFullScreen()
        drainPhoneState()
        advance(300)
        assertEquals(listOf("F2", "5760 MHz", "NTSC", "54%", "36 °C"), channelFigures())
        assertEquals(listOf("A 27 dB", "Lock 95%", "USB 100%", "CPU 88%", "20 MS/s", "Gain 30 dB"), linkFigures())
        assertTrue("left of the picture, at the foot", boxOf(info.heat)[2] <= picture().left &&
            boxOf(info.heat)[3] > root.height * 0.9f)
        assertEquals("Battery 54%", info.battery.contentDescription)
        assertEquals("fallen back", Skin.WARN, info.rate.currentTextColor)
        assertEquals("busy", Skin.WARN, info.load.currentTextColor)
        assertEquals(listOf(Skin.TEXT_2, Skin.TEXT_2), listOf(info.battery.currentTextColor, info.heat.currentTextColor))
        assertOffThePicture()
        fake.dspLoad = 0.97
        advance(300)
        assertEquals("can't keep up", Skin.ERROR, info.load.currentTextColor)
    }

    /**
     * HDZero: its mode, and the share of its blocks received corrupt, whole (amber from 1 in 100, red from 1 in 10); its
     * sample rate, 40 MS/s whatever.
     */
    @Test
    fun anHdzeroWatchSaysItsModeAndItsCorruptBlocks() {
        Settings(app).hdzero = true
        fake.hdzBlocks = 21600L to 0L
        fake.gainAuto = true
        watchingFullScreen()
        layOut()
        assertTrue("the gain straight under the rate", boxOf(info.gain)[1] - boxOf(info.rate)[3] < info.dpi(8f))
        assertTrue(figures().toString(), "40 MS/s" in figures())
        assertEquals(listOf("F2", "5760 MHz", "HDZero 720p60"), channelFigures())
        fake.hdzBlocks = 11 * 21600L to 120L   // 10 frames more, 12 corrupt blocks a frame: 1 in 1800
        advance(300)
        assertTrue(figures().toString(), "Corrupt <1%" in figures())
        assertEquals(Skin.TEXT, info.signal.currentTextColor)
        fake.hdzBlocks = 21 * 21600L to 120L + 10 * 432   // 432 a frame: 1 in 50
        advance(300)
        assertEquals(Skin.WARN, info.signal.currentTextColor)
        fake.hdzBlocks = 31 * 21600L to 120L + 10 * 432 + 10 * 10800   // half of them: 1 in 6 of the window's
        advance(300)
        assertEquals(Skin.ERROR, info.signal.currentTextColor)
        assertFalse(figures().toString(), figures().any { it.startsWith("Lock") })
        assertOffThePicture()
        // hiding off: nothing judged, nothing said
        fake.hdzBlocks = null
        advance(WatchFigures.WINDOW_MS + 300)
        assertFalse(figures().toString(), figures().any { it.startsWith("Corrupt") })
    }

    /** Record at the top right, the clip's time under it once it runs; a tap on a figure is the picture's. */
    @Test
    fun theRecordButtonIsTopRightAndItsClipsTimeUnderIt() {
        watchingFullScreen()
        val record = recordButton(R.string.record)
        assertSame(info, record.parent)
        tapOn(info.channel)
        assertEquals("the MENU button", View.VISIBLE, hint.visibility)
        assertEquals(null, fake.clipDone)
        looper.idleFor(Duration.ofMillis(MainActivity.HINT_MS + 800))
        assertEquals(View.GONE, hint.visibility)
        assertEquals(View.GONE, info.time.visibility)
        tapOn(record)
        assertNotNull(fake.clipDone)
        assertEquals("a tap on the button is not a tap on the picture", View.GONE, hint.visibility)
        assertTrue(recordButton(R.string.record_stop).isShown)
        advance(3200)
        layOut()
        assertEquals("00:03", info.time.text.toString())
        assertEquals("a touch target 56 dp square", record.dpi(56f), record.width)
        assertEquals("under the button, below its touch target", at(record)[0], at(info.time)[0], 2f)
        assertTrue(boxOf(info.time)[1] >= boxOf(record)[3])
        assertTrue("over the link's", boxOf(info.time)[3] < boxOf(info.antennaA)[1])
        assertTrue("against the screen's right edge", boxOf(record)[2] >= root.width - record.dpi(24f))
        assertOffThePicture()
    }

    /** A 16:9 picture leaves a phone 91 dp either side: the columns still fit, a figure on two lines where it must. */
    @Test
    fun aWidePicturesNarrowerBarsStillHoldTheColumns() {
        Settings(app).wide = true
        fake.diversity = "best"
        fake.gainAuto = true
        watchingFullScreen()
        assertEquals(listOf("F2", "5760 MHz", "NTSC"), channelFigures())
        assertEquals(listOf("A 24 dB", "B 19 dB", "Lock 95%", "USB 100%", "CPU 30%", "40 MS/s", "Gain 30 dB"), linkFigures())
        assertOffThePicture()
    }

    /** A screen too short for a column of every figure: the highest ranks give way, the antennas and the lock stay. */
    @Test
    fun whereAColumnHasNoRoomTheLeastFiguresGiveWay() {
        fake.diversity = "best"
        fake.gainAuto = true
        fake.fallback = true
        watchingFullScreen()
        assertEquals(7, linkFigures().size)
        val kept = shown(2400, 560).filter { it !in channelSide }.words()
        assertTrue(kept.toString(), kept.size < 7)
        assertTrue(kept.toString(), kept.containsAll(listOf("A 24 dB", "B 19 dB", "Lock 95%")))
        assertFalse("gain goes first", kept.any { it.startsWith("Gain") })
        assertTrue("the channel stays", "F2" in shown(2400, 560).words())
        assertEquals("all back on a taller screen", 7, linkFigures().size)
    }

    /** The phone's battery is of Fullscreen Info's Minimal, so among the last to give way: before it, the frequency. */
    @Test
    fun theBatteryOutlastsTheFrequency() {
        @Suppress("DEPRECATION")
        app.sendStickyBroadcast(Intent(Intent.ACTION_BATTERY_CHANGED).putExtra(BatteryManager.EXTRA_TEMPERATURE, 364)
            .putExtra(BatteryManager.EXTRA_LEVEL, 54).putExtra(BatteryManager.EXTRA_SCALE, 100))
        watchingFullScreen()
        drainPhoneState()
        advance(300)
        assertTrue(channelFigures().toString(), "54%" in channelFigures() && "5760 MHz" in channelFigures())
        val kept = (1080 downTo 200 step 20).map { h -> shown(2400, h).let { (info.mhz in it) to (info.battery in it) } }
        assertTrue("never the frequency without the battery: $kept", kept.none { (mhz, battery) -> mhz && !battery })
        assertTrue("a screen with room for the battery and not the frequency: $kept",
            kept.any { (mhz, battery) -> battery && !mhz })
    }

    /** No black to keep to: a line over the picture's foot, the channel's from the left edge, the link's to the right. */
    @Test
    fun aPictureThatFillsTheScreenHasTheSectionOverItsFoot() {
        Settings(app).fit = Settings.CROP
        watchingFullScreen()
        assertEquals(listOf("F2", "5760 MHz", "NTSC", "A 27 dB", "Lock 95%", "USB 100%", "CPU 30%", "40 MS/s"), figures())
        val boxes = shown().map { boxOf(it) }
        assertEquals("one line", 1, boxes.map { ((it[1] + it[3]) / 2).toInt() }.distinct().size)
        val lefts = boxes.map { it[0] }
        assertEquals(lefts.sorted(), lefts)
        assertTrue("the link's at the right", boxOf(info.mhz)[0] < root.width / 2 && boxOf(info.usb)[2] > root.width / 2)
        assertEquals("the last against the screen's right edge, as far in as a column",
            root.width - info.dpi(InfoLine.SIDE_PAD_DP).toFloat(), boxOf(info.rate)[2], 1.5f)
        assertTrue("the Record button at the top right", at(info.record)[1] < root.height * 0.2f &&
            at(info.record)[0] > root.width * 0.9f)
        assertEquals("the channel from the screen's left edge, as far in as a column", info.dpi(InfoLine.SIDE_PAD_DP).toFloat(),
            boxOf(info.channel)[0], 1.5f)
        assertTrue(boxes.all { it[3] <= root.height })
        tap(root, 300f, 300f)
        assertTrue("the MENU button is above the line", at(hint, 0f, 1f)[1] <= boxes.minOf { it[1] })
    }

    /**
     * Every figure of a watch with two antennas and automatic gain fits in a phone's line, none given way; the same gap
     * between each two of a group, what room is over between the channel's and the link's.
     */
    @Test
    fun aPhonesLineHasRoomForEveryFigure() {
        Settings(app).fit = Settings.CROP
        fake.diversity = "best"
        fake.gainAuto = true
        @Suppress("DEPRECATION")
        app.sendStickyBroadcast(Intent(Intent.ACTION_BATTERY_CHANGED).putExtra(BatteryManager.EXTRA_TEMPERATURE, 364)
            .putExtra(BatteryManager.EXTRA_LEVEL, 54).putExtra(BatteryManager.EXTRA_SCALE, 100))
        fake.carrierMhz = 5760.3
        watchingFullScreen()
        drainPhoneState()
        advance(300)
        assertEquals(listOf("F2", "5760 MHz", "+0.3 MHz", "NTSC", "54%", "36 °C", "A 24 dB", "B 19 dB", "Lock 95%",
            "USB 100%", "CPU 30%", "40 MS/s", "Gain 30 dB"), figures())
        for ((a, b) in shown().zipWithNext()) {
            if (a === info.heat) {
                assertTrue("the middle", boxOf(b)[0] - boxOf(a)[2] >= info.dpi(InfoLine.MIDDLE_DP))
                continue
            }
            val gap = if (a === info.channel) InfoLine.CHANNEL_GAP_DP else InfoLine.GAP_DP
            // (the Lock's place holds 100 %, a digit more than 95 %: the link's to their places' right ends)
            val slack = if (b === info.signal) 1.5f else 0f
            assertEquals("${a.text} to ${b.text}", info.dpi(gap) + slack, boxOf(b)[0] - boxOf(a)[2], 1f)
        }
        assertEquals("the gain against the screen's right edge", root.width - info.dpi(InfoLine.SIDE_PAD_DP).toFloat(),
            boxOf(info.gain)[2], 1.5f)
    }

    /** The scaling changed in the menu: when it closes the section is where the picture now leaves room, or over it. */
    @Test
    fun theSectionFollowsTheViewSettingsWhenTheMenuCloses() {
        watchingFullScreen()
        assertTrue("left of the picture", boxOf(info.channel)[2] <= picture().left)
        activity.onBackPressed()
        fades()
        viewTab()
        pick(control(R.string.scaling) as Segmented, 2, 3)   // crop
        assertEquals(Settings.CROP, savedSettings().fit)
        closeTheMenu()
        advance(300)
        layOut()
        assertEquals("one line over the picture's foot", 1, shown().map { boxOf(it)[3].toInt() / 10 }.distinct().size)
        activity.onBackPressed()
        fades()
        viewTab()
        pick(control(R.string.scaling) as Segmented, 0, 3)   // fit
        closeTheMenu()
        advance(300)
        assertTrue(boxOf(info.channel)[2] <= picture().left)
        assertOffThePicture()
    }

    /**
     * The View tab's Fullscreen Info: Minimal keeps the channel, the antennas, the picture's share and the phone's
     * battery; None no figures, the Record button still; Full them all again. Each is kept.
     */
    @Test
    fun infoSetsHowManyFiguresThereAre() {
        @Suppress("DEPRECATION")
        app.sendStickyBroadcast(Intent(Intent.ACTION_BATTERY_CHANGED).putExtra(BatteryManager.EXTRA_TEMPERATURE, 364)
            .putExtra(BatteryManager.EXTRA_LEVEL, 54).putExtra(BatteryManager.EXTRA_SCALE, 100))
        watchingFullScreen()
        drainPhoneState()
        advance(300)
        assertEquals(listOf("F2", "5760 MHz", "NTSC", "54%", "36 °C"), channelFigures())
        fun choose(d: InfoDetail) {
            activity.onBackPressed()
            fades()
            viewTab()
            pick(control(R.string.info_detail) as Segmented, d.ordinal, InfoDetail.entries.size)
            assertEquals(d, savedSettings().infoDetail)
            closeTheMenu()
            advance(300)
        }
        choose(InfoDetail.MINIMAL)
        assertEquals(listOf("F2", "54%"), channelFigures())
        assertEquals(listOf("A 27 dB", "Lock 95%"), linkFigures())
        assertOffThePicture()
        choose(InfoDetail.NONE)
        assertTrue(info.isShown)
        assertEquals(emptyList<String>(), figures())
        assertTrue("the Record button stays", recordButton(R.string.record).isShown)
        choose(InfoDetail.FULL)
        assertEquals(listOf("F2", "5760 MHz", "NTSC", "54%", "36 °C"), channelFigures())
        assertEquals(listOf("A 27 dB", "Lock 95%", "USB 100%", "CPU 30%", "40 MS/s"), linkFigures())
    }

    /** Goggles: nothing lies across the two eyes' pictures, the Record button neither; without them the section is back. */
    @Test
    fun withGogglesOnThereIsNoSection() {
        Settings(app).goggles = true
        watchingFullScreen()
        assertFalse(info.isShown)
        assertEquals(emptyList<String>(), figures())
        assertFalse(recordButton(R.string.record).isShown)
        activity.onBackPressed()
        fades()
        viewTab()
        click(control(R.string.goggles))
        assertFalse(savedSettings().goggles)
        closeTheMenu()
        advance(300)
        assertTrue(recordButton(R.string.record).isShown)
        assertEquals(listOf("F2", "5760 MHz", "NTSC"), channelFigures())
    }

    /** Auto-record still makes its clip with goggles on, where there is no button to press. */
    @Test
    fun withGogglesOnAutoRecordStillRecords() {
        Settings(app).apply { goggles = true; autoRecord = true }
        running()
        closeTheMenu()
        fake.locked = true
        advance(1500)
        assertNotNull(fake.clipDone)
        assertFalse(info.isShown)
    }

    @Test
    fun aScanHasNoFigures() {
        plug(adapter(), broadcast = false)
        launch()   // no channel saved: the first run scans
        assertEquals(State.RUNNING, link.state)
        advance(300)
        closeTheMenu()
        advance(300)
        assertEquals("scan", fake.mode)
        assertTrue(info.isShown)
        assertEquals(emptyList<String>(), figures())
        assertFalse(info.record.isShown)
    }

    // ------------------------------------------------------------------------------------------ the IQ capture's button
    private val captureSays get() = info.capture.text.toString().removePrefix("IQ\n")

    /** The capture's button wanted, [then] what is done in the Developer options, and the menu closed, on another tab and
     * with no picture. */
    private fun withDevOptions(then: () -> Unit = {}) {
        Settings(app).captureButton = true
        running()
        showTab(R.string.tab_signal)
        click(pill(R.string.dev_options))
        then()
        menu.showTab(Tab.VIEW, animate = false)
        closeTheMenu()
        advance(300)
        layOut()
    }

    /** Its switch is off at first, and kept: the Developer options need not be opened for it again. */
    @Test
    fun theCaptureButtonIsThereWithItsSwitchOn() {
        watchingFullScreen()
        layOut()
        assertFalse(info.capture.isShown)
        fun press() {
            click(control(R.string.dev_capture_over_picture))
            closeTheMenu()
            advance(300)
            layOut()
        }
        activity.onBackPressed()
        fades()
        showTab(R.string.tab_signal)
        click(pill(R.string.dev_options))
        press()
        assertTrue(savedSettings().captureButton)
        assertTrue(info.capture.isShown)
        assertTrue("under the Record button", boxOf(info.capture)[1] >= boxOf(info.record)[3])
        assertOffThePicture()
        activity.onBackPressed()
        fades()
        press()
        assertFalse(savedSettings().captureButton)
        assertFalse(info.capture.isShown)
    }

    @Test
    fun theCaptureButtonIsThereFromTheStartOnceSwitchedOn() {
        Settings(app).captureButton = true
        watchingFullScreen()
        layOut()
        assertTrue(info.capture.isShown)
    }

    @Test
    fun theCaptureButtonIsAwayWithGogglesOn() {
        Settings(app).apply { captureButton = true; goggles = true }
        watchingFullScreen()
        layOut()
        assertFalse(info.capture.isShown)
    }

    /** It captures what the menu's button does: the length set there, taken back as there. */
    @Test
    fun theCaptureButtonDoesWhatTheMenusDoes() {
        withDevOptions { pick(control(R.string.dev_capture_length) as Segmented, 0, DevOptions.LENGTHS_S.size) }
        assertEquals(str(R.string.dev_capture_button), captureSays)
        tapOn(info.capture)
        advance(300)
        assertEquals(2.0, fake.last("record")!!.args[0])
        assertEquals(str(R.string.cancel), captureSays)
        tapOn(info.capture)
        assertEquals(0.0, fake.last("record")!!.args[0])
    }

    @Test
    fun theCaptureButtonStopsASeries() {
        withDevOptions { click(control(R.string.dev_capture_again)) }
        tapOn(info.capture)
        fake.recordingRuns(doneS = 0.5)
        advance(300)
        assertEquals(str(R.string.dev_capture_stop), captureSays)
        tapOn(info.capture)
        advance(300)
        assertEquals("the one under way runs to its end", str(R.string.dev_capture_running), captureSays)
        assertFalse(info.capture.isEnabled)
    }

    @Test
    fun theCaptureButtonIsGreyedDuringAUsbCheck() {
        withDevOptions {
            click(pill(R.string.usb_check_start))
            fake.streamTestRuns(40.0, 0.3)
        }
        assertTrue(info.capture.isShown)
        assertFalse(info.capture.isEnabled)
    }

    /** How a capture ended, for a moment; then it is there to be pressed again. */
    private fun assertSaysForAMoment(outcome: Int) {
        assertEquals(str(outcome), captureSays)
        assertTrue(info.capture.isEnabled)
        advance(DevTools.SAID_S * 1000L)
        assertEquals(str(R.string.dev_capture_button), captureSays)
    }

    @Test
    fun theCaptureButtonSaysSavedForAMoment() {
        withDevOptions()
        tapOn(info.capture)
        fake.recordingRuns(doneS = 5.0)
        fake.recordingEnds()
        waitUntil("the capture saved") { advance(50); captureSays == str(R.string.info_iq_saved) }
        assertSaysForAMoment(R.string.info_iq_saved)
    }

    @Test
    fun theCaptureButtonSaysFailedForAMoment() {
        withDevOptions()
        tapOn(info.capture)
        fake.recordingFails()
        advance(300)
        assertSaysForAMoment(R.string.info_iq_failed)
    }
}
