// fpvDROID on a Meta Quest: the picture as a screen in VR. See xr_screen.h.
#include "xr_screen.h"

#include <EGL/egl.h>
#include <GLES3/gl3.h>

#define XR_USE_PLATFORM_ANDROID
#define XR_USE_GRAPHICS_API_OPENGL_ES
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <utility>
#include <vector>

#include "log.h"

namespace kp {

namespace {

constexpr float kDistance = 2.f;      // m: about where a Quest's lenses focus, so that the eyes agree with the picture
constexpr float kDegPerSecond = 25;   // the size, with the stick all the way
constexpr float kLightPerSecond = 0.6f;  // the room's brightness, with the stick all the way
constexpr float kLabelDeg = 3.5f;        // how tall the label looks
constexpr float kLabelAbove = 60;        // a picture taller than this (degrees) has the label in it, not above it
constexpr float kStickDead = 0.4f;    // a stick that is only touched changes nothing
constexpr double kHoldSeconds = 0.8;  // a button has to be held: a controller knocked in flight must not take the picture
constexpr float kDegree = 3.14159265f / 180;

// A button that does its thing once it has been held for kHoldSeconds, and not again until it was let go.
class HeldButton {
public:
  bool update(bool down, double now) {
    if (!down) {
      _since = -1;
      _done = false;
      return false;
    }
    if (_since < 0) _since = now;
    if (_done || now - _since < kHoldSeconds) return false;
    return _done = true;
  }

private:
  double _since = -1;
  bool _done = false;
};

// Where the screen stands when it is let go of the head: straight ahead of where the head looked, upright and level.
XrPosef in_front_of(const XrPosef &head) {
  const XrQuaternionf &q = head.orientation;
  const float fx = -2 * (q.x * q.z + q.w * q.y), fz = -(1 - 2 * (q.x * q.x + q.y * q.y));  // the head's -Z axis
  const float yaw = std::atan2(-fx, -fz);
  XrPosef p{};
  p.orientation = {0, std::sin(yaw / 2), 0, std::cos(yaw / 2)};
  p.position = {head.position.x - kDistance * std::sin(yaw), head.position.y,
                head.position.z - kDistance * std::cos(yaw)};
  return p;
}

class Session {
public:
  Session(JavaVM *vm, jobject activity, const XrScreenOptions &o, const XrScreenEvents &on, const std::atomic<bool> &stop,
          const std::atomic<float> &aspect, XrLabel &label)
      : _vm(vm), _activity(activity), _fastest(o.fastest), _on(on), _stop(stop), _aspect(aspect), _label(label), _room_wanted(o.room),
        _light(std::clamp(o.room_light, kXrRoomLightMin, 1.f)),
        _height(std::clamp(o.height_deg, kXrHeightMin, kXrHeightMax)) {}

  // Until it is told to stop, the headset ends it, or something fails (what, else "").
  std::string run() {
    if (start()) {
      while (!_stop && !_over && _error.empty()) {
        poll_events();
        if (_over || !_error.empty()) break;
        if (_running) frame();
        else std::this_thread::sleep_for(std::chrono::milliseconds(20));  // (the headset is off, or not ready yet)
      }
    }
    finish();
    return _error;
  }

private:
  bool ok(XrResult r, const char *what) {
    if (XR_SUCCEEDED(r)) return true;
    char name[XR_MAX_RESULT_STRING_SIZE] = "";
    if (_instance == XR_NULL_HANDLE || XR_FAILED(xrResultToString(_instance, r, name)))
      std::snprintf(name, sizeof name, "%d", static_cast<int>(r));
    if (_error.empty()) _error = std::string(what) + ": " + name;
    KP_LOGE("vr: %s: %s", what, name);
    return false;
  }
  bool fail(const char *what) {
    if (_error.empty()) _error = what;
    KP_LOGE("vr: %s", what);
    return false;
  }
  // The same for what the picture does without: into the log only.
  void note(XrResult r, const char *what) {
    if (XR_FAILED(r)) KP_LOGW("vr: %s: %d", what, static_cast<int>(r));
  }
  template <typename F>
  F function(const char *name) {
    PFN_xrVoidFunction f = nullptr;
    if (XR_FAILED(xrGetInstanceProcAddr(_instance, name, &f))) return nullptr;
    return reinterpret_cast<F>(f);
  }
  XrPath path(const char *s) {
    XrPath p = XR_NULL_PATH;
    note(xrStringToPath(_instance, s, &p), s);
    return p;
  }

  bool start() {
    return make_instance() && make_egl() && make_session() && make_actions() && make_spaces() && make_surface();
  }

