package com.fpvdroid.app

import android.view.Gravity
import android.view.View
import android.widget.LinearLayout
import kotlin.math.roundToInt

/** What a capture button says, and what a [press] of it does (null: nothing, it is greyed). */
internal class CaptureAction(val label: Int, val press: (() -> Unit)?)

/**
 * The foot of the Signal tab, on [page]: a Developer options button with the build's version beside it. The button
 * shows or hides the rows under it: the USB check (Start), an IQ capture (how long, whether again and again until
 * stopped, then Capture, and whether that button is over the full-screen picture too: [overPicture]), Save logs, and the
 * folder they are all saved to (Open). What they do is the listener's ([MenuView.Listener]: the activity's [UsbCheck] and
 * [DevTools]); what has become of it comes back in [render].
 */
internal class DevOptions(page: LinearLayout, private val s: Settings, private val on: MenuView.Listener) {
    private val ctx = page.context
    private val res = ctx.resources
    private var open = false
    private var seconds = LENGTHS_S[1]
    private var again = false   // captures one after another, until stopped

    private val toggle = PillButton(ctx, res.getString(R.string.dev_options)).apply { setOnClickListener { flip() } }
    private val usbButton = PillButton(ctx, res.getString(R.string.usb_check_start)).apply { setOnClickListener { on.onUsbCheck() } }
    private val usbRow = SettingRow(ctx, res.getString(R.string.usb_check), res.getString(R.string.usb_check_detail), usbButton)
    // the last state given ([render]), drawn while the rows are open
    private var shown = DevState()
    private var usb: UsbCheckState = UsbCheckState.Idle
    private val lengthRow = SettingRow(ctx, res.getString(R.string.dev_capture_length), lengthWords(),
        Segmented(ctx, LENGTHS_S.map { res.getString(R.string.length_s, it.roundToInt()) }, LENGTHS_S.indexOf(seconds)) { i ->
            seconds = LENGTHS_S[i]
            showLength()
        }.sized(toggle.dpi(184f)))
    private val againRow = SettingRow(ctx, res.getString(R.string.dev_capture_again),
        res.getString(R.string.dev_capture_again_detail, DevTools.PAUSE_S), Toggle(ctx, again) { again = it })
    private val captureButton = PillButton(ctx, res.getString(R.string.dev_capture_button)).apply {
        setOnClickListener { captureAction(shown, usb).press?.invoke() }
    }
    private val captureRow = SettingRow(ctx, res.getString(R.string.dev_capture), res.getString(R.string.dev_capture_detail),
        captureButton)
    private val overPictureRow = SettingRow(ctx, res.getString(R.string.dev_capture_over_picture),
        res.getString(R.string.dev_capture_over_picture_detail), Toggle(ctx, s.captureButton) { s.captureButton = it })
    private val logsButton = PillButton(ctx, res.getString(R.string.save)).apply { setOnClickListener { on.onSaveLogs() } }
    private val logsRow = SettingRow(ctx, res.getString(R.string.dev_logs), res.getString(R.string.dev_logs_detail), logsButton)
    private val folderRow = SettingRow(ctx, res.getString(R.string.dev_files), DevFolder.PATH,
        PillButton(ctx, res.getString(R.string.dev_open)).apply { setOnClickListener { on.onOpenDevFolder() } })
    // under the button: a gap, then the rows, each after a line
    private val rows: List<View> = listOf(View(ctx).apply { layoutParams = LinearLayout.LayoutParams(-1, toggle.dpi(8f)) },
        divider(ctx), usbRow, divider(ctx), lengthRow, divider(ctx), againRow, divider(ctx), captureRow, divider(ctx),
        overPictureRow, divider(ctx), logsRow, divider(ctx), folderRow)

    init {
        // the button, and at the row's other end which build this is, as the logs name it
        val version = label(ctx, res.getString(R.string.app_version, BuildConfig.VERSION_NAME, BuildConfig.GIT_COMMIT), 12f, Skin.TEXT_3)
        version.gravity = Gravity.END
        page.addView(LinearLayout(ctx).apply {
            gravity = Gravity.CENTER_VERTICAL
            addView(toggle, LinearLayout.LayoutParams(-2, -2))
            addView(version, LinearLayout.LayoutParams(0, -2, 1f).apply { marginStart = toggle.dpi(12f) })
        }, LinearLayout.LayoutParams(-1, -2).apply { topMargin = toggle.dpi(16f) })
        for (r in rows) page.addView(r)
        showRows(false, rows)
    }

    private fun flip() {
        open = !open
        toggle.text = res.getString(if (open) R.string.dev_options_hide else R.string.dev_options)
        if (open) draw()
        showRows(open, rows)
    }

    /** The capture's size, for the length set and the rate it will be at ([DevTools.captureBytes]). */
    private fun lengthWords(): String = res.getString(R.string.dev_capture_length_detail,
        sizeWords(res, DevTools.captureBytes(seconds, shown.msps)), shown.msps)

