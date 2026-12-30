// PvP Bot: fights with the local player's character, only in a world that runs on this device.
// Built on BedrockTools, Copyright (c) 2026 RadiantByte (MIT).
// The server tick pattern comes from LiveReroll, Copyright 2026 TheRealBatu (Apache 2.0).
#include "pvpbot.hpp"

#include <bedrocktools/memory/Signatures.hpp>
#include <bedrocktools/events/EventBus.hpp>
#include <bedrocktools/events/Events.hpp>
#include <bedrocktools/sdk/input/MoveInput.hpp>
#include <bedrocktools/sdk/world/Actor.hpp>

#include <pl/ModMenu.hpp>

#include <algorithm>
#include <android/log.h>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <elf.h>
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

constexpr const char* ButtonId = "pvpbot.button";
constexpr const char* MenuId = "pvpbot.bedrocktools.PvP Bot";
constexpr std::uint32_t MobCategory = 2;

constexpr const char* TypeNames[] = {"Sword", "Axe", "Mace"};
constexpr const char* DifficultyNames[] = {"Easy", "Hard", "Impossible"};
constexpr const char* PlayerNames[] = {"Never", "IfHit", "Always"};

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
float lastY = 0.0f;
float fallStartY = 0.0f;
bool falling = false;
bool moving = false;
bool jumping = false;
bool wantForward = false;
bool wantJump = false;

// How much the view turns for one unit of turn input, learned while running.
float gain[2] = {1.0f, 1.0f};
float sent[2] = {0.0f, 0.0f};
sdk::Vec2 lastRotation{};

void forgetPlayer() {
    gameMode = nullptr;
    gameModeTable = nullptr;
    gameModeOffset = -1;
    aggressor.clear();
    aggressorTicks = 0;
    lastHurt = 0;
    sent[0] = sent[1] = 0.0f;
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

// Turns toward the point and returns how many degrees are still missing horizontally.
float turnToward(sdk::Player* player, const sdk::Vec3& eye, const sdk::Vec3& point, float step) {
    constexpr float Degrees = 57.29578f;
    const float dx = point.x - eye.x, dy = point.y - eye.y, dz = point.z - eye.z;
    const float wantYaw = std::atan2(-dx, dz) * Degrees;
    const float wantPitch = -std::atan2(dy, std::sqrt(dx * dx + dz * dz)) * Degrees;
    const sdk::Vec2 now = player->rotation();  // x = pitch, y = yaw
    const float moved[2] = {wrap(now.y - lastRotation.y), now.x - lastRotation.x};
    for (int axis = 0; axis < 2; ++axis) {
        if (std::fabs(sent[axis]) < 2.0f || std::fabs(moved[axis]) < 0.2f) continue;
        const float seen = std::clamp(moved[axis] / sent[axis], -10.0f, 10.0f);
        if (std::fabs(seen) > 0.05f) gain[axis] = gain[axis] * 0.5f + seen * 0.5f;
        if (std::fabs(gain[axis]) < 0.05f) gain[axis] = seen < 0 ? -0.05f : 0.05f;
    }
    const float yawError = wrap(wantYaw - now.y);
    const float error[2] = {yawError, wantPitch - now.x};
    sdk::Vec2 delta{std::clamp(error[0], -step, step) / gain[0], std::clamp(error[1], -step, step) / gain[1]};
    delta.x = std::clamp(delta.x, -400.0f, 400.0f);
    delta.y = std::clamp(delta.y, -400.0f, 400.0f);
    sent[0] = delta.x;
    sent[1] = delta.y;
    lastRotation = now;
    if (turnDelta) turnDelta(player, &delta);
    return std::fabs(yawError);
}

}

PvpBotModule::PvpBotModule()
    : Module("PvP Bot", "Fights with your character in your own world. Turn it on with the BOT button.") {}

