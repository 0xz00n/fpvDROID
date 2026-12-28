package com.fpvdroid.app

import android.annotation.SuppressLint
import android.app.PendingIntent
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.content.res.Resources
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbDeviceConnection
import android.hardware.usb.UsbManager
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import com.fpvdroid.app.RadioStatus.Stopped
import org.xmlpull.v1.XmlPullParser
import java.util.concurrent.ExecutorService
import java.util.concurrent.Executors
import kotlin.math.roundToInt

/** The adapters Android starts the app for, as res/xml/device_filter.xml lists them: the ids the app opens. */
internal fun usbFilterIds(res: Resources): Set<Pair<Int, Int>> = buildSet {
    res.getXml(R.xml.device_filter).use { x ->
        while (x.next() != XmlPullParser.END_DOCUMENT)
            if (x.eventType == XmlPullParser.START_TAG && x.name == "usb-device") {
                fun id(attribute: String): Int = Integer.decode(x.getAttributeValue(null, attribute))   // 9047 or 0x2357
                add(id("vendor-id") to id("product-id"))
            }
    }
}

/**
 * The adapter's whole life: found, permitted, switched to USB 3, opened, watched over while it runs, and
 * brought back when anything goes wrong. Nothing here waits for the user where trying again may help: a failed
 * start is tried again by itself, a radio that stops delivering is closed and reopened, and every wait has an end.
 * What would only go the same way again is left, with the reason said ([State.FAILED]).
 *
 * All of it runs on the main thread except the native calls that block (open, close, the USB 3 switch), which
 * go through one worker thread, in order.
 */
class UsbLink(context: Context, private val engine: Engine, private val settings: Settings, private val events: Events) {
    private val ctx: Context = context.applicationContext   // receivers and the USB service outlive no activity
    interface Events {
        /** [state] or [message] changed. */
        fun onLinkChanged()
        /** The radio has just opened: apply the settings and tune. Also after every automatic reopen. */
        fun onRadioUp()
    }

    enum class State {
        NO_ADAPTER,   // nothing plugged in
        PERMISSION,   // Android is asking the user
        DENIED,       // the user said no
        SWITCHING,    // the adapter is re-enumerating as a USB 3 device
        OPENING,      // chip bring-up (about two seconds)
        REOPENING,    // the same, at once, because the USB data path wedged or the adapter stopped answering while
                      // still plugged in ([message] says which): a gap of a few seconds that fixes itself, not
                      // trouble to open the menu for unless it ends anywhere but in RUNNING
        RUNNING,      // on USB 3, or on USB 2 where that is all there is ([usb2])
        WAITING,      // something failed; trying again shortly ([message] says what)
        FAILED,       // something failed that trying again by itself will not fix ([message])
    }

    var state = State.NO_ADAPTER
        private set
    /** A short sentence in plain words for the status line: what happened, and what to do if anything. */
    var message = ""
        private set
    /**
     * What went wrong in the radio's own terms (a libusb error, a chip bring-up step), for the Signal tab and a
     * bug report: never on the status line. "" when there is nothing more to say than [message].
     */
    var cause = ""
        private set

    private val ui = Handler(Looper.getMainLooper())
    private val usb = ctx.getSystemService(Context.USB_SERVICE) as UsbManager
    private val adapters = usbFilterIds(ctx.resources)   // the ids ours() takes
    private val permAction = "com.fpvdroid.app.USB_PERMISSION"
    private var conn: UsbDeviceConnection? = null
    var started = false
        private set