  bool make_instance() {
    const auto init_loader = function<PFN_xrInitializeLoaderKHR>("xrInitializeLoaderKHR");
    if (!init_loader) return fail("OpenXR's loader cannot be started");
    XrLoaderInitInfoAndroidKHR init{XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR};
    init.applicationVM = _vm;
    init.applicationContext = _activity;
    if (!ok(init_loader(reinterpret_cast<const XrLoaderInitInfoBaseHeaderKHR *>(&init)), "starting OpenXR's loader"))
      return false;

    uint32_t n = 0;
    if (!ok(xrEnumerateInstanceExtensionProperties(nullptr, 0, &n, nullptr), "asking for OpenXR's extensions")) return false;
    std::vector<XrExtensionProperties> all(n, {XR_TYPE_EXTENSION_PROPERTIES});
    if (!ok(xrEnumerateInstanceExtensionProperties(nullptr, n, &n, all.data()), "asking for OpenXR's extensions"))
      return false;
    const auto has = [&](const char *name) {
      return std::any_of(all.begin(), all.end(), [&](const auto &e) { return !std::strcmp(e.extensionName, name); });
    };
    std::vector<const char *> use = {XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME, XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME,
                                     XR_KHR_ANDROID_SURFACE_SWAPCHAIN_EXTENSION_NAME};
    for (const char *name : use)
      if (!has(name)) return fail((std::string("this headset's OpenXR has no ") + name).c_str());
    _has_refresh = has(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME);
    _has_room = has(XR_FB_PASSTHROUGH_EXTENSION_NAME);
    if (_has_room) use.push_back(XR_FB_PASSTHROUGH_EXTENSION_NAME);
    _has_perf = has(XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME);
    _has_layout = has(XR_FB_COMPOSITION_LAYER_IMAGE_LAYOUT_EXTENSION_NAME);
    if (_has_layout) use.push_back(XR_FB_COMPOSITION_LAYER_IMAGE_LAYOUT_EXTENSION_NAME);
    else KP_LOGW("vr: no %s: the picture may be upside down", XR_FB_COMPOSITION_LAYER_IMAGE_LAYOUT_EXTENSION_NAME);
    if (_has_refresh) use.push_back(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME);
    if (_has_perf) use.push_back(XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME);

    XrInstanceCreateInfoAndroidKHR android{XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR};
    android.applicationVM = _vm;
    android.applicationActivity = _activity;
    XrInstanceCreateInfo info{XR_TYPE_INSTANCE_CREATE_INFO};
    info.next = &android;
    std::strcpy(info.applicationInfo.applicationName, "fpvDROID");
    info.applicationInfo.applicationVersion = 1;
    info.applicationInfo.apiVersion = XR_API_VERSION_1_0;  // (nothing here needs a later one)
    info.enabledExtensionCount = static_cast<uint32_t>(use.size());
    info.enabledExtensionNames = use.data();
    if (!ok(xrCreateInstance(&info, &_instance), "starting OpenXR")) return false;
    XrInstanceProperties p{XR_TYPE_INSTANCE_PROPERTIES};
    if (XR_SUCCEEDED(xrGetInstanceProperties(_instance, &p))) KP_LOGI("vr: OpenXR runtime %s", p.runtimeName);

    XrSystemGetInfo get{XR_TYPE_SYSTEM_GET_INFO};
    get.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    if (!ok(xrGetSystem(_instance, &get, &_system), "looking for the headset")) return false;
    if (_has_room) {
      XrSystemPassthroughProperties2FB cameras{XR_TYPE_SYSTEM_PASSTHROUGH_PROPERTIES2_FB};
      XrSystemProperties system{XR_TYPE_SYSTEM_PROPERTIES};
      system.next = &cameras;
      _has_room = XR_SUCCEEDED(xrGetSystemProperties(_instance, _system, &system)) &&
                  (cameras.capabilities & XR_PASSTHROUGH_CAPABILITY_BIT_FB);
    }
    if (!_has_room) KP_LOGW("vr: this headset does not show the room");
    return true;
  }

