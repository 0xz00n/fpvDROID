package com.fpvdroid.app

import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.os.BatteryManager
import android.os.Build
import android.os.PowerManager
import java.io.File
import java.util.Locale
import java.util.concurrent.ExecutorService
import java.util.concurrent.Executors

/**
 * The phone's own state in the log: a line when the app starts, and one every [EVERY_MS] through a watch (beside the
 * radio's status line, from the watch's first status on) and through a USB stream test. It is what a log needs to
 * tell a phone that is hot, or held back, from one that is not:
 *
 *     app: phone: battery 34.3 C, thermal status 0, headroom 0.71, battery saver off, clocks allowed cpu0-3 1548 of
 *     1704 MHz, cpu4-7 2245 of 2367 MHz, cpu8 2687 of 2914 MHz
 *
 * The battery's temperature; Android's thermal status (0 none, 1 light, 2 moderate, 3 severe and so on:
 * PowerManager.THERMAL_STATUS_*) and, from Android 11, its forecast of the headroom ten seconds ahead (1.0 is where
 * severe begins); Battery Saver; and for each kind of core the clock the phone allows it now, against its top. The
 * allowed clocks move first: a Pixel 8 Pro lowered them by 7 to 9 % with its battery at 34 C and its thermal status
 * still 0, which only steps at about 38.5 C, where a 40 MS/s watch already falls apart. What a phone does not tell
 * is left out of the line.
 *
 * None of it needs a permission. The line is put together on a thread of its own: the clocks are files to read.
 */
class PhoneState(context: Context, private val log: (String) -> Unit,
                 private val cpus: File = File("/sys/devices/system/cpu")) {
    private val ctx: Context = context.applicationContext
    private var saidAt = -EVERY_MS   // (the uptime clock starts at 0: a first line is always due)

    /** A line now. [now]: ms of the uptime clock. */
    fun say(now: Long) {
        saidAt = now
        // a reading that throws must cost no more than its line
        worker.execute { log(try { line() } catch (e: Exception) { "app: phone: not read ($e)" }) }
    }

    /** At each status poll of a watch or a stream test: a line when the last one is [EVERY_MS] old. */
    fun watching(now: Long) {
        if (now - saidAt >= EVERY_MS) say(now)
    }

    private fun line(): String {
        val parts = ArrayList<String>()
        // (the last battery broadcast, which Android keeps: nothing is registered)
        val tenths = ctx.registerReceiver(null, IntentFilter(Intent.ACTION_BATTERY_CHANGED))
            ?.getIntExtra(BatteryManager.EXTRA_TEMPERATURE, Int.MIN_VALUE) ?: Int.MIN_VALUE
        if (tenths != Int.MIN_VALUE) parts += "battery %.1f C".format(Locale.US, tenths / 10.0)
        ctx.getSystemService(PowerManager::class.java)?.let { pm ->
            parts += "thermal status ${pm.currentThermalStatus}"
            if (Build.VERSION.SDK_INT >= 30) {
                // (NaN: the phone has no forecast, or was asked less than a second ago)
                val headroom = try { pm.getThermalHeadroom(HEADROOM_AHEAD_S) } catch (e: Exception) { Float.NaN }
                if (!headroom.isNaN()) parts += "headroom %.2f".format(Locale.US, headroom)
            }
            parts += "battery saver ${if (pm.isPowerSaveMode) "on" else "off"}"
        }
        parts += clocks()
        return "app: phone: " + parts.joinToString(", ")
    }

    /**
     * "clocks allowed cpu0-3 1548 of 1704 MHz, cpu4-7 ...": for each run of cores with the same two figures, the
     * fastest clock the phone lets them have now (cpufreq's scaling_max_freq, which heat and Battery Saver lower)
     * of the fastest they have (cpuinfo_max_freq).
     */
    private fun clocks(): String {
        class Run(val first: Int, var last: Int, val allowedKhz: Int, val topKhz: Int)
        fun khz(f: File) = try { f.readText().trim().toInt() } catch (e: Exception) { 0 }
        val runs = ArrayList<Run>()
        var n = 0
        while (n < MAX_CPUS && File(cpus, "cpu$n").isDirectory) {
            val allowed = khz(File(cpus, "cpu$n/cpufreq/scaling_max_freq"))
            val top = khz(File(cpus, "cpu$n/cpufreq/cpuinfo_max_freq"))
            val r = runs.lastOrNull()
            if (allowed <= 0 || top <= 0) {
                // not readable (a core that is switched off has no clock): left out
            } else if (r != null && r.last == n - 1 && r.allowedKhz == allowed && r.topKhz == top) {
                r.last = n
            } else {
                runs += Run(n, n, allowed, top)
            }
            n++
        }
        if (runs.isEmpty()) return "clocks unreadable"
        return "clocks allowed " + runs.joinToString(", ") {
            "cpu${it.first}${if (it.last > it.first) "-${it.last}" else ""} ${it.allowedKhz / 1000} of ${it.topKhz / 1000} MHz"
        }
    }

    companion object {
        const val EVERY_MS = 5000L          // as often as the radio's status line of a watch
        private const val HEADROOM_AHEAD_S = 10
        private const val MAX_CPUS = 64
        /** One thread for the process, idle but for a line's worth of reading every few seconds. */
        private val worker: ExecutorService =
            Executors.newSingleThreadExecutor { r -> Thread(r, "fpvdroid-phone").apply { isDaemon = true } }
    }
}