    /** Bumped whenever the adapter in hand is given up: what an open in flight finds when it lands tells it to stand down. */
    private var generation = 0
    /** This link, to the process-wide [holder]: a token, so that nothing static holds on to an activity. */
    private val me = Any()
    private var failures = 0
    private var runningSince = 0L
    /** The device a permission request is out for (no second request, and no second dialog, while it is). */
    private var askedFor: String? = null
    /** How often the adapter now plugged in has been asked for USB 3 (it re-enumerates each time). */
    private var switchRequests = 0
    private var switchDeadline = 0L
    /**
     * The radio last came up on a USB 2 link, and the adapter has not left that for USB 3 since: analog in black and
     * white, no HDZero (native/dsp/unfold.h). If it was asked for USB 3 first, its chip remembers that until it is
     * unplugged: only plugging it in again makes it try once more.
     */
    var usb2 = false
        private set
    /** When the data path wedged, over the last [WEDGE_WINDOW_MS] (elapsedRealtime). */
    private val wedges = ArrayDeque<Long>()
    /** When the adapter stopped answering and was opened again at once, over the same window. */
    private val losses = ArrayDeque<Long>()
    /** The last picture is being kept on screen for a reopen ([reopenAtOnce]). */
    private var holding = false
    /** The chip is being brought up: an open is in flight on the worker. */
    private val opening get() = state == State.OPENING || state == State.REOPENING
    // the bank counter of the last status, and when it last moved (a stream that has silently stopped)
    private var lastBanks = -1L
    private var banksMovedAt = 0L
    private var checkedAt = 0L

    // Before Android 13 a receiver registered in code is open to any sender, whatever is asked for. So these
    // broadcasts are taken as a nudge only: UsbManager itself is asked what is plugged in and what is permitted.
    @SuppressLint("UnspecifiedRegisterReceiverFlag")
    fun start() {
        if (started) return
        started = true
        val f = IntentFilter().apply {
            addAction(UsbManager.ACTION_USB_DEVICE_ATTACHED)
            addAction(UsbManager.ACTION_USB_DEVICE_DETACHED)
        }
        if (Build.VERSION.SDK_INT >= 33) {
            ctx.registerReceiver(usbReceiver, f, Context.RECEIVER_EXPORTED)
            ctx.registerReceiver(permReceiver, IntentFilter(permAction), Context.RECEIVER_NOT_EXPORTED)
        } else {
            ctx.registerReceiver(usbReceiver, f)
            ctx.registerReceiver(permReceiver, IntentFilter(permAction))
        }
        connect()
    }

    fun stop() {
        if (!started) return
        started = false
        ui.removeCallbacksAndMessages(null)
        ctx.unregisterReceiver(usbReceiver)
        ctx.unregisterReceiver(permReceiver)
        giveUpAdapter()
        // quietly: nobody is listening any more, and start() begins from nothing
        state = State.NO_ADAPTER
        message = ""
        cause = ""
        askedFor = null
        switchDeadline = 0
        // receivers are off from here on: an adapter found at the next start() may be another, or this one plugged
        // in again, and is asked for USB 3 like any newly found one
        switchRequests = 0
        failures = 0
        wedges.clear()
        losses.clear()
        holding = false
    }

    /** The user asked for another go (a tap on the status). */
    fun retryNow() {
        when (state) {
            State.DENIED, State.WAITING, State.FAILED, State.NO_ADAPTER -> {
                ui.removeCallbacks(retry)
                askedFor = null
                switchRequests = 0
                connect(force = true)
            }
            else -> {}
        }
    }

    /** Called from the app's own launch intent when Android started it for an attached adapter. */
    fun onAttachedIntent() {
        if (state != State.RUNNING && !opening) connect(force = true)
    }

    // ---------------------------------------------------------------------------------------- connecting
    private fun ours(d: UsbDevice) = (d.vendorId to d.productId) in adapters
    /** The adapter as Android lists it now, if one is plugged in: what is there, whatever a broadcast said. */
    private fun plugged(): UsbDevice? = usb.deviceList.values.firstOrNull { ours(it) }

    private fun set(s: State, msg: String = "", why: String = "") {
        if (s == state && msg == message && why == cause) return
        // the picture kept for a reopen waits for the reopened radio's first frame: none is coming once the reopen
        // has ended any other way (the open failed, the adapter was unplugged meanwhile)
        if (holding && s != State.REOPENING) {
            holding = false
            if (s != State.RUNNING) engine.holdPicture(0)
        }
        state = s
        message = msg
        cause = why
        events.onLinkChanged()
    }

