package com.fpvdroid.app

import android.hardware.usb.UsbDevice
import com.fpvdroid.app.FakeEngine.Call
import com.fpvdroid.app.UsbLink.State
import org.junit.Assert.assertEquals

/** Start a saved analogue channel through the real receiver link. */
abstract class ReceiverSteps : AppHarness() {
    protected val f2 = 5760e6

    /** F2 saved, adapter plugged in with permission, radio up and watching. */
    protected fun running(): UsbDevice {
        saveChannel(5760, 'F')
        val d = adapter()
        plug(d, broadcast = false)
        launch()
        assertEquals(State.RUNNING, link.state)
        advance(300)
        return d
    }

    protected fun call(name: String, vararg args: Any?) = Call(name, args.toList())
}
