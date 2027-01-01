package com.fpvdroid.app

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.Robolectric
import org.robolectric.Shadows.shadowOf
import org.robolectric.annotation.Config
import java.io.File
import java.io.StringWriter

/** IQ captures and log exports exercise DevTools with the shared fake storage. */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35], qualifiers = AppHarness.PHONE, shadows = [RecordingUsbManager::class])
class DevToolsTest : ReceiverSteps() {
    @Test
    fun openShowsTheirFolderOnceThereIsOne() {
        running()
        val activity = Robolectric.buildActivity(android.app.Activity::class.java).setup().get()
        fun open(): android.content.Intent {
            dev.anySaved { made -> assertTrue(DevFolder.SHARED.open(activity, made)) }
            waitUntil("the folder shown") { shadowOf(activity).peekNextStartedActivity() != null }
            return checkNotNull(shadowOf(activity).nextStartedActivity)
        }
        val parent = open()
        assertEquals(android.content.Intent.ACTION_VIEW, parent.action)
        assertEquals("content://com.android.externalstorage.documents/document/primary%3ADownload", parent.data.toString())
        folder.files["x.txt"] = FakeDevFolder.Saved("text/plain", ByteArray(1))
        assertEquals("content://com.android.externalstorage.documents/document/primary%3ADownload%2FfpvDROID",
            open().data.toString())
    }

    private val capture get() = dev.state.capture

    private fun awaitSaved() {
        waitUntil("capture saved") { advance(50); capture is CaptureState.Saved }
    }

    private fun awaitFailure() {
        waitUntil("capture failed") { advance(50); capture is CaptureState.Failed }
    }

    private fun assertSaved(name: String, whole: Boolean = true, leftOut: Int = 0) {
        val size = folder.files.getValue("$name.zip").bytes.size.toLong()
        assertEquals(CaptureState.Saved("$name.zip", size, whole, leftOut), capture)
    }

    /** The prefix (a path without endings) of the recording the radio is asked for, once it is: its zip is begun first,
     * off the UI thread. */
    private fun asked(): String {
        waitUntil("a recording asked for") { fake.recordingAsked != null }
        return fake.recordingAsked!!
    }

    @Test
    fun captureBytesBeforePacking() {
        assertEquals(1_600_000_000L, DevTools.captureBytes(5.0, 40))
        assertEquals(3_200_000_000L, DevTools.captureBytes(10.0, 40))
    }

    /** On USB 2 a capture is of the 5 MS/s that link carries, whatever the sample rate set. */
    @Test
    fun aCaptureOnUsb2IsReckonedAtItsOwnRate() {
        fake.superspeed = false
        running()
        assertEquals(200_000_000L, DevTools.captureBytes(5.0, dev.state.msps))
    }

    @Test
    fun hdZeroUses40ForTheEstimateAndSpaceCheckEvenWithAnalogAt20() {
        running()
        pickRate(SampleRate.R20)
        assertEquals(1_600_000_000L, DevTools.captureBytes(10.0, dev.state.msps))
        settings.hdzero = true
        tune()
        assertTrue(fake.watchHdz)
        assertEquals(3_200_000_000L, DevTools.captureBytes(10.0, dev.state.msps))

        // Force the space check to fail on any test volume and inspect the amount requested.
        dev.startCapture(1e9, false)
        awaitFailure()
        val need = DevTools.captureBytes(1e9, 40) + DevTools.ROOM_SPARE
        val why = (capture as CaptureState.Failed).why
        assertTrue(why, why.contains(sizeWords(app.resources, need)))
        assertEquals(0, askedFor())
    }

