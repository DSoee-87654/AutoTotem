#include <cstddef>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "engine/Engine.hpp"
#include "game/Services.hpp"

namespace livereroll {

using namespace engine;

std::int32_t randomSeed() {
    static thread_local std::mt19937_64 generator{[] {
        std::random_device device;
        return static_cast<std::uint64_t>(device()) << 32 | device();
    }()};
    return static_cast<std::int32_t>(generator());
}

bool canPay(void* model, int levels) {
    if (levels <= 0) return true;
    if (virtualFunction<bool>(model, slot::ModelIsFree)(model)) return true;
    void* const player = at<void*>(model, field::ModelPlayer);
    return player && engine::engine().function<int (*)(void*)>(Fn::PlayerLevel)(player) >= levels;
}

namespace enchanting {
namespace {

struct Options {
    std::byte* begin;
    std::byte* end;
};

Options options(void* model) noexcept { return at<Options>(model, field::EnchantOptions); }

} // namespace

bool hasOptions(void* model) noexcept {
    const auto [begin, end] = options(model);
    for (auto* p = begin; p && p < end; p += field::EnchantOptionStride)
        if (at<std::int32_t>(p, 0) > 0) return true;
    return false;
}

std::uint32_t fingerprint(void* model) noexcept {
    const auto [begin, end] = options(model);
    std::uint32_t h = 0x811c9dc5u;
    for (auto* p = begin; p && p < end; p += field::EnchantOptionStride)
        h = (h ^ at<std::uint32_t>(p, field::EnchantOptionNetId)) * 0x01000193u;
    return h;
}

std::string names(void* model, int row) {
    const auto [begin, end] = options(model);
    if (!begin || row < 0 || row >= (end - begin) / static_cast<std::ptrdiff_t>(field::EnchantOptionStride)) return {};
    std::byte* const option = begin + static_cast<std::size_t>(row) * field::EnchantOptionStride;
    std::string text;
    for (const auto& name : engine::engine().function<std::vector<std::string> (*)(void*)>(Fn::EnchantNames)(
             option + field::EnchantOptionEnchants)) {
        if (!text.empty()) text += ", ";
        text += name;
    }
    return text;
}

Outcome reroll(void* player, const Config& config) {
    const auto& game = engine::engine();
    const auto weak = game.function<std::weak_ptr<void> (*)(void*)>(Fn::ContainerManager)(player);
    const auto model = weak.lock();
    if (!model || !game.hasTable(model.get(), Table::EnchantModelTable)) return Outcome::WrongWindow;
    // Without this the options would be worked out by the screen itself and not be sent to it.
    if (!virtualFunction<bool>(model.get(), slot::ModelServerAuthority)(model.get())) return Outcome::GameError;
    if (!hasOptions(model.get())) return Outcome::NoItem;
    const int cost = config.at(Screen::Enchanting).cost;
    if (!canPay(model.get(), cost)) return Outcome::NoLevels;

    const auto getSeed = game.function<std::int32_t (*)(void*)>(Fn::EnchantSeedGet);
    const auto setSeed = game.function<void (*)(void*, std::int32_t)>(Fn::EnchantSeedSet);
    const auto recalculate = game.function<void (*)(void*)>(Fn::EnchantRecalculate);

    const std::int32_t before = getSeed(player);
    try {
        // The same item with the same bookshelves always gives options, so one round is the rule.
        for (int round = 0; round < 4; ++round) {
            std::int32_t next = randomSeed();
            if (next == before || next == 0) next = before ^ 0x5bd1e995;
            setSeed(player, next);
            recalculate(model.get());
            if (!hasOptions(model.get())) continue;
            if (cost > 0) virtualFunction<void, int>(model.get(), slot::ModelCharge)(model.get(), cost);
            return Outcome::Done;
        }
        setSeed(player, before);
        recalculate(model.get());
    } catch (...) {
        setSeed(player, before);
    }
    return Outcome::GameError;
}

} // namespace enchanting
} // namespace livereroll
