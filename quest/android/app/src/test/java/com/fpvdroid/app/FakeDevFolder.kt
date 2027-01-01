package com.fpvdroid.app

import android.os.ParcelFileDescriptor

/** Download/fpvDROID ([DevFolder]) as a map: each file's type and bytes, by name. */
class FakeDevFolder : DevFolder {
    class Saved(val mime: String, val bytes: ByteArray)

    val files = java.util.concurrent.ConcurrentHashMap<String, Saved>()
    /** Simulate a publication failure for names with this prefix. */
    @Volatile var failOn: String? = null
    /** A file written is not yet stored until this is let go. */
    @Volatile var slow: java.util.concurrent.CountDownLatch? = null

    /** The files begun and neither published nor discarded, by name. */
    val open: MutableSet<String> = java.util.concurrent.ConcurrentHashMap.newKeySet()
    /** No file can be made there. */
    @Volatile var full = false
    /** The first file has reached the folder, past the free-space check. */
    val createStarted = java.util.concurrent.CountDownLatch(1)
    /** A file is not yet made until this is let go. */
    @Volatile var slowToCreate: java.util.concurrent.CountDownLatch? = null
    /** The files made there so far. */
    @Volatile var created = 0

    override fun create(name: String, mime: String): DevFolder.NewFile {
        createStarted.countDown()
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
