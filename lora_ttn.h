#pragma once
/*
 * lora_ttn.h — TTN LoRaWAN uplinks
 *
 * Uses the Heltec LoRaWAN stack in one-radio-at-a-time mode. TTN is intended
 * for slow breadcrumbs and marked survey points, not high-rate tracking.
 */

#include <Arduino.h>

// Placeholder — does nothing yet
void lora_ttn_init();
void lora_ttn_update();
bool lora_ttn_queue_position(double lat,
                             double lon,
                             float alt,
                             uint8_t fixType,
                             uint8_t battPct,
                             float hdop,
                             uint8_t numSats,
                             uint8_t kind);

bool lora_ttn_is_configured();
bool lora_ttn_is_joined();
bool lora_ttn_is_ready();
const char* lora_ttn_status_label();
uint32_t lora_ttn_uplink_count();
uint32_t lora_ttn_last_uplink_age_ms();
uint32_t lora_ttn_next_allowed_age_ms();
uint8_t lora_ttn_last_payload_size();
