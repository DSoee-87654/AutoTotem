#include "Tap.hpp"

#include <android/log.h>
#include <atomic>
#include <chrono>
#include <initializer_list>
#include <thread>
#include <unistd.h>

namespace tap {
namespace {

JavaVM* javaVm = nullptr;
// The launcher's input class, which knows whether the game screen is in front.
jclass launcherInput = nullptr;
jmethodID hudOpen = nullptr;
jmethodID menuOpen = nullptr;
jmethodID pauseOpen = nullptr;
std::atomic_bool working{false};
std::atomic_bool refused{false};
// A tap that Android never answers would hold every later tap back for ever.
std::atomic_llong startedAt{0};
std::atomic_llong allowedMs{0};  // how long the tap on its way may take
std::atomic_uint current{0};  // the tap that is allowed to clear "working"
std::atomic_int hung{0};
constexpr long long HungAfterMs = 1500;
constexpr int MostHung = 20;

long long nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

void finished(unsigned turn) {
    if (turn == current.load()) working = false;
}

// Takes the turn for a new tap, giving up on one that has hung.
bool claim(unsigned& turn, int holdMs) {
    if (working.exchange(true)) {
        if (nowMs() - startedAt.load() < allowedMs.load() || hung.load() >= MostHung) return false;
        ++hung;
        __android_log_print(ANDROID_LOG_INFO, "PvpBot", "a tap hung, carrying on without it");
    }
    startedAt = nowMs();
    allowedMs = holdMs + HungAfterMs;
    turn = ++current;
    return true;
}

constexpr jint ActionDown = 0;
constexpr jint ActionUp = 1;
constexpr jint Touchscreen = 0x00001002;

// Never tap while a menu, chat or inventory is open: the tap would press something there.
bool onGameScreen(JNIEnv* env) {
    if (!launcherInput) return true;
    const bool hud = env->CallStaticBooleanMethod(launcherInput, hudOpen);
    const bool menu = env->CallStaticBooleanMethod(launcherInput, menuOpen);
    const bool pause = env->CallStaticBooleanMethod(launcherInput, pauseOpen);
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        return true;
    }
    return hud && !menu && !pause;
}

// Instrumentation may touch the app's own window, but not from the app's main thread,
// so each tap runs on its own short-lived thread.
// A second touch may follow the first on the same thread; none when its x is negative.
constexpr useconds_t BetweenTaps = 60 * 1000;  // longer than one game tick

void send(float x, float y, int holdMs, unsigned turn, bool anyScreen, float thenX, float thenY) {
    JNIEnv* env = nullptr;
    bool ok = false;
    if (javaVm->AttachCurrentThread(&env, nullptr) == JNI_OK) {
        if (!anyScreen && !onGameScreen(env)) {
            ok = true;
        } else {
            jclass clock = env->FindClass("android/os/SystemClock");
            jclass motion = env->FindClass("android/view/MotionEvent");
            jclass type = env->FindClass("android/app/Instrumentation");
            jmethodID uptime = clock ? env->GetStaticMethodID(clock, "uptimeMillis", "()J") : nullptr;
            jmethodID obtain = motion ? env->GetStaticMethodID(motion, "obtain", "(JJIFFI)Landroid/view/MotionEvent;") : nullptr;
            jmethodID source = motion ? env->GetMethodID(motion, "setSource", "(I)V") : nullptr;
            jmethodID create = type ? env->GetMethodID(type, "<init>", "()V") : nullptr;
            jmethodID sync = type ? env->GetMethodID(type, "sendPointerSync", "(Landroid/view/MotionEvent;)V") : nullptr;
            if (uptime && obtain && source && create && sync && !env->ExceptionCheck()) {
                jobject instrumentation = env->NewObject(type, create);
                for (int touch = 0; touch < (thenX < 0.0f ? 1 : 2); ++touch) {
                if (touch == 1) {
                    if (!ok) break;
                    usleep(BetweenTaps);
                    x = thenX;
                    y = thenY;
                }
                const jlong down = env->CallStaticLongMethod(clock, uptime);
                ok = instrumentation != nullptr;
                for (const jint action : {ActionDown, ActionUp}) {
                    if (!ok) break;
                    if (action == ActionUp) usleep(static_cast<useconds_t>(holdMs) * 1000);
                    const jlong now = env->CallStaticLongMethod(clock, uptime);
                    jobject event = env->CallStaticObjectMethod(motion, obtain, down, now, action,
                        static_cast<jfloat>(x), static_cast<jfloat>(y), static_cast<jint>(0));
                    if (!event || env->ExceptionCheck()) {
                        ok = false;
                        break;
                    }
                    env->CallVoidMethod(event, source, Touchscreen);
                    env->CallVoidMethod(instrumentation, sync, event);
                    ok = !env->ExceptionCheck();
                }
                }
            }
        }
        if (env->ExceptionCheck()) env->ExceptionClear();
        javaVm->DetachCurrentThread();
    }
    refused = !ok;
    if (!ok) __android_log_print(ANDROID_LOG_INFO, "PvpBot", "tap was not sent");
    finished(turn);
}

}