    @Test
    fun aCaptureIsOneZipOfTheSamplesPackedWithTheirJsonSeqAndLogs() {
        app.receiverLog.writeText("12:00:00.000 I status: watch 5760.0 MHz\n")
        running()
        dev.startCapture(2.0, false)
        val prefix = asked()
        val name = File(prefix).name
        assertEquals(2.0, fake.last("record")!!.args[0])
        assertTrue(name, name.matches(Regex("rec-\\d{8}-\\d{6}")))
        assertEquals(app.dataDir().absolutePath, File(prefix).parent)
        advance(300)
        assertEquals(CaptureState.Waiting(name), capture)

        fake.recordingRuns(doneS = 1.5)
        advance(300)
        assertEquals(CaptureState.Capturing(name, 1.5, 2.0), capture)
        assertTrue(dev.state.capturing)
        dev.saveLogs()   // the logs meanwhile
        waitUntil("the logs saved") { folder.files.keys.any { it.startsWith("fpvdroid-log-") } }
        // All samples taken. The writer is still draining its backlog.
        fake.recordingWritesOut(0.6)
        advance(300)
        assertEquals(CaptureState.WritingOut(name, 0.6), capture)
        assertTrue(dev.state.capturing)

        fake.recordingEnds("whole")
        awaitSaved()
        // one file: the zip
        assertEquals(setOf("$name.zip"), folder.files.keys.filter { it.startsWith(name) }.toSet())
        val zip = folder.files.getValue("$name.zip")
        assertEquals("application/zip", zip.mime)
        assertSaved(name)
        // the samples as the radio packed them, its .seq and its .json as they are
        val entries = unzip(zip.bytes)
        assertEquals(listOf("$name.pk48", "$name.json", "$name.seq", "$name-log.txt"), entries.keys.toList())
        assertArrayEquals(ByteArray(1000) { it.toByte() }, entries.getValue("$name.pk48"))
        assertArrayEquals(ByteArray(1000) { it.toByte() }, entries.getValue("$name.seq"))
        val json = org.json.JSONObject(entries.getValue("$name.json").decodeToString())
        assertEquals("pk48", json.getString("format"))
        assertEquals("$name.pk48", json.getString("pk48"))
        assertEquals(250L, json.getLong("samples"))
        assertEquals(4096, json.getInt("bank_samples"))
        assertEquals("ab", json.getString("path"))
        assertEquals(4, json.getInt("dma"))
        assertEquals("$name.seq", json.getString("seq"))
        assertEquals(40000000L, json.getLong("sample_rate"))
        assertEquals(5770000000L, json.getLong("centre_hz"))
        assertEquals(-1000000L, json.getLong("shift_hz"))
        assertEquals(0L, json.getLong("left_out"))
        assertFalse(json.has("cut_short"))
        // The user can still export a previous build's receiver log.
        val log = entries.getValue("$name-log.txt").decodeToString()
        assertTrue(log.contains("Any receiver log below predates this session."))
        // which build: its version and commit
        assertTrue(log, log.startsWith("${str(R.string.app_name)} ${BuildConfig.VERSION_NAME} ${BuildConfig.GIT_COMMIT} ") && log.contains("==== quest.log ====\n12:00:00.000 I status: watch"))
        // the radio's own files gone once it is saved
        assertTrue(app.dataDir().listFiles()!!.none { it.name.startsWith(name) })
        assertFalse(dev.state.capturing)
    }

    /** A zip's entries, in order: name to bytes. */
    private fun unzip(bytes: ByteArray): Map<String, ByteArray> {
        val out = LinkedHashMap<String, ByteArray>()
        java.util.zip.ZipInputStream(bytes.inputStream()).use { z ->
            while (true) {
                val e = z.nextEntry ?: break
                out[e.name] = z.readBytes()
            }
        }
        return out
    }

    @Test
    fun aCaptureCutShortByTheAdapterGoingIsSavedAndOneThatCannotBeginSaysSo() {
        val adapter = running()
        dev.startCapture(5.0, false)
        val name = File(asked()).name
        fake.recordingRuns(doneS = 0.5)
        advance(300)
        // cut short with some of it still in memory: written out, not still being captured
        fake.recordingWritesOut(0.3, cutShort = true)
        advance(300)
        assertEquals(CaptureState.WritingOut(name, 0.3), capture)
        unplug(adapter)   // the radio closes: what was written stays, its .json saying it was cut short
        settle()
        assertEquals(UsbLink.State.NO_ADAPTER, link.state)
        awaitSaved()
        val zip = folder.files.getValue("$name.zip")
        assertSaved(name, whole = false)
        // the radio's .json says it was cut short
        val entries = unzip(zip.bytes)
        assertEquals(listOf("$name.pk48", "$name.json", "$name.seq", "$name-log.txt"), entries.keys.toList())
        val json = org.json.JSONObject(entries.getValue("$name.json").decodeToString())
        assertEquals("pk48", json.getString("format"))
        assertTrue(json.getBoolean("cut_short"))
        assertEquals(40000000L, json.getLong("sample_rate"))
        assertEquals(5770000000L, json.getLong("centre_hz"))
        assertEquals(250L, json.getLong("samples"))
        assertEquals(4096, json.getInt("bank_samples"))
        assertTrue(app.dataDir().listFiles()!!.none { it.name.startsWith(name) })

        // asked for with no adapter: it waits for the next watch, whose file cannot be opened
        dev.startCapture(5.0, false)
        val second = File(asked()).name
        fake.recordingFails()
        advance(300)
        assertEquals(CaptureState.Failed(str(R.string.dev_capture_not_written)), capture)
        assertFalse(dev.state.capturing)
        waitUntil("its zip gone") { folder.open.isEmpty() }
        assertFalse(folder.files.containsKey("$second.zip"))
    }

