/*
 * tracker.cpp — Movement-triggered LoRa position reporter
 *
 * Uses the Haversine formula (simplified flat-earth approximation
 * for short distances < 1 km) to compute distance between
 * current position and last transmitted position.
 */

#include "tracker.h"
#include "config.h"
#include "gnss.h"
#include "radio_manager.h"
#include "battery.h"
#include <math.h>

// ── State ──────────────────────────────────────────────────────
static double lastTxLat = 0.0;
static double lastTxLon = 0.0;
static unsigned long lastTxMs = 0;
static unsigned long lastAttemptMs = 0;
static bool forceTx = true;  // force first TX on boot
static GnssFixType lastTxFixType = FIX_NONE;

// ── Distance calculation (flat earth approx, good for < 1 km) ─
static double distanceMeters(double lat1, double lon1, double lat2, double lon2) {
  // At the equator, 1 degree ≈ 111320 m
  // Longitude degrees shrink by cos(latitude)
  double dLat = (lat2 - lat1) * 111320.0;
  double dLon = (lon2 - lon1) * 111320.0 * cos(lat1 * M_PI / 180.0);
  return sqrt(dLat * dLat + dLon * dLon);
}

// ── Public API ─────────────────────────────────────────────────

void tracker_init() {
  lastTxLat = 0;
  lastTxLon = 0;
  lastTxMs = 0;
  lastAttemptMs = 0;
  forceTx = true;
  lastTxFixType = FIX_NONE;
}

bool tracker_update() {
  const GnssData& g = gnss_get_data();

  // Don't transmit if we have no fix
  if (!g.fixValid) return false;

  unsigned long now = millis();
  unsigned long age = (lastTxMs == 0) ? UINT32_MAX : (now - lastTxMs);
  unsigned long attemptAge = (lastAttemptMs == 0) ? UINT32_MAX : (now - lastAttemptMs);

  // Enforce minimum TX interval
  if (attemptAge < (MIN_TX_INTERVAL_S * 1000UL)) return false;

  bool shouldTx = false;

  // Force TX on first valid fix or if manually requested
  if (forceTx) {
    shouldTx = true;
  }

  // Movement trigger — has position changed by more than threshold?
  if (lastTxLat != 0 && lastTxLon != 0) {
    double dist = distanceMeters(lastTxLat, lastTxLon, g.lat, g.lon);
    if (dist >= MOVE_THRESHOLD_M) {
      shouldTx = true;
    }
  }

  // Fix type changed (e.g. went from 3D to RTK Fixed — worth announcing)
  if (g.fixType != lastTxFixType && lastTxFixType != FIX_NONE) {
    shouldTx = true;
  }

  // Max interval timeout — transmit even if stationary
  if (age >= (MAX_TX_INTERVAL_S * 1000UL)) {
    shouldTx = true;
  }

  if (shouldTx) {
    uint8_t battPct = (uint8_t)battery_percent();
    lastAttemptMs = now;
    bool sent = radio_manager_send_position(
      g.lat, g.lon, g.alt,
      (uint8_t)g.fixType, battPct, g.hdop, (uint8_t)g.numSats,
      RADIO_UPLINK_BREADCRUMB
    );

    if (sent) {
      lastTxLat = g.lat;
      lastTxLon = g.lon;
      lastTxMs = now;
      lastTxFixType = g.fixType;
      forceTx = false;
      return true;
    }
  }

  return false;
}

void tracker_force_tx() {
  forceTx = true;
}

float tracker_distance_since_tx() {
  const GnssData& g = gnss_get_data();
  if (!g.fixValid || lastTxLat == 0) return 0.0f;
  return (float)distanceMeters(lastTxLat, lastTxLon, g.lat, g.lon);
}
