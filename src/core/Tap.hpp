#pragma once

#include <jni.h>

// Taps the screen inside this app, the same way a finger would.
namespace tap {

void initialize(JavaVM* vm);

// Screen position in pixels. Returns false while the previous tap is still on its way.
// holdMs longer than a tap keeps the finger down, as for eating.
// anyScreen also taps while a menu such as the inventory is open.
bool press(float x, float y, int holdMs = 40, bool anyScreen = false);

// The size of the screen as Android reports it, wider side first.
bool screenSize(int& width, int& height);

bool busy();
// The Android back key, to close the inventory.
bool back();

// Set when Android refused a tap.
bool failed();

// How many taps Android never answered.
int stuck();

}