void PvpBotModule::onInit() {
    using Id = memory::SignatureId;
    getActors = reinterpret_cast<GetActorsFn>(memory::resolve(Id::LevelGetRuntimeActorList));
    isPlayer = reinterpret_cast<IsPlayerFn>(memory::resolve(Id::ActorIsPlayer));
    turnDelta = reinterpret_cast<TurnDeltaFn>(memory::resolve(Id::LocalPlayerApplyTurnDelta));
    attack = reinterpret_cast<AttackFn>(memory::resolve(Id::GameModeAttackInternal));

    Found found;
    dl_iterate_phdr(visitModule, &found);
    if (found.named && found.id == BuildId) {
        ServerTick<0>::install(found.base);
        ServerTick<1>::install(found.base);
    }
    __android_log_print(ANDROID_LOG_INFO, "PvpBot", "server slots %d", tickSlotsHooked);

    events::bus().subscribe<events::AttackEvent>([](auto& event) {
        captureGameMode(static_cast<const sdk::Player*>(lastPlayer), event.gameMode);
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
    button.label = "BOT";
    button.behavior = pl::modmenu::ButtonBehavior::Click;
    button.stylePreset = pl::modmenu::ButtonStylePreset::Accent;
    button.onEvent = [this](std::string_view, pl::modmenu::ButtonEvent event, float) {
        if (event != pl::modmenu::ButtonEvent::Click) return;
        const bool on = !m_running.load();
        m_running = on;
        if (on) show("BOT ON", 0xFF00FF00U);
        else show("BOT OFF", 0xFFFF5555U);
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

    static int idle = 0;
    if (!m_running) {
        // Leave the "BOT OFF" message up for a moment, then clear the screen.
        if (idle < 60 && ++idle == 60) clearText();
        lastHurt = player->hurtTime();
        return;
    }
    idle = 0;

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
    const int playerRule = m_players;
    const int type = m_type;

    std::vector<Target> near;
    for (void* raw : getActors(level)) {
        if (!raw || raw == player) continue;
        auto* actor = static_cast<sdk::Actor*>(raw);
        const bool human = isPlayer(raw);
        if (!human && !(m_mobs && actor->hasCategory(MobCategory))) continue;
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
        if (t.player) {
            if (playerRule == 0) continue;
            if (playerRule == 1 && (aggressor.empty() ||
                static_cast<sdk::Player*>(t.actor)->name() != aggressor)) continue;
        }
        if (!best || t.distance < best->distance) best = &t;
    }

    char line[160];
    void* const mode = currentGameMode(player);
    if (!best) {
        sent[0] = sent[1] = 0.0f;
        std::snprintf(line, sizeof line, "BOT %s %s: no target%s", TypeNames[type],
                      DifficultyNames[m_difficulty.load()], mode ? "" : " | hit something once");
        show(line, 0xFF00FF00U);
        return;
    }

    const float missing = turnToward(player, eye, best->aim, skill.turnStep);
    wantForward = m_follow && best->distance > skill.reach - 0.8f && missing < 30.0f;

    // Sword: jump to land critical hits. Mace: hit on the way down from a height.
    const bool close = best->distance < skill.reach + 0.5f;
    if (type == 0 && m_difficulty > 0 && close && cooldown <= 3) wantJump = true;
    bool ready = cooldown == 0;
    if (type == 2 && falling && fallStartY - eye.y > 1.5f) ready = true;
    const bool waitForCrit = type == 0 && m_difficulty == 2 && !falling && cooldown == 0 && wantJump;

    if (mode && ready && !waitForCrit && best->distance <= skill.reach && missing < 25.0f) {
        const sdk::Vec3 point = best->aim;
        attack(mode, best->actor, true, &point);
        ++hits;
        const int extra = type == 1 ? 3 : type == 2 ? 6 : 0;
        cooldown = skill.hitDelay + extra;
        fallStartY = eye.y;
    }

    std::snprintf(line, sizeof line, "BOT %s %s: %s %.1f | turn %.0f | hits %d%s", TypeNames[type],
                  DifficultyNames[m_difficulty.load()], best->player ? "player" : "mob", best->distance,
                  missing, hits, mode ? "" : " | hit something once");
    show(line, 0xFF00FF00U);
}

void PvpBotModule::apply(std::string_view key, std::string_view value) {
    const auto first = value.substr(0, value.find(','));
    const auto pick = [&](const char* const (&names)[3], std::atomic<int>& out) {
        for (int i = 0; i < 3; ++i) {
            if (first == names[i]) out = i;
        }
    };
    if (key == "pvpType") pick(TypeNames, m_type);
    else if (key == "difficulty") pick(DifficultyNames, m_difficulty);
    else if (key == "attackPlayers") pick(PlayerNames, m_players);
    else if (key == "attackMobs") m_mobs = first == "true";
    else if (key == "walkToTarget") m_follow = first == "true";
}

bool PvpBotModule::onMenuConfigChanged(std::string_view key, std::string_view value) {
    apply(key, value);
    return key == "pvpType" || key == "difficulty" || key == "attackPlayers" ||
           key == "attackMobs" || key == "walkToTarget";
}

void PvpBotModule::loadConfig(const nlohmann::json& j) {
    Module::loadConfig(j);
    for (const char* key : {"pvpType", "difficulty", "attackPlayers"}) {
        if (j.contains(key)) apply(key, j[key].get<std::string>());
    }
    if (j.contains("attackMobs")) m_mobs = j["attackMobs"].get<bool>();
    if (j.contains("walkToTarget")) m_follow = j["walkToTarget"].get<bool>();
}

// A text with commas becomes a list in the menu: the current choice first, then all choices.
void PvpBotModule::saveConfig(nlohmann::json& j) {
    Module::saveConfig(j);
    j["pvpType"] = std::string(TypeNames[m_type.load()]) + ",Sword,Axe,Mace";
    j["difficulty"] = std::string(DifficultyNames[m_difficulty.load()]) + ",Easy,Hard,Impossible";
    j["attackPlayers"] = std::string(PlayerNames[m_players.load()]) + ",Never,IfHit,Always";
    j["attackMobs"] = m_mobs.load();
    j["walkToTarget"] = m_follow.load();
}
