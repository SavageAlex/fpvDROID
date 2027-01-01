package com.fpvdroid.app

import android.app.Activity
import android.os.Handler
import android.os.Looper
import android.view.Surface

/**
 * The picture as a screen in VR, through OpenXR (native/xr/xr_screen.h), from when this is made until [stop]: the
 * [engine] draws on a Surface the headset shows as a layer. In the build for a Meta Quest only (gradle -Pquest).
 *
 * On the controllers: the stick makes the screen larger or smaller, A or X held lets it stand still in the room or
 * follow the head again, the trigger held shows or hides the room around it, B or Y held is [Events.onXrBack].
 */
class XrScreen(activity: Activity, private val engine: Engine, heightDeg: Float, fastest: Boolean, room: Boolean,
               private val on: Events) {
    /** All on the main thread, and none after [stop]. */
    interface Events {
        /** The screen was made [deg] degrees tall. */
        fun onXrHeight(deg: Float)
        /** The room was switched: it is [seen] around the picture, or black is. */
        fun onXrRoom(seen: Boolean)
        fun onXrBack()
        /** It ended by itself: the app was quit from the headset's own menu ([why] is ""), or [why] says what failed. */
        fun onXrEnded(why: String)
    }

    private val ui = Handler(Looper.getMainLooper())
    private var stopped = false
    private var handle = nativeStart(activity, heightDeg, fastest, room)   // (last: its thread calls back at once)

    /** The shape of the picture, which the [engine] lays out to fit: the black beside it is left out. Main thread. */
    fun setAspect(aspect: Float) {
        if (!stopped) nativeAspect(handle, aspect)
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
    private fun onNativeBack() = tell { on.onXrBack() }

    @Suppress("unused")
    private fun onNativeEnded(why: String) = tell { on.onXrEnded(why) }

    private external fun nativeStart(activity: Activity, heightDeg: Float, fastest: Boolean, room: Boolean): Long
    private external fun nativeAspect(handle: Long, aspect: Float)
    private external fun nativeStop(handle: Long)
}