    private fun connect(force: Boolean = false) {
        if (!started) return
        if (opening || state == State.RUNNING) return
        if (state == State.DENIED && !force) return
        open(State.OPENING)
    }

    /**
     * Find the adapter, ask for permission if it has none yet, and bring the radio up: as [State.OPENING], or as
     * [State.REOPENING] with the [note] that says why.
     */
    private fun open(bringUp: State, note: String = "") {
        ui.removeCallbacks(retry)
        val d = plugged()
        if (d == null) {
            // gone because it is coming back as a USB 3 device? then keep saying so until the deadline
            if (SystemClock.elapsedRealtime() < switchDeadline) awaitSwitch() else unplugged()
            return
        }
        // it is back (or was never away): from here on, its going away is an unplugging like any other
        switchDeadline = 0
        if (!usb.hasPermission(d)) {
            // already asked about this very device and still waiting for the answer (the attach broadcast and
            // the USB 3 switch watch both come through here)
            if (state == State.PERMISSION && askedFor == d.deviceName) return
            askedFor = d.deviceName
            set(State.PERMISSION)
            val pi = PendingIntent.getBroadcast(
                ctx, 0, Intent(permAction).setPackage(ctx.packageName),
                PendingIntent.FLAG_MUTABLE or PendingIntent.FLAG_UPDATE_CURRENT
            )
            usb.requestPermission(d, pi)
            return
        }
        askedFor = null
        val c = usb.openDevice(d)
        if (c == null) {
            failLater(ctx.getString(R.string.link_in_use))
            return
        }
        conn = c
        val fd = c.fileDescriptor
        val gen = ++generation
        if (settings.usbMode != UsbMode.AUTO) engine.log("link: USB mode is set to ${settings.usbMode}")
        engine.log("adapter ${d.deviceName} ${"%04x:%04x".format(d.vendorId, d.productId)} fd=$fd")
        set(bringUp, note)
        // bring-up cannot be interrupted from here, but pulling the plug ends it: say so if it drags on
        ui.postDelayed({
            if (gen == generation && opening)
                set(state, ctx.getString(R.string.link_too_long) + " " + ctx.getString(R.string.link_replug))
        }, SLOW_OPEN_MS)
        val trySwitch = asksForUsb3() && switchRequests < MAX_SWITCH_REQUESTS
        worker.execute {
            val sw = if (trySwitch) engine.usb3Switch(fd) else "skipped"
            if (sw.startsWith("requested")) {
                // the adapter drops off the bus and comes back as SuperSpeed: a new device, a new permission
                ui.post {
                    // Android may tell of its leaving before the call is back (a Galaxy S24 FE, one time in ten), which
                    // then read as an unplugging: it is waited for all the same
                    val left = started && state == State.NO_ADAPTER && plugged() == null
                    if (gen != generation && !left) return@post
                    switchRequests++
                    usb2 = false
                    if (!left) {   // (else it has been given up, connection and all)
                        generation++
                        c.close()
                        conn = null
                    }
                    switchDeadline = SystemClock.elapsedRealtime() + SWITCH_WAIT_MS
                    awaitSwitch()
                }
                return@execute
            }
            linkReport(c)
            holder = me   // from here on the native radio is ours to close
            val err = engine.open(fd)
            val slow = err.isEmpty() && !engine.superspeed()
            ui.post {
                if (gen != generation) return@post   // unplugged meanwhile: the close queued behind us tidies up
                when {
                    err.isNotEmpty() -> failLater(ctx.getString(R.string.link_no_start), err)
                    else -> {
                        usb2 = slow
                        if (!slow) settings.usb3Chances = USB3_CHANCES
                        // failures is not forgotten yet: a radio that opens and then never streams is still failing
                        lastBanks = -1
                        banksMovedAt = SystemClock.elapsedRealtime()
                        runningSince = banksMovedAt
                        checkedAt = banksMovedAt
                        set(State.RUNNING)
                        if (state == State.RUNNING) events.onRadioUp()   // a listener may already have moved on
                    }
                }
            }
        }
    }

