// PvP Bot: fights with the local player's character, only in a world that runs on this device.
// Built on BedrockTools, Copyright (c) 2026 RadiantByte (MIT).
// The server tick pattern comes from LiveReroll, Copyright 2026 TheRealBatu (Apache 2.0).
#include "pvpbot.hpp"
#include "pvpbot_images.hpp"

#include "core/InventoryAccess.hpp"
#include "core/Tap.hpp"

#include <bedrocktools/memory/Signatures.hpp>
#include <bedrocktools/events/EventBus.hpp>
#include <bedrocktools/events/Events.hpp>
#include <bedrocktools/sdk/input/MoveInput.hpp>
#include <bedrocktools/sdk/world/Actor.hpp>
#include <bedrocktools/sdk/offsets/Inventory.hpp>

#include <pl/Input.hpp>
#include <pl/ModMenu.hpp>

#include <bedrocktools/sdk/offsets/Inventory.hpp>
#include <EGL/egl.h>
#include <fcntl.h>
#include <GLES3/gl3.h>

#include <algorithm>
#include <android/log.h>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <elf.h>
#include <iterator>
#include <link.h>
#include <span>
#include <string>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <unistd.h>
#include <unistd.h>
#include <vector>

// The game's own name for this component; only the name matters here.
struct AttributesComponent {};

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

GetActorsFn getActors = nullptr;
IsPlayerFn isPlayer = nullptr;
TurnDeltaFn turnDelta = nullptr;
using CarriedFn = const void* (*)(const void*);
CarriedFn carriedItem = nullptr;

constexpr const char* ButtonId = "pvpbot.button";
constexpr const char* MenuId = "pvpbot.bedrocktools.PvP Bot";
constexpr std::uint32_t MobCategory = 2;

enum class Weapon { Hand, Sword, Axe, Mace, Spear };
constexpr const char* WeaponNames[] = {"hand", "sword", "axe", "mace", "spear"};
constexpr const char* DifficultyNames[] = {"Easy", "Hard", "Impossible"};

struct Level {
    int hitDelay;       // ticks between hits
    float turnStep;     // degrees per tick
    float reach;        // blocks from the eyes to the target's box
};
constexpr Level Levels[] = {{22, 9.0f, 2.6f}, {10, 45.0f, 2.9f}, {8, 180.0f, 3.0f}};
constexpr float SearchRange = 96.0f;  // go after anyone the game has loaded

// Game thread state.
const void* lastPlayer = nullptr;
const void* lastLevel = nullptr;
int lastHurt = 0;
int cooldown = 0;
int hits = 0;
int critWait = 0;
float lastY = 0.0f;
float fallStartY = 0.0f;
bool falling = false;
bool moving = false;
bool jumping = false;
bool wantForward = false;
bool wantBack = false;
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
int keyWait = 0;
const void* struck = nullptr;  // last target tapped at, only ever compared with live actors
int struckTicks = 0;
int damaged = 0;
int lostTicks = 0;    // how long the view has been far from the target

// Where this player's buttons are, as parts of the screen width and height, measured from
// a recording of their layout: the attack button and the first and last hotbar boxes.
struct Point { float x = 0.0f, y = 0.0f; };
constexpr Point AttackButton{343.0f / 1280.0f, 335.0f / 592.0f};
constexpr Point FirstSlot{443.0f / 1280.0f, 557.0f / 592.0f};
constexpr Point LastSlot{793.0f / 1280.0f, 557.0f / 592.0f};
// The middle of the left half of the first heart, and the distance between hearts.
constexpr Point FirstHeart{428.0f / 1280.0f, 503.0f / 592.0f};
constexpr float HeartStep = 17.15f / 1280.0f;
// Red hearts seen on screen, or -1 when none are there (creative, or a menu).
std::atomic<int> hearts{-1};
// The hunger bar: the first drumstick from the left, and how many of the ten are not empty.
constexpr Point FirstFood{692.5f / 1280.0f, 502.0f / 592.0f};
constexpr float FoodStep = 17.4f / 1280.0f;
std::atomic<int> hunger{-1};
// The "+" button, which uses the item in the hand (throws a wind charge or a pearl).
constexpr Point UseButton{867.0f / 1280.0f, 405.0f / 592.0f};

// Set while frames are drawn, read by the game thread.
std::atomic<int> screenWidth{0}, screenHeight{0};
std::atomic<int> frames{0};  // pictures seen; none means the hearts cannot be read
// Where the game reported our own last tap, written by the touch thread.
std::atomic<float> echoX{0}, echoY{0};
std::atomic<int> echoTaps{0};
int seenEchoes = 0;
Point sentTap;
Point correction;     // difference between where a tap is sent and where the game reports it
int scanSlot = 0;     // 9 when every hotbar slot has been looked at
int scanWait = 0;
int switchTries = 0;
int maceSlot = -1, windSlot = -1, pearlSlot = -1;
// The elytra's slot holds the chestplate while the elytra is worn.
int elytraSlot = -1, rocketSlot = -1;
int spearSlot = -1, appleSlot = -1, carrotSlot = -1;
bool forHunger = false;  // why we are running: hunger, or lost hearts
bool lunged = false;
int hungryTicks = 0;
int nearTicks = 0;  // the target was close a moment ago

// Running away to heal when the hearts are nearly gone.
enum class Flee { None, Spear, Run, Apple, Eat };
Flee flee = Flee::None;
int fleeTicks = 0;
int fleePause = 0;
int meals = 0;
int lowTicks = 0;
constexpr int LowHearts = 4;

// Everything that is not a plain hit: shooting, throwing, the spear rush and cobwebs.
int bowSlot = -1, crossbowSlot = -1, tridentSlot = -1, webSlot = -1;
enum class Act { None, Bow, Crossbow, Trident, Pearl, Web };
constexpr const char* ActNames[] = {"", "bow", "crossbow", "trident", "pearl", "cobweb"};
Act act = Act::None;
int actStep = 0;
int actTicks = 0;
int actPause = 60;
int webPause = 0;
int pearlPause = 0;
const void* movingActor = nullptr;  // whose movement is being followed
sdk::Vec3 movingAt{}, movingBy{};
int wantStrafe = 0;  // 1 left, -1 right
int strafeSide = 1;
int strafeTicks = 0;
int resetTicks = 0;  // short stop after a hit, so the next sprint hit knocks back again
bool wearingElytra = false;
bool glideFromGround = false;

// The mace move: wind charge under the feet, smash on the way down, pearl back down.
enum class Combo { None, PickWind, Retreat, LookDown, Jump, PickMace, Air, Bounce, PickSpear, Lunge,
                   PickElytra, Wear, Glide, Rocket, Climb, PickChest, Unwear, Dive };
Combo combo = Combo::None;
int comboTicks = 0;   // time spent in the current step
int comboPause = 60;  // ticks before the next mace move
int smashes = 0;
int flights = 0;       // elytra flights in this mace move
const void* locked = nullptr;  // the one target of the current mace move
bool pressedAgain = false;  // the jump to open the elytra was repeated this flight
float rise = 0.0f;     // blocks moved up in the last tick
float speed = 0.0f;    // blocks moved in the last tick, any direction
sdk::Vec3 before{};
int damagedBefore = 0;  // to see whether a swing of this dive landed
int swings = 0;
constexpr int MaxFlights = 8;
float comboStartY = 0.0f;
float previousY = 0.0f;
int stillTicks = 0;

// The bag: opened with the "..." button to put a new totem in the off hand and to
// bring used up items back to their hotbar slot.
constexpr Point MoreButton{837.0f / 1280.0f, 555.0f / 592.0f};
using SelectSlotFn = std::uint32_t (*)(void*, const std::string&, int);
using OffhandFn = const void* (*)(const void*);
SelectSlotFn selectSlot = nullptr;
OffhandFn offhandOf = nullptr;
std::atomic<void*> container{nullptr};  // the open inventory screen

constexpr const char* HomeItems[] = {"wind_charge", "firework", "ender_pearl", "carrot", "apple"};
int homes[] = {-1, -1, -1, -1, -1};  // the hotbar slot each of them was last seen in

enum class Bag { None, Opening, Pick, Place, Close };
Bag bag = Bag::None;
int bagTicks = 0;
int bagPause = 0;
int bagFrom = -1;  // slot 0-35 of the player's inventory
int bagTo = -1;    // hotbar slot, or -1 for the off hand

