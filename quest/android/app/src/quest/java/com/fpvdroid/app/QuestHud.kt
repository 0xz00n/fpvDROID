package com.fpvdroid.app

import java.util.concurrent.ExecutorService
import java.util.concurrent.Executors

/**
 * The menu and the words over the picture. The XR thread picks a layer each frame. One worker paints
 * the surface. When it is free, the next XR update can send it a new snapshot to draw.
 */
internal class QuestHud<S>(
    private val draw: (S, PanelState, Float, Int, Boolean) -> Unit,
    private val worker: ExecutorService = Executors.newSingleThreadExecutor { Thread(it, "Quest HUD") }
) {
    /**
     * One completed draw. The worker painted [model], which can include a warning added by the XR thread.
     * Only the XR thread replaces [source], and only with a snapshot that would draw the same controls.
     */
    private class Paint(
        private var source: PanelState,
        val model: PanelState,
        val hz: Float,
        val hover: Int,
        val hint: Boolean
    ) {
        // Remember the last match so the next frame can skip comparing the lists.
        fun matches(next: PanelState): Boolean {
            val old = source
            if (old === next) return true
            if (!next.menu) {
                if (old.wide != next.wide && next.recording == RECORDING_DOT) return false
                if (old.recording != next.recording || old.flight != next.flight ||
                    old.reconnecting != next.reconnecting || old.disconnected != next.disconnected ||
                    old.notice != next.notice || old.capture != next.capture) return false
            } else if (old.page == null || next.page == null) {
                if (old != next) return false
            } else {
                // Settings renders the page plus the header, notice and recorder.
                // Keep controller focus and hand changes, even with identical pixels.
                if (old.row != next.row || old.leftHand != next.leftHand || old.notice != next.notice ||
                    old.recording != next.recording || old.status != next.status || old.locked != next.locked ||
                    old.page != next.page) return false
            }
            source = next
            return true
        }
    }

    @Volatile private var painted: Paint? = null
    @Volatile private var busy = false
    @Volatile private var failure: RuntimeException? = null

    // XR keeps this set until it can check the last pre-hide paint for a cache hit.
    private var hidden = false

    /** The layer the XR thread selected for submission. Input must agree with the controls on this layer. */
    var visibleModel: PanelState? = null
        private set

    /** The target sent to the painter, or -1 for none. A disabled tile gets no highlight. */
    var visibleHover: Int = -1
        private set

    /**
     * Called on the XR thread. True if there is a layer to submit this frame. While the worker paints,
     * the previous layer can still serve the same view. A menu and a hint over the picture cannot share it.
     */
    fun update(
        surface: S,
        model: PanelState,
        hz: Float,
        hover: Int,
        hint: Boolean,
        stalled: Boolean = model.stalled
    ): Boolean {
        failure?.let { throw it }
        if (!stalled && !model.hudVisible(hint)) {
            hidden = true
            visibleModel = null
            visibleHover = -1
            return false
        }
        val warn = stalled && (!model.menu || model.locked)
        if (!busy) {
            val old = painted
            val changed = old == null || old.model.menu != model.menu || old.model.stalled != warn ||
                (if (model.menu) old.hz != hz || old.hover != hover else old.hint != hint) ||
                !old.matches(model)
            if (changed) {
                busy = true
                if (hidden || old?.model?.menu != model.menu) painted = null
                worker.execute {
                    try {
                        val panel = model.forDisplay(warn)
                        draw(surface, panel, hz, hover, hint)
                        painted = Paint(model, panel, hz, hover, hint)
                    } catch (error: RuntimeException) {
                        failure = error
                    } finally {
                        busy = false
                    }
                }
            }
            hidden = false
        } else if (hidden) {
            // A draw started before the hide can still replace painted. Retry next tick.
            return false
        }

        // USB can reopen before the first picture. A timer repaint may also have
        // finished since the last submission. Bridge only an unbroken fullscreen stall.
        val continuingStall = warn && visibleModel?.let { !it.menu && it.stalled } == true
        val frame = painted
        visibleModel = frame?.model?.takeIf { shown ->
            shown.menu == model.menu && shown.stalled == warn && (model.menu || continuingStall ||
                (shown.reconnecting == model.reconnecting && shown.disconnected == model.disconnected))
        }
        visibleHover = if (visibleModel != null && frame != null) frame.hover else -1
        return visibleModel != null
    }

    /** Finish any draw before the runtime takes back its surface. Called outside the frame loop. */
    fun detach() {
        if (busy) worker.submit {}.get()
        painted = null
        hidden = false
        visibleModel = null
        visibleHover = -1
    }

    fun close() = worker.shutdown()
}