    @Test
    fun aCaptureWaitingCanBeTakenBack() {
        running()
        dev.startCapture(5.0, false)
        asked()
        advance(300)
        assertEquals(1, folder.open.size)   // its zip, begun
        dev.stopCapture()
        assertEquals(FakeEngine.Call("record", listOf(0.0, "")), fake.last("record"))
        advance(300)
        assertEquals(CaptureState.Idle, capture)
        waitUntil("its zip gone") { folder.open.isEmpty() }
        assertTrue(folder.files.isEmpty())
        // and a new one can be asked for at once
        dev.startCapture(5.0, false)
        asked()
        assertTrue((fake.last("record")!!.args[0] as Double) > 0)
    }

    /** Cancel pressed before the zip it goes into is there: the radio is never asked. */
    @Test
    fun aCaptureTakenBackBeforeItsZipIsBegunIsNeverAskedFor() {
        running()
        val begun = java.util.concurrent.CountDownLatch(1)
        folder.slowToCreate = begun
        dev.startCapture(5.0, false)
        waitUntil("opening the zip") { folder.createStarted.count == 0L }
        dev.stopCapture()
        assertEquals(CaptureState.Idle, capture)   // at once
        begun.countDown()
        waitUntil("the zip begun, and gone") { folder.created == 1 && folder.open.isEmpty() }
        advance(300)
        assertEquals(0, askedFor())
        assertTrue(folder.files.isEmpty())
    }

    @Test
    fun insufficientSpaceStopsTheSeriesBeforeOpeningTheZipOrAskingTheRadio() {
        running()
        // Ask for more space than the volume could hold. No samples should ever be requested.
        dev.startCapture(1e9, true)
        awaitFailure()
        assertTrue((capture as CaptureState.Failed).why.contains("free space"))
        assertFalse(dev.state.capturing)
        assertEquals(0, askedFor())
        assertEquals(1L, folder.createStarted.count)
        assertEquals(0, folder.created)
        assertTrue(folder.files.isEmpty())
    }

    @Test
    fun aCaptureWhoseZipCannotBeBegunSaysWhy() {
        running()
        folder.full = true
        dev.startCapture(5.0, false)
        awaitFailure()
        assertEquals(CaptureState.Failed("Not saved: the folder is full"), capture)
        assertEquals(0, askedFor())
        assertFalse(dev.state.capturing)
    }

    /** Closing the app removes the unfinished zip. The next capture cleans up the sidecars left when
     * the radio finished closing. */
    @Test
    fun aCaptureUnderWayWhenTheAppClosesLeavesNothing() {
        running()
        dev.startCapture(5.0, false)
        val name = File(asked()).name
        fake.recordingRuns(doneS = 1.0)
        advance(300)
        val dir = app.dataDir()
        // Older files with similar names must survive cleanup.
        val kept = listOf("rec-134602.json", "rec-20261224-120000.pk48", "rec-20261224-120000.json").map { File(dir, it) }
        kept.forEach { it.writeText("x") }
        shutDown()
        waitUntil("its zip gone") { folder.open.isEmpty() }
        assertTrue(folder.files.isEmpty())
        settle()

        running()
        dev.startCapture(5.0, false)
        asked()
        assertTrue(dir.listFiles()!!.none { it.name.startsWith(name) })
        assertTrue(kept.all { it.delete() })
    }