const void* bagStack(const void* player, int slot) {
    using namespace bedrocktools::sdk::offsets::Inventory;
    const auto read = [](const void* object, std::size_t offset) {
        return *reinterpret_cast<const std::uintptr_t*>(static_cast<const std::byte*>(object) + offset);
    };
    const auto proxy = reinterpret_cast<const void*>(read(player, PlayerInventory));
    if (!proxy) return nullptr;
    const auto inventory = reinterpret_cast<const void*>(read(proxy, PlayerInventoryContainer));
    if (!inventory) return nullptr;
    const auto begin = read(inventory, FillingContainerItems);
    const auto end = read(inventory, FillingContainerItems + sizeof(void*));
    if (!begin || end < begin || (end - begin) % ItemStackSize != 0) return nullptr;
    if (slot >= static_cast<int>((end - begin) / ItemStackSize)) return nullptr;
    return reinterpret_cast<const void*>(begin + slot * ItemStackSize);
}

bool emptyStack(const void* stack) {
    using namespace bedrocktools::sdk::offsets::Inventory;
    const auto* bytes = static_cast<const std::uint8_t*>(stack);
    return !bytes || !bytes[ItemStackValid] || !bytes[ItemStackCount];
}

bool stackIs(const void* stack, const char* part) {
    return stack && core::InventoryAccess::get().countStack(stack, part) > 0;
}

// The first slot from "first" on that holds the item, or -1.
int findInBag(const void* player, const char* part, int first) {
    for (int slot = first; slot < 36; ++slot) {
        if (stackIs(bagStack(player, slot), part)) return slot;
    }
    return -1;
}

bool needTotem(const void* player) {
    return offhandOf && !stackIs(offhandOf(player), "totem") && findInBag(player, "totem", 0) >= 0;
}

bool needRefill(const void* player, int& from, int& to) {
    for (int i = 0; i < 5; ++i) {
        if (homes[i] < 0 || !emptyStack(bagStack(player, homes[i]))) continue;
        const int found = findInBag(player, HomeItems[i], 9);
        if (found >= 0) {
            from = found;
            to = homes[i];
            return true;
        }
    }
    return false;
}

int restarts = 0;  // how often everything started over, shown while looking through the hotbar

void forgetPlayer() {
    ++restarts;
    lastHurt = 0;
    calibration = {};
    keyWait = 0;
    struck = nullptr;
    struckTicks = 0;
    scanSlot = 0;
    scanWait = 0;
    switchTries = 0;
    combo = Combo::None;
    comboPause = 60;
    wearingElytra = false;
    flee = Flee::None;
    fleePause = 0;
    lowTicks = 0;
    act = Act::None;
    actPause = 60;
    webPause = pearlPause = 0;
    movingActor = nullptr;
    wantStrafe = 0;
    bag = Bag::None;
    bagPause = 0;
    wantForward = wantBack = wantJump = false;
    wantStrafe = 0;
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
    if (has("spear")) return {slot, Weapon::Spear, 0};  // for escaping and lunging, never for fighting
    if (has("mace")) return {slot, Weapon::Mace, smash ? 1000 : 300};
    if (has("_sword")) return {slot, Weapon::Sword, 500 + tier};
    if (has("_axe")) return {slot, Weapon::Axe, 400 + tier};
    return {slot, Weapon::Hand, 0};
}

bool tapAt(const Point& part, int holdMs = 15, bool anyScreen = false) {
    // The size normally comes with each picture. Without pictures, ask Android.
    if (screenWidth.load() <= 0) {
        int wide = 0, high = 0;
        if (tap::screenSize(wide, high)) {
            screenHeight = high;
            screenWidth = wide;
        }
    }
    const float width = static_cast<float>(screenWidth.load());
    const float height = static_cast<float>(screenHeight.load());
    if (width <= 0.0f || height <= 0.0f) return false;
    const Point target{part.x * width + correction.x, part.y * height + correction.y};
    if (!tap::press(target.x, target.y, holdMs, anyScreen)) return false;
    sentTap = target;
    return true;
}

Point slotPoint(int slot);

// Taps two places one after the other without waiting for the game in between.
bool tapBoth(const Point& first, const Point& second) {
    const float width = static_cast<float>(screenWidth.load());
    const float height = static_cast<float>(screenHeight.load());
    if (width <= 0.0f || height <= 0.0f) return tapAt(first);
    const Point one{first.x * width + correction.x, first.y * height + correction.y};
    if (!tap::pressThen(one.x, one.y, second.x * width + correction.x, second.y * height + correction.y)) return false;
    sentTap = one;
    return true;
}

Point slotPoint(int slot) {
    const float part = static_cast<float>(slot) / 8.0f;
    return {FirstSlot.x + (LastSlot.x - FirstSlot.x) * part, FirstSlot.y};
}

// Corrects the tap position from where the game reported the last one.
void readTouches() {
    const int echoes = echoTaps.load();
    if (echoes == seenEchoes) return;
    seenEchoes = echoes;
    const Point off{sentTap.x - echoX.load(), sentTap.y - echoY.load()};
    if (std::fabs(off.x) < 250.0f && std::fabs(off.y) < 250.0f) correction = off;
}

Choice slots[9];

// Notes what one hotbar slot holds.
void learn(const void* stack, int slot) {
    slots[slot] = rate(stack, slot, false);
    const auto& items = core::InventoryAccess::get();
    const auto has = [&](const char* part) { return stack && items.countStack(stack, part) > 0; };
    if (slots[slot].weapon == Weapon::Mace) maceSlot = slot;
    if (has("wind_charge") || has("windCharge")) windSlot = slot;
    if (has("ender_pearl") || has("enderPearl")) pearlSlot = slot;
    if (has("elytra")) {
        elytraSlot = slot;
        wearingElytra = false;
    } else if (has("chestplate") && elytraSlot < 0) {
        elytraSlot = slot;
        wearingElytra = true;
    }
    if (has("firework") && !has("harge")) rocketSlot = slot;
    if (slots[slot].weapon == Weapon::Spear) spearSlot = slot;
    if (has("apple") || has("Apple")) appleSlot = slot;
    if ((has("carrot") || has("Carrot")) && !has("tick") && !has("Stick")) carrotSlot = slot;
    if (has("crossbow")) crossbowSlot = slot;
    else if (has("bow") && !has("bowl")) bowSlot = slot;
    if (has("trident")) tridentSlot = slot;
    if (has("web")) webSlot = slot;
    for (int i = 0; i < 5; ++i) {
        if (has(HomeItems[i])) homes[i] = slot;
        else if (homes[i] == slot && !emptyStack(stack)) homes[i] = -1;
    }
}

void forgetSlots() {
    maceSlot = windSlot = pearlSlot = elytraSlot = rocketSlot = spearSlot = appleSlot = carrotSlot = -1;
    bowSlot = crossbowSlot = tridentSlot = webSlot = -1;
}

// Reads the whole hotbar straight from the inventory, without touching the screen.
// False when the inventory cannot be read, then the slots are tapped one by one instead.
bool readHotbar(const void* player) {
    bool any = false;
    for (int slot = 0; slot < 9; ++slot) {
        const void* stack = bagStack(player, slot);
        if (!stack) return false;
        any = any || !emptyStack(stack);
    }
    if (!any) return false;
    forgetSlots();
    for (int slot = 0; slot < 9; ++slot) {
        const void* stack = bagStack(player, slot);
        slots[slot] = {};
        learn(emptyStack(stack) ? nullptr : stack, slot);
    }
    return true;
}

