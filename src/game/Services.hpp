#pragma once
// The two rerolls. Both run on the server thread, inside the player's own tick.
#include <cstdint>
#include <string>
#include <vector>

#include "core/Config.hpp"
#include "core/Rules.hpp"
#include "game/Result.hpp"

namespace livereroll {

class ReopenGuard;

// Random number for a new enchantment seed.
[[nodiscard]] std::int32_t randomSeed();

namespace enchanting {
// True when the options of this container model contain at least one that can be enchanted.
[[nodiscard]] bool hasOptions(void* model) noexcept;
[[nodiscard]] std::uint32_t fingerprint(void* model) noexcept;
// "Sharpness III, Unbreaking II" for one of the three options, in the game's language. Empty if none.
[[nodiscard]] std::string names(void* model, int row);
Outcome reroll(void* serverPlayer, const Config& config);
} // namespace enchanting

namespace trading {
struct Merchant {
    std::vector<OfferView> offers;
    MerchantView view;
    bool wandering{};
};
// Reads the offers of a trader; works on both sides. False when there is nothing readable.
[[nodiscard]] bool read(void* actor, Merchant& out);
[[nodiscard]] std::uint32_t fingerprint(void* actor) noexcept;
[[nodiscard]] void* findActor(void* player, std::int64_t id);
[[nodiscard]] Outcome check(const Merchant& merchant, const Config& config);
// The highest level any offer of this trader belongs to.
[[nodiscard]] int highestLevel(void* actor) noexcept;
Outcome reroll(void* serverPlayer, std::int64_t trader, const Config& config, ReopenGuard& guard);
} // namespace trading

// True when the player can pay, always in Creative.
[[nodiscard]] bool canPay(void* model, int levels);

} // namespace livereroll