    /**
     * For the log, on the worker before the radio opens: the USB 3 link's power management as the adapter reports it
     * (GET_STATUS: whether the host let it start U1 / U2 itself; the BOS descriptor: its exit latencies). A phone that
     * puts the link to sleep is one thing to rule out when the stream keeps failing.
     */
    private fun linkReport(c: UsbDeviceConnection) {
        try {
            fun status(): String {
                val b = ByteArray(2)
                val n = c.controlTransfer(0x80, 0 /* GET_STATUS */, 0, 0, b, 2, 500)
                if (n != 2) return "GET_STATUS failed ($n)"
                val s = b[0].toInt() and 0xff
                return "U1 ${if (s and 4 != 0) "on" else "off"}, U2 ${if (s and 8 != 0) "on" else "off"}, " +
                    "LTM ${if (s and 16 != 0) "on" else "off"} (status 0x%02x)".format(s)
            }
            val bos = ByteArray(64)
            val n = c.controlTransfer(0x80, 6 /* GET_DESCRIPTOR */, 0x0f shl 8 /* BOS */, 0, bos, bos.size, 500)
            var lat = "no BOS ($n)"
            var i = 5
            while (n >= 5 && i + 2 < n) {
                val len = bos[i].toInt() and 0xff
                if (len < 3) break
                // SuperSpeed USB device capability: bU1DevExitLat at +7, wU2DevExitLat at +8
                if ((bos[i + 2].toInt() and 0xff) == 3 && i + 9 < n)
                    lat = "exit latency U1 ${bos[i + 7].toInt() and 0xff} us, U2 " +
                        "${(bos[i + 8].toInt() and 0xff) or ((bos[i + 9].toInt() and 0xff) shl 8)} us"
                i += len
            }
            engine.log("usb link: ${status()}; $lat")
        } catch (e: Exception) {
            engine.log("usb link: report failed: $e")
        }
    }

    /** Waiting for the adapter to come back as a USB 3 device, with the watch that ends the wait running. */
    private fun awaitSwitch() {
        set(State.SWITCHING)
        ui.removeCallbacks(switchWatch)
        ui.postDelayed(switchWatch, 1000)
    }

    /** An adapter that is plugged in is asked for USB 3; else it runs on USB 2. */
    private fun asksForUsb3() = when (settings.usbMode) {
        UsbMode.AUTO -> settings.usb3Chances > 0
        UsbMode.USB3 -> true
        UsbMode.USB2 -> false
    }

    /** It is gone, and not for a switch: the next one found is asked for USB 3 afresh, also where this one went without. */
    private fun unplugged() {
        switchRequests = 0
        if (usb2) settings.usb3Chances = maxOf(1, settings.usb3Chances)
        set(State.NO_ADAPTER)
    }

    /** Lost in the switch, and what plugging it in again will do. */
    private fun sayLost() = set(State.FAILED, ctx.getString(when {
        !asksForUsb3() -> R.string.link_gone_after_switch_usb2_next
        settings.usbMode == UsbMode.USB3 -> R.string.link_gone_after_switch_usb3_set
        else -> R.string.link_gone_after_switch
    }))

    /** [Settings.usbMode] was changed. It is for the next plug-in: what is said of that one ([sayLost]) follows. */
    fun usbModeChanged() {
        if (state == State.FAILED && plugged() == null) sayLost()   // (one that is there has failed otherwise)
    }

