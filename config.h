#pragma once
/*
 * config.h — All hardware pins, constants, and tunable settings
 * ─────────────────────────────────────────────────────────────
 * Change values here, not scattered across source files.
 */

// ═══════════════════════════════════════════════════════════════
// GNSS UART (LG290P via Waveshare module)
// ═══════════════════════════════════════════════════════════════
#define GNSS_RX_PIN       38      // ESP32 RX ← Waveshare TXD3 (NMEA in)
#define GNSS_TX_PIN       39      // ESP32 TX → Waveshare RXD3 (RTCM/commands out)
#define GNSS_BAUD         460800  // LG290P default baud rate
#define GNSS_UART_NUM     1       // HardwareSerial(1)

// Secondary UART for dedicated RTCM injection (UART2, currently unused)
// ESP32 RX listens to LG290P TXD2; ESP32 TX drives LG290P RXD2.
#define GNSS2_RX_PIN      43      // ESP32 RX ← LG290P TXD2
#define GNSS2_TX_PIN      44      // ESP32 TX → LG290P RXD2
#define GNSS2_BAUD        460800
#define GNSS2_UART_NUM    2       // HardwareSerial(2)

// ═══════════════════════════════════════════════════════════════
// GNSS Control Pins
// ═══════════════════════════════════════════════════════════════
#define GNSS_RST_PIN      42      // GPIO42 → NPN Q1 base via R15 → pulls LG290P RST low
#define GNSS_PPS_PIN      41      // GPIO41 ← LG290P 1PPS output
#define RTK_STAT_PIN      4       // GPIO4  ← Waveshare RTK pin (HIGH = RTK fixed)
#define GNSS_PWR_EN_PIN   34      // GPIO34 → Power_EN jumper (optional GNSS power control)

// ═══════════════════════════════════════════════════════════════
// RGB LED (common cathode — LED package pin 4 to GND, GPIOs drive HIGH to light)
// Note: this is not ESP32 GPIO4. GPIO4 is RTK_STAT_PIN above.
// ═══════════════════════════════════════════════════════════════
#define LED_RED_PIN       33      // As-built PCB: GPIO33 drives the physical red channel
#define LED_GREEN_PIN     5       // GPIO5  → R9 (220Ω) → D2 Green anode
#define LED_BLUE_PIN      2       // As-built PCB: GPIO2 drives the physical blue channel
#define SAFE_MODE_PIN     0       // Heltec PRG/BOOT button; hold during reset to force radio-off setup recovery

// ═══════════════════════════════════════════════════════════════
// Battery Voltage ADC
// ═══════════════════════════════════════════════════════════════
#define VBAT_ADC_PIN      6       // GPIO6 / ADC1_CH5 — external battery sense
#define VBAT_ADC_CTRL_PIN 37      // GPIO37 / ADC Ctrl — pull HIGH to enable VBAT divider switch
// External divider target: VBAT × 100/(100+390) = ADC voltage
// So VBAT = ADC_voltage × (100+390)/100 = ADC_voltage × 4.9
#define VBAT_DIVIDER_RATIO 4.9f
// Field calibration from first custom PCB: multimeter VBAT=3.814V while firmware
// reported 3.01V using the ideal divider math. Tune this if the measured
// battery voltage and dashboard/OLED voltage disagree on another assembled PCB.
#define VBAT_CALIBRATION_SCALE 1.26711f

// ═══════════════════════════════════════════════════════════════
// OLED Display (Heltec V4)
// ═══════════════════════════════════════════════════════════════
// SDA=17, SCL=18, RST=21. This project uses manual Vext + SSD1306Wire init.