    /** The app closed for good while a capture's zip was still being begun: it goes once it has been. */
    @Test
    fun aCaptureWhoseZipIsBeingBegunWhenTheAppClosesLeavesNothing() {
        running()
        val begun = java.util.concurrent.CountDownLatch(1)
        folder.slowToCreate = begun
        dev.startCapture(5.0, false)
        waitUntil("opening the zip") { folder.createStarted.count == 0L }
        shutDown()
        begun.countDown()
        waitUntil("the zip begun, and gone") { folder.created == 1 && folder.open.isEmpty() }
        assertEquals(0, askedFor())
        assertTrue(folder.files.isEmpty())
    }

    @Test
    fun oneTheRadioHadBegunWhenTakenBackRunsToItsEndAndIsSaved() {
        running()
        dev.startCapture(5.0, false)
        val name = File(asked()).name
        fake.recordingRuns(doneS = 0.2)   // taken up before the next poll could say so
        dev.stopCapture()
        advance(300)
        assertEquals(CaptureState.Capturing(name, 0.2, 5.0), capture)
        assertTrue(dev.state.capturing)
        fake.recordingEnds()
        awaitSaved()
        assertTrue(folder.files.containsKey("$name.zip"))
        assertTrue(app.dataDir().listFiles()!!.none { it.name.startsWith(name) })
    }

    @Test
    fun aFailedSaveSaysWhyLeavesNothingAndTheNextCaptureCanBeMade() {
        running()
        dev.startCapture(5.0, false)
        val name = File(asked()).name
        folder.failOn = "$name.zip"
        fake.recordingRuns(doneS = 5.0)
        fake.recordingEnds()
        awaitFailure()
        assertEquals(CaptureState.Failed("Not saved: no room for $name.zip"), capture)
        assertFalse(dev.state.capturing)
        // neither a zip nor what the radio wrote beside it
        assertTrue(folder.open.isEmpty() && folder.files.isEmpty())
        assertTrue(app.dataDir().listFiles()!!.none { it.name.startsWith(name) })

        // the next one, under its own name though made in the same second
        folder.failOn = null
        dev.startCapture(5.0, false)
        val second = File(asked()).name
        assertTrue(second != name)
        fake.recordingRuns(doneS = 5.0)
        fake.recordingEnds()
        awaitSaved()
        assertTrue(folder.files.containsKey("$second.zip"))
    }

    /** The recordings asked for so far. */
    private fun askedFor() = fake.calls.count { it.name == "record" && it.args[0] as Double > 0 }

    /** The [nth] recording is asked for by now (its zip is begun first, off the UI thread), and no more. */
    private fun assertAsked(nth: Int) {
        waitUntil("recording $nth asked for") { askedFor() >= nth }
        assertEquals(nth, askedFor())
    }

    /** Repeat captures on, and the first of them asked for. */
    private fun repeatCaptures() {
        dev.startCapture(5.0, true)
        assertAsked(1)
    }

    /** The recording asked for is taken whole: the name of it, once it is saved. */
    private fun captured(): String {
        val name = File(asked()).name
        fake.recordingRuns(doneS = 5.0)
        fake.recordingEnds()
        awaitSaved()
        assertSaved(name)
        return name
    }


    @Test
    fun repeatedCapturesEachBeginTwoSecondsAfterTheLastIsSavedUntilStopped() {
        running()
        dev.startCapture(2.0, true)
        val first = File(asked()).name
        advance(300)
        assertEquals(Series(2.0), dev.state.series)
        assertEquals(CaptureState.Waiting(first), capture)

        // recorded, but its zip slow to store: nothing more is asked for however long that takes
        val stored = java.util.concurrent.CountDownLatch(1)
        folder.slow = stored
        fake.recordingRuns(doneS = 2.0)
        fake.recordingEnds()
        waitUntil("the capture being saved") { advance(50); capture is CaptureState.Saving }
        advance(6000)
        assertEquals(1, askedFor())
        assertEquals(CaptureState.Saving(first), capture)
        assertTrue(dev.state.more)
        folder.slow = null
        stored.countDown()
        awaitSaved()
        assertSaved(first)
        assertTrue(dev.state.more)

        // saved: 2 s more (and a refresh), and the next, as long as the first
        advance(1500)
        assertEquals(1, askedFor())
        advance(800)
        assertAsked(2)
        assertEquals(2.0, fake.last("record")!!.args[0])
        val second = File(asked()).name
        assertTrue(second != first)
        fake.recordingRuns(doneS = 0.5)
        advance(300)
        assertEquals(Series(2.0, 2), dev.state.series)
        assertEquals(CaptureState.Capturing(second, 0.5, 2.0), capture)

        // stopped: the one under way runs to its end and is saved, and none follows it
        dev.stopCapture()
        assertFalse(dev.state.more)
        assertTrue(dev.state.capturing)
        fake.recordingEnds()
        awaitSaved()
        assertSaved(second)
        assertFalse(dev.state.capturing)
        advance(6000)
        assertEquals(2, askedFor())
        assertEquals(setOf("$first.zip", "$second.zip"), folder.files.keys.toSet())
    }

