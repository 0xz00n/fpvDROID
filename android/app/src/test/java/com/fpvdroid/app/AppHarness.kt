package com.fpvdroid.app

import android.app.Application
import android.app.PendingIntent
import android.content.Context
import android.content.Intent
import android.hardware.usb.UsbConfiguration
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbManager
import android.os.Looper
import android.os.ParcelFileDescriptor
import android.os.SystemClock
import android.view.MotionEvent
import android.view.View
import android.view.ViewGroup
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.TextView
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.fail
import org.junit.Before
import org.robolectric.Robolectric
import org.robolectric.RuntimeEnvironment
import org.robolectric.Shadows.shadowOf
import org.robolectric.android.controller.ActivityController
import org.robolectric.annotation.Implementation
import org.robolectric.annotation.Implements
import org.robolectric.shadow.api.Shadow
import org.robolectric.shadows.ShadowUsbManager
import java.time.Duration
import java.util.concurrent.CopyOnWriteArrayList
import java.util.concurrent.ExecutorService
import java.util.concurrent.TimeUnit
import java.util.concurrent.TimeoutException

/** The app's text [id] (strings.xml), with [args] filled in: what the app shows, in the tests' language. */
internal fun str(id: Int): String = RuntimeEnvironment.getApplication().getString(id)
internal fun str(id: Int, vararg args: Any): String = RuntimeEnvironment.getApplication().getString(id, *args)

/**
 * Robolectric's UsbManager shadow, plus a record of permission requests (4.17 has no shadow for
 * requestPermission: the real one would call a null system service). The request's PendingIntent is kept so a
 * test can answer it the way the system does.
 */
@Implements(UsbManager::class)
class RecordingUsbManager : ShadowUsbManager() {
    @Implementation
    protected fun requestPermission(device: UsbDevice, pi: PendingIntent) {
        requests += device to pi
    }

    companion object {
        val requests = CopyOnWriteArrayList<Pair<UsbDevice, PendingIntent>>()
    }
}

/** Download/fpvDROID ([DevFolder]) as a map: each file's type and bytes, by name. */
class FakeDevFolder : DevFolder {
    class Saved(val mime: String, val bytes: ByteArray)

    val files = java.util.concurrent.ConcurrentHashMap<String, Saved>()
    /** A file whose name begins so fails as it is written. */
    @Volatile var failOn: String? = null
    /** A file written is not yet stored until this is let go. */
    @Volatile var slow: java.util.concurrent.CountDownLatch? = null

    /** The files begun and neither published nor discarded, by name. */
    val open: MutableSet<String> = java.util.concurrent.ConcurrentHashMap.newKeySet()
    /** No file can be made there. */
    @Volatile var full = false
    /** A file is not yet made until this is let go. */
    @Volatile var slowToCreate: java.util.concurrent.CountDownLatch? = null
    /** The files made there so far. */
    @Volatile var created = 0

    override fun create(name: String, mime: String): DevFolder.NewFile {
        slowToCreate?.await()
        if (full) throw java.io.IOException("the folder is full")
        val f = java.io.File.createTempFile("folder", null)
        open += name
        created++
        return object : DevFolder.NewFile {
            override val descriptor = ParcelFileDescriptor.open(f, ParcelFileDescriptor.MODE_READ_WRITE)
            override fun publish(): Long {
                slow?.await()
                if (failOn?.let { name.startsWith(it) } == true) throw java.io.IOException("no room for $name")
                descriptor.close()
                val bytes = f.readBytes()
                f.delete()
                files[name] = Saved(mime, bytes)
                open -= name
                return bytes.size.toLong()
            }
            override fun discard() {
                descriptor.close()
                f.delete()
                open -= name
            }
        }
    }

    override fun count() = files.size
}

/**
 * What every scenario needs: the fake native side in [Engine.standIn], clean settings and USB state, the activity,
 * and ways to let time pass. UsbLink runs its blocking engine calls on its own thread; [settle] waits for that
 * thread and the main looper together until neither has anything left to do now.
 */
