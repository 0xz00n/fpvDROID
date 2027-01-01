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

// UsbDevice.equals compares only the path, which a different product can reuse.
private fun UsbDevice.sameProduct(other: UsbDevice) = vendorId == other.vendorId && productId == other.productId
private fun UsbDevice.matches(other: UsbDevice?) = other != null && deviceName == other.deviceName && sameProduct(other)

/**
 * The adapter's whole life: found, permitted, switched to USB 3, opened, watched over while it runs, and
 * brought back when anything goes wrong. A failed start is retried automatically and a radio that stops
 * delivering is closed and reopened. A USB permission request can remain pending until the user answers
 * or the adapter is detached.
 * What would only go the same way again is left, with the reason said ([State.FAILED]).
 *
 * All of it runs on the main thread except the native calls that block (open, close, the USB 3 switch), which
 * go through one worker thread, in order.
 */
class UsbLink(context: Context, private val engine: Engine, private val events: Events,
              private val settings: Settings = Settings(context)) {
    private val ctx: Context = context.applicationContext   // keep the activity out of the USB service and receiver registrations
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
        REOPENING,    // the same, at once, because the USB data path wedged, stalled or stopped answering while
                      // still plugged in ([message] says which): a gap of a few seconds that fixes itself, not
                      // trouble to open the menu for unless it ends anywhere but in RUNNING
        RUNNING,      // on USB 3 or USB 2 ([usb2]), whether selected or negotiated
        WAITING,      // something failed; trying again shortly ([message] says what)
        FAILED,       // something failed that trying again by itself will not fix ([message])
    }

    var state = State.NO_ADAPTER
        private set
    /** What happened and what the pilot can do, for the menu and the USB check. */
    var message = ""
        private set
    /**
     * Details from the radio, such as a libusb error or a chip bring-up step. The panel can use this when
     * [message] is empty.
     */
    var cause = ""
        private set

    private val ui = Handler(Looper.getMainLooper())
    private val usb = ctx.getSystemService(Context.USB_SERVICE) as UsbManager
    private val adapters = usbFilterIds(ctx.resources)   // the ids ours() takes
    private val permAction = "com.fpvdroid.app.USB_PERMISSION"
    private var conn: UsbDeviceConnection? = null
    private var adapter: UsbDevice? = null
    var started = false
        private set

    /** Bumped whenever the adapter in hand is given up: what an open in flight finds when it lands tells it to stand down. */
    private var generation = 0
    /** This link, to the process-wide [holder]: a token, so that nothing static holds on to an activity. */
    private val me = Any()
    private var failures = 0
    private var runningSince = 0L
    private class PermissionRequest(private val device: UsbDevice) {
        // Distinguish replies even when Android omits EXTRA_DEVICE.
        val id = java.util.UUID.randomUUID().toString()

        fun matches(d: UsbDevice) = device.matches(d)
    }
    private var askedFor: PermissionRequest? = null
    /** Keep the product with its count across re-enumeration, even while the bus is empty. */
    private class SwitchRequests(val device: UsbDevice, val count: Int)
    private var switchRequests: SwitchRequests? = null
    private var switchDeadline = 0L
    private var switchLost = false
    /** Generation whose USB 3 request is still on the worker, even if DETACHED already arrived. */
    private var pendingSwitch: Int? = null
    /** The radio came up on USB 2. This limits video to black and white analog, whether chosen or a fallback. */
    var usb2 = false
        private set
    /** When the data path wedged, over the last [WEDGE_WINDOW_MS] (elapsedRealtime). */
    private val wedges = ArrayDeque<Long>()
    /** When the adapter stopped answering and was opened again at once, over the same window. */
    private val losses = ArrayDeque<Long>()
    /** Set before [reopenAtOnce] tries to open, even if it fails before reaching [State.REOPENING]. */
    private var reopenPending = false
    /** The chip is being brought up: an open is in flight on the worker. */
    private val opening get() = state == State.OPENING || state == State.REOPENING
    // the bank counter of the last status, and when it last moved (a stream that has silently stopped)
    private var lastBanks = -1L
    private var watchAdvanced = false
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
        adapter = null
        // quietly: nobody is listening any more, and start() begins from nothing
        state = State.NO_ADAPTER
        pendingSwitch = null
        switchLost = false
        message = ""
        cause = ""
        askedFor = null
        switchDeadline = 0
        // receivers are off from here on: an adapter found at the next start() may be another, or this one plugged
        // in again, and is asked for USB 3 like any newly found one
        switchRequests = null
        failures = 0
        wedges.clear()
        losses.clear()
        finishReopen(success = false)
    }

    /** The pilot selected Retry in the quick menu. */
    fun retryNow() {
        when (state) {
            State.DENIED, State.WAITING, State.FAILED, State.NO_ADAPTER -> {
                ui.removeCallbacks(retry)
                askedFor = null
                switchRequests = null
                connect(force = true)
            }
            else -> {}
        }
    }

    /** The activity and the USB broadcast can both announce a single attachment. */
    fun onAttachedIntent() {
        if (!started || state == State.RUNNING || opening) return
        val d = plugged() ?: return
        // The poll can find the adapter before ATTACHED arrives. Leave the switch deadline, retry timer
        // or terminal failure alone for that same device. A detach clears adapter even if the path is reused.
        if (d.matches(adapter) && (state == State.SWITCHING || state == State.WAITING || state == State.FAILED)) return
        open(State.OPENING, device = d)
    }

    /** Optional foreground check on headsets where a USB event can be missed.
     * Honor outstanding permission decisions, retry timers and USB 3 re-enumeration. */
    internal fun reconcileDevices(readDevices: () -> Map<String, UsbDevice> = { usb.deviceList }) {
        if (!started || state == State.SWITCHING || opening) return
        // A single incomplete inventory must neither interrupt a watch nor forget a permission decision.
        // Confirm a missing address immediately. Detach broadcasts bypass this check.
        val first = readDevices()
        val expected = adapter
        val devices = if (expected != null && expected.deviceName !in first) readDevices() else first
        val current = currentAdapter(devices)
        // A switch timeout needs a physical replug. The periodic inventory
        // must keep the explanation visible while the adapter is absent.
        if (switchLost && devices.values.none { ours(it) }) return
        if (current != null && state != State.NO_ADAPTER) {
            if ((state == State.PERMISSION || state == State.DENIED) && usb.hasPermission(current))
                connect(force = true)
            return
        }
        if (state != State.NO_ADAPTER) detached()
        if (devices.values.any { ours(it) }) connect()
    }

    // ---------------------------------------------------------------------------------------- connecting
    private fun ours(d: UsbDevice) = (d.vendorId to d.productId) in adapters
    private fun currentAdapter(devices: Map<String, UsbDevice>): UsbDevice? {
        val expected = adapter ?: return null
        return devices[expected.deviceName]?.takeIf { it.matches(expected) }
    }
    /** The adapter as Android lists it now, if one is plugged in: what is there, whatever a broadcast said. */
    private fun plugged(): UsbDevice? = usb.deviceList.values.firstOrNull { ours(it) }

    private fun finishReopen(success: Boolean) {
        if (!reopenPending) return
        reopenPending = false
        // RUNNING means USB opened. Only the first new video post signals that the picture is back.
        if (!success && lastOpen === me) engine.receiverInterrupted(false)
    }

    private fun set(s: State, msg: String = "", why: String = "") {
        if (s == state && msg == message && why == cause) return
        if (s != State.REOPENING) finishReopen(success = s == State.RUNNING)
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
    private fun open(bringUp: State, note: String = "", device: UsbDevice? = plugged()) {
        // A whole re-enumeration can beat the switch result. Its callback rechecks the bus
        // before the next open decides whether another request is allowed.
        if (pendingSwitch != null) return
        ui.removeCallbacks(retry)
        val d = device
        val sameAddress = state == State.SWITCHING && d?.matches(adapter) == true
        // A retry or ATTACHED can find a replacement before the inventory poll. Forget the old
        // adapter without detaching a second time during an immediate receiver reopen.
        if (d != null && adapter != null && !d.matches(adapter) && state != State.SWITCHING)
            resetAttachment()
        adapter = d
        if (d == null) {
            if (switchLost) return
            // gone because it is coming back as a USB 3 device? then keep saying so until the deadline
            if (SystemClock.elapsedRealtime() < switchDeadline) awaitSwitch()
            else {
                unplugged()
            }
            return
        }
        // it is back (or was never away): from here on, its going away is an unplugging like any other
        switchDeadline = 0
        switchLost = false
        switchRequests = switchRequests?.takeIf { d.sameProduct(it.device) }
        if (!usb.hasPermission(d)) {
            // A delayed attach can arrive after the answer. Respect a denial until
            // Retry or a detach clears askedFor, or a different device appears.
            if ((state == State.PERMISSION || state == State.DENIED) && askedFor?.matches(d) == true) return
            val request = PermissionRequest(d)
            askedFor = request
            set(State.PERMISSION)
            val pi = PendingIntent.getBroadcast(
                ctx, 0, Intent(permAction).setPackage(ctx.packageName).setIdentifier(request.id),
                PendingIntent.FLAG_MUTABLE or PendingIntent.FLAG_ONE_SHOT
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
        lastOpen = me
        set(bringUp, note)
        // bring-up cannot be interrupted from here, but pulling the plug ends it: say so if it drags on
        ui.postDelayed({
            if (gen == generation && opening)
                set(state, ctx.getString(R.string.link_too_long) + " " + ctx.getString(R.string.link_replug))
        }, SLOW_OPEN_MS)
        // If both broadcasts were missed, Android can reuse the old address.
        // Open what is there, without asking it to leave a second time.
        val attempts = switchRequests?.count ?: 0
        val trySwitch = !sameAddress && asksForUsb3() && attempts < MAX_SWITCH_REQUESTS
        if (trySwitch) pendingSwitch = gen
        worker.execute {
            if (trySwitch) {
                val requested = engine.usb3Switch(fd).startsWith("requested")
                ui.post {
                    if (pendingSwitch != gen) return@post   // stopped since the request
                    pendingSwitch = null
                    val left = gen != generation
                    val back = if (left) plugged() else null
                    if (requested) {
                        switchRequests = SwitchRequests(d, attempts + 1)
                        usb2 = false
                    }
                    if (back != null) {
                        open(State.OPENING, device = back)
                        return@post
                    }
                    if (!requested) return@post
                    if (!left) {
                        generation++
                        c.close()
                        conn = null
                    }
                    switchDeadline = SystemClock.elapsedRealtime() + SWITCH_WAIT_MS
                    awaitSwitch()
                }
                if (requested) return@execute
            }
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
                        watchAdvanced = false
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

    /** Waiting for the adapter to come back as a USB 3 device, with the watch that ends the wait running. */
    private fun awaitSwitch() {
        set(State.SWITCHING)
        ui.removeCallbacks(switchWatch)
        ui.postDelayed(switchWatch, 1000)
    }

    private fun asksForUsb3() = when (settings.usbMode) {
        UsbMode.AUTO -> settings.usb3Chances > 0
        UsbMode.USB3 -> true
        UsbMode.USB2 -> false
    }

    private fun resetAttachment() {
        failures = 0
        askedFor = null
        losses.clear()
        switchRequests = null
        if (usb2) settings.usb3Chances = maxOf(1, settings.usb3Chances)
    }

    private fun unplugged() {
        resetAttachment()
        set(State.NO_ADAPTER)
    }

    fun usbModeChanged() {
        if (!switchLost) return
        set(State.FAILED, ctx.getString(when {
            !asksForUsb3() -> R.string.link_gone_after_switch_usb2_next
            settings.usbMode == UsbMode.USB3 -> R.string.link_gone_after_switch_usb3_set
            else -> R.string.link_gone_after_switch
        }))
    }

    /** While the adapter re-enumerates: open it as soon as it is back; say so if it never comes. */
    private val switchWatch = object : Runnable {
        override fun run() {
            if (state != State.SWITCHING) return
            if (plugged() != null) {
                connect()
                if (state != State.SWITCHING) return
            } else {
                // We saw the unplug even if Android missed the detach. The next attach may reuse the address.
                adapter = null
            }
            if (SystemClock.elapsedRealtime() >= switchDeadline) {
                switchDeadline = 0
                switchRequests = null
                settings.usb3Chances = maxOf(0, settings.usb3Chances - 1)
                switchLost = true
                usbModeChanged()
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
        giveUpAdapter()
        failures++
        val persistent = failures >= PERSISTENT_FAILURES
        set(State.WAITING, if (persistent) msg + " " + ctx.getString(R.string.link_replug) else msg, why)
        ui.removeCallbacks(retry)
        ui.postDelayed(retry, if (failures <= 1) FIRST_RETRY_MS else if (persistent) SLOW_RETRY_MS else RETRY_MS)
    }

    /** The same, but for what would only go wrong again: left until the adapter is plugged in again, or [retryNow]. */
    private fun failForGood(msg: String, why: String) {
        giveUpAdapter()
        set(State.FAILED, msg, why)
    }

    /**
     * Stop using the adapter in hand. The connection closes after the native side has let go of its fd, and the
     * native radio is closed only if it is this link's: an earlier activity's link, stopping late, must not
     * close the radio a newer one has opened since.
     */
    private fun giveUpAdapter(reopening: Boolean = false) {
        generation++
        val c = conn
        conn = null
        // Invalidate on the UI thread, before close can block. A failed immediate reopen can get
        // here again while still RUNNING, but it has already given up its connection.
        val interrupt = started && state == State.RUNNING && c != null && lastOpen === me
        if (interrupt) {
            engine.receiverInterrupted(true)
            reopenPending = reopening
        }
        worker.execute {
            if (holder === me) {
                engine.close()
                // End a terminal interruption after the old decoder joins, before any queued open.
                // An immediate reopen instead waits for fresh video or cancellation.
                if (interrupt && !reopening) engine.receiverInterrupted(false)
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
     * tunes the channel again. Wedges, temporary losses and the first silent stall of a working stream can
     * reopen at once. Other failures back off. The radio is not reopened automatically on a
     * USB 2 link too slow for video, which no reopen makes faster ([failForGood]).
     *
     * The receiver's other states are not verdicts. It reads "closed" from the moment it is opened until its
     * own thread first runs, and "error" for a fifth of a second before it tries a failed retune again: a poll
     * that lands there must not take a healthy radio down. If it does stay there, no samples come, and the
     * stall rule ends it.
     */
    fun check(status: RadioStatus) {
        if (state != State.RUNNING || lastOpen !== me) return
        val now = SystemClock.elapsedRealtime()
        // polling paused for a while (the app was in the background): the clock starts again
        if (now - checkedAt > 1500) banksMovedAt = now
        checkedAt = now
        val advanced = lastBanks >= 0 && status.banks > lastBanks
        if (status.mode != RadioStatus.Mode.WATCH || status.banks < lastBanks) watchAdvanced = false
        else if (advanced) watchAdvanced = true
        if (status.banks != lastBanks) {
            lastBanks = status.banks
            banksMovedAt = now
        }
        when (status.stopped) {
            Stopped.WEDGED -> return reopenAfterWedge()
            Stopped.USB2_TOO_SLOW ->
                return failForGood(ctx.getString(R.string.link_usb2_too_slow, status.usb2MBs.roundToInt()), status.fault)
            Stopped.OTHER, null -> if (status.rxState == "lost" && reopenAfterLoss()) return
        }
        val (msg, why) = when {
            status.rxState == "lost" -> ctx.getString(R.string.link_not_answering) to status.fault
            status.stopped != null -> ctx.getString(R.string.link_radio_stopped) to status.fault
            !status.open -> ctx.getString(R.string.link_radio_stopped) to "closed under the app"   // nothing will come
            now - banksMovedAt > STALL_MS -> {
                val note = ctx.getString(R.string.link_no_data)
                if (reopenAfterStall(status, note)) return
                note to "no samples for ${STALL_MS / 1000} s"
            }
            else -> {
                // A silent tail must not clear the retry count.
                if (advanced && now - runningSince > HEALTHY_MS) failures = 0
                return
            }
        }
        failLater(msg, why)
    }

    /**
     * When the radio reports a wedged USB data path, open the adapter again at once. This recovery
     * can take several seconds. Use [State.REOPENING] without counting a failure towards the slower
     * retries. If it keeps happening, [message] says how often the link has frozen.
     */
    private fun reopenAfterWedge() {
        val now = SystemClock.elapsedRealtime()
        wedges.addLast(now)
        while (now - wedges.first() > WEDGE_WINDOW_MS) wedges.removeFirst()
        val n = wedges.size
        val minutes = WEDGE_WINDOW_MS / 60000
        reopenAtOnce(if (n >= WEDGE_ADVICE_COUNT) ctx.resources.getQuantityString(R.plurals.link_froze_often, n, n, minutes)
        else ctx.getString(R.string.link_froze))
    }

    /**
     * The receiver lost contact with the adapter. If Android still lists it, try opening it again at once,
     * as after a wedge. Return false if the adapter has gone or we have already tried [LOSS_REOPENS] times
     * in [WEDGE_WINDOW_MS]. Repeated losses get the longer retry delay and advice to check the connection.
     */
    private fun reopenAfterLoss(): Boolean {
        if (plugged() == null) return false
        val now = SystemClock.elapsedRealtime()
        while (losses.isNotEmpty() && now - losses.first() > WEDGE_WINDOW_MS) losses.removeFirst()
        if (losses.size >= LOSS_REOPENS) {
            failures = maxOf(failures, PERSISTENT_FAILURES - 1)   // the next failure is one of a radio that keeps failing
            return false
        }
        losses.addLast(now)
        reopenAtOnce(ctx.getString(R.string.link_not_answering))
        return true
    }

    /** The stall deadline already elapsed. A live watch gets one immediate restart
     * on the same permitted device. RF noise alone never stops the USB counter. */
    private fun reopenAfterStall(status: RadioStatus, note: String): Boolean {
        if (!watchAdvanced || failures != 0 || status.rxState != "streaming") return false
        val current = currentAdapter(usb.deviceList) ?: return false
        if (!usb.hasPermission(current)) return false
        failures++ // Keep normal backoff if the restart fails or the stream stalls again.
        reopenAtOnce(note, current)
        return true
    }

    /** Signal loss before closing the radio, then reopen immediately as [State.REOPENING] with [note]. */
    private fun reopenAtOnce(note: String, device: UsbDevice? = plugged()) {
        giveUpAdapter(reopening = true)
        open(State.REOPENING, note, device)
    }

    // ---------------------------------------------------------------------------------------- broadcasts
    private fun detached() {
        if (switchLost || state == State.NO_ADAPTER) return
        val switching = SystemClock.elapsedRealtime() < switchDeadline
        ui.removeCallbacks(retry)
        giveUpAdapter()
        adapter = null
        if (switching) {
            failures = 0
            askedFor = null
            awaitSwitch()
        } else unplugged()
    }

    private val usbReceiver = object : BroadcastReceiver() {
        override fun onReceive(c: Context, i: Intent) {
            val d: UsbDevice? = if (Build.VERSION.SDK_INT >= 33)
                i.getParcelableExtra(UsbManager.EXTRA_DEVICE, UsbDevice::class.java)
            else @Suppress("DEPRECATION") i.getParcelableExtra(UsbManager.EXTRA_DEVICE)
            if (d == null || !ours(d)) return
            when (i.action) {
                UsbManager.ACTION_USB_DEVICE_DETACHED -> {
                    // The detach of the old USB 2 address can arrive after the USB 3 device has opened.
                    // Check the inventory first. If it lags a real removal, the stream watchdog will
                    // still detect the loss.
                    if (plugged() == null) detached()
                }
                UsbManager.ACTION_USB_DEVICE_ATTACHED -> {
                    onAttachedIntent()
                }
            }
        }
    }

    private val permReceiver = object : BroadcastReceiver() {
        override fun onReceive(c: Context, i: Intent) {
            val request = askedFor ?: return
            if (state != State.PERMISSION || i.identifier != request.id) return
            val ok = i.getBooleanExtra(UsbManager.EXTRA_PERMISSION_GRANTED, false)
            @Suppress("DEPRECATION")
            val device = i.getParcelableExtra<UsbDevice>(UsbManager.EXTRA_DEVICE)
            if (device != null && !request.matches(device)) return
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
        /** Main thread only. A previous activity must not interrupt a newer link, even while its open is queued. */
        private var lastOpen: Any? = null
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
        const val USB3_CHANCES = 2
        const val USB2_MSPS = 5             // what a watch streams at on USB 2 (native/dsp/unfold.h's kFs)
        const val WEDGE_WINDOW_MS = 120000L
        const val WEDGE_ADVICE_COUNT = 3    // wedges within WEDGE_WINDOW_MS before the note says what to try
        const val LOSS_REOPENS = 3          // reopens at once within WEDGE_WINDOW_MS for an adapter that stopped answering
    }
}
