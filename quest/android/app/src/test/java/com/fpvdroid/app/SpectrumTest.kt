package com.fpvdroid.app

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35])
class SpectrumTest {
    @Test
    fun savedDjiIndicesKeepTheirChannelPlans() {
        assertEquals(listOf("DJI V1/V2", "DJI O3", "DJI O4"), Plans.dji.map { it.title })
    }

    /** The radio's signals as the app reads them: each kind it knows, with its span, label and whether it is active; a kind it does not know yet is left out. */
    @Test
    fun theSignalsOfTheSpectrumAreReadAndAnUnknownKindIsSkipped() {
        val sp = Spectrum.parse("""{"first_mhz":5735.0,"bin_mhz":0.5,"db":[0,0,0],"carriers":[{"mhz":5745.0,"width":16.5,"snr":12.0,"kind":"later"}],
            "signals":[{"lo_mhz":5726.0,"hi_mhz":5744.0,"kind":"dji","label":"DJI","active":true},
            {"lo_mhz":5735.0,"hi_mhz":5755.0,"kind":"later","label":"Later 149","active":false},
            {"lo_mhz":5755.4,"hi_mhz":5782.5,"kind":"hdzero","label":"HDZero","active":false}]}""")!!
        assertEquals(listOf(Signal(5726.0, 5744.0, SignalKind.DJI, "DJI"), Signal(5755.4, 5782.5, SignalKind.HDZERO, "HDZero", active = false)),
            sp.signals)
        assertEquals(null, sp.carriers.single().kind)
        assertTrue(Spectrum.parse("""{"first_mhz":5735.0,"bin_mhz":0.5,"db":[0],"carriers":[]}""")!!.signals.isEmpty())
    }

    /** The radio's networks as it sends them: signals of kind "wifi", the label as it is (an en dash), a broken one left out. */
    @Test
    fun theRadiosNetworksAreReadAsSent() {
        val sp = Spectrum.parse("""{"first_mhz":5635,"bin_mhz":0.5,"db":[0,null],"carriers":[],"signals":[""" +
            """{"lo_mhz":5490.0,"hi_mhz":5570.0,"kind":"wifi","label":"Wi-Fi 100\u2013112","active":true},""" +
            """{"lo_mhz":5600,"hi_mhz":5580,"kind":"wifi","label":"Wi-Fi 120","active":false}]}""")
        assertEquals(listOf(Signal(5490.0, 5570.0, SignalKind.WIFI, "Wi-Fi 100\u2013112", true)), sp!!.signals)
    }
}