// Looks through the hotbar by tapping each slot, then keeps the best weapon in the hand.
// Returns false while still looking. "weapon" is what the hand holds now.
bool equip(sdk::Player* player, bool smash, Weapon& weapon) {
    const void* held = carriedItem ? carriedItem(player) : nullptr;
    Choice now = held ? rate(held, -1, smash) : Choice{};
    weapon = now.weapon;
    if (scanSlot < 9) {
        if (scanSlot == 0 && scanWait == 0) {
            if (readHotbar(player)) {
                scanSlot = 9;
                return false;  // everything is known, carry on next tick
            }
            forgetSlots();
        }
        if (scanWait == 0) {
            if (tapAt(slotPoint(scanSlot))) scanWait = 7;
        } else if (--scanWait == 0) {
            learn(carriedItem(player), scanSlot);
            ++scanSlot;
        }
        return false;
    }
    int best = -1, score = now.score;
    for (const auto& slot : slots) {
        const int value = slot.weapon == Weapon::Mace && smash ? 1000 : slot.score;
        if (value > score) {
            score = value;
            best = slot.slot;
        }
    }
    if (keyWait > 0) --keyWait;
    if (best < 0) {
        switchTries = 0;
    } else if (keyWait == 0 && tapAt(slotPoint(best))) {
        keyWait = 5;
        // The weapon is not where it was: look through the hotbar again.
        if (++switchTries > 3) {
            switchTries = 0;
            scanSlot = 0;
        }
    }
    return true;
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

void nextStep(Combo step) {
    combo = step;
    comboTicks = 0;
}

void endCombo(int pause) {
    // Never stop while still wearing the elytra: put the chestplate back first.
    if (wearingElytra && elytraSlot >= 0 && combo != Combo::PickChest && combo != Combo::Unwear) {
        nextStep(Combo::PickChest);
        return;
    }
    combo = Combo::None;
    comboPause = pause;
}

bool holds(sdk::Player* player, const char* part, const char* other) {
    const void* stack = carriedItem(player);
    const auto& items = core::InventoryAccess::get();
    return stack && (items.countStack(stack, part) > 0 || items.countStack(stack, other) > 0);
}

// How many degrees the view is still away from looking up or down at the point.
float pitchError(const sdk::Player* player, const sdk::Vec3& eye, const sdk::Vec3& point) {
    const float dx = point.x - eye.x, dy = point.y - eye.y, dz = point.z - eye.z;
    const float want = -std::atan2(dy, std::sqrt(dx * dx + dz * dz)) * 57.29578f;
    return std::fabs(want - const_cast<sdk::Player*>(player)->rotation().x);
}

// Golden carrot for hunger, golden apple for hearts; either one if the other is missing.
bool eatsCarrot() { return carrotSlot >= 0 && (forHunger || appleSlot < 0); }
int foodSlot() { return eatsCarrot() ? carrotSlot : appleSlot; }

void startFlee(bool hungry) {
    forHunger = hungry;
    // A lunge costs hunger, so a hungry player just runs.
    flee = spearSlot >= 0 && !hungry ? Flee::Spear : Flee::Run;
    fleeTicks = 0;
    meals = 0;
}

void nextFlee(Flee step) {
    flee = step;
    fleeTicks = 0;
}

void endFlee(int pause) {
    flee = Flee::None;
    fleePause = pause;
}

// Someone dropping from above, most likely with a mace.
std::vector<std::pair<sdk::Actor*, float>> heights;  // how high everyone near was a tick ago
int dodgeTicks = 0;
sdk::Vec3 dodgeFrom{};

void watchSky(const sdk::Vec3& eye, const std::vector<Target>& near) {
    std::vector<std::pair<sdk::Actor*, float>> now;
    for (const auto& t : near) {
        const float x = t.aim.x - eye.x, z = t.aim.z - eye.z;
        if (x * x + z * z > 12.0f * 12.0f) continue;
        for (const auto& [actor, height] : heights) {
            if (actor == t.actor && t.aim.y - eye.y > 2.5f && height - t.aim.y > 0.25f) {
                dodgeTicks = 16;
                dodgeFrom = t.aim;
            }
        }
        now.emplace_back(t.actor, t.aim.y);
    }
    heights.swap(now);
}

// Runs one tick of running away and eating. "target" may be null when nothing is near.
void runFlee(sdk::Player* player, const sdk::Vec3& eye, const Target* target) {
    ++fleeTicks;
    const float far = target ? target->distance : 100.0f;
    float missing = 0.0f;
    if (target && far < 14.0f) {
        const sdk::Vec3 away{2.0f * eye.x - target->aim.x, eye.y, 2.0f * eye.z - target->aim.z};
        missing = turnToward(player, eye, away, 180.0f);
        wantForward = missing < 60.0f;
    }
    switch (flee) {
    case Flee::Spear:
        if (holds(player, "spear", "spear")) nextFlee(Flee::Run);
        else if (fleeTicks % 5 == 1) tapAt(slotPoint(spearSlot));
        else if (fleeTicks > 24) nextFlee(Flee::Run);
        break;
    case Flee::Run:
        // A spear with Lunge throws the player forward with each jab.
        if (holds(player, "spear", "spear")) {
            wantJump = fleeTicks % 12 >= 1 && fleeTicks % 12 <= 2;
            if (missing < 25.0f && fleeTicks % 12 == 4) tapAt(AttackButton);
        }
        if (far >= 10.0f || fleeTicks > 40) {
            if (foodSlot() >= 0) nextFlee(Flee::Apple);
            else endFlee(100);
        }
        break;
    case Flee::Apple:
        if (eatsCarrot() ? holds(player, "carrot", "Carrot") : holds(player, "apple", "Apple")) nextFlee(Flee::Eat);
        else if (fleeTicks % 5 == 1) tapAt(slotPoint(foodSlot()));
        else if (fleeTicks > 30) endFlee(100);
        break;
    case Flee::Eat:
        if (fleeTicks == 1 && !tapAt(UseButton, 2200)) fleeTicks = 0;
        if (fleeTicks >= 50) {
            const int now = hearts;
            const int food = hunger;
            const bool more = forHunger ? food >= 0 && food <= 8 : now >= 1 && now <= 6;
            if (more && ++meals < 4) nextFlee(Flee::Apple);
            else endFlee(200);
        }
        break;
    case Flee::None:
        break;
    }
}

// Reads game memory without ever crashing: false when the address is not readable.
bool peek(std::uintptr_t address, void* out, std::size_t size) {
    address &= 0x00FFFFFFFFFFFFFFULL;  // the top byte of a heap pointer is a tag
    if (address < 0x10000) return false;
    iovec local{out, size};
    iovec remote{reinterpret_cast<void*>(address), size};
    if (syscall(__NR_process_vm_readv, getpid(), &local, 1, &remote, 1, 0) == static_cast<long>(size)) return true;
    // Some phones refuse that call; the process's own memory file does the same job.
    static const int memory = open("/proc/self/mem", O_RDONLY | O_CLOEXEC);
    return memory >= 0 && pread64(memory, out, size, static_cast<off64_t>(address)) == static_cast<ssize_t>(size);
}

int nameAt = 24;  // where the name sits inside an attribute

// The name of the attribute an instance belongs to, such as "minecraft:health".
bool attributeName(std::uintptr_t instance, std::size_t pointerAt, char (&name)[40]) {
    std::uintptr_t attribute = 0;
    std::uint8_t text[24]{};
    if (!peek(instance + pointerAt, &attribute, sizeof attribute) || !peek(attribute + nameAt, text, sizeof text)) return false;
    std::size_t length = text[0] >> 1;
    std::uintptr_t from = (attribute & 0x00FFFFFFFFFFFFFFULL) + nameAt + 1;
    if (text[0] & 1) {  // a long text lives elsewhere
        std::memcpy(&length, text + 8, sizeof length);
        std::memcpy(&from, text + 16, sizeof from);
    }
    if (length < 10 || length >= sizeof name || !peek(from, name, length)) return false;
    name[length] = 0;
    return std::strncmp(name, "minecraft:", 10) == 0;
}

// The current value of an attribute that runs from 0 to 20.
float attributeValue(std::uintptr_t instance, std::size_t size) {
    float f[80]{};
    if (size > sizeof f || !peek(instance, f, size)) return -1.0f;
    // Default lowest, highest, value, then the same three as they are now.
    for (std::size_t i = 4; i + 6 <= size / 4; ++i) {
        if (f[i] == 0.0f && f[i + 1] == 20.0f && f[i + 3] == 0.0f && f[i + 4] >= 1.0f && f[i + 4] <= 2048.0f &&
            f[i + 5] >= 0.0f && f[i + 5] <= f[i + 4]) {
            return f[i + 5];
        }
    }
    return -1.0f;
}

template <std::size_t N>
struct AttributeBytes {
    unsigned char bytes[N];
};

// The player's attribute component lies at base + index * its size. The size is not known for
// sure, so base and index are worked out from two made-up sizes.
bool attributePlace(void* context, std::uintptr_t& base, std::size_t& index) {
    const sdk::EntityStorageView storage(context);
    const auto id = entt::type_hash<AttributesComponent>::value();
    const auto one = reinterpret_cast<std::uintptr_t>(storage.component<AttributeBytes<8>>(id));
    const auto two = reinterpret_cast<std::uintptr_t>(storage.component<AttributeBytes<16>>(id));
    if (!one || two < one) return false;
    index = (two - one) / 8;
    base = one - index * 8;
    return true;
}

// What the lists near the component look like, to be read off the screen when none fits.
char vitalTrace[64] = "";

// How far the last search got: 0 no component, 1 unreadable, 2 no list found, 3 found.
int vitalStage = 0;

// Fills health and hunger from the player's attributes. Each is left alone when not found.
bool readAttributes(void* context, float& health, float& food) {
    std::uintptr_t base = 0;
    std::size_t index = 0;
    if (!attributePlace(context, base, index)) return false;
    vitalStage = std::max(vitalStage, 1);

    // Where the list was the last time, so the search happens only once.
    static std::size_t knownComponent = 0, knownSize = 0, knownPointer = 0;
    static int knownAt = -1;
    std::uintptr_t words[12]{};
    const auto use = [&](int at, std::size_t size, std::size_t pointerAt) {
        const std::uintptr_t begin = words[at], end = words[at + 1];
        if (end <= begin || end - begin > 32768 || (end - begin) % size != 0) return false;
        const std::size_t count = (end - begin) / size;
        char name[40];
        if (count < 3 || count > 64 || !attributeName(begin, pointerAt, name) ||
            !attributeName(begin + size, pointerAt, name)) return false;
        for (std::size_t i = 0; i < count; ++i) {
            if (!attributeName(begin + i * size, pointerAt, name)) continue;
            if (std::strcmp(name, "minecraft:health") == 0) health = attributeValue(begin + i * size, size);
            else if (std::strcmp(name, "minecraft:player.hunger") == 0) food = attributeValue(begin + i * size, size);
        }
        return health >= 0.0f;
    };
    const auto load = [&](std::size_t component) {
        return peek(base + index * component, words, sizeof words);
    };
    if (knownAt >= 0) return load(knownComponent) && use(knownAt, knownSize, knownPointer);
    // Searching is costly, so only now and then.
    static int wait = 0;
    if (wait > 0) {
        --wait;
        return false;
    }
    for (std::size_t component = 48; component <= 176; component += 8) {
        if (!load(component)) continue;
        vitalStage = std::max(vitalStage, 2);
        for (const int offset : {24, 16, 32, 8}) {
            nameAt = offset;
            for (int at = 0; at < 11; ++at) {
                if (words[at + 1] <= words[at] || words[at + 1] - words[at] > 32768) continue;
                for (std::size_t size = 96; size <= 256; size += 8) {
                    for (const std::size_t pointerAt : {8u, 0u, 16u}) {
                        if (!use(at, size, pointerAt)) continue;
                        knownComponent = component;
                        knownAt = at;
                        knownSize = size;
                        knownPointer = pointerAt;
                        vitalStage = 3;
                        return true;
                    }
                }
            }
        }
    }
    // Nothing fits: note the lengths of what looks like lists at the most likely size.
    if (load(88)) {
        int used = std::snprintf(vitalTrace, sizeof vitalTrace, " i%zu", index);
        for (int at = 0; at < 11 && used < 48; ++at) {
            if (words[at + 1] <= words[at] || words[at + 1] - words[at] > 32768) continue;
            used += std::snprintf(vitalTrace + used, sizeof vitalTrace - used, " %d:%zu", at,
                                  static_cast<std::size_t>(words[at + 1] - words[at]));
        }
    }
    nameAt = 24;
    wait = 100;
    return false;
}

std::atomic_bool vitalsFromGame{false};
constexpr const char* VitalStages[] = {"hp: none", "hp: locked", "hp: not found", "hp: lost"};

// Hearts and drumsticks, each out of ten, as the game holds them.
void readVitals(sdk::Player* player) {
    void* context = player->entityContext();
    float health = -1.0f, food = -1.0f;
    const bool found = readAttributes(context, health, food);
    vitalsFromGame = found;
    if (!found) return;
    // Whole hearts only, so nine points of health already count as low.
    hearts = health > 0.0f ? std::clamp(static_cast<int>(health / 2.0f), 1, 10) : -1;
    hunger = food >= 0.0f ? static_cast<int>(std::ceil(food / 2.0f)) : -1;
}

// Counts the red hearts in the picture that is about to be shown.
void readHearts(int width, int height) {
    static int frame = 0;
    if (++frame % 10 != 0 || vitalsFromGame) return;
    const int left = static_cast<int>(FirstHeart.x * width);
    const int span = static_cast<int>(HeartStep * 9.0f * width) + 1;
    const int row = height - 1 - static_cast<int>(FirstHeart.y * height);
    if (left < 0 || row < 0 || span <= 0 || span > 2048 || left + span > width) return;
    static std::uint8_t pixels[2048 * 4];
    GLint frameBuffer = 0, packBuffer = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &frameBuffer);
    glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &packBuffer);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    glReadPixels(left, row, span, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    static std::uint8_t food[2048 * 4];
    const int foodLeft = static_cast<int>(FirstFood.x * width);
    const int foodSpan = static_cast<int>(FoodStep * 9.0f * width) + 1;
    const int foodRow = height - 1 - static_cast<int>(FirstFood.y * height);
    const bool haveFood = foodRow >= 0 && foodSpan > 0 && foodSpan <= 2048 && foodLeft + foodSpan <= width;
    if (haveFood) glReadPixels(foodLeft, foodRow, foodSpan, 1, GL_RGBA, GL_UNSIGNED_BYTE, food);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(frameBuffer));
    glBindBuffer(GL_PIXEL_PACK_BUFFER, static_cast<GLuint>(packBuffer));
    int red = 0;
    for (int i = 0; i < 10; ++i) {
        const int at = std::min(span - 1, static_cast<int>(HeartStep * i * width));
        const std::uint8_t* c = pixels + at * 4;
        if (c[0] > 140 && c[1] < 90 && c[2] < 90) ++red;
    }
    hearts = red > 0 ? red : -1;
    int full = 0;
    for (int i = 0; haveFood && i < 10; ++i) {
        const int at = std::min(foodSpan - 1, static_cast<int>(FoodStep * i * width));
        const std::uint8_t* c = food + at * 4;
        if (c[0] > 100 && c[0] > c[1] + 25) ++full;
    }
    hunger = red > 0 && haveFood ? full : -1;  // only trusted while the hearts are there
}

