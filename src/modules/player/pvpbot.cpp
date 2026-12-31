// PvP Bot: fights with the local player's character, only in a world that runs on this device.
// Built on BedrockTools, Copyright (c) 2026 RadiantByte (MIT).
// The server tick pattern comes from LiveReroll, Copyright 2026 TheRealBatu (Apache 2.0).
#include "pvpbot.hpp"
#include "pvpbot_images.hpp"

#include "core/InventoryAccess.hpp"

#include <bedrocktools/memory/Signatures.hpp>
#include <bedrocktools/events/EventBus.hpp>
#include <bedrocktools/events/Events.hpp>
#include <bedrocktools/sdk/input/MoveInput.hpp>
#include <bedrocktools/sdk/world/Actor.hpp>
#include <bedrocktools/sdk/offsets/Inventory.hpp>

#include <pl/ModMenu.hpp>

#include <algorithm>
#include <android/log.h>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <elf.h>
#include <fcntl.h>
#include <iterator>
#include <link.h>
#include <span>
#include <string>
#include <sys/mman.h>
#include <unistd.h>
#include <vector>

namespace {

using namespace bedrocktools;

std::atomic<long long> serverTickAt = 0;
int tickSlotsHooked = 0;

using ServerTickFn = void (*)(void*);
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


using GetActorsFn = std::vector<void*> (*)(const sdk::Level*);
using IsPlayerFn = bool (*)(void*);
using TurnDeltaFn = void (*)(sdk::Player*, sdk::Vec2*);
using AttackFn = bool (*)(void*, void*, bool, const void*);

GetActorsFn getActors = nullptr;
IsPlayerFn isPlayer = nullptr;
TurnDeltaFn turnDelta = nullptr;
AttackFn attack = nullptr;
using CarriedFn = const void* (*)(const void*);
CarriedFn carriedItem = nullptr;
int memoryFile = -1;

constexpr const char* ButtonId = "pvpbot.button";
constexpr const char* MenuId = "pvpbot.bedrocktools.PvP Bot";
constexpr std::uint32_t MobCategory = 2;

enum class Weapon { Hand, Sword, Axe, Mace };
constexpr const char* WeaponNames[] = {"hand", "sword", "axe", "mace"};
constexpr const char* DifficultyNames[] = {"Easy", "Hard", "Impossible"};

struct Level {
    int hitDelay;       // ticks between hits
    float turnStep;     // degrees per tick
    float reach;        // blocks from the eyes to the target's box
};
constexpr Level Levels[] = {{22, 9.0f, 2.6f}, {12, 28.0f, 3.1f}, {10, 180.0f, 3.5f}};
constexpr float SearchRange = 16.0f;

// Game thread state.
void* gameMode = nullptr;
void* gameModeTable = nullptr;
std::ptrdiff_t gameModeOffset = -1;
const void* lastPlayer = nullptr;
const void* lastLevel = nullptr;
std::string aggressor;
int aggressorTicks = 0;
int lastHurt = 0;
int cooldown = 0;
int hits = 0;
int searchWait = 20;
int critWait = 0;
float lastY = 0.0f;
float fallStartY = 0.0f;
bool falling = false;
bool moving = false;
bool jumping = false;
bool wantForward = false;
bool wantJump = false;

// How the view answers to turn input, measured when the bot starts:
// response[0] is yaw and response[1] pitch, per unit of input x and input y.
struct Calibration {
    int axis = 0;
    int attempt = 0;
    int wait = 0;
    bool done = false;
    sdk::Vec2 before{};
    float response[2][2]{};
};
Calibration calibration;
bool switched = false;
int slotState = 0;  // why the slot cannot be changed: 0 fine, 1 unreadable, 3 held item not found, 4 no field
int slotOffset = -1;
// Numbers inside PlayerInventory that have so far always pointed at the item in the hand.
constexpr std::size_t SlotFields = 0x200 / sizeof(int);
bool slotField[SlotFields];
bool slotFieldsReady = false;
unsigned slotsSeen = 0;

// The arguments of an attack made by the player's own hand, repeated for the bot's attacks.
struct HitShape {
    bool known = false;
    bool flag = false;
    int form = 0;  // 0: a plain value, 1: a position, 2: some other object
    std::uintptr_t value = 0;
    alignas(16) unsigned char object[64]{};
};
HitShape hitShape;
bool ownAttack = false;
const void* struck = nullptr;  // last target hit, only ever compared with live actors
int struckTicks = 0;
int damaged = 0;

void forgetPlayer() {
    gameMode = nullptr;
    gameModeTable = nullptr;
    gameModeOffset = -1;
    searchWait = 20;
    aggressor.clear();
    aggressorTicks = 0;
    lastHurt = 0;
    calibration = {};
    slotOffset = -1;
    slotFieldsReady = false;
    slotsSeen = 0;
    hitShape = {};
    struck = nullptr;
    struckTicks = 0;
    wantForward = wantJump = false;
}

void show(const std::string& text, std::uint32_t color) {
    pl::modmenu::DrawCommand command;
    command.type = pl::modmenu::DrawCommandType::Text;
    command.x = 60.0f;
    command.y = 120.0f;
    command.color = color;
    command.size = 30.0f;
    command.text = text;
    pl::modmenu::submitDrawCommands(MenuId, std::span<const pl::modmenu::DrawCommand>(&command, 1));
}

void clearText() {
    pl::modmenu::submitDrawCommands(MenuId, {});
}

float wrap(float degrees) {
    while (degrees > 180.0f) degrees -= 360.0f;
    while (degrees < -180.0f) degrees += 360.0f;
    return degrees;
}

// Reads memory that may not be valid: a bad address fails instead of crashing the game.
bool safeRead(std::uintptr_t address, void* out, std::size_t size) {
    address &= 0x00FFFFFFFFFFFFFFULL;  // Android tags the top byte of heap pointers
    return memoryFile >= 0 && address > 0x10000 &&
        pread64(memoryFile, out, size, static_cast<off64_t>(address)) == static_cast<ssize_t>(size);
}

// The player points at its game mode, whose function table holds known functions.
void findGameMode(const sdk::Player* player) {
    using Id = memory::SignatureId;
    const std::uintptr_t destroy[] = {memory::resolve(Id::GameModeStartDestroyBlock),
                                      memory::resolve(Id::SurvivalModeStartDestroyBlock)};
    const std::uintptr_t build[] = {memory::resolve(Id::GameModeStartBuildBlock),
                                    memory::resolve(Id::SurvivalModeStartBuildBlock)};
    const auto known = [](std::uintptr_t entry, const std::uintptr_t (&list)[2]) {
        return entry && (entry == list[0] || entry == list[1]);
    };
    const auto base = reinterpret_cast<std::uintptr_t>(player);
    for (std::ptrdiff_t at = 0x8; at < 0x2000; at += sizeof(void*)) {
        std::uintptr_t mode = 0, table = 0, entries[7]{};
        if (!safeRead(base + at, &mode, sizeof mode) || mode % alignof(void*) != 0) continue;
        if (!safeRead(mode, &table, sizeof table) || !safeRead(table, entries, sizeof entries)) continue;
        if (!known(entries[2], destroy) || !known(entries[6], build)) continue;
        gameMode = reinterpret_cast<void*>(mode);
        gameModeTable = reinterpret_cast<void*>(table);
        gameModeOffset = at;
        return;
    }
}

struct Choice {
    int slot = -1;
    Weapon weapon = Weapon::Hand;
    int score = 0;
};

Choice rate(const void* stack, int slot, bool smash) {
    const auto& items = core::InventoryAccess::get();
    const auto has = [&](const char* part) { return items.countStack(stack, part) > 0; };
    int tier = 1;
    if (has("netherite")) tier = 6;
    else if (has("diamond")) tier = 5;
    else if (has("iron")) tier = 4;
    else if (has("stone") || has("copper")) tier = 3;
    if (has("mace")) return {slot, Weapon::Mace, smash ? 1000 : 300};
    if (has("_sword")) return {slot, Weapon::Sword, 500 + tier};
    if (has("_axe")) return {slot, Weapon::Axe, 400 + tier};
    return {slot, Weapon::Hand, 0};
}

// Where the player's inventory keeps its items.
bool inventory(const sdk::Player* player, std::uintptr_t& proxy, std::uintptr_t& begin) {
    using namespace sdk::offsets::Inventory;
    std::uintptr_t container = 0;
    const auto base = reinterpret_cast<std::uintptr_t>(player);
    return safeRead(base + PlayerInventory, &proxy, sizeof proxy) &&
        safeRead(proxy + PlayerInventoryContainer, &container, sizeof container) &&
        safeRead(container + FillingContainerItems, &begin, sizeof begin) && begin;
}

// Learns which number holds the selected hotbar slot by watching the hand change.
void learnSlot(const sdk::Player* player) {
    using namespace sdk::offsets::Inventory;
    if (slotOffset >= 0) return;
    constexpr std::size_t StackItem = 0x8;  // the item type inside an item stack
    const void* held = carriedItem ? carriedItem(player) : nullptr;
    std::uintptr_t proxy = 0, begin = 0, heldItem = 0;
    if (!held || !inventory(player, proxy, begin) ||
        !safeRead(reinterpret_cast<std::uintptr_t>(held) + StackItem, &heldItem, sizeof heldItem)) {
        slotState = 1;
        return;
    }
    unsigned matching = 0;  // hotbar slots holding the same kind of item as the hand
    for (int slot = 0; slot < 9; ++slot) {
        std::uintptr_t item = 0;
        if (safeRead(begin + slot * ItemStackSize + StackItem, &item, sizeof item) && item == heldItem) {
            matching |= 1U << slot;
        }
    }
    if (!matching) {
        slotState = 3;
        return;
    }
    if (!slotFieldsReady) {
        std::fill(std::begin(slotField), std::end(slotField), true);
        slotFieldsReady = true;
        slotsSeen = 0;
    }
    int only = -1, left = 0;
    for (std::size_t i = 2; i < SlotFields; ++i) {  // the first 8 bytes are a function table
        if (!slotField[i]) continue;
        int value = -1;
        if (!safeRead(proxy + i * sizeof(int), &value, sizeof value) || value < 0 || value > 8 ||
            !(matching & (1U << value))) {
            slotField[i] = false;
            continue;
        }
        only = static_cast<int>(i);
        ++left;
    }
    if ((matching & (matching - 1)) == 0) slotsSeen |= matching;  // the slot is certain
    slotState = 2;
    if (!left) {
        slotState = 4;
        slotFieldsReady = false;  // try again from the start
        return;
    }
    // Two different slots must have been seen, so an unrelated number cannot pass by chance.
    if (left == 1 && (slotsSeen & (slotsSeen - 1))) {
        slotOffset = only * static_cast<int>(sizeof(int));
        slotState = 0;
    }
}

// Selects the best weapon on the hotbar and returns what is in the hand afterwards.
// The selected slot is only changed after it has been checked against the item really held.
Weapon equip(sdk::Player* player, bool smash, bool& canSwitch) {
    using namespace sdk::offsets::Inventory;
    canSwitch = false;
    const void* held = carriedItem ? carriedItem(player) : nullptr;
    if (!held) return Weapon::Hand;
    const Weapon inHand = rate(held, 0, smash).weapon;
    std::uintptr_t proxy = 0, begin = 0;
    int selected = -1;
    if (slotOffset < 0 || !inventory(player, proxy, begin) ||
        !safeRead(proxy + slotOffset, &selected, sizeof selected) || selected < 0 || selected > 8) return inHand;
    canSwitch = true;
    Choice best = rate(reinterpret_cast<const void*>(begin + selected * ItemStackSize), selected, smash);
    for (int slot = 0; slot < 9; ++slot) {
        const Choice other = rate(reinterpret_cast<const void*>(begin + slot * ItemStackSize), slot, smash);
        if (other.score > best.score) best = other;
    }
    if (best.slot != selected) {
        *reinterpret_cast<int*>(proxy + slotOffset) = best.slot;
        switched = true;
    }
    return best.weapon;
}

// Remembers the player's own game mode, taken from an attack the player made.
void captureGameMode(const sdk::Player* player, void* mode) {
    if (!player || !mode || mode == gameMode) return;
    gameMode = mode;
    gameModeTable = *static_cast<void**>(mode);
    gameModeOffset = -1;
    // The player object points at its game mode. Reading it from there later stays correct when the
    // game replaces the object, for example after a game mode change.
    const auto* bytes = reinterpret_cast<const std::byte*>(player);
    for (std::ptrdiff_t at = 0x200; at < 0x1000; at += sizeof(void*)) {
        void* value = nullptr;
        std::memcpy(&value, bytes + at, sizeof value);
        if (value == mode) {
            gameModeOffset = at;
            break;
        }
    }
}

void* currentGameMode(const sdk::Player* player) {
    if (gameModeOffset >= 0) {
        void* value = nullptr;
        std::memcpy(&value, reinterpret_cast<const std::byte*>(player) + gameModeOffset, sizeof value);
        return value;
    }
    return gameMode && *static_cast<void**>(gameMode) == gameModeTable ? gameMode : nullptr;
}

struct Target {
    sdk::Actor* actor = nullptr;
    sdk::Vec3 aim{};
    float distance = 0.0f;  // eyes to the closest point of its box
    bool player = false;
};

// Distance and aim point, or false for something without a sensible box.
bool measure(const sdk::Vec3& eye, sdk::Actor* actor, Target& out) {
    const sdk::AABB box = actor->bounds();
    if (!(box.max.y > box.min.y) || box.max.y - box.min.y > 8.0f) return false;
    const float x = std::clamp(eye.x, box.min.x, box.max.x) - eye.x;
    const float y = std::clamp(eye.y, box.min.y, box.max.y) - eye.y;
    const float z = std::clamp(eye.z, box.min.z, box.max.z) - eye.z;
    out.actor = actor;
    out.distance = std::sqrt(x * x + y * y + z * z);
    out.aim = {(box.min.x + box.max.x) * 0.5f, box.min.y + (box.max.y - box.min.y) * 0.65f,
               (box.min.z + box.max.z) * 0.5f};
    return std::isfinite(out.distance);
}

float wrapDifference(float now, float before) { return wrap(now - before); }

// Tries each input direction once and notes how the view moved. Returns true when finished.
bool calibrate(sdk::Player* player) {
    Calibration& c = calibration;
    if (c.done) return true;
    // Larger and reversed pushes are tried if the view does not move (very low sensitivity,
    // or already looking straight up or down).
    constexpr float Pushes[] = {12.0f, -12.0f, 50.0f, -50.0f, 200.0f, -200.0f};
    const float push = Pushes[c.attempt];
    if (c.wait == 0) {
        c.before = player->rotation();
        sdk::Vec2 delta{c.axis == 0 ? push : 0.0f, c.axis == 1 ? push : 0.0f};
        turnDelta(player, &delta);
        c.wait = 3;
        return false;
    }
    if (--c.wait > 0) return false;
    const sdk::Vec2 now = player->rotation();  // x = pitch, y = yaw
    const float yaw = wrapDifference(now.y, c.before.y);
    const float pitch = now.x - c.before.x;
    if (std::fabs(yaw) + std::fabs(pitch) < 0.8f) {
        c.attempt = (c.attempt + 1) % 6;
        return false;
    }
    c.response[0][c.axis] = yaw / push;
    c.response[1][c.axis] = pitch / push;
    c.attempt = 0;
    if (++c.axis < 2) return false;
    const float det = c.response[0][0] * c.response[1][1] - c.response[0][1] * c.response[1][0];
    const float size = std::fabs(c.response[0][0] * c.response[1][1]) + std::fabs(c.response[0][1] * c.response[1][0]);
    if (size > 0.0f && std::fabs(det) > size * 0.3f) c.done = true;
    else c = {};
    return c.done;
}

// Turns toward the point and returns how many degrees are still missing horizontally.
float turnToward(sdk::Player* player, const sdk::Vec3& eye, const sdk::Vec3& point, float step) {
    constexpr float Degrees = 57.29578f;
    const float dx = point.x - eye.x, dy = point.y - eye.y, dz = point.z - eye.z;
    const float wantYaw = std::atan2(-dx, dz) * Degrees;
    const float wantPitch = -std::atan2(dy, std::sqrt(dx * dx + dz * dz)) * Degrees;
    const sdk::Vec2 now = player->rotation();
    const float yawError = wrap(wantYaw - now.y);
    // Only part of what is missing each tick, so the view does not swing past the target.
    const float yaw = std::clamp(yawError * 0.6f, -step, step);
    const float pitch = std::clamp((wantPitch - now.x) * 0.6f, -step, step);
    const auto& m = calibration.response;
    const float det = m[0][0] * m[1][1] - m[0][1] * m[1][0];
    sdk::Vec2 delta{(m[1][1] * yaw - m[0][1] * pitch) / det, (m[0][0] * pitch - m[1][0] * yaw) / det};
    if (std::isfinite(delta.x) && std::isfinite(delta.y)) turnDelta(player, &delta);
    return std::fabs(yawError);
}

}