    /** While the adapter re-enumerates: open it as soon as it is back; say so if it never comes. */
    private val switchWatch = object : Runnable {
        override fun run() {
            if (state != State.SWITCHING) return
            if (plugged() != null) {
                connect()
                if (state != State.SWITCHING) return
            }
            if (SystemClock.elapsedRealtime() >= switchDeadline) {
                switchDeadline = 0
                switchRequests = 0
                settings.usb3Chances = maxOf(0, settings.usb3Chances - 1)
                engine.log("link: the adapter did not come back from the switch to USB 3" +
                    if (asksForUsb3()) "" else ": not asked for it at the next plug-in")
                sayLost()
                return
            }
            ui.postDelayed(this, 1000)
        }
    }

    private val retry = Runnable { connect(force = true) }

    /**
     * Close what there is, say what went wrong ([msg] in plain words, [why] in the radio's), and try again shortly:
     * soon the first time, then every [RETRY_MS], and less often once it keeps failing (it never gives up: the cause
     * may be a loose plug).
     */
    private fun failLater(msg: String, why: String = "") {
        engine.log("link: $msg${if (why.isNotEmpty()) " ($why)" else ""} (failure ${failures + 1})")
        giveUpAdapter()
        failures++
        val persistent = failures >= PERSISTENT_FAILURES
        set(State.WAITING, if (persistent) msg + " " + ctx.getString(R.string.link_replug) else msg, why)
        ui.removeCallbacks(retry)
        ui.postDelayed(retry, if (failures <= 1) FIRST_RETRY_MS else if (persistent) SLOW_RETRY_MS else RETRY_MS)
    }

    /** The same, but for what would only go wrong again: left until the adapter is plugged in again, or [retryNow]. */
    private fun failForGood(msg: String, why: String) {
        engine.log("link: $msg ($why) (not opened again)")
        giveUpAdapter()
        set(State.FAILED, msg, why)
    }

    /**
     * Stop using the adapter in hand. The connection closes after the native side has let go of its fd, and the
     * native radio is closed only if it is this link's: an earlier activity's link, stopping late, must not
     * close the radio a newer one has opened since.
     */
    private fun giveUpAdapter() {
        generation++
        val c = conn
        conn = null
        worker.execute {
            if (holder === me) {
                engine.close()
                holder = null
            }
            c?.close()
        }
    }

    // ---------------------------------------------------------------------------------------- watching over it
    /**
     * Once per status poll while [State.RUNNING]: is the radio still alive? A radio whose receiver has ended
     * ("stopped", or "lost": the adapter no longer answers), one that has been closed underneath us, or one that says
     * it is streaming while no samples have arrived for [STALL_MS], is closed and reopened; [Events.onRadioUp] then
     * tunes the channel again. Reopened after a wait, as a failure, but for the two cases that opening the adapter
     * again is known to cure: those are reopened at once ([reopenAfterWedge], [reopenAfterLoss]). And not at all on a
     * USB 2 link too slow for video, which no reopen makes faster ([failForGood]).
     *
     * The receiver's other states are not verdicts. It reads "closed" from the moment it is opened until its
     * own thread first runs, and "error" for a fifth of a second before it tries a failed retune again: a poll
     * that lands there must not take a healthy radio down. If it does stay there, no samples come, and the
     * stall rule ends it.
     */
    fun check(status: RadioStatus) {
        if (state != State.RUNNING) return
        val now = SystemClock.elapsedRealtime()
        // polling paused for a while (the app was in the background): the clock starts again
        if (now - checkedAt > 1500) banksMovedAt = now
        checkedAt = now
        if (status.banks != lastBanks) {
            lastBanks = status.banks
            banksMovedAt = now
        }
        when (status.stopped) {
            Stopped.WEDGED -> return reopenAfterWedge(status)
            Stopped.USB2_TOO_SLOW ->
                return failForGood(ctx.getString(R.string.link_usb2_too_slow, status.usb2MBs.roundToInt()), status.fault)
            Stopped.OTHER, null -> if (status.rxState == "lost" && reopenAfterLoss(status)) return
        }
        val (msg, why) = when {
            status.rxState == "lost" -> ctx.getString(R.string.link_not_answering) to status.fault
            status.stopped != null -> ctx.getString(R.string.link_radio_stopped) to status.fault
            !status.open -> ctx.getString(R.string.link_radio_stopped) to "closed under the app"   // nothing will come
            now - banksMovedAt > STALL_MS -> ctx.getString(R.string.link_no_data) to "no samples for ${STALL_MS / 1000} s"
            else -> {
                if (now - runningSince > HEALTHY_MS) failures = 0   // it has run well for a while: a clean slate
                return
            }
        }
        failLater(msg, why)
    }

