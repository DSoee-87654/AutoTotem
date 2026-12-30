#include "game/Hooks.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

#include "core/Hash.hpp"
#include "core/Session.hpp"
#include "core/Texts.hpp"
#include "core/UiComposer.hpp"
#include "engine/Engine.hpp"
#include "game/Clock.hpp"
#include "game/Services.hpp"
#include "game/Status.hpp"
#include "mod/Platform.hpp"

namespace livereroll {
namespace {

using namespace engine;

// One open enchanting or trading window. Used by the interface thread only.
struct Window {
    std::uint64_t id{};
    Screen screen{};
    void* controller{};
    Config config{};
    Outcome ready{Outcome::None};
    bool insideSeen{};   // the layout really contains the button: the game asked for its binding
    bool known{};        // `shown` holds the fingerprint of the offers on the screen
    std::uint32_t shown{};
    std::uint64_t ticks{}, pressedTick{};
    std::deque<std::int64_t> presses; // times of taps whose offers have not arrived yet

    [[nodiscard]] const ScreenConfig& own() const { return config.at(screen); }
    [[nodiscard]] bool active() const {
        return config.enabled && own().enabled && ready != Outcome::NotLocal && ready != Outcome::None;
    }
};

struct State {
    ConfigStore* config{};
    std::string language;
    std::atomic<bool> active{};
    std::atomic<bool> hotkey{};
    Authority authority;
    RequestQueue queue;
    ReopenGuard reopen;
    NewWindow newWindow;

