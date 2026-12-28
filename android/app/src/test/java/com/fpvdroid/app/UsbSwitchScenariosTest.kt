package com.fpvdroid.app

import android.content.Intent
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbManager
import com.fpvdroid.app.UsbLink.State
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

/**
 * The adapter's switch to USB 3 when it is plugged in, by USB mode (UsbLink, [UsbMode]), and the app on the USB 2 link that
 * is left where there is none, inside the running app. The rest of the adapter's life: [UsbLinkScenariosTest].
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35], qualifiers = AppHarness.PHONE, shadows = [RecordingUsbManager::class])
class UsbSwitchScenariosTest : AppHarness() {
    private val f2 = 5760e6

    // ------------------------------------------------------------------------------------------ 6. USB 3 switch
    @Test
    fun usb3SwitchWaitsForTheAdapterToComeBackAndOpensIt() {
        saveChannel(5760, 'F')
        fake.switchResults += "requested"
        val d = adapter()
        plug(d, broadcast = false)
        launch()
        assertEquals(State.SWITCHING, link.state)
        advance(300)
        assertEquals("Switching to USB 3", headline)
        assertEquals(0, fake.count("open"))

        unplug(d)   // re-enumeration: off the bus ...
        settle()
        assertEquals(State.SWITCHING, link.state)
        advance(1500)
        assertEquals(State.SWITCHING, link.state)

        val back = adapter()   // ... and back as a new (SuperSpeed) device, which needs permission again
        plug(back, permission = false)
        assertEquals(State.PERMISSION, link.state)
        answerPermission(true)
        assertEquals(State.RUNNING, link.state)
        assertEquals(1, fake.count("open"))
        assertEquals(2, fake.count("usb3Switch"))
        assertEquals(FakeEngine.Call("watch", listOf(f2, true)), fake.last("watch"))
    }

    @Test
    fun usb3SwitchWhoseAdapterNeverComesBackFailsAfter14SecondsAndTheStatusTapRetries() {
        saveChannel(5760, 'F')
        fake.switchResults += "requested"
        val d = adapter()
        plug(d, broadcast = false)
        launch()
        unplug(d)
        settle()
        advance(13500)
        assertEquals(State.SWITCHING, link.state)
        advance(1000)
        assertEquals(State.FAILED, link.state)
        assertTrue(link.message, link.message.startsWith("No adapter after the switch to USB 3"))
        assertEquals("Adapter problem", headline)
        assertEquals("Try again", action)

        // it is there after all (no broadcast came): the tap on the status opens it, on USB 2 as the message had it
        plug(adapter(), broadcast = false)
        tapStatus()
        assertEquals(State.RUNNING, link.state)
        assertEquals(1, fake.count("open"))
        assertEquals("not asked again", 1, fake.count("usb3Switch"))
        assertEquals(FakeEngine.Call("watch", listOf(f2, true)), fake.last("watch"))
    }

    /** Plugged in at USB 2 with every switch to USB 3 losing the adapter, as on a Galaxy S24 FE (issue 218). */
    private fun aPhoneThatLosesTheAdapterInTheSwitch() {
        saveChannel(5760, 'F')
        fake.superspeed = false
        fake.switchResult = "requested"
    }

    /** The adapter in hand is gone for the switch, and does not come back. */
    private fun lostInTheSwitch(d: UsbDevice) {
        assertEquals(State.SWITCHING, link.state)
        unplug(d)
        settle()
        advance(14500)
        assertEquals(State.FAILED, link.state)
    }

    @Test
    fun anAdapterLostInTheSwitchRunsOnUsb2AtTheNextPlugInAndIsAskedAgainAtTheOneAfter() {
        aPhoneThatLosesTheAdapterInTheSwitch()
        var d = adapter()
        plug(d, broadcast = false)
        launch()
        for (round in 1..3) {
            lostInTheSwitch(d)
            assertEquals(str(R.string.link_gone_after_switch_usb2_next), link.message)
            val asked = fake.count("usb3Switch")
            assertEquals("round $round", round, asked)
            d = adapter()
            plug(d)
            assertEquals("round $round: as it is", State.RUNNING, link.state)
            assertTrue(link.usb2)
            assertEquals("not asked", asked, fake.count("usb3Switch"))
            assertEquals(FakeEngine.Call("watch", listOf(f2, true)), fake.last("watch"))
            unplug(d)
            settle()
            assertEquals(State.NO_ADAPTER, link.state)
            d = adapter()
            plug(d)   // the fault may be gone: another cable, a system update
        }
    }

    @Test
    fun tryAgainWithTheAdapterLostInTheSwitchLeavesTheNextPlugInOnUsb2() {
        aPhoneThatLosesTheAdapterInTheSwitch()
        var d = adapter()
        plug(d, broadcast = false)
        launch()
        lostInTheSwitch(d)
        repeat(2) {   // there is nothing to try: it is still away
            link.retryNow()
            settle()
            assertEquals(State.NO_ADAPTER, link.state)
        }
        d = adapter()
        plug(d)
        assertEquals(State.RUNNING, link.state)
        assertTrue(link.usb2)
        assertEquals("asked once, before it was lost", 1, fake.count("usb3Switch"))
    }

    /** What the message says of the next plug-in holds however long that takes, and whatever becomes of the app meanwhile. */
    private fun theNextPlugInRunsOnUsb2After(meanwhile: () -> Unit) {
        aPhoneThatLosesTheAdapterInTheSwitch()
        val d = adapter()
        plug(d, broadcast = false)
        launch()
        lostInTheSwitch(d)
        assertEquals(str(R.string.link_gone_after_switch_usb2_next), link.message)
        meanwhile()
        settle()
        assertEquals(State.RUNNING, link.state)
        assertTrue(link.usb2)
        assertEquals("asked once, before it was lost", 1, fake.count("usb3Switch"))
    }

    private fun awayAndBack(meanwhile: () -> Unit = {}) {
        controller.pause().stop()
        advance(MainActivity.BACKGROUND_CLOSE_MS + 500)
        assertFalse(link.started)
        meanwhile()
        controller.restart().resume()
        settle()
    }

    @Test
    fun aLossInTheSwitchIsStillKnownAfterTheBackground() = theNextPlugInRunsOnUsb2After {
        awayAndBack()
        plug(adapter())
    }

    @Test
    fun aLossInTheSwitchIsStillKnownToAnotherScreen() = theNextPlugInRunsOnUsb2After {
        controller.pause().stop().destroy()
        plug(adapter(), broadcast = false)
        launch()
    }

    /** Left on USB 2 for a loss before it, it stays there until it is unplugged: asked now, it would be lost again. */
    @Test
    fun anAdapterThatWentWithoutTheSwitchIsNotAskedAfterTheBackgroundButAtItsNextPlugIn() {
        lateinit var d: UsbDevice
        theNextPlugInRunsOnUsb2After {
            d = adapter()
            plug(d)
            awayAndBack()
        }
        awayAndBack { unplug(d, broadcast = false) }
        assertEquals(State.NO_ADAPTER, link.state)
        plug(adapter())
        assertEquals(State.SWITCHING, link.state)
        assertEquals(2, fake.count("usb3Switch"))
    }

    @Test
    fun aPhoneThatHasHadUsb3IsAskedForItAgainAfterALossInTheSwitch() {
        saveChannel(5760, 'F')
        var d = adapter()
        plug(d, broadcast = false)
        launch()
        assertEquals(State.RUNNING, link.state)
        assertFalse(link.usb2)
        unplug(d)
        settle()

        aPhoneThatLosesTheAdapterInTheSwitch()
        val asked = fake.count("usb3Switch")
        for ((times, says) in listOf(1 to R.string.link_gone_after_switch, 2 to R.string.link_gone_after_switch_usb2_next)) {
            d = adapter()
            plug(d)
            assertEquals(asked + times, fake.count("usb3Switch"))
            lostInTheSwitch(d)
            assertEquals(str(says), link.message)
        }
        plug(adapter())
        assertEquals(State.RUNNING, link.state)
        assertTrue(link.usb2)
        assertEquals(asked + 2, fake.count("usb3Switch"))
    }

    @Test
    fun setToUsb2TheAdapterIsNeverAskedForUsb3() {
        saveChannel(5760, 'F')
        Settings(app).usbMode = UsbMode.USB2
        fake.superspeed = false
        var d = adapter()
        plug(d, broadcast = false)
        launch()
        repeat(3) { round ->
            assertEquals("round $round", State.RUNNING, link.state)
            assertTrue(link.usb2)
            assertEquals(FakeEngine.Call("watch", listOf(f2, true)), fake.last("watch"))
            advance(300)
            assertTrue(statsText(), statsText().startsWith(str(R.string.usb2_set_advice) + "\nUSB 2"))
            unplug(d)
            settle()
            assertEquals(State.NO_ADAPTER, link.state)
            d = adapter()
            plug(d)
        }
        assertEquals(0, fake.count("usb3Switch"))
    }

    @Test
    fun setToUsb3TheAdapterIsAskedAtEveryPlugInWhateverCameOfTheLast() {
        aPhoneThatLosesTheAdapterInTheSwitch()
        Settings(app).usbMode = UsbMode.USB3
        var d = adapter()
        plug(d, broadcast = false)
        launch()
        for (round in 1..4) {
            assertEquals("round $round", round, fake.count("usb3Switch"))
            lostInTheSwitch(d)
            assertEquals(str(R.string.link_gone_after_switch_usb3_set), link.message)
            d = adapter()
            plug(d)
        }
        assertEquals(0, fake.count("open"))
    }

    /** ... but not for ever within one: a cable without USB 3 lines brings it back at USB 2 each time. */
    @Test
    fun setToUsb3AnAdapterThatComesBackAtUsb2RunsThere() {
        saveChannel(5760, 'F')
        Settings(app).usbMode = UsbMode.USB3
        fake.superspeed = false
        fake.switchResult = "requested"   // (the chip has forgotten each time that it was asked)
        var d = adapter()
        plug(d, broadcast = false)
        launch()
        repeat(2) {
            assertEquals(State.SWITCHING, link.state)
            unplug(d)
            settle()
            d = adapter()
            plug(d)
        }
        assertEquals(State.RUNNING, link.state)
        assertTrue(link.usb2)
        assertEquals(2, fake.count("usb3Switch"))
        advance(300)
        assertTrue(statsText(), statsText().startsWith(str(R.string.usb2_advice) + "\nUSB 2"))
    }

    /** What is chosen once the adapter is lost is what its next plug-in goes by, and the status line says so at once. */
    @Test
    fun theUsbModeChosenAfterALossInTheSwitchIsTheNextPlugIns() {
        aPhoneThatLosesTheAdapterInTheSwitch()
        var d = adapter()
        plug(d, broadcast = false)
        launch()
        showTab(R.string.tab_signal)
        var asked = 1
        for ((mode, says, asks) in listOf(
            Triple(UsbMode.USB3, R.string.link_gone_after_switch_usb3_set, true),
            Triple(UsbMode.AUTO, R.string.link_gone_after_switch_usb2_next, false),
            Triple(UsbMode.USB2, R.string.link_gone_after_switch_usb2_next, false))) {
            lostInTheSwitch(d)
            pickUsb(mode)
            assertEquals("$mode", str(says), detail)
            d = adapter()
            plug(d)
            if (asks) asked++
            assertEquals("$mode", asked, fake.count("usb3Switch"))
            assertEquals("$mode", if (asks) State.SWITCHING else State.RUNNING, link.state)
            if (asks) continue
            if (mode == UsbMode.USB2) break
            unplug(d)   // and lost once more for the next
            settle()
            d = adapter()
            plug(d)
            asked++
        }
    }

    /** A picture is not interrupted for it: the chip stays as it is until it is unplugged. */
    @Test
    fun theUsbModeChosenWhileWatchingWaitsForTheNextPlugIn() {
        saveChannel(5760, 'F')
        val d = adapter()
        plug(d, broadcast = false)
        launch()
        assertFalse(link.usb2)
        showTab(R.string.tab_signal)
        assertEquals(UsbMode.AUTO, savedSettings().usbMode)
        fake.clearCalls()
        pickUsb(UsbMode.USB2)
        advance(3000)
        assertEquals(UsbMode.USB2, savedSettings().usbMode)
        assertEquals(State.RUNNING, link.state)
        for (call in listOf("close", "open", "watch", "usb3Switch")) assertEquals(call, 0, fake.count(call))
        assertFalse(statsText(), statsText().contains(str(R.string.usb2_set_advice)))   // it is at USB 3 still
        unplug(d)
        settle()
        fake.superspeed = false
        plug(adapter())
        assertEquals(State.RUNNING, link.state)
        assertTrue(link.usb2)
        assertEquals(0, fake.count("usb3Switch"))
    }

    @Test
    fun setToUsb2AnHdzeroChannelSaysHowToGetUsb3() {
        saveChannel(5760, 'F')
        Settings(app).run { hdzero = true; usbMode = UsbMode.USB2 }
        fake.superspeed = false
        plug(adapter(), broadcast = false)
        launch()
        advance(300)
        assertEquals(str(R.string.hdzero_usb2_set), detail)
        assertEquals("nothing is watched", "idle", fake.mode)
    }

    /** Asked for USB 3, with Android telling of the adapter's leaving before the call is back. */
    private fun leavesBeforeTheCallIsBack() {
        fake.holdSwitch()
        val d = adapter()
        plug(d, broadcast = false)
        launch(holdOpen = true)
        assertEquals(State.OPENING, link.state)
        val end = System.nanoTime() + 5_000_000_000
        while (fake.count("usb3Switch") == 0 && System.nanoTime() < end) Thread.sleep(1)
        assertEquals(1, fake.count("usb3Switch"))
        unplug(d)
        assertEquals(State.NO_ADAPTER, link.state)
        fake.letSwitchReturn()
        fake.release()
        settle()
    }

    @Test
    fun anAdapterGoneBeforeTheSwitchCallIsBackIsWaitedForAllTheSame() {
        saveChannel(5760, 'F')
        fake.switchResults += "requested"
        leavesBeforeTheCallIsBack()
        assertEquals(State.SWITCHING, link.state)
        plug(adapter())
        assertEquals(State.RUNNING, link.state)
        assertEquals(1, fake.count("open"))
        assertEquals(FakeEngine.Call("watch", listOf(f2, true)), fake.last("watch"))
    }

    @Test
    fun anAdapterGoneBeforeTheSwitchCallIsBackAndLostRunsOnUsb2AtTheNextPlugIn() {
        aPhoneThatLosesTheAdapterInTheSwitch()
        leavesBeforeTheCallIsBack()
        assertEquals(State.SWITCHING, link.state)
        advance(14500)
        assertEquals(State.FAILED, link.state)
        plug(adapter())
        assertEquals(State.RUNNING, link.state)
        assertEquals(1, fake.count("usb3Switch"))
    }

    /** Pulled out in the middle of the call, which then fails: that is an unplugging. */
    @Test
    fun anAdapterPulledOutDuringTheSwitchCallIsAnUnplugging() {
        saveChannel(5760, 'F')
        fake.switchResults += "failed: LIBUSB_ERROR_NO_DEVICE"
        fake.openResults += "no device"
        leavesBeforeTheCallIsBack()
        assertEquals(State.NO_ADAPTER, link.state)
        advance(20000)
        assertEquals(State.NO_ADAPTER, link.state)
    }

    @Test
    fun adapterBackAfterSwitchIsAskedForPermissionOnlyOnce() {
        fake.switchResults += "requested"
        val d = adapter()
        plug(d, broadcast = false)
        launch()
        unplug(d)
        settle()
        // the new device is on the bus a moment before Android's ATTACHED broadcast reaches the app, and the
        // switch watch (once a second) sees it first
        val back = adapter()
        plug(back, permission = false, broadcast = false)
        advance(1000)
        assertEquals(State.PERMISSION, link.state)
        assertEquals(1, permissionRequests.size)
        app.sendBroadcast(Intent(UsbManager.ACTION_USB_DEVICE_ATTACHED)
            .putExtra(UsbManager.EXTRA_DEVICE, back))
        settle()
        assertEquals("permission requests (one dialog per request)", 1, permissionRequests.size)
    }

    @Test
    fun usb3SwitchAdapterBackWithoutPermissionThenGoneAgainEndsAndIsNotSwitchingForEver() {
        saveChannel(5760, 'F')
        fake.switchResults += "requested"
        val d = adapter()
        plug(d, broadcast = false)
        launch()
        assertEquals(State.SWITCHING, link.state)
        unplug(d)   // re-enumeration
        settle()
        assertEquals(State.SWITCHING, link.state)
        val back = adapter()
        plug(back, permission = false)
        assertEquals(State.PERMISSION, link.state)
        advance(2000)
        unplug(back)   // gone again, well within the 14 s
        settle()
        advance(20_000)
        assertTrue("ended, not still switching: ${link.state}", link.state == State.NO_ADAPTER || link.state == State.FAILED)
        assertNotEquals(State.SWITCHING, link.state)
    }

    /**
     * Asked for USB 3, and the adapter is back as a USB 3 device (with or without [permission]) while Android has
     * yet to tell of the USB 2 device's going: its detach broadcast comes late (a Pixel 11 Pro XL: 0.9 s after the
     * USB 3 device appeared). The USB 2 device, for [unplug] to tell of at last.
     */
    private fun backAtUsb3BeforeTheOldDetachIsTold(permission: Boolean = true): UsbDevice {
        saveChannel(5760, 'F')
        fake.switchResults += "requested"
        val old = adapter()
        plug(old, broadcast = false)
        launch()
        assertEquals(State.SWITCHING, link.state)
        unplug(old, broadcast = false)
        plug(adapter(), permission)
        return old
    }

    @Test
    fun usb3SwitchOldDetachToldOnceTheNewDeviceIsWatchingChangesNothing() {
        val old = backAtUsb3BeforeTheOldDetachIsTold()
        assertEquals(State.RUNNING, link.state)
        click(preview())
        advance(500)
        assertFalse(menu.isOpen)
        unplug(old)
        advance(500)
        assertEquals(State.RUNNING, link.state)
        assertEquals(0, fake.count("close"))
        assertFalse(menu.isOpen)
    }

    @Test
    fun usb3SwitchOldDetachToldWhileTheNewDeviceAwaitsPermissionChangesNothing() {
        val old = backAtUsb3BeforeTheOldDetachIsTold(permission = false)
        assertEquals(State.PERMISSION, link.state)
        unplug(old)
        settle()
        assertEquals(State.PERMISSION, link.state)
        answerPermission(true)
        assertEquals(State.RUNNING, link.state)
        assertEquals(FakeEngine.Call("watch", listOf(f2, true)), fake.last("watch"))
    }

    @Test
    fun usb3SwitchOldDetachToldWhileTheNewDeviceWaitsToBeTriedAgainLeavesTheRetry() {
        fake.openResults += "boom"
        val old = backAtUsb3BeforeTheOldDetachIsTold()
        assertEquals(State.WAITING, link.state)
        unplug(old)
        settle()
        assertEquals(State.WAITING, link.state)
        advanceUntil("the retry", 3000) { link.state == State.RUNNING }
        assertEquals(FakeEngine.Call("watch", listOf(f2, true)), fake.last("watch"))
    }

    @Test
    fun adapterPluggedInAgainWhileTheAppWasAwayIsStillAskedForUsb3TheThirdTime() {
        saveChannel(5760, 'F')
        var d = adapter()
        plug(d, broadcast = false)
        fake.switchResults += "requested"
        launch()
        // each round: asked for USB 3, back as a USB 3 device and watching; then 30 s in the background, where the
        // adapter is let go and no broadcast is heard, and there it is unplugged and plugged in again (at USB 2)
        for (round in 1..3) {
            assertEquals("plug-in $round", State.SWITCHING, link.state)
            unplug(d)
            settle()
            d = adapter()
            plug(d)
            assertEquals("plug-in $round", State.RUNNING, link.state)
            controller.pause().stop()
            advance(MainActivity.BACKGROUND_CLOSE_MS + 500)
            assertFalse(link.started)
            unplug(d, broadcast = false)
            d = adapter()
            plug(d, broadcast = false)
            fake.switchResults += "requested"
            controller.restart().resume()
            settle()
        }
        assertEquals("the fourth plug-in is asked like the first", State.SWITCHING, link.state)
    }

    // ------------------------------------------------------------------------------------------ 7. USB 2
    /** Plugged in at USB 2, asked for USB 3, and back at USB 2: the phone, the cable or a hub has no USB 3 lines. */
    private fun backAtUsb2AfterTheSwitch(channel: Int = 5760, hdzero: Boolean = false): UsbDevice {
        if (channel > 0) saveChannel(channel, 'F')
        Settings(app).hdzero = hdzero
        fake.superspeed = false
        fake.switchResults += "requested"
        fake.switchResult = "already_tried"
        val d = adapter()
        plug(d, broadcast = false)
        launch()
        assertEquals("USB 3 first", State.SWITCHING, link.state)
        unplug(d)   // re-enumeration
        settle()
        val back = adapter()
        plug(back)
        assertEquals(State.RUNNING, link.state)
        assertTrue(link.usb2)
        advance(300)
        return back
    }

    @Test
    fun backAtUsb2TheRadioWatchesThereAndTheSignalTabSaysWhatThatLeavesOut() {
        backAtUsb2AfterTheSwitch()
        assertEquals(FakeEngine.Call("watch", listOf(f2, true)), fake.last("watch"))
        assertEquals("F2 · 5760 MHz", headline)
        assertTrue(statsText(), statsText().startsWith(str(R.string.usb2_advice) + "\nUSB 2"))
        advance(10000)   // and it stays up, on what the chip will not try again
        assertEquals(State.RUNNING, link.state)
        assertEquals(1, fake.count("open"))
        assertEquals(2, fake.count("usb3Switch"))
    }

    @Test
    fun backAtUsb2OnTheFirstRunItScansAsOnUsb3() {
        backAtUsb2AfterTheSwitch(channel = 0)
        assertEquals(1, fake.count("scan"))
    }

    /** No block comes through in time (a moto g56 5G): said once and left, not opened again and again for ever. */
    @Test
    fun aUsb2LinkTooSlowForVideoSaysSoAndIsLeftUntilAskedOrPluggedInAgain() {
        val d = backAtUsb2AfterTheSwitch()
        val says = str(R.string.link_usb2_too_slow, 6)
        fun fails(opens: Int) {
            fake.usb2TooSlowMBs = 6.2
            fake.rxError = "stream keeps failing: framing: bank 185: 31 banks lost in a row"
            advance(1000)
            assertEquals(State.FAILED, link.state)
            assertEquals(says, detail)
            assertEquals(fake.rxError, link.cause)
            advance(60000)
            assertEquals("left alone", listOf(opens, opens), listOf(fake.count("open"), fake.count("close")))
            assertEquals(State.FAILED, link.state)
        }
        fails(opens = 1)
        assertEquals("Try again", action)
        link.retryNow()
        settle()
        assertEquals(State.RUNNING, link.state)
        fails(opens = 2)
        unplug(d)
        settle()
        assertEquals(State.NO_ADAPTER, link.state)
        plug(adapter())
        settle()
        assertEquals("plugged in again, it is tried again", State.RUNNING, link.state)
        assertEquals(3, fake.count("open"))
    }

    /** An HDZero channel on USB 2 says what is missing, whatever else is on the air there. */
    @Test
    fun anHdzeroChannelOnUsb2SaysItNeedsUsb3AndShowsNoAnalogPicture() {
        fake.locked = true   // an analog VTX on that very channel
        backAtUsb2AfterTheSwitch(hdzero = true)
        fun says() = assertEquals(listOf("HDZero F2 · 5760 MHz", str(R.string.hdzero_needs_usb3)), listOf(headline, detail))
        says()
        assertEquals("nothing is watched", "idle", fake.mode)
        advance(3000)
        says()
    }

    @Test
    fun backAtUsb2ItsOwnAttachBroadcastComingLateChangesNothing() {
        // the switch watch can find the adapter back on the bus before Android's broadcast says so
        val back = backAtUsb2AfterTheSwitch()
        app.sendBroadcast(Intent(UsbManager.ACTION_USB_DEVICE_ATTACHED)
            .putExtra(UsbManager.EXTRA_DEVICE, back))
        settle()
        assertEquals(State.RUNNING, link.state)
        assertEquals("not asked again", 2, fake.count("usb3Switch"))
        assertEquals(1, fake.count("open"))
    }

    /** A new plug-in on lines that carry USB 3 is asked for it again, and comes back fast. */
    private fun plugIntoAGoodCable() {
        fake.superspeed = true
        fake.switchResults += "requested"
        fake.switchResult = "not_needed"
        val e = adapter()
        plug(e)
        advance(300)   // (where the unplugging was not seen, the radio's end is what tells)
        assertEquals(State.SWITCHING, link.state)
        unplug(e)
        settle()
        plug(adapter())
        advance(300)
        assertEquals(State.RUNNING, link.state)
        assertFalse(link.usb2)
        assertFalse(statsText(), statsText().contains(str(R.string.usb2_advice)))
        assertEquals(FakeEngine.Call("watch", listOf(f2, true)), fake.last("watch"))
    }

    @Test
    fun usb2ThenPluggedIntoAGoodCableSwitchesAndWatches() {
        val d = backAtUsb2AfterTheSwitch()
        unplug(d)
        settle()
        assertEquals(State.NO_ADAPTER, link.state)
        plugIntoAGoodCable()
    }

    @Test
    fun usb2ThenPluggedIntoAGoodCableSwitchesEvenIfTheUnpluggingWasNeverSeen() {
        val d = backAtUsb2AfterTheSwitch()
        unplug(d, broadcast = false)   // no detach broadcast comes: the radio dies
        fake.rxState = "lost"
        plugIntoAGoodCable()
    }

    @Test
    fun usb2IsFoundAgainAfterTheBackgroundWithoutAnotherSwitch() {
        backAtUsb2AfterTheSwitch()
        controller.pause().stop()
        advance(MainActivity.BACKGROUND_CLOSE_MS + 500)
        assertFalse(link.started)
        controller.restart().resume()
        settle()
        assertEquals(State.RUNNING, link.state)
        assertTrue(link.usb2)
        assertEquals("opened, closed in the background, opened again", listOf(2, 1), listOf(fake.count("open"), fake.count("close")))
    }
}
