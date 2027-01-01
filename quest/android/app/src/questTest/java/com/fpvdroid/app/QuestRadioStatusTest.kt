package com.fpvdroid.app

import android.os.Handler
import android.os.Looper
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment
import org.robolectric.annotation.Config
import org.robolectric.shadows.ShadowSystemClock
import java.time.Duration

/** When the shared receiver has enough evidence to report a search. A weak picture can still have a held line grid. */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35])
class QuestRadioStatusTest {
    private fun video(fields: String, kind: String = "analog", mode: String = "watch") =
        checkNotNull(RadioStatus.parse("""{"mode":"$mode","kind":"$kind","video":{$fields}}""").video)

    private val search = """"locked":false,"holding":false,"lock":0,"std":"NTSC","fps":59.94"""
    private val lost = """"acquisitions":1,"losses":1"""
    private val weak = """"locked":true,"holding":true,"lock":0,"std":"NTSC","acquisitions":1,"losses":0"""

    @Test
    fun onlyAnAnalogWatchWithBalancedCountersInfersSearch() {
        val initial = """$search,"acquisitions":0,"losses":0"""
        assertTrue(video(initial).signalAbsent)
        assertTrue(video("$search,$lost").signalAbsent)
        assertFalse(video(initial, kind = "hdzero").signalAbsent)
        assertFalse(video(initial, mode = "scan").signalAbsent)
        assertFalse(video(search).signalAbsent)
        assertFalse(video("""$search,"losses":0""").signalAbsent)
        assertFalse(video("""$search,"acquisitions":1,"losses":0""").signalAbsent)
        assertFalse(video("""$search,"acquisitions":2,"losses":1""").signalAbsent)
        assertFalse(video("""$search,"acquisitions":1.5,"losses":1""").signalAbsent)
        assertFalse(video("""$lost,"locked":true,"holding":false""").signalAbsent)
        assertFalse(video("""$lost,"locked":false,"holding":true""").signalAbsent)
        assertTrue(video(weak).locked)
    }

    @Test
    fun explicitStatusWinsInBothDirections() {
        assertFalse(video("""$search,$lost,"signalAbsent":false""").signalAbsent)
        val snow = video("""$weak,"signalAbsent":true""")
        assertTrue(snow.signalAbsent)
        assertFalse(snow.locked)
    }

    @Test
    fun searchEndsAutoRecordingEvenWhenTheLastPictureStaysLive() {
        val engine = FakeEngine()
        val settings = Settings(RuntimeEnvironment.getApplication()).apply { autoRecord = true }
        val dvr = DvrControl(engine, engine, settings, Handler(Looper.getMainLooper()),
            {}, { error("Recording refused") }, {}, { _, _ -> }, { _, _ -> })
        fun poll(ms: Long, fields: String) {
            ShadowSystemClock.advanceBy(Duration.ofMillis(ms))
            dvr.update(video(fields), watching = true)
        }
        try {
            poll(0, weak)
            poll(1_000, weak)
            assertTrue(dvr.state is RecordState.Recording)
            poll(12_000, weak)
            assertFalse(engine.clipStopped)
            poll(250, "$search,$lost")
            poll(9_999, "$search,$lost")
            assertFalse(engine.clipStopped)
            poll(1, "$search,$lost")
            assertTrue(engine.clipStopped)
        } finally {
            dvr.close()
        }
    }
}
