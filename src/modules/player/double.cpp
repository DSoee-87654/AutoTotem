// Double Break and Double Build. Both work only in a world that runs on this device.
// Built on BedrockTools, Copyright (c) 2026 RadiantByte (MIT).
// The server tick pattern comes from LiveReroll, Copyright 2026 TheRealBatu (Apache 2.0).
#include "double.hpp"

#include <bedrocktools/memory/Signatures.hpp>
#include <pl/memory/Signature.hpp>

#include "core/memory/Hooks.hpp"

#include <android/log.h>
#include <atomic>
#include <chrono>

namespace {

std::atomic_bool breakOn = false;
std::atomic_bool buildOn = false;
std::atomic<long long> serverTickAt = 0;

using ServerTickFn = void (*)(void*);
using ProgressFn = float (*)(void*, void*, void*, void*);
ServerTickFn serverTickOriginal = nullptr;
ProgressFn progressOriginal = nullptr;

constexpr const char* ServerTickPattern =
    "? ? ? ? FD ? ? A9 ? ? ? ? F8 ? ? A9 F6 ? ? A9 F4 ? ? A9 ? ? ? ? 58 D0 3B D5 F3 03 00 AA "
    "00 20 00 91 08 17 40 F9 A8 83 1F F8";

long long nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

// A server player ticks inside this process only when the world runs on this device.
bool ownWorld() {
    const auto at = serverTickAt.load();
    return at != 0 && nowMs() - at < 2000;
}

void serverTickDetour(void* player) {
    serverTickAt = nowMs();
    serverTickOriginal(player);
}

float progressDetour(void* a, void* b, void* c, void* d) {
    const float progress = progressOriginal(a, b, c, d);
    return breakOn && ownWorld() ? progress * 2.0f : progress;
}

void installHooks() {
    static bool done = false;
    if (done) return;
    done = true;
    using namespace bedrocktools;
    const auto tick = pl::memory::resolveSignature(ServerTickPattern, "libminecraftpe.so");
    const auto progress = memory::resolve(memory::SignatureId::GetDestroyProgress);
    const bool tickHooked = tick && hooks::install(reinterpret_cast<void*>(tick),
        reinterpret_cast<void*>(serverTickDetour), reinterpret_cast<void**>(&serverTickOriginal));
    const bool progressHooked = progress && hooks::install(reinterpret_cast<void*>(progress),
        reinterpret_cast<void*>(progressDetour), reinterpret_cast<void**>(&progressOriginal));
    __android_log_print(ANDROID_LOG_INFO, "Double", "server tick %d, break progress %d",
                        tickHooked, progressHooked);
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
