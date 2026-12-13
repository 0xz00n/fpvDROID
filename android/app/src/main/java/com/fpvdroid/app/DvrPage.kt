package com.fpvdroid.app

import android.app.AlertDialog
import android.text.InputType
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.Toast

/**
 * The menu's DVR tab, on [page]: Auto-record, the bitrate and the clips' folder (README's DVR settings). It changes
 * [Settings] itself; the clips are [DvrControl]'s. [standard]: the analog standard the menu's status last said a clip
 * would be recorded in ("PAL", "NTSC", or ""), for the bitrates the encoder can do for it.
 */
internal class DvrPage(page: LinearLayout, private val s: Settings, private val standard: () -> String) {
    private val ctx = page.context
    private val bitrateButton = PillButton(ctx, s.dvrQuality.title).apply { setOnClickListener { chooseQuality() } }
    /** The hardware encoders by picture format, once the app has asked the phone (null: not yet). */
    var formats: Map<DvrFormat, List<DvrEncoder>>? = null
        set(value) {
            field = value
            sync()
        }
    private val folderRow = SettingRow(ctx, "Recordings", DvrFolder.PATH,
        PillButton(ctx, "Open").apply { setOnClickListener { openFolder() } })
    /** The clips in the folder, as the app last counted them (null: not yet). */
    var clips: DvrClips? = null
        set(value) {
            field = value
            folderRow.detailView.text = value?.let { "${it.summary()} in ${DvrFolder.PATH}" } ?: DvrFolder.PATH
        }

    init {
        page.addView(SettingRow(ctx, "Auto-record", "Start recording when signal locks, save it when drops",
            Toggle(ctx, s.autoRecord) { s.autoRecord = it }))
        page.addView(divider(ctx))
        page.addView(SettingRow(ctx, "Quality", "Recording bitrate", bitrateButton))
        page.addView(divider(ctx))
        page.addView(folderRow)
    }

    private fun openFolder() {
        if (!DvrFolder.open(ctx, made = (clips?.count ?: 0) > 0)) {
            val where = "No app on this phone shows folders. The clips are in ${DvrFolder.PATH}."
            Toast.makeText(ctx, where, Toast.LENGTH_LONG).show()
        }
    }

    /** The bitrate button's words, for the standard now. */
    fun sync() {
        bitrateButton.text = bitrateLabel(s.recordingBitrate)
    }

    private fun saveQuality(quality: DvrQuality, custom: Int = s.dvrBitrate) {
        if (quality == DvrQuality.CUSTOM) s.dvrBitrate = custom
        s.dvrQuality = quality
        sync()
    }

    private fun chooseQuality() {
        val formats = formats
        val choices = DvrQuality.entries.filter { quality ->
            quality == DvrQuality.CUSTOM || formats == null ||
                DvrEncoders.supports(formats, recordingPal(), s.wide, DvrBitrate(quality, s.dvrBitrate))
        }
        val labels = choices.map { quality ->
            if (quality == DvrQuality.CUSTOM) "${quality.title}..." else
                bitrateLabel(DvrBitrate(quality, s.dvrBitrate))
        }.toTypedArray()
        AlertDialog.Builder(ctx).setTitle("Recording bitrate")
            .setSingleChoiceItems(labels, choices.indexOf(s.dvrQuality)) { dialog, index ->
                dialog.dismiss()
                val quality = choices[index]
                if (quality == DvrQuality.CUSTOM) editBitrate() else saveQuality(quality)
            }.setNegativeButton("Cancel", null).show()
    }

    private fun editBitrate() {
        val input = EditText(ctx).apply {
            inputType = InputType.TYPE_CLASS_NUMBER or InputType.TYPE_NUMBER_FLAG_DECIMAL
            setSingleLine()
            setText(bitrateMbps(s.dvrBitrate))
            selectAll()
            contentDescription = "Bitrate in Mb/s"
        }
        val dialog = AlertDialog.Builder(ctx).setTitle("Recording bitrate (Mb/s)").setView(input)
            .setNegativeButton("Cancel", null)
            .setNeutralButton("Use Balanced") { _, _ -> saveQuality(DvrQuality.BALANCED) }
            .setPositiveButton("Save", null).show()
        // The platform's default Save handler dismisses even on an invalid entry. Keep the editor open
        // so the user can correct the number without losing it or changing the previous preference.
        dialog.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener {
            val rate = parseBitrateMbps(input.text.toString())
            val formats = formats
            val pal = recordingPal()
            when {
                rate == null -> input.error = "Enter a positive bitrate in Mb/s"
                formats == null -> input.error = "Checking the hardware encoder"
                !DvrEncoders.supports(formats, pal, s.wide, DvrBitrate(DvrQuality.CUSTOM, rate)) ->
                    input.error = "Unsupported bitrate for this video standard"
                else -> {
                    saveQuality(DvrQuality.CUSTOM, rate)
                    dialog.dismiss()
                }
            }
        }
    }

    private fun recordingPal() = when (standard()) { "PAL" -> true; "NTSC" -> false; else -> null }

    // The first encoder's target and the standard it is for: the feed's once one locks; before that NTSC's and PAL's
    // (at the aspect set), one figure for both where they agree. A custom target is the same for either.
    private fun bitrateLabel(policy: DvrBitrate): String {
        val title = policy.quality.title
        if (policy.quality == DvrQuality.CUSTOM) return "$title · ${bitrateMbps(policy.custom)} Mb/s"
        val formats = formats ?: return title
        val rates = (recordingPal()?.let { listOf(it) } ?: listOf(false, true)).mapNotNull { pal ->
            val rate = DvrEncoders.candidates(formats, pal, s.wide, policy).firstOrNull()?.bitrate
            rate?.let { (if (pal) "PAL" else "NTSC") to it }
        }
        val figures = when {
            rates.isEmpty() -> return title
            rates.size == 2 && rates[0].second == rates[1].second -> "NTSC/PAL ${bitrateMbps(rates[0].second)}"
            else -> rates.joinToString(", ") { (standard, rate) -> "$standard ${bitrateMbps(rate)}" }
        }
        return "$title · $figures Mb/s"
    }
}
