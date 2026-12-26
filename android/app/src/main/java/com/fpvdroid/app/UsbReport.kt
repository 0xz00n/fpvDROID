package com.fpvdroid.app

import android.content.Context
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbManager
import java.io.OutputStream
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import kotlin.math.floor

/**
 * The head of the text file a USB check saves (the app's logs follow it, [AppLogs]): what came of it in [words], the
 * phone, what is plugged in, each rate's figures side by side and what happened when. For the user to read, and for
 * whoever gets it with a bug report: its first lines say which phone, and whether its USB link carries 40 MS/s.
 */
internal class UsbReport(private val words: String, private val rates: List<RateCheck>, private val events: List<UsbCheck.Event>) {
    fun write(context: Context, out: OutputStream) {
        val lines = ArrayList<String>()
        lines += "fpvDROID USB check, ${SimpleDateFormat("yyyy-MM-dd HH:mm:ss Z", Locale.US).format(Date())}"
        lines += words
        lines += ""
        lines += AppLogs.phone()
        lines += AppLogs.hardware()
        val devices = devices(context)
        for (d in devices) lines += "Plugged in: ${named(d)}, USB ${d.version}" +
            if (ours(context, d)) "" else " (not an adapter fpvDROID knows)"
        lines += if (devices.isEmpty()) "Plugged in: nothing" else "(Android does not list a hub.)"
        if (rates.isNotEmpty()) {
            val core = rates.flatMap { it.parts }.map { it.usbCore }.lastOrNull { it >= 0 }
            lines += "USB interrupts: " + (core?.let { "on core $it" } ?: "core not found")
        }
        lines += "Please say in your report which OTG adapter or cable it is, whether there is a hub or a charger in between, and " +
            "whether the same adapter works on another phone."
        if (rates.isNotEmpty()) {
            lines += ""
            lines += table()
        }
        lines += ""
        lines += "What happened:"
        for (e in events.sortedBy { it.atMs }) lines += "%6.1f s  %s".format(Locale.US, e.atMs / 1000.0, e.what)
        lines += ""
        if (rates.isNotEmpty()) {
            lines += "As the radio counted it, a line for each time the adapter was opened:"
            for (r in rates) for (p in r.parts) lines += p.json
            lines += ""
        }
        out.write(lines.joinToString("\n", postfix = "\n").toByteArray())
    }

    /** The rates' figures, a line for each and a column a rate. */
    fun table(): List<String> {
        fun row(what: String, of: (RateCheck) -> String) = what.padEnd(LABEL) + rates.joinToString("") { of(it).padStart(COLUMN) }
        fun sum(what: String, of: (RadioStatus.Test) -> Long) = row(what) { r -> r.parts.sumOf(of).toString() }
        return listOf(
            row("") { "${it.msps} MS/s" },
            row("Measured") { "%.1f s".format(Locale.US, it.seconds) },
            row("Data received") { received(it) },
            row("Seconds with drops") { it.badSeconds.toString() },
            sum("Seconds with a picture") { it.pictureS.toLong() },
            row("Blocks lost") { "${it.lost} of ${it.expected}" },
            row("Auto would have gone to 20 MS/s") { r ->
                r.autoLeavesS?.let { "after %.0f s".format(Locale.US, it) } ?: if (r.msps == 40) "no" else "-"
            },
            row("Longest wait for a block") { r -> "${r.parts.maxOfOrNull { it.longestMs } ?: 0} ms" },
            row("Adapter gone") { it.breaks.toString() },
            sum("USB port reset by Android") { it.portResets },
            row("USB froze or stream failed") { it.freezes.toString() },
            row("Adapter opened again") { it.reopens.toString() },
            row("Time without the adapter") { "%.1f s".format(Locale.US, it.awayS) },
            sum("USB freezes ended in place") { it.unwedged },
            sum("Stream started again") { it.restarts },
            sum("Blocks with holes") { it.holed },
            sum("Blocks with old samples") { it.stale },
            sum("Blocks the app had no room for") { it.appDropped },
        )
    }

    companion object {
        private const val LABEL = 32
        private const val COLUMN = 20

        /** The share of a rate's blocks that came whole: "99.98%"; 100 only when all did. */
        fun received(r: RateCheck): String = when {
            r.seconds <= 0 -> "none"
            r.lost == 0L -> "100%"
            else -> "%.2f%%".format(Locale.US, floor(10000.0 * (r.expected - r.lost) / r.expected.coerceAtLeast(1)) / 100)
        }

        /** What Android lists on the USB port. */
        private fun devices(context: Context): List<UsbDevice> =
            (context.getSystemService(Context.USB_SERVICE) as UsbManager).deviceList.values.toList()

        private fun ours(context: Context, d: UsbDevice) = (d.vendorId to d.productId) in usbFilterIds(context.resources)

        /** "2357:0138 Realtek 802.11ac NIC". */
        private fun named(d: UsbDevice) = (listOf("%04x:%04x".format(d.vendorId, d.productId)) +
            listOfNotNull(d.manufacturerName, d.productName).map { it.trim() }.filter { it.isNotEmpty() }).joinToString(" ")

        /** Those of them that are no adapter the app knows. */
        fun others(context: Context): List<String> = devices(context).filter { !ours(context, it) }.map(::named)
    }
}