// Where to look so that something thrown at "speed" blocks a tick lands on the target.
sdk::Vec3 leadAim(const sdk::Vec3& eye, const Target& target, float speed, float gravity) {
    const float dx = target.aim.x - eye.x, dz = target.aim.z - eye.z;
    const float ticks = std::sqrt(dx * dx + dz * dz) / speed * 1.07f;  // the air slows it
    return {target.aim.x + movingBy.x * ticks, target.aim.y + 0.5f * gravity * ticks * ticks,
            target.aim.z + movingBy.z * ticks};
}

void startAct(Act kind) {
    act = kind;
    actStep = 0;
    actTicks = 0;
}

void endAct(int pause) {
    act = Act::None;
    actPause = pause;
}

int actSlot() {
    switch (act) {
    case Act::Bow: return bowSlot;
    case Act::Crossbow: return crossbowSlot;
    case Act::Trident: return tridentSlot;
    case Act::Pearl: return pearlSlot;
    case Act::Web: return webSlot;
    default: return -1;
    }
}

bool holdsForAct(sdk::Player* player) {
    switch (act) {
    case Act::Bow: return holds(player, "bow", "bow") && !holds(player, "crossbow", "crossbow");
    case Act::Crossbow: return holds(player, "crossbow", "crossbow");
    case Act::Trident: return holds(player, "trident", "trident");
    case Act::Pearl: return holds(player, "ender_pearl", "enderPearl");
    case Act::Web: return holds(player, "web", "web");
    default: return false;
    }
}

