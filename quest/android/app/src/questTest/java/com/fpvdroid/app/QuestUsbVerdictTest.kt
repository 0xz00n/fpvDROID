package com.fpvdroid.app

import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment
import org.robolectric.annotation.Config

/**
 * The same receiver cases as Android's UsbVerdictTest. The advice names the controls on the Quest Signal page.
 * [UsbVerdict], [RateCheck] and [UsbReport] are shared with the Android app.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35])
class QuestUsbVerdictTest {
    private val res = RuntimeEnvironment.getApplication().resources
    private fun str(id: Int, vararg args: Any) = res.getString(id, *args)

    /** A rate measured for a minute in one part, as the radio says it ([FakeEngine.testFigures]). */
    private fun rate(msps: Int, badSeconds: Int = 0, lost: Int = 0, freezes: Int = 0, breaks: Int = 0, also: JSONObject.() -> Unit = {}) =
        RateCheck(msps, listOf(RadioStatus.Test(FakeEngine.testFigures(msps.toDouble(), 60.0, badSeconds, lost, also))), 60.0,
            freezes = freezes, breaks = breaks)

    private fun words(at40: RateCheck, at20: RateCheck) = UsbVerdict(res, listOf(at40, at20)).words()

    /** A line of the report's table: what it says for each rate. */
    private fun figures(what: String, vararg rates: RateCheck): List<String> =
        UsbReport("", rates.toList(), emptyList()).table().single { it.startsWith("$what  ") }.removePrefix(what).trim().split(Regex("\\s{2,}"))

    // A second with a loss is said, but the rate is judged as Auto judges it: a few blocks now and then are no reason to
    // leave 40 MS/s, and one spell that Auto leaves it for is.
    @Test
    fun aRateIsJudgedAsAutoDoes() {
        assertEquals("40 MS/s: drops in 5 of 60 s. 20 MS/s: no drops in 60 s. The USB link carries 40 MS/s.",
            words(rate(40, badSeconds = 5, lost = 6), rate(20)))
        val at40 = rate(40, badSeconds = 1, lost = 14) { put("auto_leaves_s", 21.3) }
        val at20 = rate(20, badSeconds = 1, lost = 3)
        assertEquals("40 MS/s: drops in 1 of 60 s. 20 MS/s: drops in 1 of 60 s. " + str(R.string.usb_check_use_20), words(at40, at20))
        assertEquals(listOf("after 21 s", "-"), figures("Auto would have gone to 20 MS/s", at40, at20))
        assertEquals(listOf("no", "-"), figures("Auto would have gone to 20 MS/s", rate(40), at20))
        assertEquals(listOf("99.99%", "99.99%"), figures("Data received", at40, at20))
        assertEquals(listOf("14 of 292968", "3 of 146484"), figures("Blocks lost", at40, at20))
        assertEquals(listOf("34 ms", "34 ms"), figures("Longest wait for a block", at40, at20))
    }

    // From 20 there is no slower rate to go to, so it is judged by its share alone. An LG G7's minute at 20 MS/s, which
    // paused twice, for 28 and 16 ms.
    @Test
    fun aPauseOrTwoAt20IsNoReasonAgainstIt() {
        val at40 = rate(40, badSeconds = 60, lost = 9000) { put("auto_leaves_s", 10.0) }
        val at20 = rate(20, badSeconds = 2, lost = 110)
        assertEquals("40 MS/s: drops in 60 of 60 s. 20 MS/s: drops in 2 of 60 s. " + str(R.string.usb_check_use_20), words(at40, at20))
        assertEquals(listOf("96.92%", "99.92%"), figures("Data received", at40, at20))
    }

    // ... but where 40 did better for all that, it is not told to go to 20.
    @Test
    fun aSpellAt40AndWorseAt20() {
        assertEquals("40 MS/s: drops in 1 of 60 s. 20 MS/s: drops in 45 of 60 s. " + str(R.string.usb_check_better_at_40),
            words(rate(40, badSeconds = 1, lost = 14) { put("auto_leaves_s", 21.0) }, rate(20, badSeconds = 45, lost = 700)))
    }

    // Blocks that come short are lost too, though none is missing in the stream's numbers.
    @Test
    fun aLinkThatLosesPackets() {
        val at40 = rate(40, badSeconds = 60) { put("lost", 3600).put("holed", 14400) }
        assertEquals("40 MS/s: drops in 60 of 60 s. 20 MS/s: no drops in 60 s. " + str(R.string.usb_check_use_20), words(at40, rate(20)))
        assertEquals(listOf("98.77%", "100%"), figures("Data received", at40, rate(20)))
        assertEquals(listOf("14400", "0"), figures("Blocks with holes", at40, rate(20)))
    }

    // One that sends too slowly delivers old samples in the new ones' place.
    @Test
    fun aLinkTooSlow() {
        val at40 = rate(40) { put("stale", 36_000) }
        val at20 = rate(20) { put("stale", 40) }
        assertEquals("40 MS/s: too slow, 12% of the blocks had old data. 20 MS/s: no drops in 60 s. " + str(R.string.usb_check_use_20),
            words(at40, at20))
        assertEquals(listOf("36000", "40"), figures("Blocks with old samples", at40, at20))
        // too slow at both, and nothing lost at either: neither is the better one
        assertEquals("40 MS/s: too slow, 34% of the blocks had old data. 20 MS/s: too slow, 7% of the blocks had old data. " +
            str(R.string.usb_check_neither), words(rate(40) { put("stale", 100_000) }, rate(20) { put("stale", 10_000) }))
    }

    // A few drops without a picture, which Auto lets pass (LostBlocksRule), are no reason to leave 40; many are, picture or not:
    // an HDZero transmitter has none in this check. The first is a Galaxy Tab S8+'s with the transmitter off (2026-12-26);
    // with it on, the same link lost nothing.
    @Test
    fun dropsWithoutAPicture() {
        val none: JSONObject.() -> Unit = { put("picture_s", 0) }
        val few = rate(40, badSeconds = 56, lost = 202, also = none)
        assertEquals("40 MS/s: drops in 56 of 60 s. 20 MS/s: no drops in 60 s. The USB link carries 40 MS/s.", words(few, rate(20, also = none)))
        assertEquals(listOf("0", "60"), figures("Seconds with a picture", few, rate(20)))
        assertEquals("40 MS/s: drops in 60 of 60 s. 20 MS/s: no drops in 60 s. " + str(R.string.usb_check_use_20),
            words(rate(40, badSeconds = 60, lost = 60_000) { none(); put("auto_leaves_s", 10.2) }, rate(20, also = none)))
    }

    @Test
    fun aLinkThatHoldsUpAtNeither() {
        val auto: JSONObject.() -> Unit = { put("auto_leaves_s", 10.0) }
        assertEquals("40 MS/s: drops in 60 of 60 s. 20 MS/s: drops in 5 of 60 s. " + str(R.string.usb_check_less, 20),
            words(rate(40, badSeconds = 60, lost = 100_000, also = auto), rate(20, badSeconds = 5, lost = 10_000)))
        assertEquals("40 MS/s: drops in 5 of 60 s. 20 MS/s: drops in 50 of 60 s. " + str(R.string.usb_check_less, 40),
            words(rate(40, badSeconds = 5, lost = 10_000, also = auto), rate(20, badSeconds = 50, lost = 50_000)))
        assertEquals("40 MS/s: drops in 40 of 60 s. 20 MS/s: drops in 30 of 60 s. " + str(R.string.usb_check_neither),
            words(rate(40, badSeconds = 40, lost = 100_000, also = auto), rate(20, badSeconds = 30, lost = 50_000)))
    }

    // Android resets the port under the stream, which goes on: nothing against the rate, and said for itself. A stream that
    // ends for good is held against it.
    @Test
    fun aPortThatAndroidResets() {
        val at40 = rate(40, badSeconds = 4, lost = 9000) { put("reset_lost", 9000).put("port_resets", 3) }
        assertEquals("40 MS/s: drops in 4 of 60 s. 20 MS/s: no drops in 60 s. " + res.getQuantityString(R.plurals.usb_check_breaks, 3, 3),
            words(at40, rate(20)))
        assertEquals(listOf("3", "0"), figures("USB port reset by Android", at40, rate(20)))
        assertEquals("40 MS/s: drops in 4 of 60 s. 20 MS/s: no drops in 60 s. " + str(R.string.usb_check_use_20),
            words(rate(40, badSeconds = 4, lost = 900, freezes = 1), rate(20)))
    }

    // The link brings every block, and one of the app's threads, whichever it is, is too slow for them: that is not the
    // cable's doing.
    @Test
    fun headsetFallsBehind() {
        val before = rate(40) { put("queue_dropped", 30_000) }
        val decoder = rate(40) { put("decode_dropped", 90_000) }
        for (at40 in listOf(before, decoder))
            assertEquals("40 MS/s: no drops in 60 s. 20 MS/s: no drops in 60 s. The USB link carries 40 MS/s. " +
                "The headset can’t keep up with 40 MS/s. Set Sample rate to 20 MS/s in Signal.", words(at40, rate(20)))
        val at20 = rate(20) { put("queue_dropped", 1000).put("decode_dropped", 9000) }
        assertEquals(listOf("90000", "10000"), figures("Blocks the app had no room for", decoder, at20))
        assertEquals(listOf("100%", "100%"), figures("Data received", decoder, at20))
        fun ends(combine: Boolean) = UsbVerdict(res, listOf(decoder, at20), combine = combine).words().substringAfter("carries 40 MS/s. ")
        assertEquals("The headset can’t keep up with 20 MS/s. Set Antennas to Best in Signal.", ends(combine = true))
        assertEquals("The headset can’t keep up with 20 MS/s.", ends(combine = false))
        // a block now and then is none
        assertEquals("40 MS/s: no drops in 60 s. 20 MS/s: no drops in 60 s. The USB link carries 40 MS/s.",
            words(rate(40) { put("decode_dropped", 1000) }, rate(20)))
    }

    // The headset's heat is said where a rate failed, and what is wrong with the link in any case.
    @Test
    fun aHotHeadsetAndALostLink() {
        val bad = rate(40, badSeconds = 60, lost = 9000)
        assertEquals(words(bad, rate(20)) + " Gone. " + str(R.string.usb_check_hot),
            UsbVerdict(res, listOf(bad, rate(20)), hot = true, link = "Gone.").words())
        assertEquals(words(rate(40), rate(20)), UsbVerdict(res, listOf(rate(40), rate(20)), hot = true).words())
        // one rate begun: no word of which to use
        assertEquals("40 MS/s: drops in 60 of 60 s.", UsbVerdict(res, listOf(bad)).words())
    }
}
