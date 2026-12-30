#include <atomic>
#include <condition_variable>
#include <dlfcn.h>
#include <jni.h>
#include <mutex>
#include <string>
#include <thread>

#include "core/Config.hpp"
#include "engine/Engine.hpp"
#include "game/Hooks.hpp"
#include "game/Status.hpp"
#include "mod/Menu.hpp"
#include "mod/Platform.hpp"
#include "pl/Input.hpp"
#include "pl/Logger.hpp"
#include "pl/Mod.hpp"
#include "pl/ModMenu.hpp"
#include "pl/memory/Hook.hpp"

namespace livereroll {
namespace {

pl::log::Logger* gLogger = nullptr;

// "de", "pt", "zh-TW": the language of the device, which Minecraft follows by default.
std::string deviceLanguage(JavaVM* vm) {
    JNIEnv* env = nullptr;
    if (!vm) return "en";
    const bool attach = vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) == JNI_EDETACHED;
    if (attach && vm->AttachCurrentThread(&env, nullptr) != JNI_OK) return "en";
    std::string result = "en";
    if (env && env->PushLocalFrame(8) == 0) {
        const auto text = [&](jobject locale, jclass type, const char* name) {
            const auto method = env->GetMethodID(type, name, "()Ljava/lang/String;");
            const auto value = method ? static_cast<jstring>(env->CallObjectMethod(locale, method)) : nullptr;
            std::string out;
            if (value && !env->ExceptionCheck()) {
                if (const char* chars = env->GetStringUTFChars(value, nullptr)) {
                    out = chars;
                    env->ReleaseStringUTFChars(value, chars);
                }
            }
            env->ExceptionClear();
            return out;
        };
        const jclass type = env->FindClass("java/util/Locale");
        const jmethodID get = type ? env->GetStaticMethodID(type, "getDefault", "()Ljava/util/Locale;") : nullptr;
        const jobject locale = get ? env->CallStaticObjectMethod(type, get) : nullptr;
        if (locale && !env->ExceptionCheck()) {
            const auto language = text(locale, type, "getLanguage");
            const auto country = text(locale, type, "getCountry");
            const auto script = text(locale, type, "getScript");
            if (!language.empty()) result = language;
            if (language == "zh" && (script == "Hant" || country == "TW" || country == "HK" || country == "MO"))
                result = "zh-TW";
        }
        env->ExceptionClear();
        env->PopLocalFrame(nullptr);
    }
    if (attach) vm->DetachCurrentThread();
    return result;
}

} // namespace

namespace platform {
bool hook(void* target, void* replacement, void** original) {
    return pl::memory::hook(target, replacement, original) == 0;
}
void unhook(void* target, void* replacement) { pl::memory::unhook(target, replacement); }
void log(const std::string& text) {
    if (gLogger) gLogger->info("{}", text);
}
} // namespace platform

class LiveReroll {
public:
    static LiveReroll& instance() {
        static LiveReroll mod;
        return mod;
    }

    bool load(pl::mod::ModContext& context) {
        gLogger = &context.logger();
        mOwner = context.id();
        mConfig.open(context.configDir() / "config.json");

        // Open windows keep callbacks into this library, so it is never unmapped.
        Dl_info self{};
        if (dladdr(reinterpret_cast<const void*>(&menuSchema), &self) && self.dli_fname)
            dlopen(self.dli_fname, RTLD_NOW | RTLD_NODELETE);

        std::string error;
        if (engine::engine().resolve(error)) installHooks(mConfig, deviceLanguage(context.javaVm()), error);
        if (error.empty()) {
            gLogger->info("ready on Minecraft {} (build {})", engine::kGameVersion, engine::kBuildId);
        } else {
            status().fail(error);
            gLogger->error("nothing was changed: {}", error);
        }
        return true; // the menu explains a start-up problem
    }

    bool enable() {
        setHooksActive(true);
        if (!mRegistered) {
            mRegistered = pl::modmenu::ModuleBuilder(kModuleId, "LiveReroll")
                              .description("New enchantments and trades with one tap, in the open window")
                              .modId(mOwner)
                              .defaultEnabled(mConfig.get().enabled)
                              .hideInHudEditor()
                              .onToggle([this](std::string_view, bool on) { change("enabled", on ? "true" : "false"); })
                              .onConfigChanged([this](std::string_view, std::string_view key, std::string_view value) {
                                  change(key, value);
                              })
                              .registerModule();
            if (!mRegistered) gLogger->error("the Mod Menu refused the module {} of {}", kModuleId, mOwner);
        }
        if (!mKeys) {
            mKeys = true;
            pl::input::registerKeyCallback([this](const pl::input::KeyEvent& event) {
                const int key = mConfig.get().hotkey;
                if (key == 0 || event.keyCode != key || !rerollWindowOpen()) return false;
                if (event.isKeyDown && !mHeld.exchange(true)) pressHotkey();
                if (!event.isKeyDown) mHeld.store(false);
                return true;
            });
        }
        showMenu();
        startStatus();
        return true;
    }

    bool disable() {
        stopStatus();
        mConfig.flush();
        setHooksActive(false);
        if (mRegistered) pl::modmenu::unregisterModule(kModuleId);
        mRegistered = false;
        return true;
    }

    bool unload() { return disable(); }

private:
    void change(std::string_view key, std::string_view value) {
        if (key == "enchanting.reset") mConfig.resetPlacement(Screen::Enchanting);
        else if (key == "trading.reset") mConfig.resetPlacement(Screen::Trading);
        else mConfig.set(key, value);
        // The launcher rebuilds the page from these values when the menu opens again. Sliders send
        // many values while they move and must not be rebuilt meanwhile, so they follow later.
        const bool slider = key.ends_with("_x") || key.ends_with("_y") || key.ends_with(".size") || key.ends_with(".cost");
        if (slider) {
            mQuiet.store(3);
        } else {
            mConfig.flush();
            showMenu();
        }
    }

    void showMenu() {
        std::lock_guard lock(mMenuMutex);
        const auto config = mConfig.get();
        auto schema = menuSchema(config, describeStatus(config));
        if (schema == mShown) return;
        pl::modmenu::setConfigSchemaJson(kModuleId, schema);
        mShown = std::move(schema);
    }

    // Keeps the status line current. Half a second is often enough and costs nothing in the game.
    void startStatus() {
        std::lock_guard lock(mThreadMutex);
        if (mThread.joinable()) return;
        mStop = false;
        mThread = std::thread([this] {
            std::unique_lock lock(mThreadMutex);
            while (!mWake.wait_for(lock, std::chrono::milliseconds(500), [this] { return mStop; })) {
                if (mQuiet.load() > 0) {
                    mQuiet.fetch_sub(1);
                    continue;
                }
                lock.unlock();
                mConfig.flush();
                showMenu();
                lock.lock();
            }
        });
    }
    void stopStatus() {
        std::thread finished;
        {
            std::lock_guard lock(mThreadMutex);
            mStop = true;
            finished = std::move(mThread);
        }
        mWake.notify_all();
        if (finished.joinable()) finished.join();
    }

    ConfigStore mConfig;
    std::string mOwner;
    bool mRegistered{}, mKeys{};
    std::atomic<bool> mHeld{};
    std::atomic<int> mQuiet{};
    std::mutex mMenuMutex;
    std::string mShown;
    std::mutex mThreadMutex;
    std::condition_variable mWake;
    std::thread mThread;
    bool mStop{};
};

} // namespace livereroll

PL_REGISTER_MOD(livereroll::LiveReroll, livereroll::LiveReroll::instance())
