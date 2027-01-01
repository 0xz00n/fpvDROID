package com.fpvdroid.app

import org.junit.Assert.assertEquals
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment
import org.robolectric.annotation.Config

/** The lines put together from several texts (strings.xml), word for word in English. */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35])
class StatusWordsTest {
    private val words = StatusWords(RuntimeEnvironment.getApplication())

    private fun figures(status: String, delay: String? = null) =
        words.figures(RadioStatus.parse("{$status}"), delay?.let { PictureDelay.parse("{$it}") })

    @Test
    fun figuresOfTheRadio() {
        assertEquals("USB 2 · processing 0% · 0 dropped · 0 restarts", figures(""))
        assertEquals("USB 3 · 40 MS/s · gain 30 dB · processing 46% · 6 dropped · 1 restart",
            figures(""""usb3":true,"watch_msps":40,"gain_auto":true,"gain_db":30,"dsp_load":0.456,"decode_load":0.2,
                "dropped":1,"stream_dropped":2,"decode_dropped":3,"restarts":1"""))
        // The manual gain control already shows the value. Auto fell back from 40 to 20 MS/s.
        assertEquals("USB 3 · 20 MS/s (40 kept dropping out) · processing 0% · 0 dropped · 12 restarts",
            figures(""""usb3":true,"watch_msps":20,"fallback":true,"gain_db":12,"restarts":12"""))
    }

    @Test
    fun droppedCountIncludesEveryStageAndKeepsTheFullNumber() {
        assertEquals("USB 2 · processing 0% · 1 dropped · 0 restarts", figures(""""stream_dropped":1"""))
        assertEquals("USB 2 · processing 0% · 2147483649 dropped · 0 restarts",
            figures(""""stream_dropped":2147483647,"dropped":1,"decode_dropped":1"""))
    }

    @Test
    fun restartCountDoesNotWrapToTheSingular() {
        assertEquals("USB 2 · processing 0% · 0 dropped · 4294967297 restarts", figures(""""restarts":4294967297"""))
    }

    @Test
    fun untimedBottomDoesNotShowZeroDelay() {
        val radio = "USB 2 · processing 0% · 0 dropped · 0 restarts"
        val partial = "Picture delay 9 ms at the top, bottom unavailable"
        assertEquals(radio, figures("", """"shown_top_ms":9,"shown_bottom_ms":0"""))
        assertEquals("$radio\n$partial, before the display", figures("", """"queued_top_ms":9"""))
        assertEquals(radio, figures("", """"queued_top_ms":0,"queued_bottom_ms":0"""))
    }

    @Test
    fun figuresOfThePictureAndTheAntennas() {
        val radio = "USB 2 · processing 0% · 0 dropped · 0 restarts"
        val antennas = """"snr_a":24.4,"snr_b":18.6,"snr_c":26,"active":1"""
        val queued = """"queued_top_ms":8.6,"queued_bottom_ms":7.2,"queued_slow_ms":20.8,"refresh_hz":120"""
        assertEquals("$radio\nPicture delay 9 ms at the top, 7 at the bottom, before the display · 5% over 21 ms" +
            " · 120 Hz display\nAntenna A 24 dB · B 19 dB · together 26 dB", figures(""""antennas":{"diversity":"combine",$antennas}""", queued))
        assertEquals("$radio\nAntenna A 24 dB · B 19 dB · combined",
            figures(""""kind":"hdzero","antennas":{"diversity":"combine",$antennas}"""))
        assertEquals("$radio\nAntenna A 24 dB · B 19 dB · using B", figures(""""antennas":{"diversity":"best",$antennas}"""))
        assertEquals("nothing measured, one antenna", radio, figures(""""antennas":{"diversity":"off",$antennas}""", ""))
    }

    @Test
    fun processingShowsTheBusierThread() {
        val expected = "USB 2 · processing 91% · 0 dropped · 0 restarts"
        assertEquals(expected, figures(""""dsp_load":0.20,"decode_load":0.91"""))
        assertEquals(expected, figures(""""dsp_load":0.91,"decode_load":0.20"""))
    }
}
