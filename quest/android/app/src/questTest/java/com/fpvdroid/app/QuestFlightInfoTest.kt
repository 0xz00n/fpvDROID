package com.fpvdroid.app

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertSame
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment
import org.robolectric.annotation.Config

/** What the pilot sees on receiver or signal loss and unsupported HDZero modes. */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35])
class QuestFlightInfoTest {
    @Test
    fun resumingOfflineClearsLivePeaksButKeepsRecentChannelHistory() {
        val app = RuntimeEnvironment.getApplication()
        val settings = questSettings(app.getSharedPreferences("xr-spectrum", 0))
        settings.spectrumSystem = ChannelSystem.ANALOG
        val options = QuestOptions(settings).apply {
            section = Section.SPECTRUM
            spectrumBand = 'R'
            sweep = true
        }
        val signal = Signal(5650.0, 5666.0, SignalKind.HDZERO_NARROW, "HDZero narrow")
        val live = Spectrum(5635.0, 1.0, FloatArray(321), listOf(Carrier(5658.0, 16.0, 35f, signal.kind)),
            sweeps = 1, signals = listOf(signal))
        options.spectrum = live
        options.lastSweep.note(live, 1000)
        fun page() = checkNotNull(options.page(null, 2000, List(8) { "" }, "", "", ""))
        val shown = page()
        val peak = shown.tiles.indexOfFirst { it.action == Option.PEAK }
        assertTrue(peak >= 0)
        assertTrue(options.acceptsSpectrumTap(shown))

        // No link change is delivered if the receiver is removed while the activity is stopped.
        options.clearLiveRadio()
        val offline = page()
        assertFalse(options.sweep)
        assertNull(offline.graph)
        assertTrue(offline.peaks.isEmpty())
        assertFalse(shown.matches(offline, peak))
        assertFalse(options.acceptsSpectrumTap(shown))
        assertTrue(options.acceptsSpectrumTap(offline))
        assertEquals(shown.plan, offline.plan)
        assertEquals(listOf(signal), options.lastSweep.over(listOf(Channel('R', 1, 5658)), 2000))
    }

    private fun hdZero(mode: String, decoded: Boolean, picture: Boolean = false,
                       kind: String = "hdzero", activity: String = "watch") = RadioStatus.parse(
        """{"mode":"$activity","kind":"$kind","usb3":true,"watch_msps":40,
            "video":{"locked":$picture,"std":"HDZero $mode","fps":0},
            "hdz":{"locked":true,"mode":"$mode","decoded":$decoded}}"""
    )

    @Test
    fun unsupportedVtxModesHaveMenuAndSignalAdviceEvenWithFlightInfoOff() {
        val app = RuntimeEnvironment.getApplication()
        val settings = questSettings(app.getSharedPreferences("xr-tests", 0))
        settings.hdzero = true
        settings.infoDetail = InfoDetail.NONE
        val info = QuestFlightInfo({ settings.infoDetail }) { "F2" }
        val options = QuestOptions(settings).apply { section = Section.SIGNAL }
        for (mode in listOf("1080p24", "720p50", "720p30")) {
            val status = hdZero(mode, decoded = false)
            val warning = checkNotNull(status.hdZeroWarning())
            assertEquals("Unsupported $mode", warning.title)
            assertTrue("720p60" in warning.advice && "1080p30" in warning.advice && "540p" in warning.advice)
            val figures = StatusWords(app).figures(status, null)
            val page = checkNotNull(options.page(status, 1000, List(8) { "" }, "",
                warning.signalFigures(figures), ""))
            assertEquals("${warning.title}. ${warning.advice}\n$figures", page.caption)
            val flight = info.update(1000, status)
            assertFalse(PanelState(flight = flight).hudVisible(false))
        }
    }

    @Test
    fun searchRecoveryAndOtherSourcesDoNotShowUnsupportedModeAdvice() {
        assertNull(hdZero("720p60", decoded = true).hdZeroWarning())
        assertNull(hdZero("720p60", decoded = true, picture = true).hdZeroWarning())
        assertNull(hdZero("1080p24", decoded = false, picture = true).hdZeroWarning())
        assertNull(hdZero("1080p24", decoded = false, kind = "analog").hdZeroWarning())
        assertNull(hdZero("1080p24", decoded = false, activity = "scan").hdZeroWarning())
        assertNull(hdZero("", decoded = false).hdZeroWarning())
        assertNull(RadioStatus.parse("""{"mode":"watch","kind":"hdzero","video":{"locked":false},
            "hdz":{"mode":"720p50"}}""").hdZeroWarning())
    }

    // An explicit absence flag overrides lock and fps. The shared analog decoder supplies counts instead.
    private fun watch(signalAbsent: Boolean? = null): RadioStatus {
        val flag = signalAbsent?.let { ",\"signalAbsent\":$it" }.orEmpty()
        return RadioStatus.parse(
            """{"mode":"watch","gain_db":30,"watch_msps":40,"snr_db":8,
                "video":{"locked":true,"std":"NTSC","fps":59.94$flag}}"""
        )
    }

    @Test
    fun fullChangesImmediatelyOnSearchAndRecoveryWithinOneRefreshInterval() {
        val info = QuestFlightInfo({ InfoDetail.FULL }) { "R1" }
        val live = watch()
        val snow = watch(signalAbsent = true)
        assertFalse(checkNotNull(live.video).signalAbsent)
        assertTrue(checkNotNull(live.video).locked)
        assertFalse(checkNotNull(snow.video).locked)
        val line = info.update(1000, live)
        assertTrue("60 fps" in line && "NTSC" in line)
        assertSame(line, info.update(1100, live))
        assertEquals("R1    8 dB    NO SIGNAL    30 dB gain    40 MS/s", info.update(1250, snow))
        assertEquals(line, info.update(1500, watch(signalAbsent = false)))
        assertEquals("", info.update(1750, null))
    }

    @Test
    fun sharedDecoderSearchCountersRefreshFlightInfoBeforeTheNextSecond() {
        fun analog(holding: Boolean, acquisitions: Int, losses: Int) = RadioStatus.parse(
            """{"mode":"watch","kind":"analog","snr_db":8,"video":{"locked":false,"holding":$holding,
                "acquisitions":$acquisitions,"losses":$losses,"fps":59.94}}"""
        )
        val info = QuestFlightInfo({ InfoDetail.MINIMAL }) { "R1" }
        val live = info.update(1000, watch())
        assertSame(live, info.update(1250, analog(holding = true, acquisitions = 2, losses = 1)))
        val searching = analog(holding = false, acquisitions = 2, losses = 2)
        assertEquals("R1    8 dB    NO SIGNAL", info.update(1500, searching))
        assertEquals(live, info.update(1750, analog(holding = false, acquisitions = 3, losses = 2)))
    }

    @Test
    fun minimalKeepsReceptionAndHiddenStaysEmpty() {
        val snow = watch(signalAbsent = true)
        val minimal = QuestFlightInfo({ InfoDetail.MINIMAL }) { "R1" }
        assertEquals("R1    8 dB    NO SIGNAL", minimal.update(1000, snow))
        assertEquals("R1    8 dB    60 fps", minimal.update(1250, watch()))
        val hidden = QuestFlightInfo({ InfoDetail.NONE }) { "R1" }
        assertEquals("", hidden.update(1000, watch()))
        assertEquals("", hidden.update(1250, snow))
    }
}
