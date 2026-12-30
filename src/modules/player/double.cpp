// Double Break and Double Build. Both work only in a world that runs on this device.
// Built on BedrockTools, Copyright (c) 2026 RadiantByte (MIT).
// The server tick pattern comes from LiveReroll, Copyright 2026 TheRealBatu (Apache 2.0).
#include "double.hpp"

#include <bedrocktools/memory/Signatures.hpp>
#include <bedrocktools/events/EventBus.hpp>
#include <pl/ModMenu.hpp>

#include "core/memory/Hooks.hpp"

#include <android/log.h>
#include <atomic>
#include <chrono>
#include <cstring>
#include <elf.h>
#include <link.h>
#include <span>
#include <string>
#include <sys/mman.h>
#include <unistd.h>

namespace {

std::atomic_bool breakOn = false;
std::atomic_bool buildOn = false;
std::atomic<long long> serverTickAt = 0;
constexpr const char* StatusId = "double.bedrocktools.Double Break";

using ServerTickFn = void (*)(void*);
using ProgressFn = float (*)(void*, void*, void*, void*);
ServerTickFn serverTickOriginal = nullptr;
ProgressFn progressOriginal = nullptr;

// Vtable entries of the server player's tick in Minecraft 1.26.71.1, as LiveReroll uses them.
constexpr std::string_view BuildId = "fe42af0577971740c92ff18cd32978ef4287d824";
constexpr std::uintptr_t ServerTickSlots[] = {0x13db6dd0, 0x13dbaa70};


struct Found {
    std::uintptr_t base{};
    std::string id;
    bool named{};
};

std::string readBuildId(const dl_phdr_info& info) {
    for (int i = 0; i < info.dlpi_phnum; ++i) {
        const auto& ph = info.dlpi_phdr[i];
        if (ph.p_type != PT_NOTE) continue;
        const auto* p = reinterpret_cast<const std::uint8_t*>(info.dlpi_addr + ph.p_vaddr);
        const auto* end = p + ph.p_memsz;
        while (p + 12 <= end) {
            std::uint32_t head[3];
            std::memcpy(head, p, sizeof head);
            const auto* name = p + 12;
            const auto* body = name + ((head[0] + 3) & ~3u);
            if (body + head[1] > end) break;
            if (head[2] == NT_GNU_BUILD_ID && head[0] == 4 && std::memcmp(name, "GNU", 4) == 0) {
                std::string id;
                for (std::uint32_t k = 0; k < head[1]; ++k) {
                    id += "0123456789abcdef"[body[k] >> 4];
                    id += "0123456789abcdef"[body[k] & 15];
                }
                return id;
            }
            p = body + ((head[1] + 3) & ~3u);
        }
    }
    return {};
}

int visitModule(dl_phdr_info* info, std::size_t, void* out) {
    const std::string_view name = info->dlpi_name ? info->dlpi_name : "";
    if (!name.ends_with("libminecraftpe.so")) return 0;
    auto& found = *static_cast<Found*>(out);
    found.base = info->dlpi_addr;
    found.id = readBuildId(*info);
    found.named = true;
    return 1;
}

bool writePointer(std::uintptr_t where, void* value) {
    const auto page = static_cast<std::uintptr_t>(sysconf(_SC_PAGESIZE));
    const auto start = where & ~(page - 1);
    if (mprotect(reinterpret_cast<void*>(start), page, PROT_READ | PROT_WRITE) != 0) return false;
    __atomic_store_n(reinterpret_cast<void**>(where), value, __ATOMIC_RELEASE);
    mprotect(reinterpret_cast<void*>(start), page, PROT_READ);
    return true;
}

std::atomic<unsigned> breakCalls = 0;
std::atomic<unsigned> buildCalls = 0;
std::atomic<unsigned> extraBlocks = 0;
int tickSlotsHooked = 0;

long long nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

// A server player ticks inside this process only when the world runs on this device.
bool ownWorld() {
    const auto at = serverTickAt.load();
    return at != 0 && nowMs() - at < 2000;
}

template <int Slot>
struct ServerTick {
    static inline ServerTickFn original = nullptr;
    static void detour(void* player) {
        serverTickAt = nowMs();
        original(player);
    }
    static void install(std::uintptr_t base) {
        const auto where = base + ServerTickSlots[Slot];
        original = *reinterpret_cast<ServerTickFn*>(where);
        if (original && writePointer(where, reinterpret_cast<void*>(&detour))) ++tickSlotsHooked;
    }
};

float progressDetour(void* a, void* b, void* c, void* d) {
    const float progress = progressOriginal(a, b, c, d);
    ++breakCalls;
    return breakOn && ownWorld() ? progress * 2.0f : progress;
}

// A short line on the screen that says which parts the game really calls.
void showStatus() {
    static int ticks = 0;
    if (++ticks % 10 != 0) return;
    if (!breakOn && !buildOn) {
        pl::modmenu::submitDrawCommands(StatusId, {});
        return;
    }
    pl::modmenu::DrawCommand line;
    line.type = pl::modmenu::DrawCommandType::Text;
    line.x = 60.0f;
    line.y = 120.0f;
    line.color = 0xFFFFFF00U;
    line.size = 32.0f;
    line.text = "World " + std::to_string(ownWorld() ? 1 : 0) + " (" + std::to_string(tickSlotsHooked) +
                ")  Break " + std::to_string(breakCalls.load()) + "  Build " +
                std::to_string(buildCalls.load()) + "  Extra " + std::to_string(extraBlocks.load());
    pl::modmenu::submitDrawCommands(StatusId, std::span<const pl::modmenu::DrawCommand>(&line, 1));
}

void installHooks() {
    static bool done = false;
    if (done) return;
    done = true;
    using namespace bedrocktools;
    Found found;
    dl_iterate_phdr(visitModule, &found);
    if (found.named && found.id == BuildId) {
        ServerTick<0>::install(found.base);
        ServerTick<1>::install(found.base);
    }
    const auto progress = memory::resolve(memory::SignatureId::GetDestroyProgress);
    const bool progressHooked = progress && hooks::install(reinterpret_cast<void*>(progress),
        reinterpret_cast<void*>(progressDetour), reinterpret_cast<void**>(&progressOriginal));
    __android_log_print(ANDROID_LOG_INFO, "Double", "server slots %d, break progress %d",
                        tickSlotsHooked, progressHooked);

    events::bus().subscribe<events::LocalPlayerTickEvent>([](auto&) { showStatus(); });
    events::bus().subscribe<events::GameModeActionEvent>([](auto& event) {
        if (event.action == events::GameModeAction::StartBuildBlock) ++buildCalls;
    });
}

}

