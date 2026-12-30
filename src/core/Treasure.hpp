#pragma once
// Lucky trades: a strong or useful item for a single item. What can be won and how it is enchanted.
// No engine types here; the game turns the name into an item (TradeService.cpp).
#include <cstdint>
#include <random>
#include <span>
#include <string_view>
#include <vector>

namespace livereroll {

using Random = std::mt19937_64;

struct EnchantRange {
    std::uint8_t id;     // the game's number of the enchantment
    std::uint8_t low, high;
    bool sure;           // always there, or in 6 of 10 cases
};

struct Treasure {
    std::string_view name;
    std::uint8_t low, high;   // how many
    std::uint8_t weight;      // how often, compared with the others
    std::uint8_t maxUses;     // until the merchant restocks
    std::span<const EnchantRange> enchants;
};

[[nodiscard]] std::span<const Treasure> treasures();

struct Enchantment {
    std::uint8_t id;
    std::uint8_t level;
};
struct Prize {
    const Treasure* treasure{};
    int count{1};
    std::vector<Enchantment> enchantments;
};
[[nodiscard]] Prize drawPrize(Random& random);

[[nodiscard]] inline int between(Random& random, int low, int high) {
    return std::uniform_int_distribution<int>(low, high)(random);
}
[[nodiscard]] inline bool chance(Random& random, int percent) { return between(random, 1, 100) <= percent; }

} // namespace livereroll