abstract class AppHarness {
    val fake = FakeEngine()
    val folder = FakeDevFolder()
    val app: Application get() = RuntimeEnvironment.getApplication()
    val usb: UsbManager get() = app.getSystemService(Context.USB_SERVICE) as UsbManager
    val usbShadow: RecordingUsbManager get() = Shadow.extract(usb)
    val looper get() = shadowOf(Looper.getMainLooper())

    lateinit var controller: ActivityController<MainActivity>
    val activity: MainActivity get() = controller.get()
    private val links = ArrayList<UsbLink>()

    @Before
    fun harnessUp() {
        Engine.standIn = fake
        Recorder.standIn = fake
        DevFolder.standIn = folder
        app.getSharedPreferences("settings", Context.MODE_PRIVATE).edit().clear().commit()
        ShadowUsbManager.reset()
        RecordingUsbManager.requests.clear()
    }

    @After
    fun harnessDown() {
        fake.release()
        // the worker is one for the process: nothing of this test may still be in it when the next one starts
        runCatching { drainWorkers(5000) }
        runCatching { drainPhoneState() }   // nor in the thread the phone's state is read on
        Engine.standIn = null
        Recorder.standIn = null
        DevFolder.standIn = null
    }

    // ------------------------------------------------------------------------------------------ the app
    /**
     * Create, start and resume the activity. The fake holds the worker's first engine call until the activity is
     * resumed, as on a device (where onCreate, onStart and onResume run in one main-thread message, so nothing the
     * worker posts can land between them; Robolectric idles the looper after each step). [holdOpen]: keep holding
     * (the test releases [FakeEngine.release]).
     */
    fun launch(intent: Intent? = null, holdOpen: Boolean = false): MainActivity {
        fake.hold()
        controller = Robolectric.buildActivity(MainActivity::class.java, intent).setup()
        links += link
        if (!holdOpen) {
            fake.release()
            settle()
        } else {
            looper.idle()
        }
        return activity
    }

    val link: UsbLink get() = linkOf(activity)

    fun linkOf(a: MainActivity): UsbLink =
        MainActivity::class.java.getDeclaredField("link").apply { isAccessible = true }.get(a) as UsbLink

    /** UsbLink's worker: one for the process (a static field), whichever link is asked. */
    private fun workerOf(l: UsbLink): ExecutorService =
        UsbLink::class.java.getDeclaredField("worker").apply { isAccessible = true }.get(l) as ExecutorService

    fun saveChannel(mhz: Int, band: Char) {
        val s = Settings(app)
        s.channelMhz = mhz
        s.band = band
    }

    fun savedSettings() = Settings(app)

    // ------------------------------------------------------------------------------------------ time
    /** Wait for every UsbLink worker to run what it has been given so far. */
    private fun drainWorkers(timeoutMs: Long) {
        for (l in links) {
            val w = workerOf(l)
            if (w.isShutdown) continue
            try {
                w.submit {}.get(timeoutMs, TimeUnit.MILLISECONDS)
            } catch (e: TimeoutException) {
                fail("UsbLink's worker is still busy after $timeoutMs ms (a held FakeEngine.open?). " +
                    "state=${l.state}, calls=${fake.radioCalls()}")
            }
        }
    }

    /** Run the worker and the main looper until neither has anything to do at the current (fake) time. */
    fun settle(timeoutMs: Long = 5000) {
        val end = System.nanoTime() + timeoutMs * 1_000_000
        while (true) {
            drainWorkers(timeoutMs)
            if (looper.isIdle) return
            looper.idle()
            if (System.nanoTime() > end) fail("settle: still busy after $timeoutMs ms; calls=${fake.radioCalls()}")
        }
    }

    /** Poll [cond], idling the looper each time; fail with [what] after [timeoutMs] of real time. */
    fun waitUntil(what: String, timeoutMs: Long = 5000, cond: () -> Boolean) {
        val end = System.nanoTime() + timeoutMs * 1_000_000
        while (true) {
            looper.idle()
            if (cond()) return
            if (System.nanoTime() > end)
                fail("Timed out after $timeoutMs ms waiting for: $what. state=${runCatching { link.state }.getOrNull()}, " +
                    "calls=${fake.radioCalls()}")
            Thread.sleep(1)
        }
    }

