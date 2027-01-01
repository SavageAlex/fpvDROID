// fpvDROID on a Meta Quest (FPVDROID_QUEST): the VR screen (xr/xr_screen.h) as the app has it (XrScreen.kt).
#include <jni.h>
#include <pthread.h>

#include <memory>
#include <string>

#include "log.h"
#include "xr_screen.h"

namespace {

// What Kotlin holds: the VR screen, and the two objects of its that the screen's thread uses.
struct Held {
  jobject self = nullptr, activity = nullptr;  // global references
  std::unique_ptr<kp::XrScreen> screen;
};

}  // namespace

extern "C" {

JNIEXPORT jlong JNICALL Java_com_fpvdroid_app_XrScreen_nativeStart(JNIEnv *env, jobject self, jobject activity,
                                                                   jfloat height_deg, jboolean fastest,
                                                                   jboolean room) {
  JavaVM *vm = nullptr;
  if (env->GetJavaVM(&vm) != JNI_OK) return 0;
  const jclass c = env->GetObjectClass(self);
  const jmethodID surface = env->GetMethodID(c, "onNativeSurface", "(Landroid/view/Surface;II)V");
  const jmethodID refresh = env->GetMethodID(c, "onNativeRefresh", "(F)V");
  const jmethodID height = env->GetMethodID(c, "onNativeHeight", "(F)V");
  const jmethodID room_set = env->GetMethodID(c, "onNativeRoom", "(Z)V");
  const jmethodID back = env->GetMethodID(c, "onNativeBack", "()V");
  const jmethodID ended = env->GetMethodID(c, "onNativeEnded", "(Ljava/lang/String;)V");
  if (!surface || !refresh || !height || !room_set || !back || !ended) return 0;  // (Java has the exception)

  auto held = std::make_unique<Held>();
  held->self = env->NewGlobalRef(self);
  held->activity = env->NewGlobalRef(activity);
  // the screen's thread, once attached to the VM; its calls all come on that one thread
  auto its = std::make_shared<JNIEnv *>(nullptr);
  const jobject to = held->self;
  const auto call = [its, to](jmethodID m, auto... args) {
    JNIEnv *e = *its;
    if (!e) return;
    e->CallVoidMethod(to, m, args...);
    if (e->ExceptionCheck()) {  // into the system's log, and the picture goes on
      e->ExceptionDescribe();
      e->ExceptionClear();
    }
  };
  kp::XrScreenEvents on;
  on.thread = [vm, its](bool begins) {
    if (begins) {
      pthread_setname_np(pthread_self(), "fpv vr");
      if (vm->AttachCurrentThread(its.get(), nullptr) != JNI_OK) *its = nullptr;
    } else {
      *its = nullptr;
      vm->DetachCurrentThread();
    }
  };
  on.surface = [=](jobject s) { call(surface, s, jint{kp::kXrSurfaceWidth}, jint{kp::kXrSurfaceHeight}); };
  on.refresh = [=](float hz) { call(refresh, jdouble{hz}); };  // (a float goes through ... as a double)
  on.height = [=](float deg) { call(height, jdouble{deg}); };
  on.room = [=](bool seen) { call(room_set, jint{seen}); };  // (and a boolean as an int)
  on.back = [=] { call(back); };
  on.ended = [=](const std::string &why) {
    if (JNIEnv *e = *its) {
      const jstring s = e->NewStringUTF(why.c_str());
      call(ended, s);
      e->DeleteLocalRef(s);
    }
  };
  held->screen = std::make_unique<kp::XrScreen>(vm, held->activity,
                                                kp::XrScreenOptions{.height_deg = height_deg, .fastest = fastest != 0, .room = room != 0},
                                                std::move(on));
  return reinterpret_cast<jlong>(held.release());
}

JNIEXPORT void JNICALL Java_com_fpvdroid_app_XrScreen_nativeAspect(JNIEnv *, jobject, jlong handle, jfloat aspect) {
  if (auto *held = reinterpret_cast<Held *>(handle)) held->screen->set_aspect(aspect);
}

// Returns once the session is over and nothing draws on its Surface.
JNIEXPORT void JNICALL Java_com_fpvdroid_app_XrScreen_nativeStop(JNIEnv *env, jobject, jlong handle) {
  const std::unique_ptr<Held> held(reinterpret_cast<Held *>(handle));
  if (!held) return;
  held->screen.reset();
  env->DeleteGlobalRef(held->self);
  env->DeleteGlobalRef(held->activity);
}

}  // extern "C"
