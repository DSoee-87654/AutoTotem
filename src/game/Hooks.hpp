#pragma once
#include <string>

#include "core/Config.hpp"

namespace livereroll {

// Puts the mod into the game. All or nothing: on failure everything is taken back.
bool installHooks(ConfigStore& config, std::string language, std::string& error);
// The hooks stay for the life of the process (screens may hold them); this makes them do nothing.
void setHooksActive(bool active);

void pressHotkey();
[[nodiscard]] bool rerollWindowOpen();

} // namespace livereroll
