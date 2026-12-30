#pragma once
// The game library: checked addresses, table slots and the few object fields the mod reads.
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

#include "engine/Bindings.gen.hpp"

namespace livereroll::engine {

// Field offsets, each read from the code named beside it (docs/ABI_RESEARCH.md).
namespace field {
inline constexpr std::size_t ActorRegistry = 0x10, ActorEntity = 0x18;   // 0xbb1c30c
inline constexpr std::size_t ActorSyncedData = 0x140;                    // 0xf583950
inline constexpr std::size_t ActorLevel = 0x1f0;                         // 0xf585680
inline constexpr std::size_t ModelPlayer = 0x30;                         // 0xfa523bc
inline constexpr std::size_t ModelContainerId = 0x50;                    // 0xfaa0848
inline constexpr std::size_t EnchantOptions = 0x140;                     // 0xfa528f8
inline constexpr std::size_t EnchantOptionStride = 0x78, EnchantOptionNetId = 0x70;
inline constexpr std::size_t EnchantOptionEnchants = 0x08;               // 0x80ae90c
inline constexpr std::size_t TradeTrader = 0x140;                        // 0xfa55264
inline constexpr std::size_t TradeSelected = 0x14c;                      // 0xfa5656c
inline constexpr std::size_t ControllerModel = 0xa0;                     // weak_ptr, 0xfa95af8
inline constexpr std::size_t ScreenManager = 0xe90;                      // 0x7c8165c, 0x9b8e210
inline constexpr std::size_t ScreenForceDirty = 0xd6a;                   // 0x921d8b4
inline constexpr std::size_t ComponentOwner = 0x18, ComponentOffers = 0x20;
inline constexpr std::size_t ComponentTable = 0x40, ComponentUsedTable = 0x80, ComponentConverted = 0x98; // 0xbb19f64, 0xbb19220
inline constexpr std::size_t ListRecipes = 0x08;                         // 0xfcfab5c
inline constexpr std::size_t RecipeStride = 0x1b0, RecipeBuyB = 0x80, RecipeSell = 0x100;
inline constexpr std::size_t RecipeTier = 0x180, RecipeUses = 0x184, RecipeMaxUses = 0x188, RecipeDemand = 0x194;
inline constexpr std::size_t RecipeCountA = 0x198, RecipeCountB = 0x19c, RecipeNetId = 0x1a8;  // 0xfcf9630 and neighbours
inline constexpr std::size_t ItemCounter = 0x08, ItemData = 0x10, ItemAux = 0x20;
} // namespace field

namespace slot {
inline constexpr int LevelFetchEntity = 0x1f8 / 8;   // 0xed06348
inline constexpr int PlayerSendPacket = 0x728 / 8;   // 0xed06364
inline constexpr int ModelCharge = 0x90 / 8;         // 0xfaa0c60, takes nothing in Creative
inline constexpr int ModelIsFree = 0x98 / 8;         // 0xfaa0cbc, true in Creative
inline constexpr int ModelServerAuthority = 0xa8 / 8; // 0xfaa0cf8
} // namespace slot

inline constexpr std::uint16_t kDataTier = 101, kDataExperience = 103;
inline constexpr std::uint32_t kTradeComponent = 0xed58c0e2u; // FNV-1a of "EconomyTradeableComponent"
inline constexpr std::size_t kTradeComponentSize = 0xa0;

template <typename T> [[nodiscard]] T& at(void* object, std::size_t offset) noexcept {
    return *reinterpret_cast<T*>(static_cast<std::byte*>(object) + offset);
}

template <typename R, typename... A> [[nodiscard]] auto virtualFunction(void* object, int index) noexcept {
    return reinterpret_cast<R (*)(void*, A...)>((*static_cast<void***>(object))[index]);
}

// A callable of the game's interface code: a table of three functions and up to seven words.
struct Callable {
    struct Table {
        void (*move)(Callable* from, Callable* to);
        void (*destroy)(Callable*);
        void* invoke;
    };
    const Table* table{};
    std::uint64_t capture[7]{};
};
static_assert(sizeof(Callable) == 0x40);

// Space for a packet the game builds into it. Not trivial, so it is returned through x8.
struct PacketSpace {
    PacketSpace() = default;
    PacketSpace(const PacketSpace&) = delete;
    PacketSpace& operator=(const PacketSpace&) = delete;
    ~PacketSpace();
    alignas(16) std::byte bytes[0x100];
};

// An item the game returns by value, also through x8.
struct ItemSpace {
    ItemSpace() = default;
    ItemSpace(const ItemSpace&) = delete;
    ItemSpace& operator=(const ItemSpace&) = delete;
    ~ItemSpace();
    alignas(16) std::byte bytes[0x80];
};
static_assert(sizeof(ItemSpace) == 0x80);

struct PathView {
    const char* data;
    std::size_t size;
};

class Engine {
public:
    // Finds the loaded game library and checks build id, code and table slots. On failure nothing
    // was changed and `error` says why.
    bool resolve(std::string& error);
    [[nodiscard]] bool ready() const noexcept { return mReady; }
    [[nodiscard]] std::uintptr_t base() const noexcept { return mBase; }
    [[nodiscard]] const std::string& foundBuildId() const noexcept { return mBuildId; }

    [[nodiscard]] void* address(Fn f) const noexcept {
        return reinterpret_cast<void*>(mBase + kFunctions[static_cast<int>(f)].rva);
    }
    template <typename F> [[nodiscard]] F function(Fn f) const noexcept { return reinterpret_cast<F>(address(f)); }
    [[nodiscard]] bool hasTable(const void* object, Table t) const noexcept {
        return *static_cast<const std::uintptr_t*>(object) == mBase + kTables[static_cast<int>(t)];
    }

    // Replaces one table slot and returns what it held. Null when the page cannot be changed.
    void* swapSlot(Slot s, void* replacement) const;
    void restoreSlot(Slot s, void* mine, void* original) const;

private:
    std::uintptr_t mBase{};
    std::string mBuildId;
    bool mReady{};
};

[[nodiscard]] Engine& engine();

// Compares code with a pattern ("1F 20 ? D5"). The first 20 bytes may differ when `hooked` is
// given, because other mods place their jump there.
[[nodiscard]] bool matches(const std::uint8_t* code, std::string_view pattern, bool* hooked = nullptr) noexcept;

// The trade component of a villager or trader, or null. Same walk as the game's own at 0xbb1c30c.
[[nodiscard]] void* findTradeComponent(void* actor) noexcept;

} // namespace livereroll::engine