    @Test
    fun repeatedCapturesCanBeStoppedBetweenTwoAndWhileOneWaits() {
        running()
        repeatCaptures()
        captured()
        dev.stopCapture()
        assertFalse(dev.state.more)
        advance(6000)
        assertEquals(1, askedFor())

        // begun again, from 1; the second waits for samples and is taken back
        dev.startCapture(5.0, true)
        captured()
        advance(2500)
        assertAsked(3)
        assertEquals(2, dev.state.series?.nth)
        assertTrue(capture is CaptureState.Waiting)
        dev.stopCapture()
        assertEquals(call("record", 0.0, ""), fake.last("record"))
        advance(6000)
        assertEquals(3, askedFor())
        assertEquals(CaptureState.Idle, capture)

        // off: one capture, on its own
        dev.startCapture(5.0, false)
        captured()
        assertEquals(null, dev.state.series)
        advance(6000)
        assertEquals(4, askedFor())
    }

    @Test
    fun repeatedCapturesGoOnAfterTheAdapterComesBackAndEndWhenOneIsNotSaved() {
        val adapter = running()
        repeatCaptures()
        fake.recordingRuns(doneS = 0.5)
        unplug(adapter)
        settle()
        awaitSaved()
        assertFalse((capture as CaptureState.Saved).whole)
        advance(2500)
        assertAsked(2)   // it waits for the adapter
        assertEquals(2, dev.state.series?.nth)
        assertTrue(capture is CaptureState.Waiting)

        val name = File(asked()).name
        folder.failOn = "$name.zip"
        fake.recordingRuns(doneS = 5.0)
        fake.recordingEnds()
        awaitFailure()
        assertEquals(CaptureState.Failed("Not saved: no room for $name.zip"), capture)
        assertFalse(dev.state.more)
        advance(6000)
        assertEquals(2, askedFor())
    }

    @Test
    fun aCaptureWithBanksLeftOutSaysHowMuchOfItWas() {
        running()
        dev.startCapture(5.0, false)
        val name = File(asked()).name
        fake.recordingRuns(doneS = 5.0)
        fake.recordingEnds(samples = 4096L * 87 + 100, leftOut = 12)   // 88 banks in it, 12 of 100 left out
        awaitSaved()
        assertSaved(name, leftOut = 12)
        // one bank of thousands: 1 %, not 0
        assertEquals(1, DevTools.leftOutPercent(org.json.JSONObject("{\"samples\":40960000,\"bank_samples\":4096,\"left_out\":1}")))
        assertEquals(0, DevTools.leftOutPercent(org.json.JSONObject("{\"samples\":40960000,\"bank_samples\":4096}")))
    }

    @Test
    fun closingBetweenCapturesEndsTheSeriesAndRejectsLateRequests() {
        running()
        repeatCaptures()
        captured()
        dev.close()
        assertFalse(dev.state.more)
        advance(3000)
        dev.startCapture(2.0, false)
        dev.saveLogs()
        assertFalse(dev.state.capturing)
        assertEquals(LogsState.Idle, dev.state.logs)
        assertEquals(1, askedFor())
        assertEquals(1, folder.created)
    }

