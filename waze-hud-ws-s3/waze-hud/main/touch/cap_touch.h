#pragma once

#include "esp_err.h"

namespace waze_hud {

// Capacitive touch panel of the Waveshare ESP32-S3-Touch-LCD-2.8 (V1: CST328 @0x1A,
// V2: CST3530 @0x58). The HUD only needs "is a finger on the screen right now",
// not coordinates. On every other board / config these are inert stubs.
esp_err_t capTouchInit();
bool capTouchPressed();

}  // namespace waze_hud
