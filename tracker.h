#pragma once
/*
 * tracker.h — Movement detection and LoRa transmission trigger
 *
 * Compares current GNSS position to last transmitted position.
 * Triggers a LoRa TX when position changes by > MOVE_THRESHOLD_M meters.
 * Also forces a TX every MAX_TX_INTERVAL_S even if stationary.
 * Enforces MIN_TX_INTERVAL_S to avoid spamming.
 */

#include <Arduino.h>

// Initialize the tracker
void tracker_init();

// Call every loop() — checks if a new TX should be triggered
// Returns true if a packet was sent
bool tracker_update();

// Force a TX on next update (e.g. after fix quality change)
void tracker_force_tx();

// Get distance from last TX position (meters)
float tracker_distance_since_tx();