    /**
     * Let [ms] of fake time pass, in small steps, settling the worker after each (so a retry's open completes when
     * due). Runs to an absolute time: settling can itself move the clock on by a few ms (Robolectric's frame
     * callbacks), so counting steps would come up short.
     */
    fun advance(ms: Long, step: Long = 50) {
        val target = SystemClock.uptimeMillis() + ms
        while (true) {
            val left = target - SystemClock.uptimeMillis()
            if (left <= 0) return
            looper.idleFor(Duration.ofMillis(minOf(step, left)))
            settle()
        }
    }

    /** Advance until [cond] holds, at most [maxMs] of fake time; returns how long it took. */
    fun advanceUntil(what: String, maxMs: Long, step: Long = 50, cond: () -> Boolean): Long {
        val t0 = SystemClock.elapsedRealtime()
        while (!cond()) {
            if (SystemClock.elapsedRealtime() - t0 > maxMs)
                fail("Not within $maxMs ms: $what. state=${link.state} '${link.message}', calls=${fake.radioCalls()}")
            looper.idleFor(Duration.ofMillis(step))
            settle()
        }
        return SystemClock.elapsedRealtime() - t0
    }

    // ------------------------------------------------------------------------------------------ USB
    private var nextAddress = 2

    /** An adapter the app knows: TP-Link Archer T4U v3 (2357:0115), at a new bus address each time. */
    fun adapter(vid: Int = 0x2357, pid: Int = 0x0115): UsbDevice = newUsbDevice("/dev/bus/usb/001/%03d".format(nextAddress++), vid, pid)

    /** Put [d] on the bus; [broadcast]: and tell the app (ACTION_USB_DEVICE_ATTACHED). */
    fun plug(d: UsbDevice, permission: Boolean = true, broadcast: Boolean = true) {
        usbShadow.addOrUpdateUsbDevice(d, permission)
        if (broadcast) {
            app.sendBroadcast(Intent(UsbManager.ACTION_USB_DEVICE_ATTACHED).putExtra(UsbManager.EXTRA_DEVICE, d))
            settle()
        }
    }

    fun unplug(d: UsbDevice, broadcast: Boolean = true) {
        usbShadow.removeUsbDevice(d)
        if (broadcast) {
            app.sendBroadcast(Intent(UsbManager.ACTION_USB_DEVICE_DETACHED).putExtra(UsbManager.EXTRA_DEVICE, d))
            looper.idle()
        }
    }

    val permissionRequests get() = RecordingUsbManager.requests.toList()

    /** Answer the last permission request as the system does: grant (or not), then fire the app's PendingIntent. */
    fun answerPermission(granted: Boolean) {
        val (d, pi) = permissionRequests.lastOrNull() ?: run { fail("no permission request was made"); return }
        if (granted) usbShadow.addOrUpdateUsbDevice(d, true)
        pi.send(app, 0, Intent().putExtra(UsbManager.EXTRA_DEVICE, d).putExtra(UsbManager.EXTRA_PERMISSION_GRANTED, granted))
        looper.idle()
        settle()
    }

    /** The engine calls that change something, since the last [FakeEngine.clearCalls]. */
    fun changes() = fake.radioCalls().filter { it.name !in setOf("setSurface", "redraw", "superspeed", "setPreview") }

    fun assertChanges(vararg expected: FakeEngine.Call) = assertEquals(expected.toList(), changes())

    // ------------------------------------------------------------------------------------------ views
    val root: FrameLayout get() = (activity.findViewById<ViewGroup>(android.R.id.content)).getChildAt(0) as FrameLayout
    val menu: MenuView get() = views().filterIsInstance<MenuView>().single()
    val hint: PictureButton get() = views().filterIsInstance<PictureButton>().single { it.text == "MENU" }

    fun views(from: View = activity.window.decorView): List<View> = viewsIn(from)

