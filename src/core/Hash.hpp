#pragma once
#include <cstdint>
#include <string_view>

namespace livereroll {

// The game's UI layer addresses bindings and buttons by the 32-bit FNV-1a hash of their name.
constexpr std::uint32_t uiHash(std::string_view text) noexcept {
    std::uint32_t h = 0x811c9dc5u;
    for (char c : text) {
        h ^= static_cast<unsigned char>(c);
        h *= 0x01000193u;
    }
    return h;
}

// Values read from the 1.26.71.1 screen constructors; a wrong hash function must not compile.
static_assert(uiHash("button.trade") == 0xab3b5351u);
static_assert(uiHash("button.enchant") == 0x2cf46ebau);
static_assert(uiHash("#name_label") == 0xbb3b8d08u);
static_assert(uiHash("#anchored_offset_value_x") == 0xd79dd4c9u);
static_assert(uiHash("EconomyTradeableComponent") == 0xed58c0e2u);

} // namespace livereroll