    @Test
    fun receiverLogTailKeepsAnExactLineBoundaryAndSkipsPartialUtf8() {
        val log = app.receiverLog
        log.writeText("old\nµs\nend\n")
        fun tail(bytes: Long) = StringWriter().also { AppLogs.tail(log, it, bytes) }.toString().substringAfter('\n')
        assertEquals("µs\nend\n", tail(8))
        assertEquals("end\n", tail(7))
        assertEquals("old\nµs\nend\n", log.readText())
    }

    @Test
    fun failedExportsLeadTheDeveloperCaptionAfterALongUsbVerdict() {
        if (!BuildConfig.QUEST_TOOLS) return
        running()
        val verdict = "40 MS/s: no drops in 60 s. 20 MS/s: no drops in 60 s. The USB link carries 40 MS/s."
        val options = QuestOptions(settings).apply {
            section = Section.SIGNAL
            developer = true
            usb = UsbCheckState.Saved(verdict, "fpvdroid-usb-check-20261231-120000.txt")
        }
        fun page(state: DevState): OptionsPage {
            options.dev = state
            return checkNotNull(options.page(null, 50, emptyList(), "", "", ""))
        }
        val logs = LogsState.Failed("No room for logs")
        val iq = CaptureState.Failed("Not saved: no room for capture")
        assertTrue(page(DevState(logs = logs)).caption.startsWith("Failed    ·    App logs    ·    ${logs.why}"))
        assertTrue(page(DevState(capture = iq)).caption.startsWith("Failed    ·    IQ capture    ·    ${iq.why}"))
        val both = page(DevState(capture = iq, logs = logs))
        assertTrue(both.caption.startsWith("Failed    ·    IQ capture / App logs"))
        assertTrue(both.caption.contains("USB check complete"))
        assertEquals(verdict, both.tiles.single { it.action == Option.USB_CHECK }.help)
        assertEquals(logs.why, both.tiles.single { it.action == Option.LOGS }.help)
        assertEquals(iq.why, both.tiles.single { it.action == Option.CAPTURE }.help)
        assertTrue(page(DevState()).caption.startsWith("USB check complete"))
        options.usb = UsbCheckState.Failed("Storage full ".repeat(40), verdict)
        assertEquals(verdict, page(DevState()).tiles.single { it.action == Option.USB_CHECK }.help)
        options.usb = UsbCheckState.Saving
        val saving = page(DevState(logs = LogsState.Saving))
        for (action in listOf(Option.USB_CHECK, Option.LOGS))
            assertFalse(saving.tiles.single { it.action == action }.enabled)
    }

    @Test
    fun failedLogExportDiscardsTheFileAndAllowsRetry() {
        running()
        folder.failOn = "fpvdroid-log-"
        dev.saveLogs()
        waitUntil("failed export") { dev.state.logs is LogsState.Failed }
        assertTrue(folder.open.isEmpty() && folder.files.isEmpty())
        folder.failOn = null
        dev.saveLogs()
        waitUntil("retry saved") { dev.state.logs is LogsState.Saved }
        assertEquals(1, folder.files.size)
    }

    @Test
    fun savingTheLogsWritesOneTextFileWithTheAppsLogInIt() {
        app.receiverLog.writeText("12:00:00.000 I status: watch 5760.0 MHz\n")
        running()
        dev.saveLogs()
        waitUntil("the logs saved") { folder.files.keys.any { it.startsWith("fpvdroid-log-") } }
        val (name, saved) = folder.files.entries.single { it.key.startsWith("fpvdroid-log-") }.toPair()
        assertTrue(name, name.matches(Regex("fpvdroid-log-\\d{8}-\\d{6}\\.txt")))
        assertEquals("text/plain", saved.mime)
        val text = saved.bytes.decodeToString()
        assertTrue(text, text.startsWith("${str(R.string.app_name)} "))
        assertTrue(text.contains("Any receiver log below predates this session."))
        assertTrue(text, text.contains("\nsettings: ") && text.contains("=5760"))   // the channel saved
        assertTrue(text, text.contains("==== quest.log ====\n12:00:00.000 I status: watch 5760.0 MHz\n"))
        assertTrue(text, text.contains("==== logcat ===="))
        waitUntil("the logs said saved") { dev.state.logs is LogsState.Saved }
        assertEquals(LogsState.Saved(name), dev.state.logs)
    }
}