    /** The menu's status, as shown: the headline over the preview, the detail and the action along the foot. */
    private fun shown(v: TextView) = if (v.visibility == View.VISIBLE) v.text.toString() else ""

    val headline: String get() = shown(menu.statusTitle)
    val detail: String get() = shown(menu.statusLine.detail)
    val action: String get() = shown(menu.statusLine.action)

    /** The Signal tab's numbers, whether or not that tab is the one open. */
    fun statsText(): String =
        (MenuView::class.java.getDeclaredField("stats").apply { isAccessible = true }.get(menu) as TextView).text.toString()

    /** The words of the status line along the top, as it shows now (closed, the menu keeps it over the picture). */
    val line: String get() = if (menu.statusLine.visibility != View.VISIBLE || menu.statusLine.alpha < 1f) ""
        else listOf(detail, action).filter { it.isNotEmpty() }.joinToString(" ")

    /** A tap on the status, as the user does to retry. */
    fun tapStatus() {
        menu.statusLine.performClick()
        settle()
    }

    fun pill(text: String): TextView = views(menu).filterIsInstance<TextView>().first {
        (it is PillButton || it is PictureButton) && it.text.toString() == text
    }
    fun pill(text: Int): TextView = pill(str(text))

    /**
     * The Record button of the full-screen picture's info section, which says [caption] of itself (a sign is all it
     * shows): "Record", "Stop recording", "Saving…". Fails if it says something else.
     */
    fun recordButton(caption: String): RecordButton = views(menu).filterIsInstance<RecordButton>().single().also {
        assertEquals(caption, it.contentDescription.toString())
    }
    fun recordButton(caption: Int): RecordButton = recordButton(str(caption))

    /** The picture, small, at the foot of the rail: tapping it closes the menu. */
    fun preview(): PreviewTile = views(menu).filterIsInstance<PreviewTile>().single()

    fun tab(name: String): TextView = views(menu).filterIsInstance<TextView>().first { it.text.toString() == name && it.isClickable }
    fun tab(name: Int): TextView = tab(str(name))

    fun showTab(name: Int) = showTab(str(name))

    fun showTab(name: String) {
        tab(name).performClick()
        looper.idleFor(Duration.ofMillis(300))
        layOut()
    }

    /** The control on the settings row titled [title]. */
    fun control(title: String): View = views(menu).filterIsInstance<SettingRow>().first { row ->
        views(row).any { it is TextView && it.text.toString() == title }
    }.control
    fun control(title: Int): View = control(str(title))

    /** What the view call [c] asked for. */
    fun viewOf(c: FakeEngine.Call?): ViewOpts {
        if (c == null || c.name != "setView") fail("expected setView, got $c")
        return c!!.args[0] as ViewOpts
    }

    /** The row titled [title] that is showing: with goggles on, theirs stands in for the screen's Size row. */
    fun shownRow(title: String): SettingRow = views(menu).filterIsInstance<SettingRow>().first { row ->
        row.visibility == View.VISIBLE && views(row).any { it is TextView && it.text.toString() == title }
    }
    fun shownRow(title: Int): SettingRow = shownRow(str(title))

    fun tile(name: String): ChannelTile = views(menu).filterIsInstance<ChannelTile>().first { it.channel?.name == name }

    /** Click [v] the way a finger would only if it can be pressed. */
    fun click(v: View) {
        if (!v.isEnabled) fail("$v is disabled")
        if (!v.isShown) fail("$v is not shown")
        v.performClick()
        settle()
    }

    fun layOut(w: Int = 2400, h: Int = 1080) {
        val r = activity.window.decorView
        r.measure(View.MeasureSpec.makeMeasureSpec(w, View.MeasureSpec.EXACTLY), View.MeasureSpec.makeMeasureSpec(h, View.MeasureSpec.EXACTLY))
        r.layout(0, 0, w, h)
    }

    fun touch(v: View, action: Int, x: Float, y: Float, downTime: Long = SystemClock.uptimeMillis()): Boolean {
        val e = MotionEvent.obtain(downTime, SystemClock.uptimeMillis(), action, x, y, 0)
        try {
            return v.dispatchTouchEvent(e)
        } finally {
            e.recycle()
        }
    }

