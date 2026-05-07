/*
 * GPS RTK Tracker — Main Firmware
 * ════════════════════════════════════════════════════════════════
 * EE 2185 Circuits Design Project — University of Vermont
 * Noah Schwartz, April 2026
 *
 * Hardware:
 *   - Heltec WiFi LoRa 32 V4 (ESP32-S3 + SX1262 + OLED)
 *   - Waveshare LG290P GNSS RTK Module (Quectel LG290P)
 *   - Custom PCB: battery charging, power path, RGB LED, etc.
 *
 * Features:
 *   - NMEA parsing from LG290P at 460800 bps
 *   - NTRIP client over WiFi for RTK corrections (graceful fallback)
 *   - Movement-triggered LoRa P2P position reporting
 *   - RGB LED fix quality indication
 *   - OLED status display
 *   - Battery voltage monitoring
 *
 * Arduino IDE Setup:
 *   Board:           WiFi LoRa 32(V4)
 *   USB CDC on Boot: Enabled
 *   Partition:       16M Flash (3MB APP/9.9MB FATFS)
 *   Library:         "Heltec ESP32 Dev-Boards" via Library Manager
 */

#include <heltec.h>
#include "config.h"
#include "gnss.h"
#include "display.h"
#include "leds.h"
#include "radio_manager.h"
#include "ntrip.h"
#include "tracker.h"
#include "battery.h"
#include "web_dashboard.h"
#include "app_log.h"
#include "runtime_config.h"

// ── Timing ─────────────────────────────────────────────────────
static unsigned long lastDisplayMs = 0;
static unsigned long lastLedMs     = 0;
static bool safeModeBoot = false;

static bool safe_mode_requested() {
  pinMode(SAFE_MODE_PIN, INPUT_PULLUP);
  delay(10);
  return digitalRead(SAFE_MODE_PIN) == LOW;
}

// ═══════════════════════════════════════════════════════════════
// SETUP
// ═══════════════════════════════════════════════════════════════
void setup() {
  // ── 1. Initialize Heltec board ─────────────────────────────
  // IMPORTANT FOR V4:
  // Keep the built-in display path disabled here. The OLED is brought up
  // manually inside display_init() using Vext + SSD1306Wire because
  // Heltec.begin(true, ...) was unstable on this hardware setup.
  //
  // Also keep the built-in LoRa path disabled here. The Heltec wrapper
  // hard-stops inside Heltec.begin(..., true, ...) when LoRa.begin() fails,
  // so radio bring-up is handled later by the selected radio_manager mode.
  delay(2000); // let TinyUSB enumerate before any output

  Heltec.begin(
    false,      // Display OFF here; initialized manually later
    false,      // LoRa OFF here; initialized manually in lora_p2p_init()
    true,       // Serial ON (USB CDC debug)
    true,       // PA_BOOST
    LORA_BAND   // 915 MHz
  );

  // ── 2. Show splash screen ──────────────────────────────────
  display_init();
  display_message("GPS RTK Tracker", "Initializing...");
  DEBUG_SERIAL.println("\n=== GPS RTK Tracker ===");
  DEBUG_SERIAL.println("EE 2185 — Noah Schwartz\n");
  app_log_init();
  app_log_line("[BOOT] GPS RTK Tracker starting");
  safeModeBoot = safe_mode_requested();
  if (safeModeBoot) {
    DEBUG_SERIAL.println("[BOOT] SAFE MODE: PRG/BOOT held, forcing radio off for this boot");
    app_log_line("[BOOT] SAFE MODE: PRG/BOOT held, forcing radio off");
    display_message("SAFE MODE", "Radio off");
    runtime_config_force_radio_mode(RADIO_MODE_OFF);
  }

  // ── 3. Initialize subsystems ───────────────────────────────
  leds_init();
  leds_set_rgb(255, 0, 0);  // Red = starting up / no fix
  DEBUG_SERIAL.println("[LED] RGB initialized");

  battery_init();
  float bootBatteryV = battery_read_voltage();
  DEBUG_SERIAL.printf("[BATT] Voltage: %.2fV (%d%%), ADC %.3fV raw=%d\n",
                      bootBatteryV, battery_percent(),
                      battery_last_adc_voltage(), battery_last_raw_adc());

  gnss_init();
  DEBUG_SERIAL.println("[GNSS] Waiting for NMEA...");

  display_message("GPS RTK Tracker", safeModeBoot ? "Safe radio off..." : "Starting radio...");
  radio_manager_init();

  if (safeModeBoot) {
    runtime_enter_setup_mode("safe mode button held");
  }

  ntrip_init();
  // NTRIP will attempt WiFi connection asynchronously

  web_dashboard_init();
#if ENABLE_WEB_DASHBOARD
  app_log_printf("[WEB] Dashboard listening on port %d", WEB_DASHBOARD_PORT);
#endif

  tracker_init();
  DEBUG_SERIAL.println("[TRACKER] Movement detection active");

  display_message("GPS RTK Tracker", "Waiting for GNSS...");
  DEBUG_SERIAL.println("\n--- Running ---\n");
}

// ═══════════════════════════════════════════════════════════════
// LOOP
// ═══════════════════════════════════════════════════════════════
void loop() {
  unsigned long now = millis();

  // ── 1. Read and parse GNSS data (every loop, non-blocking) ─
  gnss_update();

  // ── 2. Handle LoRa radio events / IRQs ─────────────────────
  radio_manager_update();

  // ── 3. Handle NTRIP corrections (every loop, non-blocking) ─
  ntrip_update();

  // ── 4. Handle web dashboard requests ───────────────────────
  web_dashboard_update();

  // ── 5. Check movement and transmit via LoRa ────────────────
  tracker_update();

  // ── 6. Update RGB LED color (every 250 ms) ─────────────────
  if (now - lastLedMs >= 250) {
    const GnssData& g = gnss_get_data();
    leds_update(g.fixType);
    lastLedMs = now;
  }

  // ── 7. Update OLED display (every 500 ms) ──────────────────
  if (now - lastDisplayMs >= DISPLAY_UPDATE_MS) {
    display_update();
    lastDisplayMs = now;
  }
}
