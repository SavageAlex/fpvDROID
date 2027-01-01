package com.fpvdroid.app

import android.app.Activity
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.os.Handler
import android.os.Looper
import android.text.TextPaint
import android.text.TextUtils
import android.view.Surface
import java.nio.ByteBuffer

/**
 * The picture as a screen in VR, through OpenXR (native/xr/xr_screen.h), from when this is made until [stop]: the
 * [engine] draws on a Surface the headset shows as a layer. In the build for a Meta Quest only (gradle -Pquest).
 *
 * On the controllers: the stick makes the screen larger or smaller and the room brighter or darker, and held down it is
 * [Events.onXrRecord]; A or X held lets it stand still in the room or
 * follow the head again, the trigger held shows or hides the room around it, B or Y held is [Events.onXrBack].
 */
class XrScreen(activity: Activity, private val engine: Engine, heightDeg: Float, fastest: Boolean, room: Boolean,
               roomLight: Float, private val on: Events) {
    /** All on the main thread, and none after [stop]. */
    interface Events {
        /** The screen was made [deg] degrees tall. */
        fun onXrHeight(deg: Float)
        /** The room was switched: it is [seen] around the picture, or black is. */
        fun onXrRoom(seen: Boolean)
        /** The room was made [light] bright (up to 1). */
        fun onXrRoomLight(light: Float)
        /** Start or stop recording. */
        fun onXrRecord()
        fun onXrBack()
        /** It ended by itself: the app was quit from the headset's own menu ([why] is ""), or [why] says what failed. */
        fun onXrEnded(why: String)
    }

    private val ui = Handler(Looper.getMainLooper())
    private var stopped = false
    private var handle = nativeStart(activity, heightDeg, fastest, room, roomLight)   // (last: its thread calls back at once)

    /** The shape of the picture, which the [engine] lays out to fit: the black beside it is left out. Main thread. */
    fun setAspect(aspect: Float) {
        if (!stopped) nativeAspect(handle, aspect)
    }

    private var label: Pair<String, Boolean>? = null

    /** [text] above the picture, with a red dot before it if [recording]; null: nothing. Main thread. */
    fun setLabel(text: String?, recording: Boolean = false) {
        val to = text?.let { it to recording }
        if (stopped || to == label) return
        label = to
        nativeLabel(handle, text?.let { pixels(it, recording) })
    }

    private fun pixels(text: String, recording: Boolean): ByteBuffer {
        val words = TextPaint(Paint.ANTI_ALIAS_FLAG).apply { color = Color.WHITE; textSize = 52f; isFakeBoldText = true }
        val dot = if (recording) 56f else 0f
        val pad = 32f
        val shown = TextUtils.ellipsize(text, words, LABEL_W - 2 * pad - dot, TextUtils.TruncateAt.END).toString()
        val half = (words.measureText(shown) + dot) / 2 + pad
        val bitmap = Bitmap.createBitmap(LABEL_W, LABEL_H, Bitmap.Config.ARGB_8888)
        val mid = LABEL_H / 2f
        Canvas(bitmap).apply {
            val paint = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = Color.argb(170, 0, 0, 0) }
            drawRoundRect(LABEL_W / 2f - half, 4f, LABEL_W / 2f + half, LABEL_H - 4f, mid, mid, paint)
            val left = LABEL_W / 2f - half + pad
            if (recording) drawCircle(left + 18f, mid, 18f, paint.apply { color = Color.rgb(255, 40, 40) })
            drawText(shown, left + dot, mid - (words.ascent() + words.descent()) / 2, words)
        }
        val to = ByteBuffer.allocateDirect(LABEL_W * LABEL_H * 4)
        bitmap.copyPixelsToBuffer(to)
        bitmap.recycle()
        return to
    }

    /** Ends the VR session. Nothing draws on its Surface once this returns. Main thread. */
    fun stop() {
        if (stopped) return
        stopped = true
        nativeStop(handle)
        handle = 0
    }

    private fun tell(what: () -> Unit) {
        ui.post { if (!stopped) what() }
    }

    // ------------------------------------------------------------------ called by the native side, on its own thread
    @Suppress("unused")
    private fun onNativeSurface(surface: Surface?, width: Int, height: Int) {
        engine.log("vr: ${if (surface != null) "surface $width x $height" else "no surface"}")
        // at once, not on the main thread: with null, nothing may draw on the old one when this returns
        engine.setSizedSurface(surface, width, height)
    }

    @Suppress("unused")
    private fun onNativeRefresh(hz: Float) {
        engine.log("vr: $hz Hz")
        engine.setDisplayRefresh(hz)
    }

    @Suppress("unused")
    private fun onNativeHeight(deg: Float) = tell { on.onXrHeight(deg) }

    @Suppress("unused")
    private fun onNativeRoom(seen: Boolean) = tell { on.onXrRoom(seen) }

    @Suppress("unused")
    private fun onNativeRoomLight(light: Float) = tell { on.onXrRoomLight(light) }

    @Suppress("unused")
    private fun onNativeRecord() = tell { on.onXrRecord() }

    @Suppress("unused")
    private fun onNativeBack() = tell { on.onXrBack() }

    @Suppress("unused")
    private fun onNativeEnded(why: String) = tell { on.onXrEnded(why) }

    private external fun nativeStart(activity: Activity, heightDeg: Float, fastest: Boolean, room: Boolean,
                                     roomLight: Float): Long
    private external fun nativeLabel(handle: Long, pixels: ByteBuffer?)
    private external fun nativeAspect(handle: Long, aspect: Float)
    private external fun nativeStop(handle: Long)

    private companion object {
        // kXrLabelWidth, kXrLabelHeight (native/xr/xr_screen.h)
        const val LABEL_W = 768
        const val LABEL_H = 96
    }
}
