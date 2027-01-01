package com.fpvdroid.app

import android.content.Context

/**
 * The DVR's access to encoders and saved clips. Call [formats], [clips], [delete] and [free] off the UI
 * thread as they can wait on Android services.
 */
interface Recorder {
    /** The hardware encoders by picture format ([DvrEncoders.byFormat]). */
    fun formats(): Map<DvrFormat, List<DvrEncoder>>
    /** The clips in the DVR's folder that this app can see ([DvrFolder.clips]). */
    fun clips(): List<SavedClip>
    /** One of those clips deleted ([DvrFolder.delete]); false: it was not. */
    fun delete(clip: SavedClip): Boolean
    /** The bytes free where the clips are saved ([DvrFolder.free]; null: not known). */
    fun free(): Long?
    /**
     * Start a clip of the picture, in [std], shown at 16:9 if [wide], with HDZero's OSD in it if [osd] (an analog
     * OSD is part of the picture) and what the headset's microphone hears as its sound if [mic] (which Android must
     * allow; a microphone that fails leaves the clip without sound). [done] says on the UI thread what became of it
     * (saved, or what failed). Throws when no clip could be started.
     */
    fun start(std: VideoStd, wide: Boolean, osd: Boolean, mic: Boolean, bitrate: DvrBitrate, done: (String) -> Unit): Clip
}

/**
 * A clip being made: the decoder's pictures, each at the time it was captured, and the sound up to the last of them if
 * the microphone is recorded. So over a loss of the picture a player holds the last one, and a clip stopped during a
 * loss ends with its last picture.
 */
interface Clip {
    /** It takes no more pictures and is saved ([Recorder.start]'s done follows). */
    fun stop()
    /** Stopped, by [stop] or by the radio (the picture went elsewhere: another channel, a scan, the radio closed), and being saved. */
    val stopping: Boolean
    /** At completion, input ended cleanly because the next picture no longer fit the encoder. */
    val formatChanged: Boolean
}

internal class AndroidRecorder(private val context: Context) : Recorder {
    override fun formats() = DvrEncoders.byFormat
    override fun clips() = DvrFolder.clips(context)
    override fun delete(clip: SavedClip) = DvrFolder.delete(context, clip)
    override fun free() = DvrFolder.free(context)
    override fun start(std: VideoStd, wide: Boolean, osd: Boolean, mic: Boolean, bitrate: DvrBitrate,
                       done: (String) -> Unit): Clip =
        DvrClip(context, std, wide, osd, mic, bitrate).also { it.start(done) }
}
