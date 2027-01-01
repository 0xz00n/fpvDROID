package com.fpvdroid.app

import com.fpvdroid.app.UsbLink.State
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.Shadows.shadowOf
import org.robolectric.annotation.Config

/** USB attachment, a switch to SuperSpeed and the return of the adapter, as [UsbLink] sees them on the headset. */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35], qualifiers = AppHarness.PHONE, shadows = [RecordingUsbManager::class])
class QuestUsbTest : AppHarness() {
    private fun checkBus() {
        link.reconcileDevices()
        settle()
    }

    // The old device leaves the bus as expected, but no replacement arrives before the switch times out.
    private fun loseSwitch() {
        fake.switchResults += "requested"
        val d = adapter()
        plug(d)
        assertEquals(State.SWITCHING, link.state)
        unplug(d)
        settle()
        advance(14500)
        assertEquals(State.FAILED, link.state)
    }

    @Test
    fun lostSwitchFallsBackAcrossRestartWithoutChangingFortyMsps() {
        saveChannel(5658, 'R')
        savedSettings().sampleRate = SampleRate.R40
        launch()
        loseSwitch()
        assertEquals(0, savedSettings().usb3Chances)
        assertTrue(link.message.contains("USB 2"))
        shutDown()
        settle()
        fake.superspeed = false
        val slow = adapter()
        plug(slow, broadcast = false)
        launch()
        assertEquals(State.RUNNING, link.state)
        assertTrue(link.usb2)
        assertEquals(1, fake.count("usb3Switch"))
        assertEquals(SampleRate.R40, savedSettings().sampleRate)
        unplug(slow)
        settle()
        fake.superspeed = true
        plug(adapter())
        assertEquals(2, fake.count("usb3Switch"))
        assertFalse(link.usb2)
        assertEquals(2, savedSettings().usb3Chances)
    }

    @Test
    fun workingSuperspeedAllowsTwoFailedSwitchesBeforeFallback() {
        launch()
        val fast = adapter()
        plug(fast)
        assertFalse(link.usb2)
        unplug(fast)
        settle()
        loseSwitch()
        assertEquals(1, savedSettings().usb3Chances)
        assertFalse(link.message.contains("USB 2"))
        loseSwitch()
        assertEquals(0, savedSettings().usb3Chances)
        assertTrue(link.message.contains("USB 2"))
        fake.superspeed = false
        plug(adapter())
        assertEquals(3, fake.count("usb3Switch"))
        assertTrue(link.usb2)
    }

    @Test
    fun modeChoiceChangesNextConnectionWithoutRetuningCurrentVideo() {
        saveChannel(5658, 'R')
        savedSettings().usbMode = UsbMode.USB3
        launch()
        loseSwitch()
        assertTrue(link.message.contains("Signal"))
        settings.usbMode = UsbMode.USB2
        link.usbModeChanged()
        assertEquals(State.FAILED, link.state)
        assertTrue(link.message.contains("USB 2"))
        fake.superspeed = false
        val d = adapter()
        plug(d)
        assertEquals(State.RUNNING, link.state)
        assertTrue(link.usb2)
        assertEquals(1, fake.count("usb3Switch"))
        settings.usbMode = UsbMode.USB3
        link.usbModeChanged()
        checkBus()
        assertEquals(1, fake.count("open"))
        assertEquals(1, fake.count("watch"))
        assertEquals(UsbMode.USB3, savedSettings().usbMode)
        unplug(d)
        settle()
        fake.superspeed = true
        plug(adapter())
        assertEquals(2, fake.count("usb3Switch"))
        assertFalse(link.usb2)
    }

    @Test
    fun fastReturnDuringSecondSwitchFallsBackUntilAPhysicalReplug() {
        saveChannel(5658, 'R')
        fake.superspeed = false
        fake.switchResult = "requested"
        val first = adapter()
        plug(first, broadcast = false)
        launch()
        assertEquals(State.SWITCHING, link.state)
        unplug(first)
        val second = adapter()
        val back = adapter()
        // Hold FakeEngine.usb3Switch while both USB events reach the main thread.
        synchronized(fake) {
            plug(second, broadcast = false)
            link.onAttachedIntent()
            unplug(second)
            plug(back, broadcast = false)
            link.onAttachedIntent()
        }
        settle()
        assertEquals(UsbLink.MAX_SWITCH_REQUESTS, fake.count("usb3Switch"))
        assertEquals(State.RUNNING, link.state)
        assertTrue(link.usb2)
        assertEquals(1, fake.count("watch"))

        unplug(back)
        fake.superspeed = true
        fake.switchResult = "not_needed"
        plug(adapter())
        assertEquals(UsbLink.MAX_SWITCH_REQUESTS + 1, fake.count("usb3Switch"))
        assertEquals(State.RUNNING, link.state)
        assertFalse(link.usb2)
    }

