#pragma once
/*
 * display.h — OLED display manager for Heltec V4 (SSD1306, 128×64)
 */

#include <Arduino.h>

// Initialize the display (call after Heltec.begin())
void display_init();

// Update the display with current GNSS data (call at DISPLAY_UPDATE_MS interval)
void display_update();

// Show a one-time splash/message screen
void display_message(const char* line1, const char* line2 = nullptr);