    /**
     * The chip's USB data path has wedged (wifi-sdr's C2H wedge, which the radio reports as "wedged"): on some USB 3
     * ports (a Pixel 8 Pro's, for one) it happens every few seconds to minutes, and only opening the adapter again
     * brings it back. That takes about three seconds, so it is done at once: not as a failure (no wait, nothing
     * counted towards slower retries), and quietly ([State.REOPENING]). When it keeps happening, [message] says
     * that this phone and this adapter do not get on.
     */
    private fun reopenAfterWedge(status: RadioStatus) {
        val now = SystemClock.elapsedRealtime()
        wedges.addLast(now)
        while (now - wedges.first() > WEDGE_WINDOW_MS) wedges.removeFirst()
        val n = wedges.size
        val minutes = WEDGE_WINDOW_MS / 60000
        engine.log("link: the USB data path wedged ($n in $minutes min): opening the adapter again at once; " +
            status.rxError)
        reopenAtOnce(if (n >= WEDGE_ADVICE_COUNT) ctx.resources.getQuantityString(R.plurals.link_froze_often, n, n, minutes)
        else ctx.getString(R.string.link_froze))
    }

    /**
     * The receiver says the adapter is lost (after a stream fault the chip gave it no answer for half a second)
     * while Android still lists it. That is not an unplugging, which the detach broadcast tells of, but a chip that
     * stopped answering for a moment: on a Pixel 8 Pro the same device opened without trouble 2.5 s later. Opening
     * the adapter again is the cure, as after a wedge, and is done the same way: at once, quietly, the picture kept.
     *
     * False, for the caller to handle as a failure (the menu, a wait, slower retries): the adapter is not listed any
     * more, or it has dropped out [LOSS_REOPENS] times within [WEDGE_WINDOW_MS] already. An adapter that keeps
     * doing that has a bad plug or cable, and is not opened at full speed for ever: it gets the advice and the
     * waits of one that keeps failing.
     */
    private fun reopenAfterLoss(status: RadioStatus): Boolean {
        if (plugged() == null) return false
        val now = SystemClock.elapsedRealtime()
        while (losses.isNotEmpty() && now - losses.first() > WEDGE_WINDOW_MS) losses.removeFirst()
        if (losses.size >= LOSS_REOPENS) {
            // (said here: the failure's own line, which follows, then counts [PERSISTENT_FAILURES] with none before it)
            engine.log("link: the adapter stopped answering while still plugged in, after ${losses.size} reopens at " +
                "once in ${WEDGE_WINDOW_MS / 60000} min: now handled as a failure, of a radio that keeps failing")
            failures = maxOf(failures, PERSISTENT_FAILURES - 1)   // the next failure is one of a radio that keeps failing
            return false
        }
        losses.addLast(now)
        engine.log("link: the adapter stopped answering while still plugged in (${losses.size} in " +
            "${WEDGE_WINDOW_MS / 60000} min): opening the adapter again at once; ${status.fault}")
        reopenAtOnce(ctx.getString(R.string.link_not_answering))
        return true
    }

    /**
     * Open the adapter again with no wait, as [State.REOPENING] with [note]. The last picture stays on screen, dimmed,
     * until the reopened radio's first frame, or until the reopen ends without one ([set]).
     */
    private fun reopenAtOnce(note: String) {
        engine.holdPicture(HOLD_PICTURE_MS)
        holding = true
        giveUpAdapter()
        open(State.REOPENING, note)
    }