    @Test
    fun newAddressAfterSlowUsb2FailureGetsFreshSwitchAttemptsWithoutDetach() = replugAfterUsb2(false)

    @Test
    fun newAddressDuringRetryGetsFreshSwitchAttemptsWithoutDetach() = replugAfterUsb2(true)

    private fun replugAfterUsb2(waiting: Boolean) {
        saveChannel(5658, 'R')
        fake.superspeed = false
        fake.switchResult = "requested"
        launch()
        repeat(UsbLink.MAX_SWITCH_REQUESTS) {
            val device = adapter()
            plug(device)
            assertEquals(State.SWITCHING, link.state)
            unplug(device)
        }
        val slow = adapter()
        plug(slow)
        assertEquals(State.RUNNING, link.state)
        assertTrue(link.usb2)
        if (waiting) {
            unplug(slow, broadcast = false)
            fake.rxState = "lost"
            advance(300)
            assertEquals(State.WAITING, link.state)
        } else {
            settings.usb3Chances = 0 // Auto had also exhausted its allowance on the old attachment.
            fake.usb2TooSlowMBs = 6.2
            advance(1000)
            assertEquals(State.FAILED, link.state)
            link.onAttachedIntent() // A duplicate for the failed address must leave it alone.
            assertEquals(State.FAILED, link.state)
            unplug(slow, broadcast = false)
        }
        plug(adapter()) // Same product, new address, before any inventory poll.
        assertEquals(State.SWITCHING, link.state)
        assertEquals(UsbLink.MAX_SWITCH_REQUESTS + 1, fake.count("usb3Switch"))
        assertEquals(1, fake.count("open"))
    }

    @Test
    fun differentProductReturningBeforeTheSwitchResultGetsItsOwnAttempts() {
        val old = adapter()
        val replacement = AppHarness.newUsbDevice(old.deviceName, old.vendorId, 0x0116)
        fake.switchResult = "requested"
        plug(old, broadcast = false)
        synchronized(fake) {
            launch(holdOpen = true)
            unplug(old)
            plug(replacement, permission = false, broadcast = false)
            link.reconcileDevices()
            fake.release()
        }
        settle()
        assertEquals(State.PERMISSION, link.state)
        assertEquals(1, permissionRequests.size)
        answerPermission(true)
        assertEquals(State.SWITCHING, link.state)
        unplug(replacement)
        plug(adapter(pid = 0x0116))
        assertEquals(1 + UsbLink.MAX_SWITCH_REQUESTS, fake.count("usb3Switch"))
        assertEquals(State.SWITCHING, link.state)
    }

    @Test
    fun differentProductAfterTheLastSwitchResultGetsItsOwnAttempts() {
        fake.superspeed = false
        fake.switchResult = "requested"
        launch()
        for (pid in listOf(0x0115, 0x0116)) {
            repeat(UsbLink.MAX_SWITCH_REQUESTS) {
                val device = adapter(pid = pid)
                plug(device) // Let the worker report success before the detach.
                assertEquals(State.SWITCHING, link.state)
                unplug(device)
            }
        }
        plug(adapter(pid = 0x0116))
        assertEquals(2 * UsbLink.MAX_SWITCH_REQUESTS, fake.count("usb3Switch"))
        assertEquals(State.RUNNING, link.state)
        assertTrue(link.usb2)
        assertEquals(1, fake.count("open"))
    }

    @Test
    fun duplicateAttachDuringUsb3SwitchDoesNotOpenTheDepartingDevice() {
        saveChannel(5658, 'R')
        launch()
        fake.switchResults += "requested"
        val old = adapter()
        plug(old)
        settle()
        assertEquals(State.SWITCHING, link.state)

        // The activity intent followed the attach broadcast by 15 ms.
        // Android still listed the old USB 2 address at that point.
        advance(9)
        link.onAttachedIntent()
        settle()
        assertEquals(State.SWITCHING, link.state)
        app.sendBroadcast(android.content.Intent(android.hardware.usb.UsbManager.ACTION_USB_DEVICE_ATTACHED)
            .putExtra(android.hardware.usb.UsbManager.EXTRA_DEVICE, old))
        settle()
        assertEquals(State.SWITCHING, link.state)
        assertEquals(1, fake.count("usb3Switch"))
        assertEquals(0, fake.count("open"))

        unplug(old)
        advance(450)
        plug(adapter())
        settle()
        assertEquals(State.RUNNING, link.state)
        assertEquals(1, fake.count("open"))
        assertEquals(1, fake.count("watch"))
    }