namespace doubling {

void afterBuild(StartBuildBlockFn original, void* gameMode, const void* position,
                std::uint8_t face, std::uint32_t interactionMode) {
    if (!buildOn || !original || !position || face > 5 || !ownWorld()) return;
    // Faces: down, up, north, south, west, east. The block just placed sits one step along the face.
    static constexpr int Step[6][3] = {{0,-1,0}, {0,1,0}, {0,0,-1}, {0,0,1}, {-1,0,0}, {1,0,0}};
    const auto* clicked = static_cast<const int*>(position);
    const int placed[3] = {clicked[0] + Step[face][0], clicked[1] + Step[face][1], clicked[2] + Step[face][2]};
    ++extraBlocks;
    original(gameMode, placed, face, interactionMode);
}

}

DoubleBreakModule::DoubleBreakModule()
    : Module("Double Break", "Blocks break twice as fast in your own world.") {}

void DoubleBreakModule::onInit() {
    installHooks();
}

void DoubleBreakModule::onEnable() {
    installHooks();
    breakOn = true;
}

void DoubleBreakModule::onDisable() {
    breakOn = false;
}

DoubleBuildModule::DoubleBuildModule()
    : Module("Double Build", "Places two blocks in a line in your own world.") {}

void DoubleBuildModule::onEnable() {
    buildOn = true;
}

void DoubleBuildModule::onDisable() {
    buildOn = false;
}
