package com.fpvdroid.app

import android.widget.LinearLayout
import kotlin.math.abs
import kotlin.math.roundToInt

/**
 * The menu's Picture tab, on [page]: Max screen Hz and Vsync, then what is for one kind of video only, in a section
 * each. It changes [Settings] itself and says so by [changed].
 */
internal class PicturePage(private val page: LinearLayout, private val s: Settings, private val changed: () -> Unit) {
    private val ctx = page.context
    private val maxHzRow = switch(R.string.max_screen_hz, R.string.max_screen_hz_detail, s.maxScreenHz) { s.maxScreenHz = it }
    private val vsyncRow = switch(R.string.vsync, R.string.vsync_detail, s.vsync) { s.vsync = it }

    init {
        page.addView(maxHzRow)
        page.addView(divider(ctx))
        page.addView(vsyncRow)
        addSection(R.string.system_analog,
            switch(R.string.comb_filter, R.string.comb_filter_detail, s.comb) { s.comb = it },
            switch(R.string.smooth_lines, R.string.smooth_lines_detail, s.smoothLines) { s.smoothLines = it },
            holdRow(),
            switch(R.string.auto_levels, R.string.auto_levels_detail, s.autoLevels) { s.autoLevels = it },
            switch(R.string.noise_filter, R.string.noise_filter_detail, s.noiseFilter) { s.noiseFilter = it },
            switch(R.string.weak_signal, R.string.weak_signal_detail, s.weakSignal) { s.weakSignal = it })
        addSection(R.string.system_hdzero,
            switch(R.string.hdzero_osd, R.string.hdzero_osd_detail, s.osd) { s.osd = it },
            switch(R.string.hdzero_hide, R.string.hdzero_hide_detail, s.hdzHide) { s.hdzHide = it })
    }

    private fun switch(title: Int, words: Int, value: Boolean, set: (Boolean) -> Unit) =
        SettingRow(ctx, ctx.getString(title), ctx.getString(words), Toggle(ctx, value) { v ->
            set(v)
            changed()
        })

    /** Hide static rows: off, or for how many frames in a row, which is where the choice is in the list. */
    private fun holdRow() = SettingRow(ctx, ctx.getString(R.string.hold_torn), ctx.getString(R.string.hold_torn_detail),
        Segmented(ctx, listOf(R.string.choice_off, R.string.hold_torn_1, R.string.hold_torn_2).map { ctx.getString(it) },
            s.holdFrames) { frames ->
            s.holdFrames = frames
            changed()
        }.sized(page.dpi(216f)))

    /** After a line, a heading that shows and hides [rows], set in a little under it. Closed to begin with. */
    private fun addSection(title: Int, vararg rows: SettingRow) {
        val inset = page.dpi(INSET_DP)
        val views = rows.flatMap { row ->
            row.setPadding(inset, row.paddingTop, row.paddingRight, row.paddingBottom)
            listOf(divider(ctx, inset), row)
        }
        page.addView(divider(ctx))
        page.addView(SettingRow(ctx, ctx.getString(title), "", SectionArrow(ctx) { open -> showRows(open, views) }))
        for (v in views) page.addView(v)
        showRows(false, views)
    }

    /** Vsync was set from outside the menu: its switch follows [Settings]. */
    fun syncVsync() = (vsyncRow.control as Toggle).set(s.vsync, animate = false)

    /**
     * The screen's refresh rate, said under Max screen Hz: [now], and where it differs [flying], what it was the
     * last time the menu was closed (0: not known). An open menu can hold the screen at a faster rate than it runs
     * at with the picture alone.
     */
    fun showScreenHz(now: Float, flying: Float) {
        fun hz(v: Float) = if (abs(v - v.roundToInt()) < 0.01f) ctx.getString(R.string.hz, v.roundToInt())
            else ctx.getString(R.string.hz_fraction, v)
        maxHzRow.detailView.text = ctx.getString(R.string.max_screen_hz_detail) + when {
            now <= 0 -> ""
            flying > 0 && hz(flying) != hz(now) -> "\n" + ctx.getString(R.string.screen_hz_now_closed, hz(now), hz(flying))
            else -> "\n" + ctx.getString(R.string.screen_hz_now, hz(now))
        }
    }

    private companion object {
        /** How far in (dp) the settings of a section are from its heading. */
        const val INSET_DP = 16f
    }
}
