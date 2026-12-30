#pragma once
// Decisions about which merchant offers may change. No engine types here, so everything is
// covered by host tests.
#include <cstddef>
#include <cstdint>
#include <vector>

namespace livereroll {

struct OfferView {
    int tier{};
    int uses{};
    int demand{};
    // Identity of the trade for the "same trade twice" check. Zero sellItem means unknown.
    std::uint64_t buyA{};
    std::uint64_t buyB{};
    std::uint64_t sell{};
    int buyCountA{};
    bool sellHasData{}; // enchantments, potions, maps: two of these are never treated as equal
};

struct MerchantView {
    int tier{};       // current tier, 0 = Novice
    int experience{}; // trading experience; always 0 for the wandering trader
};

struct RerollRules {
    // On: used offers stay and, once a villager has traded, those of the levels it has reached.
    // Off: every offer of every level is new.
    bool keepTrades{};
};

[[nodiscard]] constexpr bool canReroll(const OfferView& offer, const MerchantView& merchant,
                                       const RerollRules& rules) noexcept {
    if (!rules.keepTrades) return true;
    if (offer.uses != 0 || offer.demand != 0) return false;
    return merchant.experience <= 0 || offer.tier > merchant.tier;
}

[[nodiscard]] inline std::size_t countRerollable(const std::vector<OfferView>& offers,
                                                 const MerchantView& merchant,
                                                 const RerollRules& rules) noexcept {
    std::size_t n = 0;
    for (const auto& o : offers) n += canReroll(o, merchant, rules) ? 1 : 0;
    return n;
}

// Row i of the new list belongs to the same level as row i of the old one.
[[nodiscard]] inline bool sameShape(const std::vector<OfferView>& before,
                                    const std::vector<OfferView>& after) noexcept {
    if (before.empty() || before.size() != after.size()) return false;
    for (std::size_t i = 0; i < before.size(); ++i)
        if (before[i].tier != after[i].tier) return false;
    return true;
}

[[nodiscard]] constexpr bool sameTrade(const OfferView& a, const OfferView& b) noexcept {
    if (a.sellHasData || b.sellHasData || a.sell == 0) return false;
    return a.tier == b.tier && a.sell == b.sell && a.buyA == b.buyA && a.buyB == b.buyB &&
           a.buyCountA == b.buyCountA;
}

// For tables that give another number of offers each time: finds a row of the same level in the new
// list for every kept offer, the same row if possible. Empty when there is no room for all of them.
[[nodiscard]] inline std::vector<std::ptrdiff_t> placeKept(const std::vector<OfferView>& before,
                                                           const std::vector<OfferView>& after,
                                                           const std::vector<bool>& keep) {
    std::vector<std::ptrdiff_t> from(after.size(), -1); // which old row each new row takes
    std::vector<std::size_t> homeless;
    for (std::size_t i = 0; i < before.size(); ++i) {
        if (!keep[i]) continue;
        if (i < after.size() && after[i].tier == before[i].tier) from[i] = static_cast<std::ptrdiff_t>(i);
        else homeless.push_back(i);
    }
    for (const std::size_t i : homeless) {
        std::size_t j = 0;
        while (j < after.size() && (from[j] >= 0 || after[j].tier != before[i].tier)) ++j;
        if (j == after.size()) return {};
        from[j] = static_cast<std::ptrdiff_t>(i);
    }
    return from;
}

// keep[i] == true: row i keeps its old offer. False when a kept offer would appear twice.
[[nodiscard]] inline bool mergeIsClean(const std::vector<OfferView>& before,
                                       const std::vector<OfferView>& after,
                                       const std::vector<bool>& keep) noexcept {
    for (std::size_t i = 0; i < before.size(); ++i) {
        if (!keep[i]) continue;
        for (std::size_t j = 0; j < after.size(); ++j)
            if (!keep[j] && sameTrade(before[i], after[j])) return false;
    }
    return true;
}

} // namespace livereroll
