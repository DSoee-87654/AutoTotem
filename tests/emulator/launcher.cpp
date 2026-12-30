// Stand-in for the launcher: the functions the packaged library imports, and the calls it makes to a mod.
#include <cstddef>
#include <functional>
#include <link.h>
#include <string>

#include "pl/Input.hpp"
#include "pl/Mod.hpp"
#include "pl/ModMenu.hpp"
#include "pl/memory/Hook.hpp"

#define TEST extern "C" __attribute__((visibility("default")))
#define LAUNCHER __attribute__((visibility("default")))

TEST int test_hook(void* target, void* detour, void** original);

namespace {
pl::modmenu::ModuleInfo gModule;
std::string gSchema, gRemoved, gText;
pl::input::KeyCallback gKey;
int gSchemas = 0, gUnhooked = 0;
alignas(pl::mod::ModContext) std::byte gContext[sizeof(pl::mod::ModContext)];
} // namespace

namespace pl {
namespace memory {
LAUNCHER int hook(FuncPtr target, FuncPtr detour, FuncPtr* original, HookPriority) {
    return test_hook(target, detour, original);
}
LAUNCHER bool unhook(FuncPtr, FuncPtr) { return ++gUnhooked > 0; }
} // namespace memory
namespace input {
LAUNCHER void registerKeyCallback(KeyCallback callback) { gKey = std::move(callback); }
} // namespace input
namespace modmenu {
LAUNCHER bool registerModule(const ModuleInfo& info) {
    gModule = info; // copies every string and callback, as the launcher does
    return true;
}
LAUNCHER void unregisterModule(std::string_view id) { gRemoved = id; }
LAUNCHER bool setConfigSchemaJson(std::string_view, std::string_view json) {
    gSchema = json;
    ++gSchemas;
    return true;
}
} // namespace modmenu
} // namespace pl

// 0 load, 1 enable, 2 disable, 3 unload, on the library's own registration.
TEST int l_phase(pl::mod::ModRegistration* mod, int phase) {
    auto* const context = reinterpret_cast<pl::mod::ModContext*>(gContext);
    if (phase == 0) {
        pl::mod::ModInfo info;
        info.id = info.displayName = "LiveReroll";
        info.modRootPath = "/data/mods/LiveReroll";
        new (context) pl::mod::ModContext(nullptr, info);
    }
    const pl::mod::LifecycleFunction all[] = {mod->load, mod->enable, mod->disable, mod->unload};
    return all[phase](mod->instance, *context);
}
TEST const char* l_text(int what) {
    const std::string all[] = {gModule.moduleId, gModule.modId, gModule.displayName, gSchema, gRemoved};
    gText = all[what];
    return gText.c_str();
}
TEST int l_count(int what) { return what == 0 ? gSchemas : gUnhooked; }
TEST void l_toggle(int on) { gModule.onToggle(gModule.moduleId, on != 0); }
TEST void l_change(const char* key, const char* value) { gModule.onConfigChanged(gModule.moduleId, key, value); }
TEST int l_key(int code, int down) {
    pl::input::KeyEvent event{};
    event.keyCode = code;
    event.isKeyDown = down != 0;
    return gKey ? gKey(event) : -1;
}

TEST dl_phdr_info test_modules[4] = {};
TEST int dl_iterate_phdr(int (*visit)(dl_phdr_info*, std::size_t, void*), void* data) {
    for (auto& m : test_modules)
        if (m.dlpi_phdr)
            if (const int r = visit(&m, sizeof m, data)) return r;
    return 0;
}