PvpBotModule::PvpBotModule()
    : Module("PvP Bot", "Fights with your character in your own world. Turn it on with the sword button.") {
    masterEnabled = true;
    enabled = true;
}

void PvpBotModule::onInit() {
    using Id = memory::SignatureId;
    getActors = reinterpret_cast<GetActorsFn>(memory::resolve(Id::LevelGetRuntimeActorList));
    isPlayer = reinterpret_cast<IsPlayerFn>(memory::resolve(Id::ActorIsPlayer));
    turnDelta = reinterpret_cast<TurnDeltaFn>(memory::resolve(Id::LocalPlayerApplyTurnDelta));
    attack = reinterpret_cast<AttackFn>(memory::resolve(Id::GameModeAttackInternal));
    carriedItem = reinterpret_cast<CarriedFn>(memory::resolve(Id::PlayerGetCarriedItem));
    memoryFile = open("/proc/self/mem", O_RDONLY | O_CLOEXEC);

    Found found;
    dl_iterate_phdr(visitModule, &found);
    if (found.named && found.id == BuildId) {
        ServerTick<0>::install(found.base);
        ServerTick<1>::install(found.base);
    }
    __android_log_print(ANDROID_LOG_INFO, "PvpBot", "server slots %d", tickSlotsHooked);

    events::bus().subscribe<events::AttackEvent>([](auto& event) {
        if (ownAttack) return;
        const auto* player = static_cast<const sdk::Player*>(lastPlayer);
        captureGameMode(player, event.gameMode);
        if (!player || !event.target) return;
        hitShape.flag = event.argument2 != nullptr;
        hitShape.value = reinterpret_cast<std::uintptr_t>(event.argument3);
        hitShape.form = 0;
        float point[3];
        if (safeRead(hitShape.value, point, sizeof point)) {
            const sdk::Vec3 at = event.target->position();
            const bool position = std::fabs(point[0] - at.x) < 6.0f && std::fabs(point[1] - at.y) < 6.0f &&
                std::fabs(point[2] - at.z) < 6.0f;
            hitShape.form = position ? 1 : 2;
            if (!position && !safeRead(hitShape.value, hitShape.object, sizeof hitShape.object)) {
                hitShape.form = 0;
            }
        }
        hitShape.known = true;
    });
    events::bus().subscribe<events::LocalPlayerPreTickEvent>([this](auto& event) { preTick(event.player); });
    events::bus().subscribe<events::LocalPlayerTickEvent>([this](auto& event) { tick(event.player); });
}

