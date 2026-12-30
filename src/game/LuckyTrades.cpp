#include "game/LuckyTrades.hpp"

#include <memory>
#include <string>

#include "engine/Engine.hpp"

namespace livereroll::trading {

using namespace engine;

namespace {

struct DestroyTag {
    void operator()(void* tag) const { virtualFunction<void>(tag, 1)(tag); }
};
// The same size and place in memory as the game's std::unique_ptr<Tag>.
using TagPointer = std::unique_ptr<void, DestroyTag>;
static_assert(sizeof(TagPointer) == sizeof(void*));

TagPointer newTag(Fn constructor, std::size_t size) {
    void* const memory = ::operator new(size);
    engine::engine().function<void (*)(void*)>(constructor)(memory);
    return TagPointer(memory);
}

void putShort(void* tag, const std::string& key, int value) {
    engine::engine().function<void (*)(void*, const std::string&, std::int16_t)>(Fn::TagPutShort)(
        tag, key, static_cast<std::int16_t>(value));
}

// The item as a saved chest would hold it. The game builds it from that, so every item it knows works.
TagPointer describe(const Prize& prize) {
    const auto& game = engine::engine();
    TagPointer item = newTag(Fn::TagCtor, 0x20);
    std::string name(prize.treasure->name);
    game.function<void (*)(void*, const std::string&, std::string*)>(Fn::TagPutString)(item.get(), "Name", &name);
    game.function<void (*)(void*, const std::string&, std::uint8_t)>(Fn::TagPutByte)(
        item.get(), "Count", static_cast<std::uint8_t>(prize.count));
    putShort(item.get(), "Damage", 0);
    if (prize.enchantments.empty()) return item;

    TagPointer list = newTag(Fn::ListCtor, 0x28);
    for (const auto& e : prize.enchantments) {
        TagPointer entry = newTag(Fn::TagCtor, 0x20);
        putShort(entry.get(), "id", e.id);
        putShort(entry.get(), "lvl", e.level);
        game.function<void (*)(void*, TagPointer*)>(Fn::ListAdd)(list.get(), &entry);
    }
    TagPointer data = newTag(Fn::TagCtor, 0x20);
    std::string key = "ench";
    game.function<void (*)(void*, std::string*, TagPointer*)>(Fn::TagPut)(data.get(), &key, &list);
    game.function<void (*)(void*, const std::string&, TagPointer*)>(Fn::TagPutCompound)(item.get(), "tag", &data);
    return item;
}

bool isNull(void* item) { return engine::engine().function<bool (*)(void*)>(Fn::ItemIsNull)(item); }

bool fromAddon(std::byte* item) {
    void** const counter = at<void**>(item, field::ItemCounter);
    if (!counter || !*counter) return false;
    const auto name = engine::engine().function<std::string (*)(void*)>(Fn::ItemName)(*counter);
    const auto colon = name.find(':');
    return colon != std::string::npos && name.compare(0, colon, "minecraft") != 0;
}

} // namespace

Random& dice() {
    static thread_local Random generator{[] {
        std::random_device device;
        return static_cast<std::uint64_t>(device()) << 32 | device();
    }()};
    return generator;
}

bool makeLucky(std::byte* recipe) {
    const auto& game = engine::engine();
    if (isNull(recipe)) return false;
    int maxUses = 1;
    if (!(fromAddon(recipe + field::RecipeSell) && chance(dice(), 50))) {
        const Prize prize = drawPrize(dice());
        const auto tag = describe(prize);
        const auto goods = game.function<ItemSpace (*)(void*)>(Fn::ItemFromTag)(tag.get());
        if (isNull(const_cast<std::byte*>(goods.bytes))) return false;
        game.function<void* (*)(void*, const void*)>(Fn::ItemAssign)(recipe + field::RecipeSell, goods.bytes);
        maxUses = prize.treasure->maxUses;
    }
    // One piece of what the merchant asked for first; nothing else.
    game.function<void (*)(void*, int)>(Fn::ItemSetCount)(recipe, 1);
    {
        alignas(16) std::byte memory[sizeof(ItemSpace)];
        game.function<void (*)(void*)>(Fn::ItemCtor)(memory);
        auto* const nothing = reinterpret_cast<ItemSpace*>(memory);
        game.function<void* (*)(void*, const void*)>(Fn::ItemAssign)(recipe + field::RecipeBuyB, nothing->bytes);
        nothing->~ItemSpace();
    }
    at<std::int32_t>(recipe, field::RecipeCountA) = 1;
    at<std::int32_t>(recipe, field::RecipeCountB) = 0;
    at<std::int32_t>(recipe, field::RecipeUses) = 0;
    at<std::int32_t>(recipe, field::RecipeDemand) = 0;
    at<std::int32_t>(recipe, field::RecipeMaxUses) = maxUses;
    return true;
}

} // namespace livereroll::trading
