package com.fpvdroid.app

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

/**
 * The rule behind the "can't keep up" advice, one status poll at a time, at the edges of its figures
 * (KeepingUpScenariosTest has it in the app). Robolectric only for org.json, which RadioStatus reads with.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35])
class KeepingUpTest {
    private val said = ArrayList<String>()
    private val k = KeepingUp { said.add(it) }

    private fun status(queued: Long = 0, load: Double = 0.3, lateBusy: Long = 0) = RadioStatus.parse(
        """{"mode":"watch","dropped":$queued,"decode_dropped":0,"dsp_load":$load,"decode_load":0,"late_busy":$lateBusy}""")

    @Test
    fun aBlockLostInTheQueuesSaysItAtOnceAndForHoldMs() {
        assertFalse(k.update(status(), true, 0))
        assertTrue(k.update(status(queued = 1), true, 1000))
        assertTrue("held", k.update(status(queued = 1), true, 1000 + KeepingUp.HOLD_MS - 1))
        assertFalse(k.update(status(queued = 1), true, 1000 + KeepingUp.HOLD_MS))
    }

    @Test
    fun aThreadOverFullLoadSaysItAtOnceAndForHoldMs() {
        assertFalse("at the line is not over it", k.update(status(load = KeepingUp.FULL_LOAD), true, 0))
        assertTrue(k.update(status(load = KeepingUp.FULL_LOAD + 0.01), true, 1000))
        assertTrue("held", k.update(status(), true, 1000 + KeepingUp.HOLD_MS - 1))
        assertFalse(k.update(status(), true, 1000 + KeepingUp.HOLD_MS))
    }

    @Test
    fun blocksLostWhileBusySayItWhileTheRadioCountsEnough() {
        assertFalse(k.update(status(lateBusy = KeepingUp.LATE_BLOCKS - 1L), true, 0))
        assertTrue(k.update(status(lateBusy = KeepingUp.LATE_BLOCKS.toLong()), true, 250))
        // not held: how long they count is the radio's window
        assertFalse(k.update(status(lateBusy = KeepingUp.LATE_BLOCKS - 1L), true, 500))
    }

    @Test
    fun outsideAWatchNothingIsSaidNorHeldOver() {
        assertFalse(k.update(status(queued = 3, load = 1.0, lateBusy = 10), false, 0))
        // the queues' count moved on meanwhile: those were not lost by the watch that follows
        assertFalse(k.update(status(queued = 3), true, 250))
    }

    @Test
    fun aReopenedRadiosQueuesCountFromZeroAgain() {
        assertFalse(k.update(status(queued = 5), false, 0))
        assertFalse("fewer than it last had: nothing new as far as it can tell", k.update(status(queued = 1), true, 250))
        k.radioUp()
        assertTrue("counted from 0 after the reopen: one lost", k.update(status(queued = 1), true, 500))
    }

    @Test
    fun eachChangeGoesToTheLogOnce() {
        k.update(status(), true, 0)
        k.update(status(lateBusy = 3), true, 250)
        k.update(status(lateBusy = 4), true, 500)
        k.update(status(), true, 750)
        assertEquals(said.toString(), 2, said.size)
        assertTrue(said[0], said[0].startsWith("app: can't keep up: advice up (busier thread 30%"))
        assertTrue(said[1], said[1].startsWith("app: can't keep up: advice down"))
    }
}
