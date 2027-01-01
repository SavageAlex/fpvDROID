package com.fpvdroid.app

import android.app.PendingIntent
import android.content.Intent
import android.os.Bundle
import android.os.SystemClock
import android.widget.Toast

/**
 * On a Meta Quest: the app with nothing but its picture, in VR. It is [MainActivity] in all it does with the adapter
 * (which is opened again when it drops out, and let go of while the headset is off), the channel and the DVR's
 * recording (with a label above the picture while it does); only the picture goes to an [XrScreen], and the menu stays shut. Settings are changed on the panel.
 */
class VrActivity : MainActivity(), XrScreen.Events {
    private var xr: XrScreen? = null

    override val immersive get() = true
    /** The whole picture at its own shape: how large it looks is the VR screen's to say. */
    override val viewWanted get() = ViewOpts(settings.aspect, Settings.FIT, 1f)

    override fun onCreate(savedInstanceState: Bundle?) {
        showing = true
        super.onCreate(savedInstanceState)
        xr = XrScreen(this, engine, settings.vrHeight, settings.maxScreenHz, settings.vrRoom,
            settings.vrRoomLight, this)
        xr?.setAspect(settings.aspect)
    }

    override fun onViewGiven(view: ViewOpts) {
        xr?.setAspect(view.aspect)
    }

    override fun onDestroy() {
        stopXr()
        super.onDestroy()
    }

    private fun stopXr() {
        xr?.stop()
        xr = null
        showing = false
    }

    override fun onXrHeight(deg: Float) {
        settings.vrHeight = deg
    }

    override fun onXrRoom(seen: Boolean) {
        settings.vrRoom = seen
    }

    override fun onXrRoomLight(light: Float) {
        settings.vrRoomLight = light
    }

    override fun onXrRecord() {
        if (recordState == RecordState.Off) toast(getString(R.string.vr_nothing_to_record))
        onRecord()
    }

    private var recordState: RecordState = RecordState.Off
    private var said: String? = null   // above the picture until [saidUntil]
    private var saidUntil = 0L

    /** In VR nothing is seen of Android's own toasts. */
    override fun toast(text: String) {
        said = text
        saidUntil = SystemClock.elapsedRealtime() + SAID_MS
        showLabel()
    }

    override fun onRecordState(state: RecordState) {   // (at each status poll)
        recordState = state
        showLabel()
    }

    private fun showLabel() {
        val now = SystemClock.elapsedRealtime()
        if (now >= saidUntil) said = null
        val state = recordState
        when {
            said != null -> xr?.setLabel(said)
            state is RecordState.Recording -> {
                val s = (now - state.since) / 1000
                xr?.setLabel("REC %d:%02d".format(java.util.Locale.US, s / 60, s % 60), recording = true)
            }
            state is RecordState.Saving -> xr?.setLabel(getString(R.string.record_saving))
            else -> xr?.setLabel(null)
        }
    }

    override fun onXrBack() = leave()

    override fun onLeavePicture() = leave()

    override fun onXrEnded(why: String) {
        if (why.isEmpty()) {   // quit from the headset's menu: not back to the panel
            stopXr()
            finishAndRemoveTask()
            return
        }
        engine.log("vr: ended: $why")
        Toast.makeText(applicationContext, getString(R.string.vr_failed, why), Toast.LENGTH_LONG).show()
        leave()
    }

    /** Back to the panel: the headset's home comes up, and opens it. */
    private fun leave() {
        if (isFinishing) return
        engine.log("vr: back to the panel")
        stopXr()
        handOver()
        val panel = PendingIntent.getActivity(this, 0,
            Intent(this, MainActivity::class.java).setAction(Intent.ACTION_MAIN).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK),
            PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE)
        startActivity(Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_HOME)
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK).putExtra("extra_launch_in_home_pending_intent", panel))
        finishAndRemoveTask()
    }

    companion object {
        private const val SAID_MS = 4000L

        /** The VR screen is up (main thread only): an adapter plugged in then does not bring the panel up over it. */
        var showing = false
            private set
    }
}
