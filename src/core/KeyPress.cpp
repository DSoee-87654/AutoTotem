#include "KeyPress.hpp"

#include <android/log.h>
#include <atomic>
#include <thread>

namespace keypress {
namespace {

JavaVM* javaVm = nullptr;
std::atomic_bool busy{false};
std::atomic_bool refused{false};

// Instrumentation may send keys to the app's own window, but not from the app's main thread,
// so each press runs on its own short-lived thread.
void send(int key) {
    JNIEnv* env = nullptr;
    bool ok = false;
    if (javaVm->AttachCurrentThread(&env, nullptr) == JNI_OK) {
        jclass type = env->FindClass("android/app/Instrumentation");
        jmethodID create = type ? env->GetMethodID(type, "<init>", "()V") : nullptr;
        jmethodID tap = type ? env->GetMethodID(type, "sendKeyDownUpSync", "(I)V") : nullptr;
        jobject instrumentation = create && tap ? env->NewObject(type, create) : nullptr;
        if (instrumentation && !env->ExceptionCheck()) {
            env->CallVoidMethod(instrumentation, tap, static_cast<jint>(key));
            ok = !env->ExceptionCheck();
        }
        if (env->ExceptionCheck()) env->ExceptionClear();
        javaVm->DetachCurrentThread();
    }
    refused = !ok;
    if (!ok) __android_log_print(ANDROID_LOG_INFO, "PvpBot", "key %d was not sent", key);
    busy = false;
}

}

void initialize(JavaVM* vm) { javaVm = vm; }

bool press(int androidKeyCode) {
    if (!javaVm || busy.exchange(true)) return false;
    std::thread(send, androidKeyCode).detach();
    return true;
}

bool failed() { return refused; }

}