    @Test
    fun newAddressOpensImmediatelyEvenWithoutUsb2DetachBroadcast() {
        saveChannel(5658, 'R')
        launch()
        fake.switchResults += "requested"
        val old = adapter()
        plug(old)
        settle()
        assertEquals(State.SWITCHING, link.state)
        unplug(old, broadcast = false)
        plug(adapter(), broadcast = false)
        link.onAttachedIntent()
        settle()
        assertEquals(State.RUNNING, link.state)
        advance(1100)
        assertEquals(1, fake.count("open"))
        assertEquals(1, fake.count("watch"))
    }

    @Test
    fun reusedAddressAfterEmptySwitchPollIsNotADuplicateAttach() {
        saveChannel(5658, 'R')
        fake.switchResults += "requested"
        val old = adapter()
        plug(old, broadcast = false)
        launch()
        assertEquals(State.SWITCHING, link.state)

        unplug(old, broadcast = false)
        advance(1100) // Only the switch watch saw the adapter leave.
        val back = AppHarness.newUsbDevice(old.deviceName, old.vendorId, old.productId)
        plug(back, permission = false)
        assertEquals(State.PERMISSION, link.state)
        link.onAttachedIntent()
        assertEquals(1, permissionRequests.size)
        answerPermission(true)
        advance(1100)
        assertEquals(State.RUNNING, link.state)
        assertEquals(1, fake.count("open"))
        assertEquals(1, fake.count("watch"))
    }

    @Test
    fun lateAttachAndOneEmptyInventoryReadDoNotInterruptWatching() {
        saveChannel(5658, 'R')
        val device = adapter()
        plug(device, broadcast = false)
        launch()
        assertEquals(State.RUNNING, link.state)

        // QuestActivity forwards the attach intent and makes the next poll check USB.
        link.onAttachedIntent()
        var reads = 0
        link.reconcileDevices { if (++reads == 1) emptyMap() else usb.deviceList }
        settle()
        assertEquals(2, reads)
        assertEquals(State.RUNNING, link.state)
        assertEquals(1, fake.count("open"))
        assertEquals(1, fake.count("watch"))
        assertEquals(0, fake.count("close"))

        unplug(device)
        assertEquals(State.NO_ADAPTER, link.state)
        settle()
        assertEquals(1, fake.count("close"))
    }

    @Test
    fun oneMissingReceiverReadWithAnotherDevicePresentKeepsRecording() {
        saveChannel(5658, 'R')
        Settings(app).autoRecord = true
        val receiver = adapter()
        plug(receiver, broadcast = false)
        plug(adapter(0x1234, 0x5678), broadcast = false)
        fake.locked = true
        launch()
        advance(1600)
        assertNotNull(fake.clipDone)

        var reads = 0
        link.reconcileDevices {
            if (++reads == 1) usb.deviceList - receiver.deviceName else usb.deviceList
        }
        settle()
        assertEquals(2, reads)
        assertEquals(State.RUNNING, link.state)
        assertFalse(fake.clipStopped)
        assertEquals(0, fake.count("close"))
        assertEquals(1, fake.count("open"))
        assertEquals(1, fake.count("watch"))
    }

    @Test
    fun confirmedRemovalWithAnotherDevicePresentClosesOnceInTheSamePoll() {
        saveChannel(5658, 'R')
        val receiver = adapter()
        plug(receiver, broadcast = false)
        plug(adapter(0x1234, 0x5678), broadcast = false)
        launch()
        assertEquals(State.RUNNING, link.state)

        unplug(receiver, broadcast = false)
        var reads = 0
        link.reconcileDevices { reads++; usb.deviceList }
        settle()
        assertEquals(2, reads)
        assertEquals(State.NO_ADAPTER, link.state)
        assertEquals(1, fake.count("close"))
        checkBus()
        assertEquals(1, fake.count("close"))
        assertEquals(1, fake.count("open"))
        assertEquals(1, fake.count("watch"))
    }

    @Test
    fun attachOfDifferentProductAtRunningAddressReplacesTheRadio() {
        val first = adapter()
        plug(first, broadcast = false)
        launch()
        unplug(first, broadcast = false)
        plug(AppHarness.newUsbDevice(first.deviceName, first.vendorId, 0x0116), broadcast = false)
        link.onAttachedIntent()
        checkBus()
        assertEquals(listOf("open", "close", "open"),
            fake.radioCalls().map { it.name }.filter { it == "open" || it == "close" })
        assertEquals(State.RUNNING, link.state)
    }

    @Test
    fun attachAndReplugWithoutBroadcastsRetuneOnceEach() {
        saveChannel(5658, 'R')
        launch()
        val device = adapter(0x0bda, 0xb812)
        plug(device, broadcast = false)
        checkBus()
        assertEquals(State.RUNNING, link.state)
        checkBus()
        assertEquals(1, fake.count("open"))
        unplug(device, broadcast = false)
        checkBus()
        assertEquals(State.NO_ADAPTER, link.state)
        plug(adapter(), broadcast = false)
        checkBus()
        assertEquals(State.RUNNING, link.state)
        assertEquals(1, fake.count("close"))
        assertEquals(2, fake.count("watch"))
    }