    // ---------------------------------------------------------------------------------------- broadcasts
    private val usbReceiver = object : BroadcastReceiver() {
        override fun onReceive(c: Context, i: Intent) {
            val d: UsbDevice? = if (Build.VERSION.SDK_INT >= 33)
                i.getParcelableExtra(UsbManager.EXTRA_DEVICE, UsbDevice::class.java)
            else @Suppress("DEPRECATION") i.getParcelableExtra(UsbManager.EXTRA_DEVICE)
            if (d == null || !ours(d)) return
            when (i.action) {
                UsbManager.ACTION_USB_DEVICE_DETACHED -> {
                    // really gone? Android's list says, not the broadcast: an adapter it still lists is not taken
                    // away by a detach nobody sent, nor by that of an address the adapter has left (after the USB 3
                    // switch a Pixel 11 Pro XL told of the USB 2 device's going 0.9 s after the USB 3 one had
                    // appeared, and been opened). If the one in hand is gone all the same, the list merely behind
                    // or holding another, the radio dying brings us back here anyway.
                    val still = plugged()
                    if (still != null) {
                        if (still.deviceName != d.deviceName)
                            engine.log("detach of ${d.deviceName} changes nothing: ${still.deviceName} is plugged in")
                        return
                    }
                    val switching = SystemClock.elapsedRealtime() < switchDeadline
                    engine.log("adapter detached${if (switching) " (USB 3 switch)" else ""}")
                    ui.removeCallbacks(retry)
                    giveUpAdapter()
                    failures = 0
                    askedFor = null
                    if (switching) awaitSwitch() else { losses.clear(); unplugged() }
                }
                UsbManager.ACTION_USB_DEVICE_ATTACHED -> {
                    engine.log("adapter attached")
                    if (state != State.RUNNING && !opening) connect(force = true)
                }
            }
        }
    }

    private val permReceiver = object : BroadcastReceiver() {
        override fun onReceive(c: Context, i: Intent) {
            val ok = i.getBooleanExtra(UsbManager.EXTRA_PERMISSION_GRANTED, false)
            engine.log("usb permission ${if (ok) "granted" else "denied"}")
            if (state != State.PERMISSION) return
            if (ok) connect(force = true) else set(State.DENIED)
        }
    }

    companion object {
        /**
         * One worker for the process, as the native radio is one for the process: every open and close runs in
         * the order it was asked for, whichever activity instance asked.
         */
        private val worker: ExecutorService =
            Executors.newSingleThreadExecutor { r -> Thread(r, "fpvdroid-usb").apply { isDaemon = true } }
        /** The token ([me]) of the link whose radio the native side has open, if any (touched on the worker only). */
        private var holder: Any? = null

        const val FIRST_RETRY_MS = 2500L
        const val RETRY_MS = 5000L
        const val SLOW_RETRY_MS = 10000L
        const val PERSISTENT_FAILURES = 4   // in a row, with no healthy spell between
        const val HEALTHY_MS = 10000L
        const val SWITCH_WAIT_MS = 14000L   // re-enumeration takes "well over 4 s" on some controllers
        const val STALL_MS = 4000L
        const val SLOW_OPEN_MS = 25000L
        const val MAX_SWITCH_REQUESTS = 2   // a link without USB 3 lines would otherwise bounce for ever
        const val USB3_CHANCES = 2          // Settings.usb3Chances on a phone that has had the adapter at USB 3
        const val USB2_MSPS = 5             // what a watch streams at on USB 2 (native/dsp/unfold.h's kFs)
        const val WEDGE_WINDOW_MS = 120000L
        const val WEDGE_ADVICE_COUNT = 3    // wedges within WEDGE_WINDOW_MS before the note says what to try
        const val LOSS_REOPENS = 3          // reopens at once within WEDGE_WINDOW_MS for an adapter that stopped answering
        const val HOLD_PICTURE_MS = 6000    // a reopen takes ~3 s; the picture goes black if it takes longer than this
    }
}