void PvpBotModule::onEnable() {
    if (m_menuReady) showButton();
}

void PvpBotModule::onDisable() {
    m_running = false;
    pl::modmenu::unregisterButton(ButtonId);
    clearText();
}

void PvpBotModule::onMenuRegistered() {
    m_menuReady = true;
    if (enabled) showButton();
}

void PvpBotModule::showButton() {
    pl::modmenu::ButtonInfo button;
    button.buttonId = ButtonId;
    button.moduleId = MenuId;
    button.displayName = "PvP Bot";
    button.label = "";
    button.iconFormat = pl::modmenu::ButtonIconFormat::Png;
    button.hideLabelWhenIconPresent = true;
    button.normalBgColor = button.activeBgColor = button.borderColor = 0x00000001;
    button.widthScale = button.heightScale = 0.9f;
    button.iconData.assign(std::begin(ButtonNormalPng), std::end(ButtonNormalPng));
    button.activeIconData.assign(std::begin(ButtonPressedPng), std::end(ButtonPressedPng));
    button.behavior = pl::modmenu::ButtonBehavior::Click;
    button.stylePreset = pl::modmenu::ButtonStylePreset::Accent;
    button.onEvent = [this](std::string_view, pl::modmenu::ButtonEvent event, float) {
        if (event != pl::modmenu::ButtonEvent::Click) return;
        m_running = !m_running.load();
    };
    if (!pl::modmenu::registerButton(button)) {
        __android_log_print(ANDROID_LOG_ERROR, "PvpBot", "button registration failed");
    }
}

