package com.fpvdroid.app

import android.content.Intent
import android.os.BatteryManager
import android.os.Build
import android.os.PowerManager
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment
import org.robolectric.annotation.Config
import org.robolectric.annotation.Implementation
import org.robolectric.annotation.Implements
import org.robolectric.shadow.api.Shadow
import org.robolectric.shadows.ShadowPowerManager
import org.robolectric.util.ReflectionHelpers
import java.io.File
import java.nio.file.Files
import java.util.concurrent.CopyOnWriteArrayList
import java.util.concurrent.ExecutorService
import java.util.concurrent.TimeUnit

/**
 * Robolectric's PowerManager shadow, plus the thermal headroom (4.17 has no shadow for it: the real call would go to
 * a thermal service that is not there). [asked] counts the calls.
 */
@Implements(PowerManager::class)
class HeadroomPowerManager : ShadowPowerManager() {
    @Implementation(minSdk = 30)
    protected fun getThermalHeadroom(forecastSeconds: Int): Float {
        asked++
        return headroom
    }

    companion object {
        @Volatile var headroom = Float.NaN
        @Volatile var asked = 0
    }
}

/** Wait for [PhoneState]'s thread (one for the process, a static field) to have written what it was asked for so far. */
internal fun drainPhoneState(timeoutMs: Long = 5000) {
    val worker = PhoneState::class.java.getDeclaredField("worker").apply { isAccessible = true }.get(null) as ExecutorService
    worker.submit {}.get(timeoutMs, TimeUnit.MILLISECONDS)
}

/**
 * The phone's state as [PhoneState] writes it into the log, against Robolectric's power manager and battery and a
 * made-up tree of the cores' clock files.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35], shadows = [HeadroomPowerManager::class])
class PhoneStateTest {
    private val app get() = RuntimeEnvironment.getApplication()
    private val power: HeadroomPowerManager get() = Shadow.extract(app.getSystemService(PowerManager::class.java))
    private val lines = CopyOnWriteArrayList<String>()
    private lateinit var cpus: File
    private lateinit var phone: PhoneState

    @Before
    fun up() {
        HeadroomPowerManager.headroom = Float.NaN
        HeadroomPowerManager.asked = 0
        cpus = Files.createTempDirectory("cpus").toFile()
        phone = PhoneState(app, { lines += it }, cpus)
    }

    @After
    fun down() {
        drainPhoneState()
        cpus.deleteRecursively()
        ReflectionHelpers.setStaticField(Build.VERSION::class.java, "SDK_INT", 35)
    }

    /** The clock files of core [n]: what it is allowed now and its top, in MHz. */
    private fun core(n: Int, allowed: Int, top: Int) {
        val dir = File(cpus, "cpu$n/cpufreq").apply { mkdirs() }
        File(dir, "scaling_max_freq").writeText("${allowed * 1000}\n")
        File(dir, "cpuinfo_max_freq").writeText("${top * 1000}\n")
    }

    /** A Pixel 8 Pro's nine cores (four little, four mid, one prime), each kind allowed what is given. */
    private fun pixel(little: Int = 1704, mid: Int = 2367, prime: Int = 2914) {
        for (n in 0..3) core(n, little, 1704)
        for (n in 4..7) core(n, mid, 2367)
        core(8, prime, 2914)
        // what else is in that directory
        File(cpus, "cpufreq/policy0").mkdirs()
        File(cpus, "cpuidle").mkdirs()
    }

    /** The battery at [tenths] of a degree, as Android broadcasts it and keeps the last one for whoever asks. */
    @Suppress("DEPRECATION")
    private fun battery(tenths: Int) =
        app.sendStickyBroadcast(Intent(Intent.ACTION_BATTERY_CHANGED).putExtra(BatteryManager.EXTRA_TEMPERATURE, tenths))

    private fun said(): List<String> {
        drainPhoneState()
        return lines.toList()
    }

    @Test
    fun aLineHasAllThePhoneTells() {
        pixel()
        battery(298)
        HeadroomPowerManager.headroom = 0.71f
        phone.say(0)
        assertEquals(listOf("app: phone: battery 29.8 C, thermal status 0, headroom 0.71, battery saver off, " +
            "clocks allowed cpu0-3 1704 of 1704 MHz, cpu4-7 2367 of 2367 MHz, cpu8 2914 of 2914 MHz"), said())
    }

    @Test
    fun heatShowsInTheAllowedClocksBeforeTheStatusSteps() {
        // as the Pixel 8 Pro read after seven watches in twelve minutes: the status still 0
        pixel(little = 1548, mid = 2245, prime = 2687)
        battery(343)
        phone.say(0)
        assertEquals("app: phone: battery 34.3 C, thermal status 0, battery saver off, " +
            "clocks allowed cpu0-3 1548 of 1704 MHz, cpu4-7 2245 of 2367 MHz, cpu8 2687 of 2914 MHz", said().last())
        // and further on
        battery(385)
        power.setCurrentThermalStatus(PowerManager.THERMAL_STATUS_LIGHT)
        power.setIsPowerSaveMode(true)
        HeadroomPowerManager.headroom = 0.9f
        phone.say(5000)
        assertTrue(said().last(), said().last().startsWith(
            "app: phone: battery 38.5 C, thermal status 1, headroom 0.90, battery saver on, clocks allowed cpu0-3 1548 of"))
    }

    @Test
    fun aWatchGetsALineEveryFiveSeconds() {
        pixel()
        phone.watching(1000)
        assertEquals(1, said().size)
        for (t in 1250L..5750L step 250) phone.watching(t)
        assertEquals("one in five seconds", 1, said().size)
        phone.watching(6000)
        assertEquals(2, said().size)
        // one said out of turn (the app's start) counts as well
        phone.say(7000)
        phone.watching(11750)
        assertEquals(3, said().size)
        phone.watching(12000)
        assertEquals(4, said().size)
    }

    @Test
    fun whatThePhoneDoesNotTellIsLeftOut() {
        // no battery broadcast yet, no headroom forecast, no clock files
        phone.say(0)
        assertEquals(listOf("app: phone: thermal status 0, battery saver off, clocks unreadable"), said())
    }

    @Test
    fun onAndroid10NoHeadroomIsAskedFor() {
        // the LG G7: Android 10 has no such call, and its two kinds of core
        ReflectionHelpers.setStaticField(Build.VERSION::class.java, "SDK_INT", 29)
        HeadroomPowerManager.headroom = 0.5f
        for (n in 0..3) core(n, 1766, 1766)
        for (n in 4..7) core(n, 2803, 2803)
        battery(301)
        phone.say(0)
        assertEquals(listOf("app: phone: battery 30.1 C, thermal status 0, battery saver off, " +
            "clocks allowed cpu0-3 1766 of 1766 MHz, cpu4-7 2803 of 2803 MHz"), said())
        assertEquals(0, HeadroomPowerManager.asked)
    }

    @Test
    fun aCoreWithoutAClockIsLeftOut() {
        pixel()
        File(cpus, "cpu5/cpufreq").deleteRecursively()   // switched off: the directory stays, its clock goes
        phone.say(0)
        val line = said().single()
        assertTrue(line, line.endsWith("clocks allowed cpu0-3 1704 of 1704 MHz, cpu4 2367 of 2367 MHz, " +
            "cpu6-7 2367 of 2367 MHz, cpu8 2914 of 2914 MHz"))
        assertFalse(line, line.contains("cpu5"))
    }
}
