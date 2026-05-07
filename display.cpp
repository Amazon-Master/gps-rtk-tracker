/*
 * display.cpp — OLED display (128×64 SSD1306 on Heltec V4)
 *
 * IMPORTANT FOR HELTEC V4:
 * The built-in Heltec.display path is not reliable on this setup when
 * initialized through Heltec.begin(true, ...). Instead, the main sketch
 * calls Heltec.begin(false, ...) to keep the board stable, and this file
 * manually powers and initializes the OLED using Vext + SSD1306Wire.
 */

#include "display.h"
#include "config.h"
#include "gnss.h"
#include "battery.h"
#include "runtime_config.h"
#include <WiFi.h>
#include <heltec.h>
#include "HT_SSD1306Wire.h"

static SSD1306Wire oled(0x3c, 500000, SDA_OLED, SCL_OLED, GEOMETRY_128_64, RST_OLED);
static bool displayReady = false;
static unsigned long lastDisplayFallbackMs = 0;

static void display_power_on() {
  pinMode(Vext, OUTPUT);
  digitalWrite(Vext, LOW);   // LOW enables Vext rail on Heltec V4
}

void display_init() {
  if (displayReady) {
    return;
  }

  display_power_on();
  delay(100);

  oled.init();
  oled.setFont(ArialMT_Plain_10);
  oled.setTextAlignment(TEXT_ALIGN_LEFT);
  oled.clear();
  oled.display();

  displayReady = true;
  DEBUG_SERIAL.println("[DISPLAY] OLED initialized (manual Vext + SSD1306Wire path)");
}

void display_message(const char* line1, const char* line2) {
  if (!displayReady) {
    DEBUG_SERIAL.printf("[DISPLAY] %s", line1 ? line1 : "(null)");
    if (line2) {
      DEBUG_SERIAL.printf(" | %s", line2);
    }
    DEBUG_SERIAL.println();
    return;
  }

  oled.clear();
  oled.setFont(ArialMT_Plain_10);
  oled.setTextAlignment(TEXT_ALIGN_LEFT);
  oled.drawString(0, 0, line1 ? line1 : "");
  if (line2) {
    oled.drawString(0, 14, line2);
  }
  oled.display();
}

void display_update() {
  const GnssData& g = gnss_get_data();

  if (!displayReady) {
    unsigned long now = millis();
    if (now - lastDisplayFallbackMs >= 2000) {
      DEBUG_SERIAL.printf("[DISPLAY:FALLBACK] fix=%s sats=%d lat=%.7f lon=%.7f batt=%.2fV %d%%\n",
                          gnss_fix_label(g.fixType),
                          g.numSats,
                          g.lat,
                          g.lon,
                          battery_read_voltage(),
                          battery_percent());
      lastDisplayFallbackMs = now;
    }
    return;
  }

  oled.clear();
  oled.setFont(ArialMT_Plain_10);
  oled.setTextAlignment(TEXT_ALIGN_LEFT);

  char row0[40];
  snprintf(row0, sizeof(row0), "%s  Sats:%d",
           gnss_fix_label(g.fixType), g.numSats);
  oled.drawString(0, 0, row0);

  if (g.fixValid) {
    char row1[24];
    snprintf(row1, sizeof(row1), "Lat: %.7f", g.lat);
    oled.drawString(0, 13, row1);

    char row2[24];
    snprintf(row2, sizeof(row2), "Lon: %.7f", g.lon);
    oled.drawString(0, 25, row2);

    char row3[28];
    snprintf(row3, sizeof(row3), "Alt:%.1fm HDOP:%.1f", g.alt, g.hdop);
    oled.drawString(0, 37, row3);
  } else {
    oled.drawString(0, 16, "Waiting for fix...");
    oled.drawString(0, 30, "Point antenna at sky");
  }

  char row4[32];
  unsigned long page = (millis() / 3000UL) % 3UL;
  if (runtime_setup_ap_active() && page == 1UL) {
    IPAddress ip = runtime_setup_ap_ip();
    snprintf(row4, sizeof(row4), "AP SETUP:%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
  } else if (WiFi.status() == WL_CONNECTED && page == 2UL) {
    IPAddress ip = WiFi.localIP();
    snprintf(row4, sizeof(row4), "Web:%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
  } else {
    float vbat = battery_read_voltage();
    int pct = battery_percent();
    snprintf(row4, sizeof(row4), "Bat:%.2fV %d%%", vbat, pct);
  }
  oled.drawString(0, 52, row4);

  if (gnss_rtk_stat_pin()) {
    oled.setTextAlignment(TEXT_ALIGN_RIGHT);
    oled.drawString(128, 52, "RTK");
    oled.setTextAlignment(TEXT_ALIGN_LEFT);
  }

  oled.display();
}