    std::mutex windowsMutex;
    std::unordered_map<std::uint64_t, std::shared_ptr<Window>> windows;
    std::uint64_t nextWindow{1};
    std::atomic<std::int64_t> windowsSeenAt{};
};
State& state() {
    static State s;
    return s;
}

bool switchedOn() { return state().active.load() && state().config->get().enabled; }

std::shared_ptr<Window> findWindow(std::uint64_t id) {
    std::lock_guard lock(state().windowsMutex);
    const auto it = state().windows.find(id);
    return it == state().windows.end() ? nullptr : it->second;
}

std::shared_ptr<Window> findWindow(const void* controller) {
    std::lock_guard lock(state().windowsMutex);
    for (const auto& [id, w] : state().windows)
        if (w->controller == controller) return w;
    return nullptr;
}

// ---------------------------------------------------------------- bindings of the button

std::shared_ptr<Window> windowOf(const Callable* c) { return findWindow(c->capture[0]); }

void moveCallable(Callable* from, Callable* to) { std::copy(from->capture, from->capture + 7, to->capture); }
void destroyCallable(Callable*) {}

bool always(Callable*) { return true; }

bool insideVisible(Callable* c) {
    const auto w = windowOf(c);
    if (!w) return false;
    w->insideSeen = true;
    return w->active() && w->own().showButton && w->own().placement == Placement::Inside;
}
bool freeVisible(Callable* c) {
    const auto w = windowOf(c);
    return w && w->active() && w->own().showButton && w->own().placement == Placement::Free;
}
bool buttonEnabled(Callable* c) {
    const auto w = windowOf(c);
    return w && w->ready == Outcome::Done;
}
// Shares of the area the button lives in; capture[1] is the axis.
float insideMove(Callable* c) {
    const auto w = windowOf(c);
    if (!w) return 0.0f;
    return static_cast<float>(c->capture[1] ? w->own().nudgeY : w->own().nudgeX) / 1000.0f;
}
float freePlace(Callable* c) {
    const auto w = windowOf(c);
    const ScreenConfig usual;
    const auto& own = w ? w->own() : usual;
    return static_cast<float>(c->capture[1] ? own.placeY : own.placeX) / 1000.0f;
}
// Shifts the button by up to half its size, so its edge meets the edge of the safe area at 0 and 10.
float freeInset(Callable* c) {
    const auto w = windowOf(c);
    const float size = w ? static_cast<float>(w->own().size) / 100.0f : 1.0f;
    return (0.5f - freePlace(c)) * size * static_cast<float>(kFreeButtonSize) / static_cast<float>(kButtonBox);
}
float buttonSize(Callable* c) {
    const auto w = windowOf(c);
    const float base = static_cast<float>(c->capture[1]) / static_cast<float>(kButtonBox);
    return w ? base * static_cast<float>(w->own().size) / 100.0f : base;
}
std::string tooltip(Callable* c) {
    const auto w = windowOf(c);
    if (!w || !w->config.tooltip) return {};
    return std::string(tooltipText(w->screen, state().language));
}
std::uint32_t pressed(Callable* c, void* event);

template <auto Invoke> const Callable::Table* tableFor() {
    static const Callable::Table table{moveCallable, destroyCallable, reinterpret_cast<void*>(Invoke)};
    return &table;
}

template <auto Invoke> Callable callable(std::uint64_t window, std::uint64_t value = 0) {
    Callable c;
    c.table = tableFor<Invoke>();
    c.capture[0] = window;
    c.capture[1] = value;
    return c;
}

// Not called "bind": with a std::string argument the compiler would quietly prefer std::bind.
void addBinding(void* controller, Fn how, std::string_view name, Callable getter) {
    const std::uint32_t hash = uiHash(name);
    Callable condition = callable<always>(0);
    engine::engine().function<void (*)(void*, const std::uint32_t*, Callable*, Callable*)>(how)(
        controller, &hash, &getter, &condition);
}

void registerButton(const Window& w) {
    void* const c = w.controller;
    addBinding(c, Fn::BindBool, "#livereroll_visible", callable<insideVisible>(w.id));
    addBinding(c, Fn::BindBool, "#livereroll_free_visible", callable<freeVisible>(w.id));
    addBinding(c, Fn::BindBool, "#livereroll_enabled", callable<buttonEnabled>(w.id));
    addBinding(c, Fn::BindString, "#livereroll_tip", callable<tooltip>(w.id));
    addBinding(c, Fn::BindFloat, "#livereroll_x", callable<insideMove>(w.id, 0));
    addBinding(c, Fn::BindFloat, "#livereroll_y", callable<insideMove>(w.id, 1));
    addBinding(c, Fn::BindFloat, "#livereroll_free_x", callable<freePlace>(w.id, 0));
    addBinding(c, Fn::BindFloat, "#livereroll_free_y", callable<freePlace>(w.id, 1));
    addBinding(c, Fn::BindFloat, "#livereroll_free_inset_x", callable<freeInset>(w.id, 0));
    addBinding(c, Fn::BindFloat, "#livereroll_free_inset_y", callable<freeInset>(w.id, 1));
    for (int size : kButtonSizes)
        addBinding(c, Fn::BindFloat, "#livereroll_size_" + std::to_string(size),
             callable<buttonSize>(w.id, static_cast<std::uint64_t>(size)));
    Callable press = callable<pressed>(w.id);
    const auto name = w.screen == Screen::Enchanting ? "button.livereroll_enchant" : "button.livereroll_trade";
    engine::engine().function<void (*)(void*, std::uint32_t, Callable*)>(Fn::RegisterButton)(c, uiHash(name), &press);
}

// ---------------------------------------------------------------- interface thread

struct ClientView {
    std::shared_ptr<void> model;
    void* manager{};
    void* player{};
    std::int64_t playerId{};
    std::int64_t trader{};
    void* actor{};
};

bool look(const Window& w, ClientView& v) {
    v.manager = at<void*>(w.controller, field::ScreenManager);
    if (!v.manager) return false;
    v.model = at<std::weak_ptr<void>>(v.manager, field::ControllerModel).lock();
    const auto table = w.screen == Screen::Enchanting ? Table::EnchantModelTable : Table::TradeModelTable;
    if (!v.model || !engine::engine().hasTable(v.model.get(), table)) return false;
    v.player = at<void*>(v.model.get(), field::ModelPlayer);
    if (!v.player) return false;
    v.playerId = *engine::engine().function<const std::int64_t* (*)(void*)>(Fn::ActorUniqueId)(v.player);
    if (w.screen == Screen::Trading) {
        v.trader = at<std::int64_t>(v.model.get(), field::TradeTrader);
        v.actor = trading::findActor(v.player, v.trader);
    }
    return true;
}

// Modified from LiveReroll 1.2.0: trading also works while guests are in your own world.
// Enchanting still needs you to be alone. Other people's worlds and servers stay locked.
bool permitted(Screen screen, std::int64_t id, Milliseconds now) {
    return screen == Screen::Trading ? state().authority.hosts(id, now) : state().authority.allows(id, now);
}

Outcome judge(const Window& w, const ClientView& v) {
    if (!permitted(w.screen, v.playerId, nowMs())) return Outcome::NotLocal;
    if (w.screen == Screen::Enchanting) {
        if (!enchanting::hasOptions(v.model.get())) return Outcome::NoItem;
    } else {
        trading::Merchant merchant;
        if (!trading::read(v.actor, merchant)) return v.actor ? Outcome::OldTrader : Outcome::WrongWindow;
        if (const auto o = trading::check(merchant, w.config); o != Outcome::Done) return o;
    }
    return canPay(v.model.get(), w.own().cost) ? Outcome::Done : Outcome::NoLevels;
}

void press(Window& w) {
    if (!state().active.load() || w.pressedTick == w.ticks) return; // one press per frame, whatever sent it
    ClientView v;
    if (!look(w, v)) return;
    w.config = state().config->get();
    if (!w.config.enabled || !w.own().enabled) return;
    w.ready = judge(w, v);
    if (w.ready != Outcome::Done) return;
    const auto now = nowMs();
    if (state().queue.push({w.screen, w.id, state().authority.world(), v.playerId, v.trader, now})) {
        w.pressedTick = w.ticks;
        w.presses.push_back(now);
    }
}

std::uint32_t pressed(Callable* c, void*) {
    try {
        if (const auto w = windowOf(c)) press(*w);
    } catch (...) {
    }
    return 1; // handled, draw again
}

// Returns true when something on the screen has to be drawn again.
bool update(Window& w) {
    if (++w.ticks == 1) state().hotkey.store(false); // a key pressed before this window opened
    state().windowsSeenAt.store(nowMs());
    bool dirty = false;
    if (auto next = state().config->get(); next != w.config) {
        w.config = next;
        dirty = true;
    }
    ClientView v;
    if (!look(w, v)) return dirty;

    const std::uint32_t print = w.screen == Screen::Enchanting ? enchanting::fingerprint(v.model.get())
                                                               : trading::fingerprint(v.actor);
    const bool replaced = w.known && print != w.shown;
    if (replaced) {
        dirty = true;
        if (w.screen == Screen::Trading && w.ready != Outcome::NotLocal && w.ready != Outcome::None) {
            // Same row, new offer: the result slot is worked out again exactly as after a selection.
            auto& selected = at<std::int32_t>(v.model.get(), field::TradeSelected);
            trading::Merchant merchant;
            if (trading::read(v.actor, merchant) && selected >= static_cast<std::int32_t>(merchant.offers.size()))
                selected = 0;
            engine::engine().function<void (*)(void*, bool)>(Fn::TradeResult)(v.manager, false);
        }
        if (!w.presses.empty()) {
            status().latencyMs.store(nowMs() - w.presses.front());
            w.presses.pop_front();
        }
    }
    while (!w.presses.empty() && nowMs() - w.presses.front() > RequestQueue::kMaxAge) w.presses.pop_front();
    w.known = true;
    w.shown = print;

    if (dirty || w.ticks % 4 == 1) {
        const auto ready = judge(w, v);
        dirty = dirty || ready != w.ready;
        w.ready = ready;
    }
    if (state().hotkey.exchange(false)) press(w);

    auto& s = status();
    s.windowOpen.store(true);
    s.window.store(static_cast<int>(w.screen));
    s.allowed.store(w.ready != Outcome::NotLocal);
    s.hosted.store(state().authority.hosts(v.playerId, nowMs()));
    s.ready.store(w.ready);
    // Bindings are read within the first frames; before that nothing can be said.
    s.insideButton.store(w.insideSeen || w.ticks < 60);
    return dirty;
}

template <Slot S> struct SlotHook {
    static inline std::atomic<void*> original{};
};

template <Slot S> std::uint32_t screenTick(void* controller) {
    std::uint32_t flags = reinterpret_cast<std::uint32_t (*)(void*)>(SlotHook<S>::original.load())(controller);
    if (!state().active.load()) return flags;
    try {
        if (const auto w = findWindow(controller); w && update(*w)) flags |= 1;
    } catch (...) {
    }
    return flags;
}

using Constructor = void* (*)(void*, void*, void*, void*, void*, void*, void*, void*);
using Destructor = void* (*)(void*);
template <Screen S> struct ScreenHook {
    static inline Constructor construct{};
    static inline Destructor destroy{};
};

template <Screen S>
void* onConstruct(void* self, void* a, void* b, void* c, void* d, void* e, void* f, void* g) {
    void* const result = ScreenHook<S>::construct(self, a, b, c, d, e, f, g);
    try {
        auto& st = state();
        auto w = std::make_shared<Window>();
        w->screen = S;
        w->controller = self;
        w->config = st.config->get();
        {
            std::lock_guard lock(st.windowsMutex);
            w->id = st.nextWindow++;
            st.windows.emplace(w->id, w);
        }
        registerButton(*w); // also while switched off, so the settings work on an open window
    } catch (...) {
    }
    return result;
}

template <Screen S> void* onDestroy(void* self) {
    try {
        auto& st = state();
        std::uint64_t id = 0;
        bool none = false;
        {
            std::lock_guard lock(st.windowsMutex);
            for (auto it = st.windows.begin(); it != st.windows.end(); ++it)
                if (it->second->controller == self) {
                    id = it->first;
                    st.windows.erase(it);
                    break;
                }
            none = st.windows.empty();
        }
        st.queue.cancelWindow(id);
        if (none) status().windowOpen.store(false);
    } catch (...) {
    }
    return ScreenHook<S>::destroy(self);
}

using OpenTradingCall = void (*)(void*, const std::int64_t*, bool);

template <Slot S> void onServerOpenTrading(void* player, const std::int64_t* trader, bool newWindow) {
    try {
        // With guests in the world the game's own choice stays: a guest's screen would not follow.
        if (!newWindow && trader && switchedOn()) {
            const auto id = *engine::engine().function<const std::int64_t* (*)(void*)>(Fn::ActorUniqueId)(player);
            void* const actor = trading::findActor(player, *trader);
            if (state().authority.allows(id, nowMs()) && actor && findTradeComponent(actor)) {
                newWindow = true;
                state().newWindow.chosen(*trader, nowMs());
            }
        }
    } catch (...) {
    }
    reinterpret_cast<OpenTradingCall>(SlotHook<S>::original.load())(player, trader, newWindow);
}

void onOpenTrading(void* player, const std::int64_t* trader, bool newWindow) {
    if (trader && state().reopen.consume(*trader, nowMs())) return;
    if (trader && !newWindow && state().newWindow.take(*trader, nowMs())) newWindow = true;
    reinterpret_cast<OpenTradingCall>(SlotHook<Slot::OpenTrading>::original.load())(player, trader, newWindow);
}

// ---------------------------------------------------------------- open trades and readable enchantments

thread_local bool gTitle = false; // the window's title names the level the villager really has

int (*tradeLevelBefore)(void*) = nullptr;
// Every lock in the trading window asks this. In a world of someone else the answer stays, because
// which offers are open there is up to that world.
int tradeLevel(void* model) {
    const int level = tradeLevelBefore(model);
    if (gTitle) return level;
    try {
        void* const player = at<void*>(model, field::ModelPlayer);
        if (!player || !switchedOn()) return level;
        const auto id = *engine::engine().function<const std::int64_t* (*)(void*)>(Fn::ActorUniqueId)(player);
        if (state().authority.hosts(id, nowMs()))
            return std::max(level, trading::highestLevel(
                                       trading::findActor(player, at<std::int64_t>(model, field::TradeTrader))));
    } catch (...) {
    }
    return level;
}

std::string tradeTitle(Callable* c) {
    struct Real {
        Real() { gTitle = true; }
        ~Real() { gTitle = false; }
    } real;
    return reinterpret_cast<std::string (*)(Callable*)>(SlotHook<Slot::TradeTitle>::original.load())(c);
}

// The game hides levels beyond the next one; with the mod all of them are listed, in any world.
bool tierShown(Callable* c, const std::int32_t* tier) {
    if (reinterpret_cast<bool (*)(Callable*, const std::int32_t*)>(SlotHook<Slot::TierShown>::original.load())(c, tier))
        return true;
    try {
        return switchedOn();
    } catch (...) {
        return false;
    }
}

std::string enchantText(Callable* c, const std::int32_t* row) {
    try {
        if (switchedOn())
            if (void* const manager = at<void*>(reinterpret_cast<void*>(c->capture[0]), field::ScreenManager))
                if (const auto model = at<std::weak_ptr<void>>(manager, field::ControllerModel).lock())
                    if (auto names = enchanting::names(model.get(), *row); !names.empty()) return names;
    } catch (...) {
    }
    return reinterpret_cast<std::string (*)(Callable*, const std::int32_t*)>(
        SlotHook<Slot::EnchantText>::original.load())(c, row);
}

// ---------------------------------------------------------------- server thread

void watchForUnknownWindow(void* player, std::int64_t now) {
    static std::int64_t since = 0;
    const auto& game = engine::engine();
    const auto model = game.function<std::weak_ptr<void> (*)(void*)>(Fn::ContainerManager)(player).lock();
    const bool trade = model && game.hasTable(model.get(), Table::TradeModelTable);
    const bool shown = now - state().windowsSeenAt.load() < 1000;
    if (!trade || shown) since = 0;
    else if (since == 0) since = now;
    status().newStyleWindow.store(since != 0 && now - since > 2000);
}

void serve(void* player) {
    const auto& game = engine::engine();
    if (game.function<bool (*)(void*)>(Fn::ActorIsClientSide)(player)) return;
    auto& st = state();
    const auto now = nowMs();
    const auto id = *game.function<const std::int64_t* (*)(void*)>(Fn::ActorUniqueId)(player);
    st.authority.playerTicked(player, id, now);
    static std::uint32_t counter = 0;
    if (++counter % 20 == 0) watchForUnknownWindow(player, now);

    const auto request = st.queue.pop(id, st.authority.world(), now);
    if (!request) return;
    const auto config = st.config->get();
    Outcome outcome = Outcome::WrongWindow;
    if (!permitted(request->screen, id, now)) {
        outcome = Outcome::NotLocal;
    } else if (config.enabled && config.at(request->screen).enabled && findWindow(request->window)) {
        outcome = request->screen == Screen::Enchanting
                      ? enchanting::reroll(player, config)
                      : trading::reroll(player, request->trader, config, st.reopen);
    }
    status().last.store(outcome);
    if (outcome == Outcome::Done) status().rerolls.fetch_add(1);
    else platform::log("reroll refused: " + std::string(explain(outcome)));
}

template <Slot S> void serverTick(void* player) {
    reinterpret_cast<void (*)(void*)>(SlotHook<S>::original.load())(player);
    if (!state().active.load()) return;
    try {
        serve(player);
    } catch (...) {
        status().last.store(Outcome::GameError);
    }
}

// ---------------------------------------------------------------- layout files

template <Slot S> bool readAsset(void* self, const PathView* path, std::string* out, bool trusted) {
    const bool found = reinterpret_cast<bool (*)(void*, const PathView*, std::string*, bool)>(
        SlotHook<S>::original.load())(self, path, out, trusted);
    if (!found || !path || !path->data || !out) return found;
    const std::string_view name(path->data, path->size);
    if (!isLayoutPath(name)) return found;
    try {
        ComposeReport report;
        if (auto extended = composeLayout(name, *out, &report)) {
            *out = std::move(*extended);
            status().layouts.fetch_add(1);
            platform::log("layout extended: " + std::string(name));
        }
    } catch (...) {
    }
    return found;
}

// ---------------------------------------------------------------- installation

template <Slot S, auto Function> struct Swap {
    static bool install() {
        void* const mine = reinterpret_cast<void*>(Function);
        // The original must be known before the first call can arrive.
        SlotHook<S>::original.store(*reinterpret_cast<void**>(engine::engine().base() + kSlots[static_cast<int>(S)].rva));
        return engine::engine().swapSlot(S, mine) != nullptr;
    }
    static void remove() {
        if (void* const before = SlotHook<S>::original.load())
            engine::engine().restoreSlot(S, reinterpret_cast<void*>(Function), before);
    }
};

struct Step {
    bool (*install)();
    void (*remove)();
};
template <typename T> constexpr Step step() { return {&T::install, &T::remove}; }

constexpr Step kSwaps[] = {
    step<Swap<Slot::AssetDirectory, readAsset<Slot::AssetDirectory>>>(),
    step<Swap<Slot::AssetZip, readAsset<Slot::AssetZip>>>(),
    step<Swap<Slot::AssetBaked, readAsset<Slot::AssetBaked>>>(),
    step<Swap<Slot::AssetBakedCached, readAsset<Slot::AssetBakedCached>>>(),
    step<Swap<Slot::AssetEncryptedA, readAsset<Slot::AssetEncryptedA>>>(),
    step<Swap<Slot::AssetEncryptedB, readAsset<Slot::AssetEncryptedB>>>(),
    step<Swap<Slot::AssetSubpack, readAsset<Slot::AssetSubpack>>>(),
    step<Swap<Slot::ServerTickA, serverTick<Slot::ServerTickA>>>(),
    step<Swap<Slot::ServerTickB, serverTick<Slot::ServerTickB>>>(),
    step<Swap<Slot::OpenTrading, onOpenTrading>>(),
    step<Swap<Slot::EnchantTick, screenTick<Slot::EnchantTick>>>(),
    step<Swap<Slot::TradeTick, screenTick<Slot::TradeTick>>>(),
    step<Swap<Slot::TradeTitle, tradeTitle>>(),
    step<Swap<Slot::TierShown, tierShown>>(),
    step<Swap<Slot::EnchantText, enchantText>>(),
    step<Swap<Slot::ServerOpenA, onServerOpenTrading<Slot::ServerOpenA>>>(),
    step<Swap<Slot::ServerOpenB, onServerOpenTrading<Slot::ServerOpenB>>>(),
};
static_assert(std::size(kSwaps) == static_cast<std::size_t>(Slot::Count));

struct Detour {
    Fn target;
    void* mine;
    void** original;
};

} // namespace

bool installHooks(ConfigStore& config, std::string language, std::string& error) {
    auto& st = state();
    if (st.config) return true;
    st.config = &config;
    st.language = std::move(language);

    const Detour detours[] = {
        {Fn::EnchantScreenCtor, reinterpret_cast<void*>(onConstruct<Screen::Enchanting>),
         reinterpret_cast<void**>(&ScreenHook<Screen::Enchanting>::construct)},
        {Fn::EnchantScreenDtor, reinterpret_cast<void*>(onDestroy<Screen::Enchanting>),
         reinterpret_cast<void**>(&ScreenHook<Screen::Enchanting>::destroy)},
        {Fn::TradeScreenCtor, reinterpret_cast<void*>(onConstruct<Screen::Trading>),
         reinterpret_cast<void**>(&ScreenHook<Screen::Trading>::construct)},
        {Fn::TradeScreenDtor, reinterpret_cast<void*>(onDestroy<Screen::Trading>),
         reinterpret_cast<void**>(&ScreenHook<Screen::Trading>::destroy)},
        {Fn::TradeLevel, reinterpret_cast<void*>(tradeLevel), reinterpret_cast<void**>(&tradeLevelBefore)},
    };
    std::size_t hooked = 0, swapped = 0;
    for (; hooked < std::size(detours); ++hooked) {
        const auto& d = detours[hooked];
        if (!platform::hook(engine::engine().address(d.target), d.mine, d.original)) {
            error = "The hook for " + std::string(kFunctions[static_cast<int>(d.target)].name) + " was refused.";
            break;
        }
    }
    if (error.empty())
        for (; swapped < std::size(kSwaps); ++swapped)
            if (!kSwaps[swapped].install()) {
                error = "The game table for " + std::string(kSlots[swapped].name) + " cannot be changed.";
                break;
            }
    if (error.empty()) return true;

    while (swapped > 0) kSwaps[--swapped].remove();
    while (hooked > 0) {
        const auto& d = detours[--hooked];
        platform::unhook(engine::engine().address(d.target), d.mine);
    }
    st.config = nullptr;
    return false;
}

void setHooksActive(bool active) {
    state().active.store(active);
    if (!active) state().queue.clear();
}

void pressHotkey() { state().hotkey.store(true); }

bool rerollWindowOpen() { return status().windowOpen.load(); }

} // namespace livereroll
