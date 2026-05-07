/*
 * leds.cpp — RGB LED color control
 */

#include "leds.h"
#include "config.h"

static unsigned long manualHoldUntilMs = 0;
static GnssFixType lastVisibleFix = FIX_NONE;
static unsigned long noFixSinceMs = 0;
static const unsigned long NO_FIX_LED_DEBOUNCE_MS = 3000;

void leds_init() {
  pinMode(LED_RED_PIN,   OUTPUT);
  pinMode(LED_GREEN_PIN, OUTPUT);
  pinMode(LED_BLUE_PIN,  OUTPUT);
  leds_off();
}

void leds_set_rgb(uint8_t r, uint8_t g, uint8_t b) {
  analogWrite(LED_RED_PIN,   r);
  analogWrite(LED_GREEN_PIN, g);
  analogWrite(LED_BLUE_PIN,  b);
}

void leds_off() {
  analogWrite(LED_RED_PIN,   0);
  analogWrite(LED_GREEN_PIN, 0);
  analogWrite(LED_BLUE_PIN,  0);
}

void leds_hold_rgb(uint8_t r, uint8_t g, uint8_t b, unsigned long durationMs) {
  leds_set_rgb(r, g, b);
  manualHoldUntilMs = millis() + durationMs;
}

void leds_update(GnssFixType fix) {
  if (manualHoldUntilMs != 0 && (long)(manualHoldUntilMs - millis()) > 0) {
    return;
  }
  manualHoldUntilMs = 0;

  unsigned long now = millis();
  if (fix == FIX_NONE && lastVisibleFix != FIX_NONE) {
    if (noFixSinceMs == 0) noFixSinceMs = now;
    if ((now - noFixSinceMs) < NO_FIX_LED_DEBOUNCE_MS) {
      fix = lastVisibleFix;
    }
  } else {
    noFixSinceMs = 0;
    if (fix != FIX_NONE) {
      lastVisibleFix = fix;
    }
  }

  switch (fix) {
    case FIX_NONE:
      leds_set_rgb(255, 0, 0);       // Red
      break;
    case FIX_3D:
      leds_set_rgb(0, 0, 255);       // Blue
      break;
    case FIX_DGPS_SBAS:
      leds_set_rgb(0, 255, 255);     // Cyan (blue + green)
      break;
    case FIX_RTK_FLOAT:
      leds_set_rgb(255, 180, 0);     // Yellow (red + green, green dimmed)
      break;
    case FIX_RTK_FIXED:
      leds_set_rgb(0, 255, 0);       // Green
      break;
    case FIX_PPP_HAS:
      leds_set_rgb(200, 0, 255);     // Purple (red + blue)
      break;
    default:
      leds_set_rgb(50, 50, 50);      // Dim white = unknown state
      break;
  }
}
