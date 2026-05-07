#pragma once
/*
 * lora_p2p.h — Direct point-to-point LoRa communication
 *
 * Sends a compact 14-byte position packet.
 * Packet format:
 *   [0-3]  int32  latitude  (degrees × 1e7)
 *   [4-7]  int32  longitude (degrees × 1e7)
 *   [8-9]  uint16 altitude  (cm, 0-65535 = 0-655m)
 *   [10]   uint8  fix quality (0-6)
 *   [11]   uint8  battery percent (0-100)
 *   [12]   uint8  sequence counter (0-255, wraps)
 *   [13]   uint8  HDOP × 10 (0-255, so max displayable HDOP = 25.5)
 */

#include <Arduino.h>

// Initialize SX1262 LoRa radio
void lora_p2p_init();

// Process radio IRQs / background events (call every loop)
void lora_p2p_update();

// True when the LoRa radio has completed bring-up successfully
bool lora_p2p_is_ready();

// Transmit a position packet
// Returns true if the packet was queued for TX, false otherwise
bool lora_p2p_send_position(double lat, double lon, float alt,
                             uint8_t fixType, uint8_t battPct, float hdop);

// Check for incoming packets (call in loop if needed)
// Returns number of bytes received (0 if none)
int lora_p2p_receive(uint8_t* buf, size_t maxLen);

// Get time since last successful TX (ms)
unsigned long lora_p2p_last_tx_age();
