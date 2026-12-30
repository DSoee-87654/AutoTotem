#pragma once
#include <string>

#include "core/Config.hpp"

namespace livereroll {

inline constexpr const char* kModuleId = "LiveReroll.main";

// The page in the launcher's Mod Menu, as the JSON it expects.
[[nodiscard]] std::string menuSchema(const Config& config, const std::string& statusText);

} // namespace livereroll
