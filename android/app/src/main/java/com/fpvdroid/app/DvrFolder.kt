package com.fpvdroid.app

import android.content.ActivityNotFoundException
import android.content.Context
import android.content.Intent
import android.os.Environment
import android.provider.DocumentsContract
import android.provider.MediaStore
import java.util.Locale

/** The clips in the folder: how many, their bytes and their length (0 for one the media scanner has not read yet). */
data class DvrClips(val count: Int, val bytes: Long, val millis: Long) {
    /** "3 clips · 412 MB · 9 min 12 s", or "No clips". */
    fun summary(): String {
        if (count == 0) return "No clips"
        val clips = if (count == 1) "1 clip" else "$count clips"
        val size = when {
            bytes >= 1_000_000_000 -> String.format(Locale.US, "%.1f GB", bytes / 1e9)
            bytes >= 1_000_000 -> "${(bytes + 500_000) / 1_000_000} MB"
            else -> "${(bytes + 500) / 1000} kB"
        }
        val s = (millis + 500) / 1000
        val length = when {
            s < 60 -> "$s s"
            s < 3600 -> "${s / 60} min ${s % 60} s"
            else -> "${s / 3600} h ${s % 3600 / 60} min"
        }
        return "$clips · $size · $length"
    }
}

/** Where [AnalogDvr] saves clips, through MediaStore: Movies/fpvDROID on the phone's shared storage. */
internal object DvrFolder {
    const val PATH = "Movies/fpvDROID"

    /** The clips there that this app can see. It asks for no media permission, so these are the clips it made since
     * it was installed: those of an earlier install, or of another build, are in the folder but not counted. */
    fun clips(context: Context): DvrClips {
        var count = 0
        var bytes = 0L
        var millis = 0L
        context.contentResolver.query(MediaStore.Video.Media.EXTERNAL_CONTENT_URI,
            arrayOf(MediaStore.Video.Media.SIZE, MediaStore.Video.Media.DURATION),
            "${MediaStore.Video.Media.RELATIVE_PATH} = ?", arrayOf("$PATH/"), null)?.use { c ->
            while (c.moveToNext()) {
                count++
                bytes += c.getLong(0)
                millis += c.getLong(1)
            }
        }
        return DvrClips(count, bytes, millis)
    }

    /**
     * Show the folder in the phone's file app: Android's own (DocumentsUI, Google's build or AOSP's) by name, as
     * other apps also offer to view folders and the phone would ask which; any that will, after that. [made]: the
     * folder exists (MediaStore makes it with the first clip); if not known to, Movies is shown. False: no app here
     * shows folders.
     */
    fun open(context: Context, made: Boolean): Boolean {
        val folder = if (made) PATH else Environment.DIRECTORY_MOVIES
        val uri = DocumentsContract.buildDocumentUri("com.android.externalstorage.documents", "primary:$folder")
        for (app in listOf("com.google.android.documentsui", "com.android.documentsui", null)) {
            val view = Intent(Intent.ACTION_VIEW).setDataAndType(uri, DocumentsContract.Document.MIME_TYPE_DIR)
            try {
                context.startActivity(view.setPackage(app))
                return true
            } catch (_: ActivityNotFoundException) {
            }
        }
        return false
    }
}
