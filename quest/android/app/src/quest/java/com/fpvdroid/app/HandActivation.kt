package com.fpvdroid.app

import android.content.SharedPreferences
import kotlin.math.abs
import kotlin.math.ceil

internal enum class HandMode(val label: String) {
    FULLSCREEN("Fullscreen only"), ALWAYS("Always"), OFF("Off")
}

/** UI thread only. Palm distances increase downwards from the headset. */
internal class HandActivation(private val prefs: SharedPreferences?) {
    private var selected = HandMode.FULLSCREEN
    private var height = 35
    private var delay = 150
    private var margin = 5
    val mode get() = selected
    val thresholdCm get() = height
    val delayMs get() = delay
    val marginCm get() = margin

    init {
        // A preference written with a different type is invalid too.
        val saved = prefs?.all.orEmpty()
        selected = HandMode.entries.firstOrNull { it.name == saved["handMode"] } ?: selected
        height = (saved["handThresholdCm"] as? Int)?.takeIf { it in 15..80 && it % 5 == 0 } ?: height
        delay = (saved["handDelayMs"] as? Int)?.takeIf { it in 0..500 && it % 50 == 0 } ?: delay
        margin = (saved["handMarginCm"] as? Int)?.takeIf { it in 0..15 } ?: margin
    }

    private fun save() {
        prefs?.edit()?.putString("handMode", mode.name)?.putInt("handThresholdCm", height)
            ?.putInt("handDelayMs", delay)?.putInt("handMarginCm", margin)?.apply()
    }

    fun stepMode(step: Int) {
        selected = mode.next(step % HandMode.entries.size)
        save()
    }

    fun stepHeight(step: Int) {
        height = (height + 5L * step).coerceIn(15, 80).toInt()
        suggestion = null
        save()
    }

    fun stepDelay(step: Int) {
        delay = (delay + 50L * step).coerceIn(0, 500).toInt()
        save()
    }

    fun stepMargin(step: Int) {
        margin = (margin + step.toLong()).coerceIn(0, 15).toInt()
        suggestion = null
        save()
    }

    fun reset() {
        cancel()
        selected = HandMode.FULLSCREEN
        height = 35
        delay = 150
        margin = 5
        save()
    }

    var plane = false
    var planeAvailable = true
    private var started: Long? = null
    private var palm = UNTRACKED
    private val samples = IntArray(10)
    private var failure: String? = null
    private var suggestion: Int? = null
    val calibrating get() = started != null
    val suggestionCm get() = suggestion

    fun cancel() {
        started = null
        palm = UNTRACKED
        samples.fill(UNTRACKED)
        failure = null
        suggestion = null
        plane = false
    }

    fun start(now: Long) {
        cancel()
        started = now
        plane = true
    }

    fun sample(now: Long, heightMm: Int, sampledAt: Long = now) {
        palm = if (now - sampledAt in 0L..200L) heightMm else UNTRACKED
        val start = started ?: return
        // The observation determines the slot. The UI clock ends the wait even if tracking stops.
        val offset = sampledAt - start - COUNTDOWN
        if (palm != UNTRACKED && offset in 0L until 1000L) samples[(offset / 100).toInt()] = palm
        if (now - start < COUNTDOWN + 1000) return
        started = null
        val seen = samples.filter { it != UNTRACKED }.sorted()
        if (seen.size < 7) {
            failure = "Keep your palm in view and retry."
            return
        }
        if (seen.last().toLong() - seen.first() > 40) {
            failure = "Keep your resting hand still and retry."
            return
        }
        // Pointing stays active at the release boundary. Choose the lowest plane whose
        // release boundary is strictly above the median resting palm, in 5 cm steps.
        val mid = seen.size / 2
        val restCm = (seen[mid].toDouble() + seen[(seen.size - 1) / 2]) / 20
        val cm = (ceil((restCm - margin) / 5).toInt() - 1) * 5
        if (cm !in 15..80) {
            failure = if (cm < 15) "Rest your hand lower and retry." else "Rest your hand higher and retry."
            return
        }
        suggestion = cm
    }

    fun applySuggestion() {
        height = suggestion ?: return
        save()
        cancel()
    }

    fun status(now: Long): String {
        started?.let {
            val left = COUNTDOWN - (now - it)
            return if (left > 0) "Rest your hand in view. Measuring in ${(left + 999) / 1000} s."
            else "Measuring resting palm height. Hold still."
        }
        val live = if (palm == UNTRACKED) "Palm not tracked" else {
            val side = when {
                palm < height * 10 -> "above"
                palm > height * 10 -> "below"
                else -> "at"
            }
            val direction = if (palm < 0) "up" else "down"
            "Palm ${abs(palm / 10f)} cm $direction, $side threshold"
        }
        suggestion?.let { return "$live. Suggested height $it cm. Apply to save." }
        return failure?.let { "$live. $it" } ?: live
    }

    private companion object {
        const val UNTRACKED = -10000
        const val COUNTDOWN = 5000L
    }
}