    private fun showLength() {
        lengthRow.detailView.say(lengthWords())
    }

    /** A capture and the USB check keep out of each other's way: the one loads the phone the other measures. */
    private val UsbCheckState.checking get() = this is UsbCheckState.Measuring || this is UsbCheckState.Waiting

    private fun captureAction(st: DevState, check: UsbCheckState): CaptureAction {
        val c = st.capture
        return when {
            c is CaptureState.Waiting -> CaptureAction(R.string.cancel, on::onStopCapture)
            st.more -> CaptureAction(R.string.dev_capture_stop, on::onStopCapture)
            c is CaptureState.Capturing || c is CaptureState.WritingOut -> CaptureAction(R.string.dev_capture_running, null)
            c is CaptureState.Saving -> CaptureAction(R.string.dev_saving, null)
            check.checking -> CaptureAction(R.string.dev_capture_button, null)
            else -> CaptureAction(R.string.dev_capture_button) { on.onCapture(seconds, again) }
        }
    }

    /**
     * The capture's button over the full-screen picture, where [Settings.captureButton] has it there (null: none): the one
     * here, saying for a moment how a capture ended (here the words beside it do).
     */
    fun overPicture(st: DevState, check: UsbCheckState): CaptureAction? {
        if (!s.captureButton) return null
        val action = captureAction(st, check)
        if (st.capturing || !st.justOver) return action
        return when (st.capture) {
            is CaptureState.Saved -> CaptureAction(R.string.info_iq_saved, action.press)
            is CaptureState.Failed -> CaptureAction(R.string.info_iq_failed, action.press)
            else -> action
        }
    }

    /** What has become of the capture, in words; of a series, which one it is, and whether another follows. */
    private fun captureWords(st: DevState): String {
        val c = st.capture
        val words = when (c) {
            CaptureState.Idle -> return res.getString(R.string.dev_capture_detail)
            is CaptureState.Waiting -> res.getString(R.string.dev_capture_waiting)
            is CaptureState.Capturing -> res.getString(R.string.dev_capture_progress, c.doneS, c.totalS)
            is CaptureState.WritingOut -> res.getString(R.string.dev_capture_writing, (c.share * 100).roundToInt())
            is CaptureState.Saving -> res.getString(R.string.dev_capture_saving, DevFolder.PATH)
            is CaptureState.Saved -> listOfNotNull(
                res.getString(if (c.whole) R.string.dev_capture_saved else R.string.dev_capture_saved_cut, c.name, sizeWords(res, c.bytes)),
                if (c.leftOutPercent > 0) res.getString(R.string.dev_capture_left_out, c.leftOutPercent) else null,
                if (st.more) res.getString(R.string.dev_capture_next, DevTools.PAUSE_S) else null).joinToString(". ")
            is CaptureState.Failed -> c.why
        }
        return st.series?.let { res.getString(R.string.dev_capture_nth, it.nth, words) } ?: words
    }

    fun render(st: DevState, check: UsbCheckState) {
        if (st == shown && check == usb) return
        shown = st
        usb = check
        if (open) draw()
    }

    private fun draw() {
        val st = shown
        showLength()
        // what a series goes by was settled as it began
        lengthRow.setAvailable(!st.more)
        againRow.setAvailable(!st.more)
        captureRow.detailView.say(captureWords(st))
        val u = usb
        val action = captureAction(st, u)
        captureButton.say(res.getString(action.label))
        captureButton.isEnabled = action.press != null
        usbRow.detailView.say(when (u) {
            UsbCheckState.Idle -> res.getString(R.string.usb_check_detail)
            is UsbCheckState.Measuring -> res.getString(R.string.usb_check_progress, u.msps, u.doneS, RateRun.SECONDS)
            is UsbCheckState.Waiting -> res.getString(R.string.usb_check_waiting, u.msps)
            UsbCheckState.Saving -> res.getString(R.string.dev_saving)
            is UsbCheckState.Saved -> u.words + "\n" + res.getString(R.string.dev_logs_saved, u.name, DevFolder.PATH)
            is UsbCheckState.Failed -> u.why
        })
        usbButton.say(res.getString(if (u.checking) R.string.dev_capture_stop else R.string.usb_check_start))
        usbButton.isEnabled = u.checking || u != UsbCheckState.Saving && !st.capturing
        val l = st.logs
        logsRow.detailView.say(when (l) {
            LogsState.Idle -> res.getString(R.string.dev_logs_detail)
            LogsState.Saving -> res.getString(R.string.dev_saving)
            is LogsState.Saved -> res.getString(R.string.dev_logs_saved, l.name, DevFolder.PATH)
            is LogsState.Failed -> res.getString(R.string.dev_logs_failed, l.why)
        })
        logsButton.isEnabled = l != LogsState.Saving
    }

    companion object {
        /** The lengths a capture can be (s): 2 s at 40 MS/s is 640 MB, 10 s 3.2 GB. */
        val LENGTHS_S = listOf(2.0, 5.0, 10.0)
    }
}
