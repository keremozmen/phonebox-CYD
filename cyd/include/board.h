#pragma once
#include <Arduino.h>
// Original ESP32-2432S028R, 320x240 landscape; touch on a separate SPI bus.
constexpr int SCREEN_W = 320, SCREEN_H = 240;
constexpr int TOUCH_CLK = 25, TOUCH_MOSI = 32, TOUCH_MISO = 39, TOUCH_CS = 33;
constexpr int TOUCH_X_MIN = 250, TOUCH_X_MAX = 3800;
constexpr int TOUCH_Y_MIN = 250, TOUCH_Y_MAX = 3800;
constexpr bool TOUCH_INVERT_X = false, TOUCH_INVERT_Y = false;
