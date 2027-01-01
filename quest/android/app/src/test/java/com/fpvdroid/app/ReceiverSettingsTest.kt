package com.fpvdroid.app

import com.fpvdroid.app.UsbLink.State
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35], shadows = [RecordingUsbManager::class])
class ReceiverSettingsTest : ReceiverSteps() {
    @Test
    fun invalidSavedRetentionLimitKeepsAllClips() {
        val prefs = app.getSharedPreferences("settings", android.content.Context.MODE_PRIVATE)
        val clips = List(3) { SavedClip(it.toLong(), 800_000_000L, 5000, it.toLong(), "$it.mp4") }
        for (limit in listOf(-1, Int.MIN_VALUE, 10001, 0)) {
            prefs.edit().putInt("dvr_keep_gb", limit).apply()
            val settings = Settings(prefs)
            assertEquals(0, settings.dvrKeepGb)
            assertTrue(oldestBeyond(clips, settings.dvrKeepBytes).isEmpty())
        }
        prefs.edit().putInt("dvr_keep_gb", 1).apply()
        assertEquals(clips.take(2), oldestBeyond(clips, Settings(prefs).dvrKeepBytes))
    }

    /** Hide static rows was a switch: on held a row for two frames at most, which is one of its choices now. */
    @Test
    fun aSavedHoldSwitchBecomesTwoFramesOrOff() {
        fun saved(holdTorn: Boolean? = null): Int {
            val p = app.getSharedPreferences("settings", android.content.Context.MODE_PRIVATE)
            p.edit().clear().apply { if (holdTorn != null) putBoolean("hold_torn", holdTorn) }.commit()
            return Settings(app).holdFrames
        }
        assertEquals(0, saved())
        assertEquals(2, saved(holdTorn = true))
        assertEquals(0, saved(holdTorn = false))
        Settings(app).holdFrames = 1   // and once chosen, the choice is what is read
        assertEquals(1, Settings(app).holdFrames)
    }

    /** The sample rate was a switch, 40 or 20: 40 fell back to 20 when it kept dropping out, which is Auto now. */
    @Test
    fun aSavedRateSwitchBecomesAutoOr20() {
        fun saved(rate40: Boolean? = null): SampleRate {
            val p = app.getSharedPreferences("settings", android.content.Context.MODE_PRIVATE)
            p.edit().clear().apply { if (rate40 != null) putBoolean("rate40", rate40) }.commit()
            return Settings(app).sampleRate
        }
        assertEquals(SampleRate.AUTO, saved())   // nothing saved: the default, Auto
        assertEquals(SampleRate.AUTO, saved(rate40 = true))
        assertEquals(SampleRate.R20, saved(rate40 = false))
        Settings(app).sampleRate = SampleRate.R40   // and once chosen, the choice is what is read
        assertEquals(SampleRate.R40, Settings(app).sampleRate)
    }

    /**
     * A saved Off or a disabled legacy diversity switch selects Best. An enabled switch selects Combine.
     */
    @Test
    fun aSavedDiversityOffBecomesBest() {
        fun saved(on: Boolean? = null, mode: String? = null): Diversity {
            val p = app.getSharedPreferences("settings", android.content.Context.MODE_PRIVATE)
            p.edit().clear().apply {
                if (on != null) putBoolean("diversity", on)
                if (mode != null) putString("diversity_mode", mode)
            }.commit()
            return Settings(app).diversity
        }
        assertEquals(Diversity.COMBINE, saved())   // nothing saved: the default, Combine
        assertEquals(Diversity.COMBINE, saved(on = true))
        assertEquals(Diversity.BEST, saved(on = false))
        assertEquals(Diversity.BEST, saved(mode = "OFF"))
        assertEquals(Diversity.BEST, saved(on = true, mode = "OFF"))
        assertEquals(Diversity.COMBINE, saved(on = false, mode = "COMBINE"))   // a mode saved is what counts
        Settings(app).diversity = Diversity.BEST   // and once chosen, the choice is what is read
        assertEquals(Diversity.BEST, Settings(app).diversity)
    }

    @Test
    fun savedManualGainIsAppliedWhenTheRadioOpens() {
        val s = Settings(app)
        s.gainAuto = false
        s.gainDb = 20f
        running()
        val opened = fake.calls.indexOfFirst { it.name == "open" }
        assertTrue(fake.calls.drop(opened).contains(call("setGain", 20.0)))
    }

    @Test
    fun statusWithNanDoesNotCrashAndTheNextGoodOneIsUsed() {
        running()
        fake.rawStatus += """{"open":true,"banks":nan}"""
        advance(500)
        assertEquals(State.RUNNING, link.state)
        assertTrue(fake.rawStatus.isEmpty())
        advance(500)
        assertEquals(5760e6, checkNotNull(status).watchHz, 0.0)
        assertEquals(1, fake.count("open"))
        assertEquals(0, fake.count("close"))
    }

    /** Text that org.json cannot read at all (cut short, not JSON): skipped, the next status is used. */
    @Test
    fun unreadableStatusIsSkippedAndTheNextGoodOneIsUsed() {
        running()
        fake.rawStatus += """{"open":true,"banks":"""
        fake.rawStatus += "not json"
        advance(250 * 3)
        assertEquals(State.RUNNING, link.state)
        assertTrue(fake.rawStatus.isEmpty())
        advance(500)
        assertEquals(5760e6, checkNotNull(status).watchHz, 0.0)
        assertEquals(0, fake.count("close"))
    }

    /** A non-finite frame rate in a full status must display as zero, even while locked. */
    @Test
    fun nanAndInfInTheMeasurementsOfAFullStatusDoNotCrash() {
        running()
        fake.locked = true
        val good = fake.status()
        val bad = good.replace(Regex("\"dsp_load\":[^,]*"), "\"dsp_load\":nan")
            .replace(Regex("\"snr_db\":[^,]*"), "\"snr_db\":-nan")
            .replace(Regex("\"snr_a\":[^,]*"), "\"snr_a\":-inf")
            .replace(Regex("\"fps\":[^,]*"), "\"fps\":inf")
        assertTrue(bad, bad.contains("dsp_load\":nan") && bad.contains("snr_db\":-nan") && bad.contains("fps\":inf"))
        val malformed = RadioStatus.parse(bad)
        assertEquals(0.0, checkNotNull(malformed.video).fps, 0.0)
        repeat(3) { fake.rawStatus += bad }
        advance(1000)
        assertEquals(State.RUNNING, link.state)
        val detail = QuestFlightInfo({ InfoDetail.FULL }) { "R1" }.update(0, malformed)
        assertTrue(detail, Regex("""\b0 fps\b""").containsMatchIn(detail))
    }

    /** A pilot whose frequency came out as nan (the scan's measurement, not the app's): no crash. */
    @Test
    fun pilotWithNanFrequencyDoesNotCrashPolling() {
        running()
        val good = fake.status()
        val bad = good.replace(Regex("\"pilots\":\\[\\]"), "\"pilots\":[{\"mhz\":nan,\"name\":\"\",\"std\":\"NTSC\",\"snr\":20,\"age_s\":0}]")
        assertTrue(bad, bad.contains("mhz\":nan"))
        repeat(3) { fake.rawStatus += bad }
        advance(1000)
        assertEquals(State.RUNNING, link.state)
    }
}