// Movement is written before the game reads this tick's input.
void PvpBotModule::preTick(sdk::Player* player) {
    if (!player || (!wantForward && !wantJump && !moving && !jumping)) return;
    auto* input = sdk::moveInputComponent(player);
    if (!input) return;
    const bool active = enabled && m_running;
    const bool forward = active && wantForward;
    const bool jump = active && wantJump;
    if (forward || moving) {
        input->mRawInputState.set(MoveInputState::Flag::Up, forward);
        input->mRawInputState.mAnalogMoveVector = {0.0f, forward ? 1.0f : 0.0f};
        input->mRawInputState.set(MoveInputState::Flag::SprintDown, forward && m_difficulty > 0);
    }
    if (jump || jumping) input->mRawInputState.set(MoveInputState::Flag::JumpDown, jump);
    moving = forward;
    jumping = jump;
}

void PvpBotModule::tick(sdk::Player* player) {
    if (!player) return;
    const auto* level = player->level();
    if (player != lastPlayer || level != lastLevel) {
        forgetPlayer();
        lastPlayer = player;
        lastLevel = level;
    }
    wantForward = wantJump = false;
    if (!enabled) return;
    if (ownWorld()) learnSlot(player);

    if (!m_running) {
        show("BOT OFF - press the sword button", 0xFFFF5555U);
        calibration = {};  // measured again at the next start
        lastHurt = player->hurtTime();
        return;
    }
    const sdk::Vec3 eye = player->position();
    if (eye.y < lastY - 0.08f) {
        if (!falling) fallStartY = lastY;
        falling = true;
    } else {
        falling = false;
    }
    lastY = eye.y;

    const int hurt = player->hurtTime();
    const bool wasHit = hurt > lastHurt;
    lastHurt = hurt;
    if (aggressorTicks > 0 && --aggressorTicks == 0) aggressor.clear();
    if (cooldown > 0) --cooldown;

    if (!ownWorld()) {
        show("BOT: works only in YOUR world", 0xFFFF5555U);
        return;
    }
    if (!level || !getActors || !isPlayer || !turnDelta || !attack) {
        show("BOT: game version not supported", 0xFFFF5555U);
        return;
    }

    const Level& skill = Levels[std::clamp(m_difficulty.load(), 0, 2)];

    std::vector<Target> near;
    for (void* raw : getActors(level)) {
        if (!raw || raw == player) continue;
        auto* actor = static_cast<sdk::Actor*>(raw);
        const bool human = isPlayer(raw);
        if (!human && !actor->hasCategory(MobCategory)) continue;
        Target target;
        if (!measure(eye, actor, target) || target.distance > SearchRange) continue;
        target.player = human;
        near.push_back(target);
    }

    // The game does not say who did the damage, so the closest player nearby is taken.
    if (wasHit) {
        const Target* closest = nullptr;
        for (const auto& t : near) {
            if (t.player && t.distance < 6.0f && (!closest || t.distance < closest->distance)) closest = &t;
        }
        if (closest) {
            aggressor = static_cast<sdk::Player*>(closest->actor)->name();
            aggressorTicks = 20 * 15;
        }
    }

    const Target* best = nullptr;
    for (const auto& t : near) {
        // Another player is fought only after hitting you.
        if (t.player && (aggressor.empty() ||
            static_cast<sdk::Player*>(t.actor)->name() != aggressor)) continue;
        if (!best || t.distance < best->distance) best = &t;
    }

    char line[160];
    if (gameModeOffset < 0 && ++searchWait >= 20) {
        searchWait = 0;
        findGameMode(player);
    }
    void* const mode = currentGameMode(player);
    const char* const skillName = DifficultyNames[std::clamp(m_difficulty.load(), 0, 2)];
    if (!best) {
        std::snprintf(line, sizeof line, "BOT ON %s: no target%s", skillName,
                      hitShape.known ? "" : " | hit a mob once yourself");
        show(line, 0xFF00FF00U);
        return;
    }

    if (!calibrate(player)) {
        show("BOT ON: learning to turn... do not touch the screen", 0xFF00FF00U);
        return;
    }

    // What to fight with is decided from what is on the hotbar.
    const bool smash = falling && fallStartY - eye.y > 1.5f;
    bool canSwitch = false;
    switched = false;
    const Weapon weapon = equip(player, smash, canSwitch);
    if (switched) cooldown = std::max(cooldown, 2);  // let the new item reach the hand

    // Count the hits the game really registered.
    if (struckTicks > 0 && --struckTicks >= 0) {
        for (const auto& t : near) {
            if (t.actor == struck && t.actor->hurtTime() > 0) {
                ++damaged;
                struckTicks = 0;
                break;
            }
        }
    }

    const float missing = turnToward(player, eye, best->aim, skill.turnStep);
    wantForward = best->distance > skill.reach - 0.8f && missing < 30.0f;

    // A sword gets jumps for critical hits.
    const bool close = best->distance < skill.reach + 0.5f;
    if (weapon == Weapon::Sword && m_difficulty > 0 && close && cooldown <= 3) wantJump = true;
    bool ready = cooldown == 0;
    if (weapon == Weapon::Mace && smash) ready = true;
    const bool waitForCrit = wantJump && m_difficulty == 2 && !falling && cooldown == 0 && ++critWait < 12;

    if (mode && hitShape.known && ready && !waitForCrit && best->distance <= skill.reach && missing < 25.0f) {
        const sdk::Vec3 point = best->aim;
        const void* argument = reinterpret_cast<const void*>(hitShape.value);
        if (hitShape.form == 1) argument = &point;
        else if (hitShape.form == 2) argument = hitShape.object;
        ownAttack = true;
        attack(mode, best->actor, hitShape.flag, argument);
        ownAttack = false;
        ++hits;
        struck = best->actor;
        struckTicks = 9;
        critWait = 0;
        const int extra = weapon == Weapon::Axe ? 3 : weapon == Weapon::Mace ? 6 : 0;
        cooldown = skill.hitDelay + extra;
        fallStartY = eye.y;
    }

    std::snprintf(line, sizeof line, "BOT ON %s: %s %.1f | %s%s | hits %d real %d | %s%d%d%s", skillName,
                  best->player ? "player" : "mob", best->distance, WeaponNames[static_cast<int>(weapon)],
                  canSwitch ? "" : slotState == 1 ? " (slot 1)" : slotState == 3 ? " (slot 3)" :
                      slotState == 4 ? " (slot 4)" : " (change slots)",
                  hits, damaged, hitShape.known ? "k" : "", hitShape.flag ? 1 : 0, hitShape.form,
                  hitShape.known ? "" : " HIT THE MOB ONCE YOURSELF");
    show(line, 0xFF00FF00U);
}

void PvpBotModule::apply(std::string_view key, std::string_view value) {
    if (key != "difficulty") return;
    const auto first = value.substr(0, value.find(','));
    for (int i = 0; i < 3; ++i) {
        if (first == DifficultyNames[i]) m_difficulty = i;
    }
}

bool PvpBotModule::onMenuConfigChanged(std::string_view key, std::string_view value) {
    apply(key, value);
    return key == "difficulty";
}

void PvpBotModule::loadConfig(const nlohmann::json& j) {
    Module::loadConfig(j);
    if (j.contains("difficulty")) apply("difficulty", j["difficulty"].get<std::string>());
}

// A text with commas becomes a list in the menu: the current choice first, then all choices.
void PvpBotModule::saveConfig(nlohmann::json& j) {
    Module::saveConfig(j);
    j["difficulty"] = std::string(DifficultyNames[m_difficulty.load()]) + ",Easy,Hard,Impossible";
}
