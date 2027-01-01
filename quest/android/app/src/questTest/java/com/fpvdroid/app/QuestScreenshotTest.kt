package com.fpvdroid.app

import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import org.junit.Assert.assertEquals
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode
import java.io.File

/** The handle and hint in the small compositor layer must agree with the full panel, down to the transparent edges. */
@RunWith(RobolectricTestRunner::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [35])
class QuestScreenshotTest {
    @Test
    fun activationPlaneTilesHaveDistinctCentresAndFadeToClearMargins() {
        val atlas = Bitmap.createBitmap(1536, 512, Bitmap.Config.ARGB_8888)
        atlas.eraseColor(Color.MAGENTA)
        drawActivationPlane(Canvas(atlas))
        for (tile in 0..2) {
            val cx = tile * 512 + 256
            fun alpha(x: Int, y: Int) = Color.alpha(atlas.getPixel(cx + x, 256 + y))

            val centre = atlas.getPixel(cx, 256)
            val r = Color.red(centre)
            val g = Color.green(centre)
            val b = Color.blue(centre)
            check(Color.alpha(centre) in 140..200)
            when (tile) {
                0 -> check(minOf(r, g, b) > 200 && maxOf(r, g, b) - minOf(r, g, b) < 24)
                1 -> check(g > b && b > r + 60)
                2 -> check(r > g && g > b + 60)
            }

            // Sample the first three 10 cm lines on both axes, away from intersections.
            val cell = alpha(12, 12)
            check(cell in 1..50)
            for (p in listOf(25, 51, 76)) {
                check(alpha(p, 12) in (cell + 25)..120)
                check(alpha(12, p) in (cell + 25)..120)
            }
            check(alpha(0, 218) < alpha(0, 90))
            check(alpha(243, 0) in 80..160)
            assertEquals(0, alpha(200, 200))
            for (p in -256..255) {
                assertEquals(0, alpha(-256, p))
                assertEquals(0, alpha(255, p))
                assertEquals(0, alpha(p, -256))
                assertEquals(0, alpha(p, 255))
            }
        }
    }

    @Test
    fun grabHandleTilesMatchTheFullscreenHintAndStayInsideTheirBounds() {
        val panel = QuestPanel()
        val atlas = Bitmap.createBitmap(2048, 224, Bitmap.Config.ARGB_8888)
        val full = Bitmap.createBitmap(1600, 900, Bitmap.Config.ARGB_8888)
        panel.drawHandles(Canvas(atlas))
        panel.draw(Canvas(full), PanelState(), 120f, showHint = true)
        val hint = Bitmap.createBitmap(full, 544, 788, 512, 112)
        check(Color.alpha(hint.getPixel(256, 30)) > 0)
        for ((index, width) in intArrayOf(512, 288, 368, 400).withIndex()) {
            val x = index * 512
            val y = if (index == 0) 112 else 184
            if (index != 0) {
                check(hint.sameAs(Bitmap.createBitmap(atlas, x, 0, 512, 112)))
                for (row in 0 until 224) for (edge in 0 until 8) {
                    assertEquals(0, Color.alpha(atlas.getPixel(x + edge, row)))
                    assertEquals(0, Color.alpha(atlas.getPixel(x + 511 - edge, row)))
                }
            }
            val bar = (0 until 512).filter { Color.alpha(atlas.getPixel(x + it, y)) > 0 }
            assertEquals(width, bar.size)
            assertEquals((512 - width) / 2, bar.first())
            assertEquals(0, Color.alpha(atlas.getPixel(x + 256, y - width / 16 - 1)))
            assertEquals(0, Color.alpha(atlas.getPixel(x + 256, y + width / 16)))
        }
    }

    @Test
    fun migrateForcedVsyncOnceAndKeepUserChoices() {
        val prefs = org.robolectric.RuntimeEnvironment.getApplication().getSharedPreferences("settings", 0)
        prefs.edit().putBoolean("vsync", true).putInt("channel_mhz", 5658).apply()
        val settings = questSettings(prefs)
        assertEquals(false, settings.vsync)
        assertEquals(true, settings.picture.strips)
        assertEquals(5658, settings.channelMhz)
        settings.vsync = true
        assertEquals(false, questSettings(prefs).picture.strips)
        settings.vsync = false
        assertEquals(true, questSettings(prefs).picture.strips)
    }

