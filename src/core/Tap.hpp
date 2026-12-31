#pragma once

#include <jni.h>

// Taps the screen inside this app, the same way a finger would.
namespace tap {

void initialize(JavaVM* vm);

// Screen position in pixels. Returns false while the previous tap is still on its way.
// holdMs longer than a tap keeps the finger down, as for eating.
bool press(float x, float y, int holdMs = 60);

bool busy();

// Set when Android refused a tap.
bool failed();

}
