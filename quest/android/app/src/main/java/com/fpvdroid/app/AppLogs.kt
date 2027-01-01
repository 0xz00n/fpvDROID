package com.fpvdroid.app

import android.content.Context
import android.os.Build
import java.io.File
import java.io.IOException
import java.io.OutputStream
import java.io.Reader
import java.io.Writer
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

internal val Context.receiverLog: File get() = filesDir.resolve("quest.log")

/**
 * The device, settings and logs saved by [DevTools] and included with an IQ capture. At most the last [TAIL]
 * bytes of a previous build's receiver log go into the report. Quest leaves that file untouched.
 * The Android log is limited to the app's own messages.
 */
internal object AppLogs {
    const val TAIL = 16L shl 20

    fun write(context: Context, settings: Settings, log: File, out: OutputStream) {
        val w = out.bufferedWriter()
        val pkg = context.packageManager.getPackageInfo(context.packageName, 0)
        w.line("${context.getString(R.string.app_name)} ${pkg.versionName} ${BuildConfig.GIT_COMMIT} (${context.packageName}), ${phone()}")
        w.line(hardware())
        w.line("saved ${SimpleDateFormat("yyyy-MM-dd HH:mm:ss Z", Locale.US).format(Date())}")
        w.line("settings: " + settings.all().entries.joinToString(", ") { "${it.key}=${it.value}" })
        w.line("")
        w.line("Quiet build. Any receiver log below predates this session. Live logging is off.")
        w.line("==== ${log.name} ====")
        tail(log, w)
        w.line("")
        w.line("==== logcat ====")
        logcat(w)
        w.flush()
    }

    /** The model and Android version reported by the headset. */
    fun phone() = "${Build.MANUFACTURER} ${Build.MODEL}, Android ${Build.VERSION.RELEASE} (API ${Build.VERSION.SDK_INT})"

    /** The board, system build and kernel, to distinguish devices with the same model name. */
    fun hardware(): String {
        val chip = if (Build.VERSION.SDK_INT >= 31) "${Build.SOC_MANUFACTURER} ${Build.SOC_MODEL}, " else ""
        return "hardware: $chip${Build.HARDWARE}, board ${Build.BOARD}, device ${Build.DEVICE}, " +
            "build ${Build.DISPLAY}, security patch ${Build.VERSION.SECURITY_PATCH}, kernel ${System.getProperty("os.version")}"
    }

    /** Copy from the first whole line within the last [limit] bytes of [log]. */
    fun tail(log: File, w: Writer, limit: Long = TAIL) {
        if (!log.isFile) return w.line("(none)")
        val file = try {
            log.inputStream()
        } catch (e: IOException) {
            return w.line("(not readable: $e)")
        }
        file.buffered().use { inp ->
            val skip = file.channel.size() - limit
            if (skip > 0) {
                // Keep the first line when the tail starts exactly after a newline.
                file.channel.position(skip - 1)
                while (true) {
                    val c = inp.read()
                    if (c < 0 || c == '\n'.code) break
                }
                w.line("(at least $skip bytes left out)")
            }
            inp.reader().copyLog(w)
        }
    }

    private fun logcat(w: Writer) {
        val process = try {
            ProcessBuilder("logcat", "-d", "-v", "threadtime").redirectErrorStream(true).start()
        } catch (e: IOException) {
            return w.line("(not readable: $e)")
        }
        try {
            process.inputStream.reader().use { it.copyLog(w) }
        } finally {
            process.destroy()
        }
    }

    // A diagnostic read failure should not cost an IQ capture. A write failure
    // must reach DevFolder so it discards the incomplete export.
    private fun Reader.copyLog(w: Writer) {
        val buffer = CharArray(DEFAULT_BUFFER_SIZE)
        while (true) {
            val count = try {
                read(buffer)
            } catch (e: IOException) {
                return w.line("(not readable: $e)")
            }
            if (count < 0) return
            w.write(buffer, 0, count)
        }
    }

    private fun Writer.line(s: String) {
        write(s)
        write("\n")
    }
}