// ═══════════════════════════════════════════════════════════════
// LoRa Radio (SX1262)
// ═══════════════════════════════════════════════════════════════
#define ENABLE_LORA_RADIO 1       // 0 = skip SX1262 startup, 1 = try manual radio init in lora_p2p_init()
#define ENABLE_LORA_TX    0       // Default dashboard P2P TX setting; saved setup can override after reboot
#define TTN_CALL_MCU_BEGIN 1      // TTN uses Heltec's LoRaWAN stack; call Mcu.begin() after board license activation
#define TTN_MARK_MIN_GAP_MS 15000UL       // Manual survey marks can be sent faster than breadcrumbs, but not back-to-back
#define TTN_BREADCRUMB_MIN_GAP_MS 60000UL // Extra safety floor even if dashboard interval is accidentally too low
#define LORA_BAND         915E6   // US ISM band (Hz)
#define LORA_TX_POWER     14      // dBm (14 = moderate, 22 = max but draws 400 mA)
#define LORA_SF           9       // Spreading factor (7-12; higher = longer range, slower)
#define LORA_BW           125E3   // Bandwidth (Hz)
#define LORA_CR           5       // Coding rate denominator (5 = 4/5)
#define LORA_PREAMBLE     8       // Preamble symbols
#define LORA_SYNC_WORD    0x12    // Private sync word (TTN uses 0x34)

// ═══════════════════════════════════════════════════════════════
// Tracker / Movement Detection
// ═══════════════════════════════════════════════════════════════
#define MOVE_THRESHOLD_M  2.0f    // Transmit if position changed by this many meters
#define MAX_TX_INTERVAL_S 120     // Force a TX at least every N seconds even if stationary
#define MIN_TX_INTERVAL_S 5       // Never TX faster than every N seconds

// ═══════════════════════════════════════════════════════════════
// WiFi / NTRIP (for RTK corrections)
// ═══════════════════════════════════════════════════════════════
#ifdef __has_include
#if __has_include("config_private.h")
#include "config_private.h"
#endif
#endif

#ifndef WIFI_SSID
#define WIFI_SSID         ""
#endif
#ifndef WIFI_PASS
#define WIFI_PASS         ""
#endif

#ifndef NTRIP_HOST
#define NTRIP_HOST        ""
#endif
#ifndef NTRIP_PORT
#define NTRIP_PORT        2101
#endif
#ifndef NTRIP_MOUNT
#define NTRIP_MOUNT       ""
#endif
#ifndef NTRIP_USER
#define NTRIP_USER        ""
#endif
#ifndef NTRIP_PASS
#define NTRIP_PASS        ""
#endif

#define NTRIP_RECONNECT_S 30      // Retry NTRIP connection every N seconds if disconnected
#define NTRIP_TIMEOUT_MS  10000   // Connection timeout
#define NTRIP_SETUP_AP_STA_RETRY_MS 60000 // Slow WiFi retry while setup AP stays available
#define NTRIP_DEBUG_STATUS_MS 5000 // Print WiFi/NTRIP/RTCM status every N ms
#define NTRIP_GGA_SEND_MS 10000   // Send rover GGA to VRS caster every N ms

// ═══════════════════════════════════════════════════════════════
// Web Dashboard
// ═══════════════════════════════════════════════════════════════
#define ENABLE_WEB_DASHBOARD 1
#define WEB_DASHBOARD_PORT 80
#define WEB_DASHBOARD_HOSTNAME "gps-rtk"
#define WEB_SERVER_POLL_MS 20
#define WEB_CLIENT_TIMEOUT_MS 1500
#define WEB_ROUTE_MAX_POINTS 900
#define WEB_PRECISION_MAX_POINTS 1200
#define WEB_STATUS_MAX_POINTS 100
#define WEB_ROUTE_SAMPLE_MS 1000
#define WEB_ROUTE_MIN_MOVE_M 0.02f
#define WEB_LOG_MAX_LINES 80
#define WEB_LOG_LINE_LEN 120
#define GNSS_MAX_SATELLITES 48
#define WEB_SURVEY_MAX_MARKS 40

// ═══════════════════════════════════════════════════════════════
// Display
// ═══════════════════════════════════════════════════════════════
#define DISPLAY_UPDATE_MS 500     // Refresh OLED every N milliseconds

// ═══════════════════════════════════════════════════════════════
// Serial Debug
// ═══════════════════════════════════════════════════════════════
#define DEBUG_SERIAL      Serial  // USB CDC serial for debug output
#define DEBUG_BAUD        115200
#define PRINT_RAW_NMEA    false   // Set true to echo all NMEA to serial (verbose)
