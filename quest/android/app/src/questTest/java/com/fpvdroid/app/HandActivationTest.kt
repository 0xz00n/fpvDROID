package com.fpvdroid.app

import org.junit.Assert.*
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment
import org.robolectric.annotation.Config

private fun HandActivation.measure(mm: Int) {
    start(0)
    for (time in 5000L..6000L step 100) sample(time, mm)
}

class HandActivationTest {
    private val hand = HandActivation(null)

    @Test
    fun stepsCycleModesAndClampNumbers() {
        assertEquals(HandMode.FULLSCREEN, hand.mode)
        hand.stepMode(-1)
        assertEquals(HandMode.OFF, hand.mode)
        hand.stepMode(1)
        assertEquals(HandMode.FULLSCREEN, hand.mode)
        for ((step, expected) in listOf(1 to listOf(40, 200, 6), 100 to listOf(80, 500, 15),
                -100 to listOf(15, 0, 0))) {
            hand.stepHeight(step)
            hand.stepDelay(step)
            hand.stepMargin(step)
            assertEquals(expected, listOf(hand.thresholdCm, hand.delayMs, hand.marginCm))
        }
    }

    @Test
    fun distanceIncreasesDownwardsAndTrackingLossClearsTheReading() {
        fun read(mm: Int): String {
            hand.sample(0, mm)
            return hand.status(0)
        }
        assertTrue(read(-120).contains("12.0 cm up, above"))
        assertTrue(read(350).contains("at threshold"))
        assertTrue(read(410).contains("below threshold"))
        assertEquals("Palm not tracked", read(-10000))
    }

    @Test
    fun countdownIgnoresMotionAndSamplingRequiresExplicitApply() {
        hand.start(100)
        assertTrue(hand.plane)
        assertTrue(hand.status(100).contains("5 s"))
        hand.sample(5099, -800)
        assertTrue(hand.status(5099).contains("1 s"))
        assertTrue(hand.status(5100).contains("Measuring"))
        // Median 50 cm, exactly on a step. A 45 cm limit with 5 cm margin would stay active.
        repeat(10) { hand.sample(5100L + 100 * it, if (it < 5) 490 else 510) }
        assertTrue(hand.calibrating)
        assertNull(hand.suggestionCm)
        hand.sample(6100, 20)
        assertFalse(hand.calibrating)
        assertEquals(40, hand.suggestionCm)
        assertTrue(hand.status(6100).contains("40 cm"))
        assertEquals(35, hand.thresholdCm)
        hand.applySuggestion()
        assertEquals(40, hand.thresholdCm)
        assertNull(hand.suggestionCm)
        assertFalse(hand.plane)
    }

    @Test
    fun delayedPollUsesAcquisitionTimeAndFinishesOnTheUiClock() {
        hand.start(0)
        hand.sample(5001, -800, sampledAt = 4999)
        repeat(6) { hand.sample(5100L + 100 * it, 500) }
        assertTrue(hand.calibrating)
        // The seventh observation is exactly 200 ms old and still belongs to the measurement.
        hand.sample(6000, 500, sampledAt = 5800)
        assertFalse(hand.calibrating)
        assertEquals(40, hand.suggestionCm)
    }

    @Test
    fun repeatedStaleAndFutureObservationsCannotFillMissingSlots() {
        hand.start(0)
        repeat(6) { hand.sample(5000L + 100 * it, 500) }
        hand.sample(5600, 500, sampledAt = 5500)
        hand.sample(5700, 500, sampledAt = 5800)
        hand.sample(6000, 500, sampledAt = 5799)
        assertFalse(hand.calibrating)
        assertNull(hand.suggestionCm)
        assertTrue(hand.status(6000).startsWith("Palm not tracked"))
    }

    @Test
    fun briefGapsUseTheMedianOfTrackedSamplesOnly() {
        hand.start(0)
        val heights = listOf(450, -10000, 485, 450, -10000, 485, 450, -10000, 485, 450)
        heights.forEachIndexed { i, mm -> hand.sample(5000L + i * 100, mm) }
        hand.sample(6000, -10000)
        // The median is 45 cm. Using the mean would suggest 40 cm and leave pointing active at rest.
        assertEquals(35, hand.suggestionCm)
        hand.measure(250)
        assertEquals(15, hand.suggestionCm)
        hand.measure(860)
        assertEquals(80, hand.suggestionCm)
    }