// Runs one tick of the move. Step 0 takes the item, then each kind has its own steps.
void runAct(sdk::Player* player, const sdk::Vec3& eye, const Target& target, int difficulty) {
    ++actTicks;
    const bool shooting = act == Act::Bow || act == Act::Crossbow || act == Act::Trident;
    const int rest = shooting ? (difficulty == 2 ? 50 : 80) : difficulty == 2 ? 10 : 40;
    if (actSlot() < 0 || actTicks > 90) {
        endAct(rest);
        return;
    }
    if (actStep == 0) {
        if (holdsForAct(player)) {
            actStep = 1;
            actTicks = 0;
        } else if (actTicks > 24) {
            int* const gone[] = {nullptr, &bowSlot, &crossbowSlot, &tridentSlot, &pearlSlot, &webSlot};
            *gone[static_cast<int>(act)] = -1;
            endAct(rest);
        } else if (actTicks % 5 == 1) {
            tapAt(slotPoint(actSlot()));
        }
        return;
    }
    const auto next = [] {
        ++actStep;
        actTicks = 0;
    };
    switch (act) {
    case Act::Bow:
    case Act::Trident: {
        const float speed = act == Act::Bow ? 2.9f : 2.3f;
        const float missing = turnToward(player, eye, leadAim(eye, target, speed, 0.05f), 180.0f);
        if (actStep == 1) {
            if (missing < 20.0f && tapAt(UseButton, act == Act::Bow ? 1150 : 750)) next();
        } else if (actTicks > (act == Act::Bow ? 27 : 19)) {
            endAct(rest);
        }
        break;
    }
    case Act::Crossbow: {
        const float missing = turnToward(player, eye, leadAim(eye, target, 3.1f, 0.05f), 180.0f);
        if (actStep == 1) {
            if (tapAt(UseButton, 1400)) next();  // hold to load
        } else if (actStep == 2) {
            if (actTicks > 34 && missing < 6.0f && tapAt(UseButton)) next();  // tap to shoot
        } else if (actTicks > 6) {
            endAct(rest);
        }
        break;
    }
    case Act::Pearl: {
        const float missing = turnToward(player, eye, leadAim(eye, target, 1.5f, 0.03f), 180.0f);
        if (actStep == 1 && missing < 8.0f && actTicks > 3 && tapAt(UseButton)) {
            pearlPause = 60;
            endAct(rest);
        }
        break;
    }
    case Act::Web: {
        const sdk::AABB box = target.actor->bounds();
        const sdk::Vec3 feet{target.aim.x, box.min.y - 0.05f, target.aim.z};
        turnToward(player, eye, feet, 180.0f);
        if (actStep == 1 && actTicks > 2 && pitchError(player, eye, feet) < 8.0f && tapAt(UseButton)) {
            webPause = 200;
            endAct(rest);
        }
        break;
    }
    case Act::None:
        break;
    }
}

// Which move suits this target right now.
Act chooseAct(const sdk::Vec3& eye, const Target& target, int difficulty) {
    const float d = target.distance;
    const bool level = std::fabs(target.aim.y - eye.y) < 6.0f;  // not far below in a cave
    if (!level) return Act::None;
    if (target.player && webSlot >= 0 && webPause == 0 && d < 4.0f) return Act::Web;
    if (d >= 9.0f && crossbowSlot >= 0) return Act::Crossbow;
    if (d >= 9.0f && bowSlot >= 0) return Act::Bow;
    if (d >= 9.0f && tridentSlot >= 0) return Act::Trident;
    return Act::None;
}

// Where things are on the open inventory, taken from a picture of it.
Point bagPoint(int slot) {
    const int column = slot < 9 ? slot : (slot - 9) % 9;
    const float y = slot < 9 ? 817.0f : 589.0f + 72.0f * static_cast<float>((slot - 9) / 9);
    return {(1181.0f + 72.0f * static_cast<float>(column)) / 2340.0f, y / 1080.0f};
}
constexpr Point OffhandPoint{1468.0f / 2340.0f, 487.0f / 1080.0f};
constexpr Point ClosePoint{1766.0f / 2340.0f, 167.0f / 1080.0f};

bool bagTapped = false;  // the tap of this step is on its way
int bagTries = 0;

void nextBag(Bag step) {
    bagTapped = false;
    bag = step;
    bagTicks = 0;
}

void runBag(const void* player) {
    ++bagTicks;
    void* screen = container.load();
    switch (bag) {
    case Bag::Opening:
        if (screen && bagTicks > 2) {
            nextBag(Bag::Pick);
        } else if (!screen && bagTicks % 15 == 1) {
            tapAt(MoreButton);
        }
        if (bag == Bag::Opening && bagTicks > 40) {
            bag = Bag::None;  // the inventory did not open
            bagPause = 600;
        }
        break;
    case Bag::Pick:
        // Touch the item, then touch where it belongs, as a finger would.
        if (!screen) {
            nextBag(Bag::Close);
        } else if (!bagTapped) {
            if (bagTicks >= 3) bagTapped = tapAt(bagPoint(bagFrom), 40, true);
            if (bagTicks > 60) nextBag(Bag::Close);
        } else {
            nextBag(Bag::Place);
        }
        break;
    case Bag::Place:
        if (!screen) {
            nextBag(Bag::Close);
        } else if (!bagTapped) {
            if (bagTicks >= 2) bagTapped = tapAt(bagTo < 0 ? OffhandPoint : bagPoint(bagTo), 40, true);
            if (bagTicks > 60) nextBag(Bag::Close);
        } else if (bagTicks >= 7) {
            const bool done = bagTo < 0 ? stackIs(offhandOf(player), "totem") : !emptyStack(bagStack(player, bagTo));
            bagPause = done ? 10 : 200;
            if (!done && ++bagTries < 3) {
                bagPause = 10;
                nextBag(Bag::Pick);
            } else if (done && needRefill(player, bagFrom, bagTo)) {
                // Something else run out too: fetch it while the bag is open.
                bagTries = 0;
                nextBag(Bag::Pick);
            } else {
                bagTries = 0;
                nextBag(Bag::Close);
            }
        }
        break;
    case Bag::Close:
        if (screen && bagTicks % 6 == 1 && bagTicks < 40) {
            // The cross first, the back key if that did not do it.
            if (bagTicks < 6) tapAt(ClosePoint, 40, true);
            else tap::back();
        } else if (!screen && bagTicks > 2) {
            bag = Bag::None;
            scanSlot = 0;  // look through the hotbar again
            scanWait = 0;
        } else if (bagTicks > 100) {
            bag = Bag::None;
        }
        break;
    case Bag::None:
        break;
    }
}

// Runs one tick of the mace move.
bool boosted = false;     // the rocket for the way down has been used
bool healNeeded = false;  // the hearts are low: finish safely and eat