    /** A finger down and up at ([x], [y]) on [v]. */
    fun tap(v: View, x: Float = v.width / 2f, y: Float = v.height / 2f) {
        val t = SystemClock.uptimeMillis()
        touch(v, MotionEvent.ACTION_DOWN, x, y, t)
        touch(v, MotionEvent.ACTION_UP, x, y, t)
        settle()
    }

    /** Pick segment [index] of [count] on a laid-out [Segmented]. */
    fun pick(seg: Segmented, index: Int, count: Int) {
        if (seg.width == 0) fail("the Segmented control is not laid out (is its tab shown?)")
        tap(seg, seg.width * (index + 0.5f) / count)
    }

    /** Pick [rate] on the Signal tab's sample rate (the tab shown). */
    fun pickRate(rate: SampleRate) = pick(control(R.string.sample_rate) as Segmented, rate.ordinal, SampleRate.entries.size)

    /** Pick [mode] on the Signal tab's USB mode (the tab shown). */
    fun pickUsb(mode: UsbMode) = pick(control(R.string.usb_mode) as Segmented, mode.ordinal, UsbMode.entries.size)

    /** A tap on a laid-out [Slider] where [value] sits: it takes that value. */
    fun slide(s: Slider, value: Float) {
        if (s.width == 0) fail("the Slider is not laid out (is its tab shown?)")
        val x = s.xOf(value)
        val t = SystemClock.uptimeMillis()
        touch(s, MotionEvent.ACTION_DOWN, x, s.height / 2f, t)
        settle()
        touch(s, MotionEvent.ACTION_UP, x, s.height / 2f, t)
        settle()
    }

    /** A finger down on a laid-out [Slider] where [from] sits, dragged to [to] and held there: lift it with what this returns. */
    fun hold(s: Slider, from: Float, to: Float): () -> Unit {
        if (s.width == 0) fail("the Slider is not laid out (is its tab shown?)")
        val y = s.height / 2f
        val t = SystemClock.uptimeMillis()
        touch(s, MotionEvent.ACTION_DOWN, s.xOf(from), y, t)
        for (i in 1..8) touch(s, MotionEvent.ACTION_MOVE, s.xOf(from + (to - from) * i / 8), y, t)
        settle()
        return {
            touch(s, MotionEvent.ACTION_UP, s.xOf(to), y, t)
            settle()
        }
    }

    companion object {
        const val PHONE = "w914dp-h411dp-land-420dpi"

        /** UsbDevice's constructor is hidden; its (hidden) Builder is the way the system makes one. */
        fun newUsbDevice(name: String, vid: Int, pid: Int): UsbDevice {
            val builder = Class.forName("android.hardware.usb.UsbDevice\$Builder")
            val b = builder.getConstructor(
                String::class.java, Int::class.java, Int::class.java, Int::class.java, Int::class.java, Int::class.java,
                String::class.java, String::class.java, String::class.java, Array<UsbConfiguration>::class.java,
                String::class.java, Boolean::class.java, Boolean::class.java, Boolean::class.java, Boolean::class.java,
                Boolean::class.java,
            ).newInstance(name, vid, pid, 0, 0, 0, "TP-Link", "802.11ac NIC", "2.10", arrayOf<UsbConfiguration>(),
                "123456", false, false, false, false, false)
            val reader = Class.forName("android.hardware.usb.IUsbSerialReader")
            val proxy = java.lang.reflect.Proxy.newProxyInstance(reader.classLoader, arrayOf(reader)) { _, m, _ ->
                if (m.returnType == String::class.java) "123456" else null
            }
            return builder.getMethod("build", reader).invoke(b, proxy) as UsbDevice
        }
    }
}

/** [v] and every view in it, each before what is in it. */
fun viewsIn(v: View): List<View> =
    listOf(v) + if (v is ViewGroup) (0 until v.childCount).flatMap { viewsIn(v.getChildAt(it)) } else emptyList()