// Called while the mod loads, on a thread that can see the launcher's classes.
void initialize(JavaVM* vm) {
    javaVm = vm;
    JNIEnv* env = nullptr;
    if (!vm || vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK || !env) return;
    jclass found = env->FindClass("org/levimc/launcher/preloader/PreloaderInput");
    if (found) {
        hudOpen = env->GetStaticMethodID(found, "isHudScreenOpen", "()Z");
        menuOpen = hudOpen ? env->GetStaticMethodID(found, "isShowingMenu", "()Z") : nullptr;
        pauseOpen = menuOpen ? env->GetStaticMethodID(found, "isPauseMenuOpen", "()Z") : nullptr;
        if (pauseOpen) launcherInput = static_cast<jclass>(env->NewGlobalRef(found));
    }
    if (env->ExceptionCheck()) env->ExceptionClear();
}

// Asks Android for the size of the whole screen, held sideways.
bool screenSize(int& width, int& height) {
    if (!javaVm) return false;
    JNIEnv* env = nullptr;
    bool attached = false;
    if (javaVm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK || !env) {
        if (javaVm->AttachCurrentThread(&env, nullptr) != JNI_OK) return false;
        attached = true;
    }
    bool ok = false;
    if (env->PushLocalFrame(16) == 0) {
        jclass thread = env->FindClass("android/app/ActivityThread");
        jmethodID current = thread ? env->GetStaticMethodID(thread, "currentApplication", "()Landroid/app/Application;") : nullptr;
        jobject app = current ? env->CallStaticObjectMethod(thread, current) : nullptr;
        jclass context = app && !env->ExceptionCheck() ? env->FindClass("android/content/Context") : nullptr;
        jmethodID service = context ? env->GetMethodID(context, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;") : nullptr;
        jobject displays = service ? env->CallObjectMethod(app, service, env->NewStringUTF("display")) : nullptr;
        jclass manager = displays && !env->ExceptionCheck() ? env->FindClass("android/hardware/display/DisplayManager") : nullptr;
        jmethodID get = manager ? env->GetMethodID(manager, "getDisplay", "(I)Landroid/view/Display;") : nullptr;
        jobject display = get ? env->CallObjectMethod(displays, get, static_cast<jint>(0)) : nullptr;
        jclass displayType = display && !env->ExceptionCheck() ? env->FindClass("android/view/Display") : nullptr;
        jmethodID real = displayType ? env->GetMethodID(displayType, "getRealSize", "(Landroid/graphics/Point;)V") : nullptr;
        jclass point = real ? env->FindClass("android/graphics/Point") : nullptr;
        jmethodID create = point ? env->GetMethodID(point, "<init>", "()V") : nullptr;
        jfieldID x = create ? env->GetFieldID(point, "x", "I") : nullptr;
        jfieldID y = x ? env->GetFieldID(point, "y", "I") : nullptr;
        jobject size = y ? env->NewObject(point, create) : nullptr;
        if (size) env->CallVoidMethod(display, real, size);
        if (size && !env->ExceptionCheck()) {
            const int a = env->GetIntField(size, x), b = env->GetIntField(size, y);
            width = a > b ? a : b;
            height = a > b ? b : a;
            ok = height > 0;
        }
        if (env->ExceptionCheck()) env->ExceptionClear();
        env->PopLocalFrame(nullptr);
    }
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (attached) javaVm->DetachCurrentThread();
    return ok;
}

bool pressThen(float x, float y, float thenX, float thenY, int holdMs) {
    unsigned turn = 0;
    if (!javaVm || !claim(turn, holdMs * 2 + 60)) return false;
    std::thread(send, x, y, holdMs, turn, false, thenX, thenY).detach();
    return true;
}

bool press(float x, float y, int holdMs, bool anyScreen) {
    unsigned turn = 0;
    if (!javaVm || !claim(turn, holdMs)) return false;
    std::thread(send, x, y, holdMs, turn, anyScreen, -1.0f, -1.0f).detach();
    return true;
}

// Not held back by the screen check: it is meant for the screen that is in front.
void sendBack(unsigned turn) {
    JNIEnv* env = nullptr;
    if (javaVm->AttachCurrentThread(&env, nullptr) == JNI_OK) {
        jclass type = env->FindClass("android/app/Instrumentation");
        jmethodID create = type ? env->GetMethodID(type, "<init>", "()V") : nullptr;
        jmethodID key = type ? env->GetMethodID(type, "sendKeyDownUpSync", "(I)V") : nullptr;
        if (create && key && !env->ExceptionCheck()) {
            jobject instrumentation = env->NewObject(type, create);
            if (instrumentation) env->CallVoidMethod(instrumentation, key, static_cast<jint>(4));
        }
        if (env->ExceptionCheck()) env->ExceptionClear();
        javaVm->DetachCurrentThread();
    }
    finished(turn);
}

bool back() {
    unsigned turn = 0;
    if (!javaVm || !claim(turn, 40)) return false;
    std::thread(sendBack, turn).detach();
    return true;
}

bool busy() { return working; }

bool failed() { return refused; }

int stuck() { return hung; }

}