  // OpenXR wants a GL context to go with the session, though nothing is drawn with it.
  bool make_egl() {
    // OpenXR has this asked before a session is made
    const auto requirements = function<PFN_xrGetOpenGLESGraphicsRequirementsKHR>("xrGetOpenGLESGraphicsRequirementsKHR");
    XrGraphicsRequirementsOpenGLESKHR need{XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_ES_KHR};
    if (!requirements) return fail("xrGetOpenGLESGraphicsRequirementsKHR is missing");
    if (!ok(requirements(_instance, _system, &need), "asking for the graphics OpenXR needs")) return false;

    _dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (_dpy == EGL_NO_DISPLAY || !eglInitialize(_dpy, nullptr, nullptr)) {
      _dpy = EGL_NO_DISPLAY;
      return fail("no EGL display");
    }
    const EGLint attr[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
                           EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    EGLint n = 0;
    if (!eglChooseConfig(_dpy, attr, &_cfg, 1, &n) || n < 1) return fail("no EGL config");
    const EGLint ctx[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE}, size[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
    _ctx = eglCreateContext(_dpy, _cfg, EGL_NO_CONTEXT, ctx);
    if (_ctx == EGL_NO_CONTEXT) return fail("no OpenGL ES 3 context");
    _pbuffer = eglCreatePbufferSurface(_dpy, _cfg, size);
    if (_pbuffer == EGL_NO_SURFACE || !eglMakeCurrent(_dpy, _pbuffer, _pbuffer, _ctx))
      return fail("the OpenGL ES context cannot be used");
    return true;
  }

  bool make_session() {
    XrGraphicsBindingOpenGLESAndroidKHR gl{XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR};
    gl.display = _dpy;
    gl.config = _cfg;
    gl.context = _ctx;
    XrSessionCreateInfo info{XR_TYPE_SESSION_CREATE_INFO};
    info.next = &gl;
    info.systemId = _system;
    return ok(xrCreateSession(_instance, &info, &_session), "opening a VR session");
  }

  bool make_actions() {
    XrActionSetCreateInfo set{XR_TYPE_ACTION_SET_CREATE_INFO};
    std::strcpy(set.actionSetName, "screen");
    std::strcpy(set.localizedActionSetName, "Screen");
    if (!ok(xrCreateActionSet(_instance, &set, &_actions), "setting up the controllers")) return false;
    const auto make = [&](XrAction &to, XrActionType type, const char *name, const char *words) {
      XrActionCreateInfo a{XR_TYPE_ACTION_CREATE_INFO};
      a.actionType = type;
      std::strcpy(a.actionName, name);
      std::strcpy(a.localizedActionName, words);
      return ok(xrCreateAction(_actions, &a, &to), "setting up the controllers");
    };
    if (!make(_size, XR_ACTION_TYPE_FLOAT_INPUT, "size", "Size") ||
        !make(_dim, XR_ACTION_TYPE_FLOAT_INPUT, "dim", "Brightness of the room") ||
        !make(_record, XR_ACTION_TYPE_BOOLEAN_INPUT, "capture", "Start or stop recording") ||
        !make(_lock, XR_ACTION_TYPE_BOOLEAN_INPUT, "lock", "Follow the head or stand still") ||
        !make(_see_room, XR_ACTION_TYPE_BOOLEAN_INPUT, "room", "Show or hide the room") ||
        !make(_back, XR_ACTION_TYPE_BOOLEAN_INPUT, "back", "Back to the menu"))
      return false;
    const XrActionSuggestedBinding to[] = {
        {_size, path("/user/hand/left/input/thumbstick/y")}, {_size, path("/user/hand/right/input/thumbstick/y")},
        {_lock, path("/user/hand/left/input/x/click")},      {_lock, path("/user/hand/right/input/a/click")},
        {_back, path("/user/hand/left/input/y/click")},      {_back, path("/user/hand/right/input/b/click")},
        {_see_room, path("/user/hand/left/input/trigger/value")}, {_see_room, path("/user/hand/right/input/trigger/value")},
        {_dim, path("/user/hand/left/input/thumbstick/x")},  {_dim, path("/user/hand/right/input/thumbstick/x")},
        {_record, path("/user/hand/left/input/thumbstick/click")},
        {_record, path("/user/hand/right/input/thumbstick/click")},
    };
    XrInteractionProfileSuggestedBinding s{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
    s.interactionProfile = path("/interaction_profiles/oculus/touch_controller");
    s.suggestedBindings = to;
    s.countSuggestedBindings = static_cast<uint32_t>(std::size(to));
    note(xrSuggestInteractionProfileBindings(_instance, &s), "the controllers' buttons");  // (the picture needs none)
    XrSessionActionSetsAttachInfo attach{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    attach.countActionSets = 1;
    attach.actionSets = &_actions;
    return ok(xrAttachSessionActionSets(_session, &attach), "setting up the controllers");
  }

  bool make_spaces() {
    XrReferenceSpaceCreateInfo s{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    s.poseInReferenceSpace.orientation.w = 1;
    s.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
    if (!ok(xrCreateReferenceSpace(_session, &s, &_head), "following the head")) return false;
    s.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    return ok(xrCreateReferenceSpace(_session, &s, &_room), "following the head");
  }

  bool make_surface() {
    const auto create = function<PFN_xrCreateSwapchainAndroidSurfaceKHR>("xrCreateSwapchainAndroidSurfaceKHR");
    if (!create) return fail("xrCreateSwapchainAndroidSurfaceKHR is missing");
    // The format and the counts have to be 0 here: they are the producer's (our renderer's) to choose. Nor is the Surface
    // made synchronous (XR_FB_android_surface_swapchain_create): a new picture is to take the place of one not shown yet.
    XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    info.usageFlags = XR_SWAPCHAIN_USAGE_SAMPLED_BIT | XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
    info.width = kXrSurfaceWidth;
    info.height = kXrSurfaceHeight;
    if (!ok(create(_session, &info, &_swapchain, &_surface), "making the picture's Surface")) return false;
    return _surface ? true : fail("OpenXR gave no Surface");
  }

  void poll_events() {
    XrEventDataBuffer e{XR_TYPE_EVENT_DATA_BUFFER};
    while (xrPollEvent(_instance, &e) == XR_SUCCESS) {
      if (e.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
        state_changed(reinterpret_cast<const XrEventDataSessionStateChanged &>(e).state);
      } else if (e.type == XR_TYPE_EVENT_DATA_DISPLAY_REFRESH_RATE_CHANGED_FB) {
        _on.refresh(reinterpret_cast<const XrEventDataDisplayRefreshRateChangedFB &>(e).toDisplayRefreshRate);
      } else if (e.type == XR_TYPE_EVENT_DATA_PASSTHROUGH_STATE_CHANGED_FB) {
        const auto flags = reinterpret_cast<const XrEventDataPassthroughStateChangedFB &>(e).flags;
        KP_LOGW("vr: the room's state changed: %x", static_cast<unsigned>(flags));
        if (flags & XR_PASSTHROUGH_STATE_CHANGED_NON_RECOVERABLE_ERROR_BIT_FB) _has_room = false;
        // (made again by the next frame, if it can be)
        if (flags & (XR_PASSTHROUGH_STATE_CHANGED_NON_RECOVERABLE_ERROR_BIT_FB |
                     XR_PASSTHROUGH_STATE_CHANGED_REINIT_REQUIRED_BIT_FB))
          drop_room();
      } else if (e.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) {
        fail("the headset's OpenXR is going away");
      }
      if (_over || !_error.empty()) return;
      e = {XR_TYPE_EVENT_DATA_BUFFER};
    }
  }

  void state_changed(XrSessionState to) {
    KP_LOGI("vr: session state %d", static_cast<int>(to));
    _focused = to == XR_SESSION_STATE_FOCUSED;
    switch (to) {
      case XR_SESSION_STATE_READY: {
        XrSessionBeginInfo b{XR_TYPE_SESSION_BEGIN_INFO};
        b.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        if (!ok(xrBeginSession(_session, &b), "beginning the VR session")) return;
        _running = true;
        ask_for_speed();
        give_surface(true);
        break;
      }
      case XR_SESSION_STATE_STOPPING:  // the headset is taken off, or another app comes up
        give_surface(false);           // (nothing may draw on it once the session has ended)
        _running = false;
        ok(xrEndSession(_session), "ending the VR session");
        break;
      case XR_SESSION_STATE_EXITING:
        _over = true;
        break;
      case XR_SESSION_STATE_LOSS_PENDING:
        fail("the headset ended the VR session");
        break;
      default:
        break;
    }
  }

  void give_surface(bool on) {
    if (on == _given) return;
    _given = on;
    _on.surface(on ? _surface : nullptr);
  }

  // The processor kept fast (the decoder is most of the work, and the headset clocks down an app that draws little), and
  // the display at its fastest rate. The system may refuse either.
  void ask_for_speed() {
    if (_has_perf) {
      if (const auto set = function<PFN_xrPerfSettingsSetPerformanceLevelEXT>("xrPerfSettingsSetPerformanceLevelEXT")) {
        note(set(_session, XR_PERF_SETTINGS_DOMAIN_CPU_EXT, XR_PERF_SETTINGS_LEVEL_SUSTAINED_HIGH_EXT), "a fast processor");
        note(set(_session, XR_PERF_SETTINGS_DOMAIN_GPU_EXT, XR_PERF_SETTINGS_LEVEL_SUSTAINED_LOW_EXT), "a cool GPU");
      }
    }
    if (!_has_refresh) return;
    const auto list = function<PFN_xrEnumerateDisplayRefreshRatesFB>("xrEnumerateDisplayRefreshRatesFB");
    const auto ask = function<PFN_xrRequestDisplayRefreshRateFB>("xrRequestDisplayRefreshRateFB");
    const auto get = function<PFN_xrGetDisplayRefreshRateFB>("xrGetDisplayRefreshRateFB");
    uint32_t n = 0;
    if (_fastest && list && ask && XR_SUCCEEDED(list(_session, 0, &n, nullptr)) && n > 0) {
      std::vector<float> hz(n);
      if (XR_SUCCEEDED(list(_session, n, &n, hz.data())) && n > 0) {
        const float most = *std::max_element(hz.begin(), hz.begin() + n);
        KP_LOGI("vr: asking for %.0f Hz", most);
        note(ask(_session, most), "the fastest refresh rate");
      }
    }
    float now = 0;
    if (get && XR_SUCCEEDED(get(_session, &now)) && now > 0) _on.refresh(now);
  }

  // The room behind the picture, on or off as wanted. Paused while off, so that the cameras cost nothing. Where anything of
  // it fails it is black instead: the picture goes on.
  void show_room() {
    const bool on = _room_wanted && _has_room;
    if (on == _room_on) return;
    if (on && _cameras == XR_NULL_HANDLE) {
      const auto make = function<PFN_xrCreatePassthroughFB>("xrCreatePassthroughFB");
      const auto make_layer = function<PFN_xrCreatePassthroughLayerFB>("xrCreatePassthroughLayerFB");
      XrPassthroughCreateInfoFB c{XR_TYPE_PASSTHROUGH_CREATE_INFO_FB};
      c.flags = XR_PASSTHROUGH_IS_RUNNING_AT_CREATION_BIT_FB;
      if (!make || !make_layer || !room_ok(make(_session, &c, &_cameras), "the cameras")) return give_up_room();
      XrPassthroughLayerCreateInfoFB l{XR_TYPE_PASSTHROUGH_LAYER_CREATE_INFO_FB};
      l.passthrough = _cameras;
      l.flags = XR_PASSTHROUGH_IS_RUNNING_AT_CREATION_BIT_FB;
      l.purpose = XR_PASSTHROUGH_LAYER_PURPOSE_RECONSTRUCTION_FB;
      if (!room_ok(make_layer(_session, &l, &_room_layer), "the room's layer")) return give_up_room();
    } else if (on) {
      const auto start = function<PFN_xrPassthroughStartFB>("xrPassthroughStartFB");
      const auto resume = function<PFN_xrPassthroughLayerResumeFB>("xrPassthroughLayerResumeFB");
      if (!start || !resume || !room_ok(start(_cameras), "starting the cameras") ||
          !room_ok(resume(_room_layer), "showing the room"))
        return give_up_room();
    } else {
      const auto pause = function<PFN_xrPassthroughPauseFB>("xrPassthroughPauseFB");
      const auto pause_layer = function<PFN_xrPassthroughLayerPauseFB>("xrPassthroughLayerPauseFB");
      if (pause_layer) note(pause_layer(_room_layer), "hiding the room");
      if (pause) note(pause(_cameras), "pausing the cameras");
    }
    _room_on = on;
    _light_set = -1;
    KP_LOGI("vr: the room is %s", on ? "seen" : "hidden");
  }
  // How bright the room is: its layer shines through that much, over the black behind it.
  void light_room() {
    if (!_room_on || _light == _light_set) return;
    _light_set = _light;
    XrPassthroughStyleFB style{XR_TYPE_PASSTHROUGH_STYLE_FB};
    style.textureOpacityFactor = _light;
    if (const auto set = function<PFN_xrPassthroughLayerSetStyleFB>("xrPassthroughLayerSetStyleFB"))
      note(set(_room_layer, &style), "the room's brightness");
  }

  // The label, where another has been set, into the next image of its swapchain. Where that fails there is none.
  void take_label() {
    std::vector<uint8_t> rgba;
    {
      std::lock_guard<std::mutex> l(_label.m);
      if (!std::exchange(_label.changed, false)) return;
      rgba = _label.rgba;
    }
    _label_up = false;
    if (rgba.empty() || _label_failed) return;
    _label_up = draw_label(rgba);
    if (!_label_up) {
      _label_failed = true;
      KP_LOGW("vr: no label above the picture");
    }
  }
  bool draw_label(const std::vector<uint8_t> &rgba) {
    if (_label_chain == XR_NULL_HANDLE && !make_label()) return false;
    uint32_t i = 0;
    XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
    wait.timeout = XR_INFINITE_DURATION;
    if (!room_ok(xrAcquireSwapchainImage(_label_chain, nullptr, &i), "the label's image") ||
        !room_ok(xrWaitSwapchainImage(_label_chain, &wait), "the label's image"))
      return false;
    glBindTexture(GL_TEXTURE_2D, _label_images[i].image);
    // OpenGL ES has the bottom row first
    constexpr size_t kRow = static_cast<size_t>(kXrLabelWidth) * 4;
    std::vector<uint8_t> up(rgba.size());
    for (int y = 0; y < kXrLabelHeight; y++)
      std::memcpy(&up[y * kRow], &rgba[(kXrLabelHeight - 1 - y) * kRow], kRow);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, kXrLabelWidth, kXrLabelHeight, GL_RGBA, GL_UNSIGNED_BYTE, up.data());
    glBindTexture(GL_TEXTURE_2D, 0);
    return room_ok(xrReleaseSwapchainImage(_label_chain, nullptr), "the label's image");
  }
  bool make_label() {
    uint32_t n = 0;
    if (!room_ok(xrEnumerateSwapchainFormats(_session, 0, &n, nullptr), "the label's format")) return false;
    std::vector<int64_t> formats(n);
    if (!room_ok(xrEnumerateSwapchainFormats(_session, n, &n, formats.data()), "the label's format")) return false;
    const auto can = [&](int64_t f) { return std::find(formats.begin(), formats.end(), f) != formats.end(); };
    XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    info.usageFlags = XR_SWAPCHAIN_USAGE_SAMPLED_BIT | XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT |
                      XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT;
    info.format = can(GL_SRGB8_ALPHA8) ? GL_SRGB8_ALPHA8 : GL_RGBA8;
    info.width = kXrLabelWidth;
    info.height = kXrLabelHeight;
    info.sampleCount = info.faceCount = info.arraySize = info.mipCount = 1;
    if (!room_ok(xrCreateSwapchain(_session, &info, &_label_chain), "the label's images")) return false;
    if (!room_ok(xrEnumerateSwapchainImages(_label_chain, 0, &n, nullptr), "the label's images")) return false;
    _label_images.assign(n, {XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR});
    return room_ok(xrEnumerateSwapchainImages(_label_chain, n, &n,
                                              reinterpret_cast<XrSwapchainImageBaseHeader *>(_label_images.data())),
                   "the label's images");
  }

  bool room_ok(XrResult r, const char *what) {
    note(r, what);
    return XR_SUCCEEDED(r);
  }
  void give_up_room() {
    KP_LOGW("vr: the room cannot be shown");
    _has_room = false;
    drop_room();
  }
  void drop_room() {
    if (_room_layer != XR_NULL_HANDLE)
      if (const auto f = function<PFN_xrDestroyPassthroughLayerFB>("xrDestroyPassthroughLayerFB")) f(_room_layer);
    if (_cameras != XR_NULL_HANDLE)
      if (const auto f = function<PFN_xrDestroyPassthroughFB>("xrDestroyPassthroughFB")) f(_cameras);
    _room_layer = XR_NULL_HANDLE;
    _cameras = XR_NULL_HANDLE;
    _room_on = false;
  }

  void frame() {
    XrFrameState t{XR_TYPE_FRAME_STATE};
    if (!ok(xrWaitFrame(_session, nullptr, &t), "waiting for the next frame")) return;
    if (!ok(xrBeginFrame(_session, nullptr), "beginning a frame")) return;
    const double now = static_cast<double>(t.predictedDisplayTime) * 1e-9;
    const float dt = _last_t > 0 ? std::clamp(static_cast<float>(now - _last_t), 0.f, 0.1f) : 0.f;
    _last_t = now;
    buttons(now, dt, t.predictedDisplayTime);
    show_room();
    light_room();
    take_label();

    XrCompositionLayerQuad quad{XR_TYPE_COMPOSITION_LAYER_QUAD};
    // A Surface's buffers have their top row first, and with OpenGL ES the compositor takes a layer's first row for the
    // bottom one: without this the picture is upside down.
    XrCompositionLayerImageLayoutFB layout{XR_TYPE_COMPOSITION_LAYER_IMAGE_LAYOUT_FB};
    layout.flags = XR_COMPOSITION_LAYER_IMAGE_LAYOUT_VERTICAL_FLIP_BIT_FB;
    if (_has_layout) quad.next = &layout;
    quad.space = _follows ? _head : _room;
    quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
    quad.subImage.swapchain = _swapchain;
    // the part of the Surface the picture is on, without the black bars beside a 4:3 one
    const int w = std::clamp(static_cast<int>(std::lround(kXrSurfaceHeight * _aspect.load())), 1, kXrSurfaceWidth);
    quad.subImage.imageRect.offset = {(kXrSurfaceWidth - w) / 2, 0};
    quad.subImage.imageRect.extent = {w, kXrSurfaceHeight};
    quad.pose = _placed;
    if (_follows) quad.pose = {{0, 0, 0, 1}, {0, 0, -kDistance}};
    quad.size.height = 2 * kDistance * std::tan(_height * kDegree / 2);
    quad.size.width = quad.size.height * static_cast<float>(w) / kXrSurfaceHeight;

    XrCompositionLayerPassthroughFB room{XR_TYPE_COMPOSITION_LAYER_PASSTHROUGH_FB};
    room.flags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
    room.layerHandle = _room_layer;
    XrCompositionLayerQuad label{XR_TYPE_COMPOSITION_LAYER_QUAD};
    label.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
    label.space = quad.space;
    label.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
    label.subImage.swapchain = _label_chain;
    label.subImage.imageRect.extent = {kXrLabelWidth, kXrLabelHeight};
    label.size.height = 2 * kDistance * std::tan(kLabelDeg * kDegree / 2);
    label.size.width = label.size.height * kXrLabelWidth / kXrLabelHeight;
    label.pose = quad.pose;  // (upright, so that up is up)
    label.pose.position.y += quad.size.height / 2 + label.size.height * (_height > kLabelAbove ? -0.7f : 0.7f);

    // from back to front
    const XrCompositionLayerBaseHeader *layers[3];
    uint32_t n = 0;
    if (_room_on) layers[n++] = reinterpret_cast<const XrCompositionLayerBaseHeader *>(&room);
    layers[n++] = reinterpret_cast<const XrCompositionLayerBaseHeader *>(&quad);
    if (_label_up) layers[n++] = reinterpret_cast<const XrCompositionLayerBaseHeader *>(&label);
    XrFrameEndInfo end{XR_TYPE_FRAME_END_INFO};
    end.displayTime = t.predictedDisplayTime;
    end.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;  // (with the room too: it is a layer)
    end.layerCount = t.shouldRender ? n : 0;
    end.layers = layers;
    ok(xrEndFrame(_session, &end), "showing a frame");
  }

  bool pressed(XrAction a) {
    XrActionStateGetInfo g{XR_TYPE_ACTION_STATE_GET_INFO};
    g.action = a;
    XrActionStateBoolean s{XR_TYPE_ACTION_STATE_BOOLEAN};
    return XR_SUCCEEDED(xrGetActionStateBoolean(_session, &g, &s)) && s.isActive && s.currentState;
  }

  float stick_at(XrAction a) {
    XrActionStateGetInfo g{XR_TYPE_ACTION_STATE_GET_INFO};
    g.action = a;
    XrActionStateFloat f{XR_TYPE_ACTION_STATE_FLOAT};
    return XR_SUCCEEDED(xrGetActionStateFloat(_session, &g, &f)) && f.isActive ? f.currentState : 0;
  }

  void buttons(double now, float dt, XrTime at) {
    float stick = 0, side = 0;
    bool lock = false, back = false, room = false, record = false;
    if (_focused) {
      const XrActiveActionSet active{_actions, XR_NULL_PATH};
      XrActionsSyncInfo sync{XR_TYPE_ACTIONS_SYNC_INFO};
      sync.countActiveActionSets = 1;
      sync.activeActionSets = &active;
      if (xrSyncActions(_session, &sync) == XR_SUCCESS) {
        stick = stick_at(_size);
        side = stick_at(_dim);
        record = pressed(_record);
        lock = pressed(_lock);
        back = pressed(_back);
        room = pressed(_see_room);
      }
    }
    // one thing at a time: what the stick is pushed along most, and neither while it is pressed
    (std::abs(stick) >= std::abs(side) ? side : stick) = 0;
    if (record) stick = side = 0;
    if (std::abs(stick) > kStickDead) {
      _height = std::clamp(_height + stick * kDegPerSecond * dt, kXrHeightMin, kXrHeightMax);
      _resized = true;
    } else if (std::exchange(_resized, false)) {
      _on.height(_height);
    }
    if (std::abs(side) > kStickDead && _room_on) {
      _light = std::clamp(_light + side * kLightPerSecond * dt, kXrRoomLightMin, 1.f);
      _relit = true;
    } else if (std::exchange(_relit, false)) {
      _on.room_light(_light);
    }
    if (_record_held.update(record, now)) _on.record();
    if (_lock_held.update(lock, now)) {
      XrSpaceLocation head{XR_TYPE_SPACE_LOCATION};
      constexpr XrSpaceLocationFlags kKnown = XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT;
      if (!_follows) {
        _follows = true;
      } else if (XR_SUCCEEDED(xrLocateSpace(_head, _room, at, &head)) && (head.locationFlags & kKnown) == kKnown) {
        _placed = in_front_of(head.pose);
        _follows = false;
      }
    }
    if (_room_held.update(room, now) && _has_room) {
      _room_wanted = !_room_wanted;
      _on.room(_room_wanted);
    }
    if (_back_held.update(back, now)) _on.back();
  }

  void finish() {
    give_surface(false);
    drop_room();
    if (_label_chain != XR_NULL_HANDLE) xrDestroySwapchain(_label_chain);
    if (_swapchain != XR_NULL_HANDLE) xrDestroySwapchain(_swapchain);
    if (_head != XR_NULL_HANDLE) xrDestroySpace(_head);
    if (_room != XR_NULL_HANDLE) xrDestroySpace(_room);
    if (_session != XR_NULL_HANDLE) xrDestroySession(_session);
    if (_actions != XR_NULL_HANDLE) xrDestroyActionSet(_actions);
    if (_instance != XR_NULL_HANDLE) xrDestroyInstance(_instance);
    if (_dpy != EGL_NO_DISPLAY) {
      eglMakeCurrent(_dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
      if (_pbuffer != EGL_NO_SURFACE) eglDestroySurface(_dpy, _pbuffer);
      if (_ctx != EGL_NO_CONTEXT) eglDestroyContext(_dpy, _ctx);
      eglTerminate(_dpy);  // (Android counts these: the picture's own EGL stays up)
    }
    eglReleaseThread();
  }

  JavaVM *const _vm;
  const jobject _activity;
  const bool _fastest;
  const XrScreenEvents &_on;
  const std::atomic<bool> &_stop;
  const std::atomic<float> &_aspect;
  XrLabel &_label;
  std::string _error;
  bool _over = false;     // the headset asked for the end
  bool _running = false;  // between xrBeginSession and xrEndSession
  bool _focused = false;  // the controllers are ours
  bool _has_refresh = false, _has_perf = false, _has_layout = false, _has_room = false;

  XrInstance _instance = XR_NULL_HANDLE;
  XrSystemId _system = XR_NULL_SYSTEM_ID;
  XrSession _session = XR_NULL_HANDLE;
  XrActionSet _actions = XR_NULL_HANDLE;
  XrAction _size = XR_NULL_HANDLE, _lock = XR_NULL_HANDLE, _back = XR_NULL_HANDLE,
           _see_room = XR_NULL_HANDLE, _dim = XR_NULL_HANDLE, _record = XR_NULL_HANDLE;
  XrSpace _head = XR_NULL_HANDLE, _room = XR_NULL_HANDLE;
  XrSwapchain _swapchain = XR_NULL_HANDLE;
  jobject _surface = nullptr;
  bool _given = false;  // the app has the Surface
  EGLDisplay _dpy = EGL_NO_DISPLAY;
  EGLConfig _cfg = nullptr;
  EGLContext _ctx = EGL_NO_CONTEXT;
  EGLSurface _pbuffer = EGL_NO_SURFACE;

  float _height;  // degrees
  bool _resized = false;
  bool _follows = true;  // the screen goes with the head, as in goggles; else it stands at _placed
  XrPosef _placed{{0, 0, 0, 1}, {0, 0, -kDistance}};
  bool _room_wanted, _room_on = false;  // on: its layer runs
  XrPassthroughFB _cameras = XR_NULL_HANDLE;
  XrPassthroughLayerFB _room_layer = XR_NULL_HANDLE;
  float _light, _light_set = -1;  // the room's brightness, and the one its layer has (-1: not told)
  bool _relit = false;
  XrSwapchain _label_chain = XR_NULL_HANDLE;
  std::vector<XrSwapchainImageOpenGLESKHR> _label_images;
  bool _label_up = false, _label_failed = false;
  HeldButton _lock_held, _back_held, _room_held, _record_held;
  double _last_t = 0;
};

}  // namespace

XrScreen::XrScreen(JavaVM *vm, jobject activity, const XrScreenOptions &options, XrScreenEvents events)
    : _th([this, vm, activity, options, on = std::move(events)] {
        on.thread(true);
        const std::string error = Session(vm, activity, options, on, _stop, _aspect, _label).run();
        if (!_stop) on.ended(error);
        on.thread(false);
      }) {}

XrScreen::~XrScreen() {
  _stop = true;
  _th.join();
}

void XrScreen::set_label(const uint8_t *rgba) {
  std::lock_guard<std::mutex> l(_label.m);
  if (rgba) _label.rgba.assign(rgba, rgba + static_cast<size_t>(kXrLabelWidth) * kXrLabelHeight * 4);
  else _label.rgba.clear();
  _label.changed = true;
}

}  // namespace kp
