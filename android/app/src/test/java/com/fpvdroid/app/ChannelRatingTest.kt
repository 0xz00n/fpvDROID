package com.fpvdroid.app

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** Which channels are the best to use ([InTheWay], [LastSweep]). desktop/tests/channels_tests.cpp has the same cases. */
class ChannelRatingTest {
    private val wifi = Signal(5735.0, 5755.0, SignalKind.WIFI, "Wi-Fi 149")
    private val idle = wifi.copy(active = false)
    private val hdz = Signal(5866.5, 5893.5, SignalKind.HDZERO, "HDZero")

    private fun rate(mhz: Int, hdzero: Boolean, vararg heard: Signal) = InTheWay.rating(InTheWay.on(mhz, hdzero, true, heard.toList()))
    private fun best(channels: List<Channel>, hdzero: Boolean, beside: Boolean = true) =
        channels.filter { InTheWay.on(it.mhz, hdzero, beside, emptyList()) == null }.joinToString(" ") { it.name }

    @Test
    fun `before any sweep it goes by what the adapter does by itself`() {
        assertEquals("R1 R2 R3 R4 R5", best(Channels.of('R'), false))
        assertEquals("F1 F3 F5 F7", best(Channels.of('F'), false))
        assertEquals("A1 A2 A3 A4 A5 A6 A7 A8", best(Channels.of('A'), false))
        assertEquals("L4 L5 L6 L7 L8", best(Channels.of('L'), false))
        assertEquals("R2 R7 E1 F1 F2 F4", best(HdzBand.RACEBAND.channels, true))
        assertEquals("", best(HdzBand.LOWBAND.channels, true))   // (L5 is clear of the blind spot, but not of the clock)
        assertEquals(InTheWay.ClockLine(5520), InTheWay.on(5510, true, true, emptyList()))
        assertEquals(InTheWay.ClockLine(5920), InTheWay.on(5917, false, true, emptyList()))
        assertEquals(InTheWay.ClockLine(5840), InTheWay.on(5843, false, true, emptyList()))
        assertEquals(InTheWay.ClockLine(5880), InTheWay.on(5880, false, true, emptyList()))
        assertEquals(InTheWay.BlindSpot, InTheWay.on(5769, true, true, emptyList()))
    }

    @Test
    fun `on the channel, at 20 MS per s, the blind spot shows least 2 MHz from the carrier`() {
        assertEquals("R1 R3", best(Channels.of('R'), false, beside = false))
        assertEquals("", best(Channels.of('F'), false, beside = false))
        assertEquals("B1 B2 B6 B7", best(Channels.of('B'), false, beside = false))
        assertEquals("L4 L6", best(Channels.of('L'), false, beside = false))
        assertEquals("R2 R7 E1 F1 F2 F4", best(HdzBand.RACEBAND.channels, true, beside = false))   // always on its channel
        assertEquals(InTheWay.BlindSpot, InTheWay.on(5806, false, false, emptyList()))
        assertEquals(InTheWay.ClockLine(5920), InTheWay.on(5917, false, false, emptyList()))
    }

    @Test
    fun `somebody else's signal takes the channels it reaches into`() {
        assertEquals(Rating.TAKEN, rate(5732, false, wifi))   // R3 reaches into it
        assertEquals(Rating.BEST, rate(5695, false, wifi))
        assertEquals(Rating.BEST, rate(5769, false, wifi))    // R4: 14 MHz from its edge
        assertEquals(Rating.FAIR, rate(5732, false, idle))
        assertEquals(InTheWay.OnAir(wifi), InTheWay.on(5732, false, true, listOf(idle, wifi)))   // the one in use counts
        assertEquals(Rating.TAKEN, rate(5880, false, hdz))
        assertEquals(Rating.TAKEN, rate(5740, true, wifi))
    }

    @Test
    fun `HDZero is looked for on its own channel, and in the way on those next to it`() {
        assertEquals(Rating.BEST, rate(5880, true, hdz))
        val onF1 = Signal(5727.0, 5754.5, SignalKind.HDZERO, "HDZero")   // its middle 0.75 MHz out, as measured
        val narrow = Signal(5731.5, 5748.5, SignalKind.HDZERO_NARROW, "HDZero narrow")
        val taken = { on: Signal -> HdzBand.RACEBAND.channels.filter { rate(it.mhz, true, on) == Rating.TAKEN }.joinToString(" ") { it.name } }
        assertEquals("R3 F2", taken(onF1))
        assertEquals("R3 F2", taken(narrow))
        assertEquals(Rating.BEST, rate(5740, true, onF1))
        assertEquals("R3 F1 F2", taken(wifi))   // anybody else's is in the way on all it reaches into
    }

    @Test
    fun `a sweep counts once it has been over the band, and for ten minutes`() {
        val last = LastSweep()
        fun sweep(at: Double, sweeps: Int, vararg on: Signal) =
            Spectrum(5635.0, 1.0, FloatArray(320), emptyList(), atMhz = at, sweeps = sweeps, signals = on.toList())
        val raceband = Channels.of('R')
        assertNull(last.over(raceband, 0))
        last.note(sweep(5700.0, 0, wifi), 10_000)
        assertNull(last.over(raceband, 10_000))    // it has not been over the band yet
        last.note(sweep(5700.0, 1, wifi), 20_000)
        assertEquals(listOf(wifi), last.over(raceband, 20_000))
        assertNull(last.over(Channels.of('L'), 20_000))    // the low band was not swept
        last.note(sweep(0.0, 0), 400_000)          // the same shown again later
        last.note(sweep(5700.0, 0), 500_000)       // a new one, left before it had been over the band
        assertEquals(listOf(wifi), last.over(raceband, 500_000))
        assertEquals(listOf(wifi), last.over(raceband, 20_000 + LastSweep.KEEP_MS - 1))
        assertNull(last.over(raceband, 20_000 + LastSweep.KEEP_MS))
    }

    /** One look at a sweep is all a band's marks need: whichever span it is swept in has all of its channels. */
    @Test
    fun `a band's channels are all in the span it is swept in`() {
        for ((band, _) in Channels.bands) {
            val (lo, hi) = Plans.span(band)
            assertTrue(Channels.of(band).all { it.mhz > lo && it.mhz < hi })
        }
        for (b in HdzBand.entries) assertTrue(b.channels.all { it.mhz > b.plan.span.first && it.mhz < b.plan.span.second })
    }
}