    @Test
    fun replacementBetweenPollsReleasesOldConnectionFirst() {
        val first = adapter()
        plug(first, broadcast = false)
        launch()
        unplug(first, broadcast = false)
        plug(adapter(), broadcast = false)
        checkBus()
        assertEquals(listOf("open", "close", "open"),
            fake.radioCalls().map { it.name }.filter { it == "open" || it == "close" })
        assertEquals(State.RUNNING, link.state)
    }

    @Test
    fun obsoletePermissionReplyCannotDenyTheReplacement() {
        launch()
        val first = adapter()
        plug(first, permission = false, broadcast = false)
        checkBus()
        val old = permissionRequests.last().second
        unplug(first, broadcast = false)
        checkBus()
        plug(adapter(), permission = false, broadcast = false)
        checkBus()
        old.send(app, 0, android.content.Intent().putExtra(
            android.hardware.usb.UsbManager.EXTRA_PERMISSION_GRANTED, false))
        settle()
        assertEquals(State.PERMISSION, link.state)
        answerPermission(true)
        assertEquals(State.RUNNING, link.state)
        assertEquals(1, fake.count("open"))
    }

    @Test
    fun differentProductAtPendingAddressGetsItsOwnPermissionRequest() {
        launch()
        val first = adapter(0x2357, 0x0115)
        plug(first, permission = false)
        assertEquals(State.PERMISSION, link.state)
        val old = permissionRequests.single().second
        val oldId = shadowOf(old).savedIntent.identifier

        // No detach broadcast or empty poll before the replacement's attach.
        unplug(first, broadcast = false)
        val replacement = AppHarness.newUsbDevice(first.deviceName, first.vendorId, 0x0116)
        plug(replacement, permission = false)
        assertEquals(2, permissionRequests.size)
        val (device, pending) = permissionRequests.last()
        assertEquals(replacement.productId, device.productId)
        assertNotEquals(oldId, shadowOf(pending).savedIntent.identifier)

        // The old denial may arrive without EXTRA_DEVICE.
        old.send(app, 0, android.content.Intent().putExtra(
            android.hardware.usb.UsbManager.EXTRA_PERMISSION_GRANTED, false))
        settle()
        assertEquals(State.PERMISSION, link.state)
        link.onAttachedIntent()
        checkBus()
        assertEquals(2, permissionRequests.size)
        assertEquals(0, fake.count("open"))
        answerPermission(true)
        assertEquals(State.RUNNING, link.state)
        assertEquals(1, fake.count("open"))
    }

    @Test
    fun oneMissingInventoryReadKeepsThePermissionRequestAndItsAnswer() {
        launch()
        val d = adapter()
        plug(d, permission = false)
        fun incompletePoll() {
            var reads = 0
            link.reconcileDevices { if (++reads == 1) emptyMap() else usb.deviceList }
            checkBus()
            assertEquals(1, permissionRequests.size)
        }
        incompletePoll()
        assertEquals(State.PERMISSION, link.state)
        answerPermission(false)
        incompletePoll()
        assertEquals(State.DENIED, link.state)

        unplug(d, broadcast = false)
        checkBus()
        assertEquals(State.NO_ADAPTER, link.state)
        plug(d, permission = false)
        assertEquals(2, permissionRequests.size)
        answerPermission(true)
        assertEquals(State.RUNNING, link.state)
    }

    @Test
    fun permissionIsNotRepeatedAndGrantCanArriveWithoutCallback() {
        launch()
        val d = adapter()
        plug(d, permission = false, broadcast = false)
        repeat(3) { checkBus() }
        assertEquals(1, permissionRequests.size)
        answerPermission(false)
        checkBus()
        assertEquals(State.DENIED, link.state)
        assertEquals(1, permissionRequests.size)
        plug(d, permission = true, broadcast = false)
        checkBus()
        assertEquals(State.RUNNING, link.state)
    }

    @Test
    fun switchingAndStoppedLinksDoNotStartExtraOpens() {
        fake.switchResults += "requested"
        val first = adapter()
        plug(first, broadcast = false)
        launch()
        unplug(first, broadcast = false)
        checkBus()
        assertEquals(State.SWITCHING, link.state)
        plug(adapter(), broadcast = false)
        checkBus()
        advance(1100)
        assertEquals(State.RUNNING, link.state)
        link.stop()
        checkBus()
        assertEquals(1, fake.count("open"))
    }
}
