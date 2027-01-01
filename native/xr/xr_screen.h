// fpvDROID on a Meta Quest (FPVDROID_QUEST): the picture as a screen in VR, through OpenXR.
//
// Nothing is drawn here. OpenXR makes an Android Surface whose newest buffer the headset's compositor shows on a flat
// layer (XR_KHR_android_surface_swapchain); the app's own screen (render/screen.h) draws on that Surface as it does on a
// phone's, and the frame loop here only says, once a refresh, where the layer is. So the picture goes from the decoder to
// the compositor without waiting for a VR frame of ours.
//
// No JNI calls in here: the Surface is passed on as it came (jni/xr_jni.cpp hands it to the app).
#pragma once
#include <jni.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace kp {

struct XrScreenOptions {
  float height_deg = 40;  // how tall the 16:9 screen looks, in degrees (kXrHeightMin..kXrHeightMax)
  bool fastest = true;    // the headset is asked for its highest refresh rate
  bool room = false;      // the room is seen around the picture, through the headset's cameras; else black
  float room_light = 1;   // how bright the room is (kXrRoomLightMin..1)
};
inline constexpr float kXrHeightMin = 20, kXrHeightMax = 75;
inline constexpr float kXrRoomLightMin = 0.05f;
// The label above the picture, in pixels (XrScreen::set_label).
inline constexpr int kXrLabelWidth = 768, kXrLabelHeight = 96;
// The Surface: 16:9, as HDZero's largest picture is; a 4:3 one stands between black bars, which are left out of
// the layer (XrScreen::set_aspect).
inline constexpr int kXrSurfaceWidth = 1920, kXrSurfaceHeight = 1080;

// All of these are called on the XrScreen's own thread.
struct XrScreenEvents {
  std::function<void(bool)> thread;      // it begins (true: attach it to the VM) and ends (false)
  std::function<void(jobject)> surface;  // the Surface to draw on; nullptr: none any more, and nothing may draw on the
                                         // last one once this returns
  std::function<void(float)> refresh;    // the headset's refresh rate (Hz)
  std::function<void(float)> height;     // the size was changed with the stick (to be kept)
  std::function<void(bool)> room;        // the room was switched on or off with the trigger (to be kept)
  std::function<void(float)> room_light; // the room was made brighter or darker with the stick (to be kept)
  std::function<void()> record;          // the stick was held down: start or stop recording
  std::function<void()> back;            // B or Y was held: back to the menu
  // It ended by itself: "" when the headset asked for it (the app was quit), else what went wrong. Not after ~XrScreen.
  std::function<void(const std::string &)> ended;
};

// The label as it was last set, for the session's thread to take up.
struct XrLabel {
  std::mutex m;
  std::vector<uint8_t> rgba;  // empty: none
  bool changed = false;
};

// One VR session, from its making to its end, on a thread of its own.
class XrScreen {
public:
  // vm, activity (a global reference, kept until this is gone): for OpenXR's loader.
  XrScreen(JavaVM *vm, jobject activity, const XrScreenOptions &options, XrScreenEvents events);
  // Ends the session and waits for that. Not from one of the events.
  ~XrScreen();
  // The shape of the picture on the Surface, where it is laid out to fit (16:9 until this says otherwise). Any thread.
  void set_aspect(float aspect) { _aspect = aspect; }
  // What stands above the picture: kXrLabelWidth x kXrLabelHeight pixels, RGBA with the colours multiplied by the alpha, the
  // top row first; nullptr: nothing. Any thread.
  void set_label(const uint8_t *rgba);
  XrScreen(const XrScreen &) = delete;
  XrScreen &operator=(const XrScreen &) = delete;

private:
  std::atomic<bool> _stop{false};
  std::atomic<float> _aspect{16.f / 9};
  XrLabel _label;
  std::thread _th;
};

}  // namespace kp
