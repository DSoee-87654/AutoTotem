#pragma once

#include <jni.h>

// Presses a keyboard key inside this app, the same way a connected keyboard would.
namespace keypress {

void initialize(JavaVM* vm);

// Returns false while the previous key is still on its way or when Java is not available.
bool press(int androidKeyCode);

// Set when Android refused a key.
bool failed();

}