    @Test
    fun rejectsSparseMissingUnstableAndUnusableReadings() {
        fun reject(hint: String, mm: (Int) -> Int) {
            hand.start(0)
            repeat(10) { hand.sample(5000L + it * 100, mm(it)) }
            hand.sample(6000, -10000)
            assertFalse(hand.calibrating)
            assertNull(hand.suggestionCm)
            val text = hand.status(6000)
            assertTrue(text, hint in text && text.length <= 90 && '\n' !in text)
            hand.applySuggestion()
            assertEquals(35, hand.thresholdCm)
        }
        reject("in view") { -10000 }
        reject("in view") { if (it < 5) 500 else -10000 }
        reject("still") { if (it % 2 == 0) 450 else 560 }
        reject("lower") { -80 }
        reject("higher") { 1100 }
        hand.start(0)
        repeat(20) { hand.sample(5000L + it, 500) }
        hand.sample(6000, 500)
        assertNull(hand.suggestionCm)
    }

    @Test
    fun cancelAndRestartDiscardSamplesAndSuggestions() {
        hand.start(0)
        repeat(9) { hand.sample(5000L + 100 * it, 500) }
        hand.cancel()
        assertFalse(hand.calibrating)
        assertFalse(hand.plane)
        assertEquals("Palm not tracked", hand.status(6000))
        hand.start(7000)
        hand.sample(13000, 500)
        assertNull(hand.suggestionCm)
        hand.measure(500)
        hand.cancel()
        hand.applySuggestion()
        assertEquals(35, hand.thresholdCm)
        hand.stepMargin(5)
        hand.measure(500)
        assertEquals(35, hand.suggestionCm)
        hand.stepMargin(-1)
        assertNull(hand.suggestionCm)
    }
}

@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35])
class HandActivationPrefsTest {
    private val prefs get() = RuntimeEnvironment.getApplication().getSharedPreferences("hand-test", 0)

    @Test
    fun invalidTypesRangesAndStepsFallBackWithoutWriting() {
        prefs.edit().clear().putString("handMode", "unknown").putInt("handThresholdCm", 36)
            .putInt("handDelayMs", 550).putString("handMarginCm", "7").apply()
        val hand = HandActivation(prefs)
        assertEquals(HandMode.FULLSCREEN, hand.mode)
        assertEquals(35, hand.thresholdCm)
        assertEquals(150, hand.delayMs)
        assertEquals(5, hand.marginCm)
        assertEquals(36, prefs.getInt("handThresholdCm", 0))
    }

    @Test
    fun savesOnlySettingsAndAppliedSuggestionsAndResetsOnlyHandActivation() {
        prefs.edit().clear().putBoolean("leftHand", true).apply()
        val hand = HandActivation(prefs)
        hand.stepMode(1)
        hand.stepHeight(-1)
        hand.stepDelay(1)
        hand.stepMargin(1)
        hand.measure(500)
        val restored = HandActivation(prefs)
        assertEquals(HandMode.ALWAYS, restored.mode)
        assertEquals(30, restored.thresholdCm)
        assertEquals(200, restored.delayMs)
        assertEquals(6, restored.marginCm)
        assertFalse(restored.plane)
        assertNull(restored.suggestionCm)
        hand.applySuggestion()
        assertEquals(40, HandActivation(prefs).thresholdCm)
        hand.start(8000)
        hand.reset()
        assertFalse(hand.calibrating)
        assertFalse(hand.plane)
        val defaults = HandActivation(prefs)
        assertEquals(HandMode.FULLSCREEN, defaults.mode)
        assertEquals(listOf(35, 150, 5), listOf(defaults.thresholdCm, defaults.delayMs, defaults.marginCm))
        assertTrue(prefs.getBoolean("leftHand", false))
    }
}
