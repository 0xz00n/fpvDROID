package com.fpvdroid.app

import android.content.Context

/**
 * What the DVR asks of the phone: its hardware encoders, the clips saved, and a clip made. In the app
 * [PhoneRecorder] (MediaCodec, MediaStore and the native DVR input); a test, which has none of those, sets
 * [standIn]. [formats] and [clips] may be slow (vendor services, a MediaStore query): not on the UI thread.
 */
interface Recorder {
    /** The hardware encoders by picture format ([DvrEncoders.byFormat]). */
    fun formats(): Map<DvrFormat, List<DvrEncoder>>
    /** The clips in the DVR's folder that this app can see ([DvrFolder.clips]). */
    fun clips(): DvrClips
    /**
     * Start a clip of the analog picture, in [std]; [done] says on the UI thread what became of it (saved, or what
     * failed). Throws when no clip could be started.
     */
    fun start(std: AnalogStd, wide: Boolean, bitrate: DvrBitrate, done: (String) -> Unit): Clip

    companion object {
        @Volatile var standIn: Recorder? = null
        fun get(context: Context): Recorder = standIn ?: PhoneRecorder(context.applicationContext)
    }
}

/** A clip being made. */
interface Clip {
    /** It takes no more pictures and is saved ([Recorder.start]'s done follows). */
    fun stop()
    /** Stopped, by [stop] or by the radio (the picture went elsewhere: another channel, a scan, the radio closed), and being saved. */
    val stopping: Boolean
}

private class PhoneRecorder(private val context: Context) : Recorder {
    override fun formats() = DvrEncoders.byFormat
    override fun clips() = DvrFolder.clips(context)
    override fun start(std: AnalogStd, wide: Boolean, bitrate: DvrBitrate, done: (String) -> Unit): Clip =
        AnalogDvr(context, std, wide, bitrate).also { it.start(done) }
}
