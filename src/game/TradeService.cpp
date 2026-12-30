#include <algorithm>
#include <cstddef>
#include <cstring>
#include <memory>
#include <string>
#include <utility>

#include "core/Session.hpp"
#include "engine/Engine.hpp"
#include "game/Clock.hpp"
#include "game/LuckyTrades.hpp"
#include "game/Services.hpp"

namespace livereroll::trading {

using namespace engine;

namespace {

struct Recipes {
    std::byte* begin;
    std::byte* end;

    [[nodiscard]] std::size_t size() const noexcept {
        return static_cast<std::size_t>(end - begin) / field::RecipeStride;
    }
    [[nodiscard]] std::byte* operator[](std::size_t i) const noexcept { return begin + i * field::RecipeStride; }
};

Recipes recipesOf(void* list) noexcept { return at<Recipes>(list, field::ListRecipes); }

// Item plus data value. Items are compared by address: one item type is one object.
std::uint64_t identity(std::byte* stack) noexcept {
    void** const counter = at<void**>(stack, field::ItemCounter);
    const auto item = counter ? reinterpret_cast<std::uint64_t>(*counter) : 0;
    return item ? item ^ static_cast<std::uint64_t>(at<std::uint16_t>(stack, field::ItemAux)) << 48 : 0;
}

std::vector<OfferView> views(Recipes recipes) {
    std::vector<OfferView> out;
    out.reserve(recipes.size());
    for (std::size_t i = 0; i < recipes.size(); ++i) {
        std::byte* const r = recipes[i];
        OfferView v;
        v.tier = at<std::int32_t>(r, field::RecipeTier);
        v.uses = at<std::int32_t>(r, field::RecipeUses);
        v.demand = at<std::int32_t>(r, field::RecipeDemand);
        v.buyA = identity(r);
        v.buyB = identity(r + field::RecipeBuyB);
        v.sell = identity(r + field::RecipeSell);
        v.buyCountA = at<std::int32_t>(r, field::RecipeCountA);
        v.sellHasData = at<void*>(r + field::RecipeSell, field::ItemData) != nullptr;
        out.push_back(v);
    }
    return out;
}

int synced(void* actor, std::uint16_t id) {
    const auto& game = engine::engine();
    void* const data = static_cast<std::byte*>(actor) + field::ActorSyncedData;
    if (!game.function<bool (*)(void*, std::uint16_t)>(Fn::SyncedHas)(data, id)) return 0;
    return game.function<int (*)(void*, std::uint16_t)>(Fn::SyncedInt)(data, id);
}

void destroyList(void* list) { if (list) virtualFunction<void>(list, 1)(list); }

// Recipes hold plain values and owning pointers, never a pointer to themselves (constructor
// 0x100085dc, destructor 0x100185d4), so two of them can trade places byte by byte.
void swapRecipes(std::byte* a, std::byte* b) noexcept {
    alignas(16) std::byte t[field::RecipeStride];
    std::memcpy(t, a, sizeof t);
    std::memcpy(a, b, sizeof t);
    std::memcpy(b, t, sizeof t);
}

// Tables of the game's own villagers. A mod that changes one of them is used automatically.
constexpr std::string_view kVillagerTables = "trading/economy_trades/";
constexpr std::string_view kProfessions[] = {
    "armorer", "butcher", "cartographer", "cleric", "farmer", "fisherman", "fletcher",
    "leather_worker", "librarian", "shepherd", "stone_mason", "tool_smith", "weapon_smith"};

// Lets the game build a complete list from the merchant's trade table. The merchant's own list stays
// where it is; the new one belongs to the caller. Null when the table gave nothing.
void* generate(void* component) {
    auto& offers = at<void*>(component, field::ComponentOffers);
    void* const original = std::exchange(offers, nullptr);
    try {
        engine::engine().function<bool (*)(void*)>(Fn::TradeRefresh)(component);
    } catch (...) {
        destroyList(std::exchange(offers, original));
        throw;
    }
    return std::exchange(offers, original);
}

// The same with the table of another villager.
void* generateFrom(void* component, const std::string& table) {
    struct Restore {
        std::string &own, &used;
        std::string ownBefore, usedBefore;
        Restore(std::string& o, std::string& u) : own(o), used(u), ownBefore(o), usedBefore(u) {}
        ~Restore() {
            own.swap(ownBefore);
            used.swap(usedBefore);
        }
    } restore(at<std::string>(component, field::ComponentTable), at<std::string>(component, field::ComponentUsedTable));
    restore.own = table;
    return generate(component);
}

// Many levels of the game's tables hold a single choice, so a new list repeats them. Those rows get a
// random offer of the same level from other villagers.
void mixIn(void* component, Recipes rows, const std::vector<bool>& fresh, const std::vector<OfferView>& before) {
    const std::string own = at<std::string>(component, field::ComponentTable);
    if (!own.starts_with(kVillagerTables)) return;
    if (std::none_of(std::begin(kProfessions), std::end(kProfessions),
                     [&](std::string_view p) { return own.find(p) != std::string::npos; }))
        return; // the wandering trader has plenty of its own

    std::vector<OfferView> now = views(rows);
    const auto repeats = [&](std::size_t i) {
        return std::any_of(before.begin(), before.end(), [&](const OfferView& b) { return sameTrade(b, now[i]); });
    };
    for (int attempt = 0; attempt < 6; ++attempt) {
        std::vector<std::size_t> open;
        for (std::size_t i = 0; i < now.size(); ++i)
            if (fresh[i] && repeats(i)) open.push_back(i);
        if (open.empty()) return;
        const auto pick = kProfessions[static_cast<std::size_t>(between(dice(), 0, std::size(kProfessions) - 1))];
        if (own.find(pick) != std::string::npos) continue;
        void* const list = generateFrom(component, std::string(kVillagerTables) + std::string(pick) + "_trades.json");
        if (!list) continue;
        const auto others = recipesOf(list);
        const auto offered = views(others);
        std::vector<bool> taken(offered.size());
        for (const std::size_t i : open) {
            if (!chance(dice(), 50) && attempt < 3) continue; // so one other villager does not fill them all
            std::vector<std::size_t> fits;
            for (std::size_t j = 0; j < offered.size(); ++j) {
                const auto same = [&](const OfferView& o) { return sameTrade(o, offered[j]); };
                if (!taken[j] && offered[j].tier == now[i].tier && std::none_of(now.begin(), now.end(), same) &&
                    std::none_of(before.begin(), before.end(), same))
                    fits.push_back(j);
            }
            if (fits.empty()) continue;
            const std::size_t j = fits[static_cast<std::size_t>(between(dice(), 0, static_cast<int>(fits.size()) - 1))];
            swapRecipes(rows[i], others[j]);
            now[i] = offered[j];
            taken[j] = true;
        }
        destroyList(list);
    }
}

} // namespace

void* findActor(void* player, std::int64_t id) {
    void* const level = at<void*>(player, field::ActorLevel);
    return level ? virtualFunction<void*, std::int64_t, bool>(level, slot::LevelFetchEntity)(level, id, false)
                 : nullptr;
}

bool read(void* actor, Merchant& out) {
    void* const component = actor ? findTradeComponent(actor) : nullptr;
    void* const list = component ? at<void*>(component, field::ComponentOffers) : nullptr;
    if (!list) return false;
    out.offers = views(recipesOf(list));
    out.view = {synced(actor, kDataTier), synced(actor, kDataExperience)};
    out.wandering = at<std::string>(component, field::ComponentTable).find("wandering_trader") != std::string::npos;
    return true;
}

std::uint32_t fingerprint(void* actor) noexcept {
    void* const component = actor ? findTradeComponent(actor) : nullptr;
    void* const list = component ? at<void*>(component, field::ComponentOffers) : nullptr;
    std::uint32_t h = 0x811c9dc5u;
    if (!list) return h;
    const auto recipes = recipesOf(list);
    for (std::size_t i = 0; i < recipes.size(); ++i)
        h = (h ^ at<std::uint32_t>(recipes[i], field::RecipeNetId)) * 0x01000193u;
    return h;
}

Outcome check(const Merchant& m, const Config& config) {
    if (m.wandering && !config.wanderingTrader) return Outcome::TraderOff;
    if (m.offers.empty()) return Outcome::NoTable;
    return countRerollable(m.offers, m.view, {config.keepTrades}) ? Outcome::Done : Outcome::AllLocked;
}

int highestLevel(void* actor) noexcept {
    void* const component = actor ? findTradeComponent(actor) : nullptr;
    void* const list = component ? at<void*>(component, field::ComponentOffers) : nullptr;
    int level = 0;
    if (!list) return level;
    const auto recipes = recipesOf(list);
    for (std::size_t i = 0; i < recipes.size(); ++i)
        level = std::max(level, at<std::int32_t>(recipes[i], field::RecipeTier));
    return level;
}

namespace {

// Puts a new list in place. `fresh` tells afterwards which rows are new.
Outcome renew(void* component, const Merchant& merchant, const Config& config, std::vector<bool>& fresh) {
    std::vector<bool> keep(merchant.offers.size());
    for (std::size_t i = 0; i < keep.size(); ++i)
        keep[i] = !canReroll(merchant.offers[i], merchant.view, {config.keepTrades});

    auto& offers = at<void*>(component, field::ComponentOffers);
    Outcome failure = Outcome::NoTable;
    constexpr int kRounds = 12;
    for (int round = 0; round < kRounds; ++round) {
        void* const list = generate(component);
        if (!list) return failure;
        const auto then = recipesOf(list);
        const auto next = views(then);
        if (next.empty()) {
            destroyList(list);
            return failure;
        }
        if (sameShape(merchant.offers, next)) {
            // In the last round a repeated trade is left out instead of trying again.
            auto rows = keep;
            if (round + 1 == kRounds)
                for (std::size_t j = 0; j < rows.size(); ++j)
                    for (std::size_t i = 0; i < keep.size() && !rows[j]; ++i)
                        rows[j] = keep[i] && sameTrade(merchant.offers[i], next[j]);
            const bool clean = mergeIsClean(merchant.offers, next, rows);
            if (clean) {
                const auto now = recipesOf(offers);
                for (std::size_t i = 0; i < rows.size(); ++i)
                    if (!rows[i]) swapRecipes(now[i], then[i]);
                fresh = rows;
                fresh.flip();
            }
            destroyList(list); // holds the replaced offers now
            if (clean) return Outcome::Done;
        } else if (const auto from = placeKept(merchant.offers, next, keep); !from.empty()) {
            // Tables of add-ons may give more or fewer offers each time: the new list takes over.
            const auto now = recipesOf(offers);
            fresh.assign(next.size(), true);
            for (std::size_t j = 0; j < from.size(); ++j) {
                if (from[j] < 0) continue;
                swapRecipes(then[j], now[static_cast<std::size_t>(from[j])]);
                fresh[j] = false;
            }
            destroyList(std::exchange(offers, list));
            return Outcome::Done;
        } else {
            failure = Outcome::OtherShape;
            destroyList(list);
        }
    }
    return failure;
}

} // namespace

Outcome reroll(void* player, std::int64_t traderId, const Config& config, ReopenGuard& guard) {
    const auto& game = engine::engine();
    const auto weak = game.function<std::weak_ptr<void> (*)(void*)>(Fn::ContainerManager)(player);
    const auto model = weak.lock();
    if (!model || !game.hasTable(model.get(), Table::TradeModelTable) ||
        at<std::int64_t>(model.get(), field::TradeTrader) != traderId)
        return Outcome::WrongWindow;
    void* const actor = findActor(player, traderId);
    if (!actor) return Outcome::WrongWindow;
    void* const component = findTradeComponent(actor);
    if (!component || at<void*>(component, field::ComponentOwner) != actor) return Outcome::OldTrader;

    auto& offers = at<void*>(component, field::ComponentOffers);
    if (!offers || at<bool>(component, field::ComponentConverted))
        game.function<void* (*)(void*)>(Fn::TradeOffers)(component);

    Merchant merchant;
    if (!read(actor, merchant)) return Outcome::NoTable;
    if (const auto allowed = check(merchant, config); allowed != Outcome::Done) return allowed;
    const int cost = config.at(Screen::Trading).cost;
    if (!canPay(model.get(), cost)) return Outcome::NoLevels;

    std::vector<bool> fresh;
    try {
        if (const auto done = renew(component, merchant, config, fresh); done != Outcome::Done) return done;
    } catch (...) {
        return Outcome::GameError; // the old list is still in place
    }
    try {
        // Extras. If one of them fails, the new list is complete without it.
        const auto rows = recipesOf(offers);
        if (config.mixTrades) mixIn(component, rows, fresh, merchant.offers);
        for (std::size_t i = 0; i < rows.size(); ++i)
            if (fresh[i] && chance(dice(), config.luck)) makeLucky(rows[i]);
    } catch (...) {
    }

    if (cost > 0) virtualFunction<void, int>(model.get(), slot::ModelCharge)(model.get(), cost);
    {
        // The same packet that filled the window when it opened, through the player's own connection.
        const auto containerId = at<std::int8_t>(model.get(), field::ModelContainerId);
        auto packet = game.function<PacketSpace (*)(void*, std::int8_t)>(Fn::ActorTradePacket)(actor, containerId);
        guard.expect(traderId, nowMs());
        virtualFunction<void, PacketSpace&>(player, slot::PlayerSendPacket)(player, packet);
    }
    return Outcome::Done;
}

} // namespace livereroll::trading