    @Test
    fun previewAndFullScreenLeaveVideoVisible() {
        val panel = QuestPanel()
        val image = Bitmap.createBitmap(1600, 900, Bitmap.Config.ARGB_8888)
        val canvas = Canvas(image)
        val live = PanelState(menu = true, row = 5, values = listOf(
            "Raceband", "R5   5806", "Analog", "4:3", "Medium", "120 Hz", "Combine", "A"
        ), status = "LOCKED   NTSC", locked = true, recording = RECORDING_DOT,
            message = receiverLine(false, RadioStatus.parse(
                """{"mode":"watch","watch_hz":5806200000,"centre_hz":5810000000}""")),
            snr = "21 dB", fps = "60 fps", action = "Scan")
        panel.draw(canvas, live, 120f, hover = 5)
        val active = image.getPixel(120, 560)
        val idle = image.getPixel(120, 480)
        org.junit.Assert.assertNotEquals(idle, active)
        panel.draw(canvas, live, 120f, hover = -1)
        assertEquals(idle, image.getPixel(120, 560))
        val off = image.getPixel(1495, 832)
        panel.draw(canvas, live.copy(room = RoomView.ON), 120f, hover = 5)
        org.junit.Assert.assertNotEquals(off, image.getPixel(1495, 832))
        assertEquals(0, Color.alpha(image.getPixel(1070, 342)))
        assertEquals(255, Color.alpha(image.getPixel(720, 342)))
        panel.draw(canvas, live.copy(wide = true), 120f)
        assertEquals(0, Color.alpha(image.getPixel(720, 342)))
        panel.draw(canvas, live.copy(room = RoomView.ON), 120f, hover = 5)
        assertEquals(255, Color.alpha(image.getPixel(80, 175)))
        val dir = File(System.getProperty("fpvdroid.shots") ?: "build/menu-shots")
        dir.mkdirs()
        dir.resolve("quest.png").outputStream().use { image.compress(Bitmap.CompressFormat.PNG, 100, it) }
        val red = 0xffff4444.toInt()
        assertEquals(red, image.getPixel(1568, 70))
        val on = image.getPixel(1495, 832)
        panel.draw(canvas, live.copy(requestRoom = true, room = RoomView.RECOVERING), 120f)
        org.junit.Assert.assertNotEquals(on, image.getPixel(1495, 832))
        assertEquals(0, Color.alpha(image.getPixel(1070, 342)))
        dir.resolve("quest-room-recovery.png").outputStream().use { image.compress(Bitmap.CompressFormat.PNG, 100, it) }
        panel.draw(canvas, live.copy(menu = false, recording = ""), 120f)
        assertEquals(0, Color.alpha(image.getPixel(80, 175)))
        assertEquals(0, Color.alpha(image.getPixel(800, 60)))
        for (wide in listOf(false, true)) {
            val x = if (wide) 1568 else 1368
            panel.draw(canvas, PanelState(recording = RECORDING_DOT, wide = wide), 120f)
            assertEquals(red, image.getPixel(x, 32))
            assertEquals(0, Color.alpha(image.getPixel(800, 60)))
            panel.draw(canvas, PanelState(recording = RECORDING_DOT, wide = wide, flight = "R1"), 120f)
            assertEquals(red, if (wide) image.getPixel(x, 32) else image.getPixel(1344, 54))
            panel.draw(canvas, PanelState(recording = "Saving clip", wide = wide), 120f)
            assertEquals(0, Color.alpha(image.getPixel(x, 32)))
            assertEquals(255, Color.alpha(image.getPixel(800, 60)))
        }
        panel.draw(canvas, PanelState(locked = true), 120f, showHint = true)
        org.junit.Assert.assertTrue(Color.alpha(image.getPixel(800, 820)) > 0)
        panel.draw(canvas, PanelState(notice = "Screen centered"), 120f)
        org.junit.Assert.assertTrue(Color.alpha(image.getPixel(800, 820)) > 0)
        panel.draw(canvas, PanelState(reconnecting = true), 120f)
        org.junit.Assert.assertTrue(Color.alpha(image.getPixel(800, 820)) > 0)
        panel.draw(canvas, PanelState(disconnected = true), 120f)
        org.junit.Assert.assertTrue(Color.alpha(image.getPixel(800, 820)) > 0)
        for (state in listOf(PanelState(disconnected = true), PanelState(stalled = true),
                PanelState(reconnecting = true), PanelState(notice = "Screen centered"))) {
            panel.draw(canvas, state, 120f, showHint = state.controlsHintAt(800, 450))
            check(Color.alpha(image.getPixel(800, 740)) > 0)
            check(Color.alpha(image.getPixel(800, 820)) > 0)
            check(Color.alpha(image.getPixel(800, 780)) == 0)
            panel.draw(canvas, state, 120f, showHint = state.controlsHintAt(-1, 450))
            check(Color.alpha(image.getPixel(800, 740)) == 0)
            check(Color.alpha(image.getPixel(800, 820)) > 0)
        }
        assertEquals(0, Color.alpha(image.getPixel(800, 450)))
        panel.draw(canvas, PanelState(), 120f)
        assertEquals(0, Color.alpha(image.getPixel(800, 820)))
    }
}
