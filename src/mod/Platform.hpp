#pragma once
// The few things the game code needs from the launcher. Kept apart so tests can stand in for it.
#include <string>

namespace livereroll::platform {
bool hook(void* target, void* replacement, void** original);
void unhook(void* target, void* replacement);
void log(const std::string& text);
} // namespace livereroll::platform