void runCombo(sdk::Player* player, const sdk::Vec3& eye, const Target& target, int difficulty) {
    ++comboTicks;
    const float flatX = target.aim.x - eye.x, flatZ = target.aim.z - eye.z;
    const float flat = std::sqrt(flatX * flatX + flatZ * flatZ);
    const int rest = difficulty == 2 ? 15 : 60;
    // A step that takes far too long means something went wrong: give up and look again.
    if (comboTicks > 120) {
        endCombo(rest);
        if (combo == Combo::None) {
            scanSlot = 0;
            scanWait = 0;
        }
        return;
    }
    if (combo == Combo::PickElytra || combo == Combo::Wear || combo == Combo::Glide) {
        const float yaw = player->rotation().y / 57.29578f;
        const bool far = flat > 0.5f;
        const sdk::Vec3 up{eye.x + (far ? flatX / flat : -std::sin(yaw)), eye.y + 4.0f,
                           eye.z + (far ? flatZ / flat : std::cos(yaw))};
        turnToward(player, eye, up, 180.0f);
    }
    switch (combo) {
    case Combo::PickWind:
        if (holds(player, "wind_charge", "windCharge")) nextStep(Combo::Retreat);
        else if (comboTicks % 3 == 1) tapAt(slotPoint(windSlot));
        break;
    case Combo::Retreat: {
        // Run away from the target first, so it cannot knock us off the move.
        if (flat >= 3.5f || comboTicks > 16) {
            nextStep(Combo::LookDown);
            break;
        }
        const sdk::Vec3 away{eye.x - flatX, eye.y, eye.z - flatZ};
        wantForward = turnToward(player, eye, away, 180.0f) < 60.0f;
        break;
    }
    case Combo::LookDown: {
        // Down, but already facing the target again.
        const float near = flat > 0.01f ? 0.2f / flat : 0.0f;
        const sdk::Vec3 below{eye.x + flatX * near, eye.y - 4.0f, eye.z + flatZ * near};
        turnToward(player, eye, below, 180.0f);
        if (player->rotation().x > 78.0f) {
            comboStartY = eye.y;
            nextStep(Combo::Jump);
        }
        break;
    }
    case Combo::Jump:
        // Jump and "+" in the same tick, which throws the player highest.
        wantJump = comboTicks <= 3;
        // The mace is picked straight after, in the same go.
        if (tapBoth(UseButton, slotPoint(maceSlot))) {
            wantJump = true;
            smashes = 0;
            flights = 0;
            swings = 0;
            damagedBefore = damaged;
            lunged = false;
            stillTicks = 0;
            nextStep(Combo::PickMace);
        }
        break;
    case Combo::PickMace:
        wantJump = comboTicks <= 2;
        // Chestplate on: now turn round to the mob.
        if (flights > 0) turnToward(player, eye, target.aim, 180.0f);
        if (holds(player, "mace", "mace")) nextStep(Combo::Air);
        else if (comboTicks % 2 == 1) tapAt(slotPoint(maceSlot));
        else if (comboTicks > 24) nextStep(Combo::Air);
        break;
    case Combo::Air: {
        const float missing = turnToward(player, eye, target.aim, 180.0f);
        wantForward = flat > 2.6f;
        wantBack = flat < 1.6f;
        if (spearSlot >= 0 && !lunged && flat > 9.0f && eye.y - target.aim.y > 5.0f) {
            nextStep(Combo::PickSpear);
            break;
        }
        const bool aimed = (flat < 1.5f || missing < 45.0f) && pitchError(player, eye, target.aim) < 45.0f;
        const bool maceInHand = holds(player, "mace", "mace");
        // A mace only smashes while falling: swing in the air on the way down, never on the way
        // up (the mob would shrug off the real hit) and not once on the ground.
        const bool dropping = falling && fallStartY - eye.y > 1.5f;
        // A little before it is in reach, because the tap takes a moment to arrive.
        const float reach = 4.5f + std::min(1.0f, -std::min(0.0f, rise));
        const bool strike = dropping && (aimed || target.distance < 2.5f) && target.distance <= reach;
        // Mace not out yet: take it and swing in one go.
        const bool swung = strike && (maceInHand ? tapAt(AttackButton) : tapBoth(slotPoint(maceSlot), AttackButton));
        if (!strike && !maceInHand && comboTicks % 2 == 1) tapAt(slotPoint(maceSlot));
        if (swung) {
            ++hits;
            ++swings;
            struck = target.actor;
            struckTicks = 12;
        }
        const bool landed = damaged > damagedBefore;
        // Once on the ground the chance is gone: go up again.
        const bool down = comboTicks > 15 && stillTicks > 4;
        if (landed || down) {
            if (landed) ++smashes;
            damagedBefore = damaged;
            fallStartY = eye.y;
            nextStep(Combo::Bounce);
        } else if (comboTicks == 15 && eye.y < comboStartY + 2.0f && flights == 0) {
            endCombo(rest);  // the wind charge did not lift us
        }
        break;
    }
    case Combo::Bounce:
        turnToward(player, eye, target.aim, 180.0f);
        if (comboTicks >= 2) {
            // Straight back up with the elytra, again and again while there are rockets.
            if (difficulty > 0 && elytraSlot >= 0 && rocketSlot >= 0 && flights < MaxFlights) {
                ++flights;
                pressedAgain = false;
                nextStep(Combo::PickElytra);
            } else {
                endCombo(rest);
            }
        }
        break;
    case Combo::PickSpear:
        turnToward(player, eye, target.aim, 180.0f);
        if (holds(player, "spear", "spear")) nextStep(Combo::Lunge);
        else if (comboTicks % 3 == 1) tapAt(slotPoint(spearSlot));
        else if (comboTicks > 20) nextStep(Combo::PickMace);
        break;
    case Combo::Lunge:
        // One jab with Lunge carries the player over to the target, then the mace comes out.
        if (turnToward(player, eye, target.aim, 180.0f) < 20.0f && tapAt(AttackButton)) {
            lunged = true;
            nextStep(Combo::PickMace);
        } else if (comboTicks > 10) {
            nextStep(Combo::PickMace);
        }
        break;
    case Combo::PickElytra:
        if (wearingElytra) {
            nextStep(Combo::Glide);
        } else if (holds(player, "elytra", "elytra")) {
            if (tapAt(UseButton)) nextStep(Combo::Wear);
        } else if (comboTicks % 3 == 1) {
            tapAt(slotPoint(elytraSlot));
        } else if (comboTicks > 30) {
            nextStep(Combo::Air);
        }
        break;
    case Combo::Wear:
        if (holds(player, "chestplate", "chestplate")) {
            wearingElytra = true;
            nextStep(Combo::Glide);
        } else if (comboTicks > 40) {
            endCombo(rest);
        } else if (comboTicks % 6 == 0 && holds(player, "elytra", "elytra")) {
            tapAt(UseButton);
        }
        break;
    case Combo::Glide:
        // From the ground it takes two jumps: one to leave it, one to open the elytra.
        if (comboTicks == 1) glideFromGround = !falling && std::fabs(rise) < 0.05f;
        wantJump = comboTicks <= 2 || (glideFromGround && comboTicks >= 5 && comboTicks <= 6);
        if (comboTicks % 4 == 1 && !holds(player, "firework", "firework")) tapAt(slotPoint(rocketSlot));
        if (comboTicks >= (glideFromGround ? 7 : 3)) nextStep(Combo::Rocket);
        break;
    case Combo::Rocket:
    case Combo::Climb: {
        const float lean = flat > 0.01f ? std::clamp(flat / 8.0f, 0.15f, 1.0f) / flat : 0.0f;
        const sdk::Vec3 up{eye.x + flatX * lean, eye.y + 4.0f, eye.z + flatZ * lean};
        turnToward(player, eye, up, 180.0f);
        if (combo == Combo::Climb) {
            // No push from the rocket means the elytra did not open: jump once more.
            if (comboTicks == 6 && rise < 0.35f && !pressedAgain) {
                pressedAgain = true;
                nextStep(Combo::Glide);
            } else if (comboTicks >= 8 || eye.y - target.aim.y >= 8.0f) {
                nextStep(Combo::Dive);
            }
        } else if (holds(player, "firework", "firework")) {
            if (player->rotation().x < -50.0f && tapAt(UseButton)) nextStep(Combo::Climb);
        } else if (comboTicks % 4 == 1) {
            tapAt(slotPoint(rocketSlot));
        }
        if (combo == Combo::Rocket && comboTicks > 30) endCombo(rest);
        break;
    }
    case Combo::PickChest:
        turnToward(player, eye, target.aim, 180.0f);
        if (holds(player, "chestplate", "chestplate")) {
            if (tapBoth(UseButton, slotPoint(maceSlot))) nextStep(Combo::Unwear);
        } else if (comboTicks % 3 == 1) {
            tapAt(slotPoint(elytraSlot));
        }
        break;
    case Combo::Unwear:
        turnToward(player, eye, target.aim, 180.0f);
        // Done when the slot the chestplate came from now holds the elytra.
        if (stackIs(bagStack(player, elytraSlot), "elytra") || holds(player, "elytra", "elytra")) {
            wearingElytra = false;
            if (healNeeded) {
                combo = Combo::None;  // go and eat instead
                comboPause = 60;
            } else {
                nextStep(Combo::PickMace);
            }
        } else if (comboTicks % 5 == 0) {
            // It did not take: hold the chestplate and try again.
            if (holds(player, "chestplate", "chestplate")) tapAt(UseButton);
            else tapAt(slotPoint(elytraSlot));
        }
        break;
    case Combo::Dive: {
        // Down to the mob fast with the elytra on, aimed a little over it so the ground is not hit.
        const sdk::Vec3 over{target.aim.x, target.aim.y + 1.5f, target.aim.z};
        const float missing = turnToward(player, eye, over, 180.0f);
        if (comboTicks == 1) boosted = false;
        // One more rocket, now pointing at the mob.
        if (!boosted && missing < 25.0f && target.distance > 8.0f && holds(player, "firework", "firework")) {
            boosted = tapAt(UseButton);
            break;
        }
        const bool ready = holds(player, "chestplate", "chestplate");
        if (!ready && comboTicks % 3 == 2) tapAt(slotPoint(elytraSlot));
        // Change only when about to arrive.
        const bool near = target.distance < 3.0f + speed * 3.0f;
        const bool low = rise < 0.0f && eye.y - target.aim.y < 1.0f - rise * 2.0f;
        if (ready && (near || low || comboTicks > 60) && tapBoth(UseButton, slotPoint(maceSlot))) nextStep(Combo::Unwear);
        else if (comboTicks > 90) nextStep(Combo::PickChest);
        break;
    }
    case Combo::None:
        break;
    }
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
    carriedItem = reinterpret_cast<CarriedFn>(memory::resolve(Id::PlayerGetCarriedItem));
    Found found;
    dl_iterate_phdr(visitModule, &found);
    if (found.named && found.id == BuildId) {
        ServerTick<0>::install(found.base);
        ServerTick<1>::install(found.base);
    }
    __android_log_print(ANDROID_LOG_INFO, "PvpBot", "server slots %d", tickSlotsHooked);

    events::bus().subscribe<events::FrameEvent>([](auto&) {
        ++frames;
        EGLint width = 0, height = 0;
        const EGLDisplay display = eglGetCurrentDisplay();
        const EGLSurface surface = eglGetCurrentSurface(EGL_DRAW);
        if (eglQuerySurface(display, surface, EGL_WIDTH, &width) &&
            eglQuerySurface(display, surface, EGL_HEIGHT, &height) && width > height) {
            screenWidth = width;
            screenHeight = height;
            readHearts(width, height);
        }
    });
    pl::input::registerTouchCallback([](const pl::input::TouchEvent& event) {
        const int action = event.action & 0xFF;
        if (action != 0 && action != 5) return false;  // only a finger going down
        if (tap::busy()) {  // our own tap coming back
            echoX = event.x;
            echoY = event.y;
            ++echoTaps;
        }
        return false;
    });
    selectSlot = reinterpret_cast<SelectSlotFn>(
        memory::resolve(memory::SignatureId::ContainerScreenControllerOnContainerSlotSelected));
    offhandOf = reinterpret_cast<OffhandFn>(memory::resolve(memory::SignatureId::ActorGetOffhandSlot));
    events::bus().subscribe<events::ScreenStateEvent>([](auto& event) {
        if (event.screen != events::ScreenKind::Container) return;
        if (event.phase == events::ScreenPhase::Opened) container = event.controller;
        else if (container.load() == event.controller) container = nullptr;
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
    if (!player || (!wantForward && !wantBack && !wantStrafe && !wantJump && !moving && !jumping)) return;
    auto* input = sdk::moveInputComponent(player);
    if (!input) return;
    const bool active = enabled && m_running;
    const bool forward = active && wantForward;
    const bool back = active && wantBack && !forward;
    const bool jump = active && wantJump;
    const int strafe = active ? wantStrafe : 0;
    if (forward || back || strafe || moving) {
        input->mRawInputState.set(MoveInputState::Flag::Up, forward);
        input->mRawInputState.set(MoveInputState::Flag::Down, back);
        input->mRawInputState.set(MoveInputState::Flag::Left, strafe > 0);
        input->mRawInputState.set(MoveInputState::Flag::Right, strafe < 0);
        input->mRawInputState.mAnalogMoveVector = {static_cast<float>(strafe),
                                                   forward ? 1.0f : back ? -1.0f : 0.0f};
        input->mRawInputState.set(MoveInputState::Flag::SprintDown, forward && m_difficulty > 0);
    }
    if (jump || jumping) input->mRawInputState.set(MoveInputState::Flag::JumpDown, jump);
    moving = forward || back || strafe;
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
    wantForward = wantBack = wantJump = false;
    wantStrafe = 0;
    if (!enabled) return;
    readTouches();

    if (!m_running) {
        show("BOT OFF - press the sword button", 0xFFFF5555U);
        calibration = {};  // measured again at the next start
        scanSlot = 0;      // and the hotbar is looked through again
        combo = Combo::None;
        comboPause = 60;
        flee = Flee::None;
        act = Act::None;
        bag = Bag::None;
        lostTicks = 0;
        scanWait = 0;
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
    rise = eye.y - previousY;
    speed = std::min(3.0f, std::sqrt((eye.x - before.x) * (eye.x - before.x) + rise * rise +
                                     (eye.z - before.z) * (eye.z - before.z)));
    before = eye;
    stillTicks = std::fabs(eye.y - previousY) < 0.02f ? stillTicks + 1 : 0;
    previousY = eye.y;
    if (comboPause > 0) --comboPause;

    const int hurt = player->hurtTime();
    const bool wasHit = hurt > lastHurt;
    lastHurt = hurt;
    if (cooldown > 0) --cooldown;

    if (!ownWorld()) {
        show("BOT: works only in YOUR world", 0xFFFF5555U);
        return;
    }
    if (!level || !getActors || !isPlayer || !turnDelta || !carriedItem) {
        show("BOT: game version not supported", 0xFFFF5555U);
        return;
    }

    if (bagPause > 0) --bagPause;
    const bool onGround = stillTicks > 3;
    if (bag == Bag::None && bagPause == 0 && offhandOf && !wearingElytra && (onGround || needTotem(player)) && scanSlot >= 9 &&
        m_difficulty > 0 && !container.load()) {
        if (needTotem(player)) {
            // The totem popped: a new one comes before anything else.
            bagFrom = findInBag(player, "totem", 0);
            bagTo = -1;
            combo = Combo::None;
            act = Act::None;
            flee = Flee::None;
            nextBag(Bag::Opening);
        } else if (combo == Combo::None && act == Act::None && flee == Flee::None && needRefill(player, bagFrom, bagTo)) {
            nextBag(Bag::Opening);
        }
    }
    if (bag != Bag::None) {
        runBag(player);
        show(bagTo < 0 ? "BOT 0.36 BAG: new totem" : "BOT 0.36 BAG: refill", 0xFF00FFFFU);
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

    const Target* best = nullptr;
    for (const auto& t : near) {
        // Players only when switched on, and then before any mob.
        if (t.player && !m_fightPlayers) continue;
        if (!best || (t.player && !best->player) || (t.player == best->player && t.distance < best->distance)) best = &t;
    }
    // In the middle of a mace move another mob coming nearer must not steal the aim.
    if (combo != Combo::None) {
        for (const auto& t : near) {
            if (t.actor == locked) best = &t;
        }
        if (best) locked = best->actor;
    }

    char line[320];
    const char* const skillName = DifficultyNames[std::clamp(m_difficulty.load(), 0, 2)];
    const bool smash = falling && fallStartY - eye.y > 3.0f;
    Weapon weapon = Weapon::Hand;

    if (fleePause > 0) --fleePause;
    readVitals(player);
    const int seen = hearts;
    // Hearts unknown: after a few hits taken, assume it is time to eat.
    static int hitsTaken = 0;
    if (wasHit) ++hitsTaken;
    if (seen >= 0) hitsTaken = 0;
    static int sinceMeal = 0;
    if (hunger < 0) ++sinceMeal;
    else sinceMeal = 0;
    if (sinceMeal > 20 * 90 && carrotSlot >= 0 && flee == Flee::None && fleePause == 0 && combo == Combo::None &&
        act == Act::None && m_difficulty > 0 && scanSlot >= 9 && calibration.done) {
        sinceMeal = 0;
        startFlee(true);
    }
    if (seen < 0 && hitsTaken >= 4 && flee == Flee::None && fleePause == 0 && combo == Combo::None &&
        act == Act::None && appleSlot >= 0 && m_difficulty > 0 && scanSlot >= 9 && calibration.done) {
        hitsTaken = 0;
        startFlee(false);
    }
    lowTicks = seen >= 1 && seen <= LowHearts ? lowTicks + 1 : 0;
    healNeeded = lowTicks > 6 && appleSlot >= 0 && m_difficulty > 0;
    if (flee == Flee::None && fleePause == 0 && lowTicks > 6 && scanSlot >= 9 && m_difficulty > 0 &&
        calibration.done) {
        // With the elytra on, the chestplate goes back first; anything else stops at once.
        if (combo != Combo::None && wearingElytra && elytraSlot >= 0) {
            if (combo != Combo::PickChest && combo != Combo::Unwear) nextStep(Combo::PickChest);
        } else {
            combo = Combo::None;
            comboPause = 60;
            startFlee(false);
        }
    }
    // Nothing close and some hearts missing: eat before the next fight.
    if (flee == Flee::None && act == Act::None && combo == Combo::None && fleePause == 0 && scanSlot >= 9 &&
        appleSlot >= 0 && m_difficulty > 0 && seen >= 1 && seen <= 6 && (!best || best->distance > 12.0f)) {
        forHunger = false;
        flee = Flee::Apple;
        fleeTicks = 0;
        meals = 0;
    }
    const int food = hunger;
    hungryTicks = food >= 0 && food <= 7 ? hungryTicks + 1 : 0;
    if (flee == Flee::None && fleePause == 0 && hungryTicks > 6 && carrotSlot >= 0 && scanSlot >= 9 &&
        m_difficulty > 0 && calibration.done) {
        if (food <= 4) {
            // Nearly too hungry to sprint: get away first, then eat.
            combo = Combo::None;
            startFlee(true);
        } else if (combo == Combo::None && act == Act::None && (!best || best->distance > 12.0f)) {
            startFlee(true);
            flee = Flee::Apple;
        }
    }
    // A mace on its way down: drop everything on the ground and sprint out from under it.
    watchSky(eye, near);
    const bool grounded = combo == Combo::None || combo == Combo::PickWind || combo == Combo::Retreat ||
                          combo == Combo::LookDown;
    if (dodgeTicks > 0 && grounded && !falling && m_difficulty > 0 && calibration.done) {
        --dodgeTicks;
        combo = Combo::None;
        act = Act::None;
        const sdk::Vec3 away{2.0f * eye.x - dodgeFrom.x, eye.y, 2.0f * eye.z - dodgeFrom.z};
        wantForward = turnToward(player, eye, away, 180.0f) < 70.0f;
        wantJump = dodgeTicks % 8 >= 6;
        show("BOT 0.36 DODGE: mace coming", 0xFFFF8800U);
        return;
    }
    if (dodgeTicks > 0) --dodgeTicks;

    if (flee != Flee::None) {
        act = Act::None;
        runFlee(player, eye, best);
        constexpr const char* Steps[] = {"", "spear", "running", "take food", "eating"};
        std::snprintf(line, sizeof line, "BOT EAT: %s | hp %d | food %d", Steps[static_cast<int>(flee)], seen, food);
        show(line, 0xFFFFFF00U);
        return;
    }

    if (actPause > 0) --actPause;
    if (webPause > 0) --webPause;
    if (pearlPause > 0) --pearlPause;
    // How the target is moving, to shoot ahead of it.
    if (best && best->actor == movingActor) {
        movingBy = {best->aim.x - movingAt.x, 0.0f, best->aim.z - movingAt.z};
    } else {
        movingBy = {};
    }
    movingActor = best ? best->actor : nullptr;
    if (best) movingAt = best->aim;

    if (best && best->distance < 8.0f) nearTicks = 100;
    else if (nearTicks > 0) --nearTicks;
    // It ran or pearled away: follow at once. A pearl costs hearts, so not when low.
    if (best && act == Act::None && combo == Combo::None && m_difficulty > 0 && scanSlot >= 9 && calibration.done &&
        pearlSlot >= 0 && pearlPause == 0 && (seen < 0 || seen > 4) &&
        std::fabs(best->aim.y - eye.y) < 10.0f &&
        ((nearTicks > 0 && best->distance >= 10.0f) || (m_difficulty == 2 && best->distance >= 16.0f))) {
        nearTicks = 0;
        startAct(Act::Pearl);
    }
    if (best && act == Act::None && combo == Combo::None && actPause == 0 && m_difficulty > 0 &&
        scanSlot >= 9 && calibration.done) {
        const Act next = chooseAct(eye, *best, m_difficulty);
        if (next != Act::None) startAct(next);
    }
    if (act != Act::None) {
        if (!best) {
            endAct(10);
        } else {
            runAct(player, eye, *best, m_difficulty);
            std::snprintf(line, sizeof line, "BOT: %s %.1f | step %d | hp %d", ActNames[static_cast<int>(act)],
                          best->distance, actStep, seen);
            show(line, 0xFF00FFFFU);
            return;
        }
    }

    if (combo == Combo::None && !equip(player, smash, weapon)) {
        std::snprintf(line, sizeof line, "BOT 0.36: checking hotbar %d/9 | taps %d stuck %d%s%s | r%d", scanSlot + 1,
                      echoTaps.load(), tap::stuck(), tap::busy() ? " busy" : "", tap::failed() ? " REFUSED" : "",
                      restarts);
        show(line, 0xFF00FF00U);
        return;
    }
    if (!best) {
        std::snprintf(line, sizeof line, "BOT ON %s: no target", skillName);
        show(line, 0xFF00FF00U);
        return;
    }

    if (!calibrate(player)) {
        std::snprintf(line, sizeof line, "BOT 0.36 ON: learning to turn... do not touch | stuck %d | r%d", tap::stuck(), restarts);
        show(line, 0xFF00FF00U);
        return;
    }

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

    // Start the mace move when close, standing, and both the mace and wind charges are there.
    if (combo == Combo::None && comboPause == 0 && m_difficulty > 0 && maceSlot >= 0 && windSlot >= 0 &&
        stillTicks > 2 && best->distance < 6.0f) {
        locked = best->actor;
        nextStep(Combo::PickWind);
    }
    if (combo != Combo::None) {
        runCombo(player, eye, *best, m_difficulty);
        constexpr const char* Steps[] = {"", "wind charge", "back off", "look down", "jump", "mace", "in the air",
                                         "bounce", "spear", "lunge",
                                         "elytra", "wear", "glide", "rocket", "climb", "chestplate", "armor on", "dive at it"};
        std::snprintf(line, sizeof line, "BOT 0.36 MACE: %s | smash %d | taps %d real %d | hp %d%s",
                      Steps[static_cast<int>(combo)], smashes, hits, damaged, seen,
                      vitalsFromGame ? "" : " (screen)");
        show(line, 0xFF00FFFFU);
        return;
    }

    const float missing = turnToward(player, eye, best->aim, skill.turnStep);
    // Stay at the edge of reach: come closer only to hit, and step back when it gets near.
    wantForward = best->distance > skill.reach - 0.2f && missing < 30.0f;
    wantBack = m_difficulty > 0 && best->distance < skill.reach - 0.8f && missing < 45.0f;
    // Still looking the wrong way after three seconds: measure the turning again.
    lostTicks = missing > 45.0f ? lostTicks + 1 : 0;
    if (lostTicks > 60) {
        calibration = {};
        lostTicks = 0;
    }

    if (m_difficulty > 0) {
        // Circle around the target, changing side now and then and after being hit.
        if (wasHit || ++strafeTicks > 25) {
            strafeSide = -strafeSide;
            strafeTicks = 0;
        }
        if (best->distance < skill.reach + 1.0f && missing < 30.0f) wantStrafe = strafeSide;
        if (resetTicks > 0) {
            --resetTicks;
            wantForward = false;
        }
        // Jumping the moment we are hit shortens the knockback.
        if (m_difficulty == 2 && wasHit) wantJump = true;
    }

    // A sword gets jumps for critical hits.
    const bool close = best->distance < skill.reach + 0.5f;
    if ((weapon == Weapon::Sword || weapon == Weapon::Mace) && m_difficulty > 0 && close && cooldown <= 3) wantJump = true;
    bool ready = cooldown == 0;
    if (weapon == Weapon::Mace && smash) ready = true;
    const bool waitForCrit = false;  // hits come as fast as a player taps

    if (ready && !waitForCrit &&
        weapon != Weapon::Spear && best->distance <= skill.reach && missing < 15.0f && tapAt(AttackButton)) {
        ++hits;
        struck = best->actor;
        struckTicks = 9;  // the game says within this time whether it landed
        critWait = 0;
        if (m_difficulty > 0 && hits % 5 == 0) resetTicks = 3;
        const int extra = weapon == Weapon::Axe ? 3 : weapon == Weapon::Mace ? 6 : 0;
        cooldown = m_difficulty > 0 ? 1 : skill.hitDelay + extra;
        fallStartY = eye.y;
    }

    std::snprintf(line, sizeof line, "BOT 0.36 ON %s: %s %.1f | %s | hp %d food %d | taps %d real %d%s | %s%s", skillName,
                  best->player ? "player" : "mob", best->distance, WeaponNames[static_cast<int>(weapon)],
                  seen, food, hits, damaged, tap::failed() ? " | taps REFUSED" : "",
                  vitalsFromGame ? "hp from game" : VitalStages[vitalStage], vitalsFromGame ? "" : vitalTrace);
    show(line, 0xFF00FF00U);
}

void PvpBotModule::apply(std::string_view key, std::string_view value) {
    if (key == "fightPlayers") m_fightPlayers = value == "true";
    if (key != "difficulty") return;
    const auto first = value.substr(0, value.find(','));
    for (int i = 0; i < 3; ++i) {
        if (first == DifficultyNames[i]) m_difficulty = i;
    }
}

bool PvpBotModule::onMenuConfigChanged(std::string_view key, std::string_view value) {
    apply(key, value);
    return key == "difficulty" || key == "fightPlayers";
}

void PvpBotModule::loadConfig(const nlohmann::json& j) {
    Module::loadConfig(j);
    if (j.contains("difficulty")) apply("difficulty", j["difficulty"].get<std::string>());
    if (j.contains("fightPlayers")) m_fightPlayers = j["fightPlayers"].get<bool>();
}

// A text with commas becomes a list in the menu: the current choice first, then all choices.
void PvpBotModule::saveConfig(nlohmann::json& j) {
    Module::saveConfig(j);
    j["difficulty"] = std::string(DifficultyNames[m_difficulty.load()]) + ",Easy,Hard,Impossible";
    j["fightPlayers"] = m_fightPlayers.load();
}
