#pragma once
/*
 * gnss.h — GNSS NMEA parser and RTCM forwarder for LG290P
 */

#include <Arduino.h>

// Fix quality codes from GGA field 6
enum GnssFixType : uint8_t {
  FIX_NONE      = 0,
  FIX_3D        = 1,
  FIX_DGPS_SBAS = 2,
  FIX_PPS       = 3,
  FIX_RTK_FIXED = 4,
  FIX_RTK_FLOAT = 5,
  FIX_PPP_HAS   = 6,   // future firmware on LG290P
};

// Parsed position data
struct GnssData {
  double   lat;          // decimal degrees, positive = N
  double   lon;          // decimal degrees, positive = E
  float    alt;          // meters above MSL
  float    hdop;         // horizontal dilution of precision
  int      numSats;      // satellites in use
  GnssFixType fixType;   // from GGA quality field
  bool     fixValid;     // true when fixType > 0 and data is fresh
  unsigned long lastFixMs; // millis() of last valid GGA
  float    speed_knots;  // from RMC (0 if no RMC parsed yet)
  float    course_deg;   // from RMC
};

struct GnssSatellite {
  char     talker[3];      // NMEA talker/constellation, e.g. GP, GL, GA
  uint16_t prn;            // PRN/SVID from GSV/GSA
  int16_t  elevation_deg;  // -1 when not reported
  int16_t  azimuth_deg;    // -1 when not reported
  int16_t  snr_dbhz;       // -1 when not reported
  int16_t  signal_id;       // optional NMEA 4.x GSV signal ID, -1 when unknown
  bool     used_in_fix;    // true when present in current GSA set
  unsigned long last_seen_ms;
};

// Initialize GNSS UARTs
void gnss_init();

// Call every loop() — reads bytes from GNSS UART, parses sentences
void gnss_update();

// Get current parsed data (read-only reference)
const GnssData& gnss_get_data();

// Get current, non-stale satellite details parsed from GSV/GSA.
int gnss_satellite_count();
int gnss_used_satellite_count();
bool gnss_get_satellite(int index, GnssSatellite* out);

// Copy the latest valid raw GGA sentence from the GNSS module.
// Returns false if no fresh valid GGA has been parsed yet.
bool gnss_latest_gga(char* out, size_t outSize, unsigned long* ageMs = nullptr);

// Get human-readable fix label
const char* gnss_fix_label(GnssFixType fix);

// Forward RTCM data to GNSS module (call from NTRIP client)
// Sends raw bytes to Waveshare RXD3 via GNSS UART TX
void gnss_send_rtcm(const uint8_t* data, size_t len);

// Reset the GNSS module by pulsing RST low for 100ms via NPN transistor
void gnss_reset();

// Read RTK_STAT hardware pin (HIGH = RTK fixed)
bool gnss_rtk_stat_pin();
