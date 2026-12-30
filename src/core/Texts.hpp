#pragma once
#include <string_view>

#include "core/Config.hpp"

namespace livereroll {
// Tooltip for a language code such as "de", "pt" or "zh-TW". English when there is no translation.
[[nodiscard]] std::string_view tooltipText(Screen screen, std::string_view language);
} // namespace livereroll
