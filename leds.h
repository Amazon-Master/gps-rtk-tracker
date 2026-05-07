#pragma once
/*
 * leds.h — RGB LED driver for fix quality indication
 *
 * Common cathode LED (LED_RGBK): package pin 4 to GND; R/G/B anodes driven HIGH.
 * Do not confuse the LED package pin number with ESP32 GPIO4, which is used
 * as RTK_STAT_PIN in config.h.
 * Uses analogWrite (PWM) for color mixing.
 *
 * Color map:
 *   Red        = No Fix
 *   Blue       = 3D Fix
 *   Cyan       = SBAS/DGPS
 *   Yellow     = RTK Float
 *   Green      = RTK Fixed
 *   Purple     = PPP/HAS (future)
 */

#include <Arduino.h>
#include "gnss.h"

// Initialize LED pins
void leds_init();

// Update LED color based on current fix type
void leds_update(GnssFixType fix);

// Set a specific RGB color (0-255 each)
void leds_set_rgb(uint8_t r, uint8_t g, uint8_t b);

// Hold a manual test color for a short time before automatic fix colors resume.
void leds_hold_rgb(uint8_t r, uint8_t g, uint8_t b, unsigned long durationMs);

// Turn all LEDs off
void leds_off();
