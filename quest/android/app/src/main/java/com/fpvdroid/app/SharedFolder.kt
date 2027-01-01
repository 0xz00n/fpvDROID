package com.fpvdroid.app

import android.content.ActivityNotFoundException
import android.content.ContentUris
import android.content.ContentValues
import android.content.Context
import android.content.Intent
import android.content.res.Resources
import android.database.Cursor
import android.net.Uri
import android.provider.DocumentsContract
import android.provider.MediaStore.MediaColumns
import java.io.File

/**
 * A folder in MediaStore's [collection] at [path] on the headset. Without storage permission the app sees only
 * its own files. MediaStore creates the folder with the first file. Until then [open] shows [parent].
 * [cannotCreate] and [cannotPublish] supply the two failure messages. Call [put], [create] and [query] off
 * the UI thread as a file may be several gigabytes.
 */
internal class SharedFolder(
    val path: String,
    private val collection: Uri,
    private val parent: String,
    private val cannotCreate: Int,
    private val cannotPublish: Int,
) {
    /**
     * A new file there named [name], of type [mime], written by [write] (given its uri): visible to other apps once
     * [write] has returned. Remove failed writes and confirmed pending files. If publication is uncertain,
     * keep the completed file and report the error. Returns [write]'s answer.
     */
    fun <T> put(context: Context, name: String, mime: String, write: (Uri) -> T): T {
        val file = create(context, name, mime)
        try {
            val answer = write(file.uri)
            file.publish()
            return answer
        } catch (failure: Throwable) {
            try {
                file.discard()
            } catch (cleanup: Throwable) {
                if (cleanup !== failure) failure.addSuppressed(cleanup)
            }
            throw failure
        }
    }

    /** A new file there named [name], of type [mime], that other apps do not see before it is [NewFile.publish]ed. */
    fun create(context: Context, name: String, mime: String): NewFile {
        val values = ContentValues().apply {
            put(MediaColumns.DISPLAY_NAME, name)
            put(MediaColumns.MIME_TYPE, mime)
            put(MediaColumns.RELATIVE_PATH, path)
            put(MediaColumns.IS_PENDING, 1)
        }
        return NewFile(context, checkNotNull(context.contentResolver.insert(collection, values)) { context.getString(cannotCreate) })
    }

    inner class NewFile(private val context: Context, val uri: Uri) {
        private var pending = true

        fun publish() {
            val values = ContentValues().apply { put(MediaColumns.IS_PENDING, 0) }
            val resolver = context.contentResolver
            // A provider can commit before the caller receives its reply. Only
            // allow cleanup after an ambiguous update if the row is still pending.
            pending = false
            try {
                check(resolver.update(uri, values, null, null) == 1) { context.getString(cannotPublish) }
            } catch (failure: Exception) {
                val state = try {
                    resolver.query(uri, arrayOf(MediaColumns.IS_PENDING), null, null, null)?.use {
                        if (it.moveToFirst() && !it.isNull(0)) it.getInt(0) else null
                    }
                } catch (_: Exception) { null }
                if (state == 0) return
                pending = state == 1
                throw failure
            }
        }

        /** Only unpublished files are ours to discard. */
        fun discard() {
            if (pending) context.contentResolver.delete(uri, null, null)
        }
    }

    /** Each file of this install's there, [columns] of it at the cursor [each] is given. */
    fun query(context: Context, columns: Array<String>, each: (Cursor) -> Unit) {
        val cursor = context.contentResolver.query(collection, columns, "${MediaColumns.RELATIVE_PATH} = ?", arrayOf("$path/"), null)
        checkNotNull(cursor) { "MediaStore unavailable" }.use { c -> while (c.moveToNext()) each(c) }
    }

    /** The file of this install's there with MediaStore id [id] deleted; false: it was not (gone already, or not
     * this install's to delete). */
    fun delete(context: Context, id: Long): Boolean = try {
        context.contentResolver.delete(ContentUris.withAppendedId(collection, id), null, null) == 1
    } catch (_: SecurityException) {
        false
    }

    /**
     * Open the folder if [made], otherwise its parent. Try DocumentsUI by name first to avoid the app chooser.
     * Return false when no installed app can show folders.
     */
    fun open(context: Context, made: Boolean): Boolean {
        val uri = DocumentsContract.buildDocumentUri("com.android.externalstorage.documents",
            "primary:" + if (made) path else parent)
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

/**
 * Temporary IQ capture files, including the .seq and .json sidecars. Use the app's external files directory
 * when mounted, otherwise its private files directory. [DevFolder] holds the published zip and log exports.
 */
internal fun Context.dataDir(): File = getExternalFilesDir(null) ?: filesDir

/** The size of what is saved, in the language of [res]: "412 MB", "1.4 GB", "800 kB". */
fun sizeWords(res: Resources, bytes: Long): String = when {
    bytes >= 1_000_000_000 -> res.getString(R.string.size_gb, bytes / 1e9)
    bytes >= 1_000_000 -> res.getString(R.string.size_mb, (bytes + 500_000) / 1_000_000)
    else -> res.getString(R.string.size_kb, (bytes + 500) / 1000)
}
