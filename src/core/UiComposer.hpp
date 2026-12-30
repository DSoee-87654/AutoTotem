#pragma once
// Changes the enchanting and trading layouts while the game reads them:
//  - the reroll button is added to the enchanting table and takes the place of the "?" trading button,
//  - the freely placed button is added to both screens,
//  - enchantments are written in normal letters.
// Everything else in the text stays exactly as the pack wrote it, and files on disk are never touched.
#include <optional>
#include <string>
#include <string_view>

namespace livereroll {

// Sizes in interface pixels at 100 %. Each has its own binding, "#livereroll_size_<n>".
inline constexpr int kButtonSizes[] = {10, 20, 24, 38};
inline constexpr int kFreeButtonSize = 20;
inline constexpr int kButtonBox = 40;

struct ComposeReport {
    bool insideButton{}; // the button was added next to the offers, or in place of the "?" button
    bool freeButton{};   // the freely placed button was added to the screen
    bool readable{};     // enchantments are written in normal letters
};

// `path` is the path inside the pack ("ui/trade_2_screen.json", also below a subpack folder).
[[nodiscard]] bool isLayoutPath(std::string_view path) noexcept;

// Returns the extended text, or nothing when there is nothing to change in this file.
[[nodiscard]] std::optional<std::string> composeLayout(std::string_view path, std::string_view text,
                                                       ComposeReport* report = nullptr);

} // namespace livereroll
