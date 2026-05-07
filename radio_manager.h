#pragma once

#include <Arduino.h>

enum RadioUplinkKind : uint8_t {
  RADIO_UPLINK_BREADCRUMB = 1,
  RADIO_UPLINK_MARK = 2,
};

void radio_manager_init();
void radio_manager_update();

bool radio_manager_send_position(double lat,
                                 double lon,
                                 float alt,
                                 uint8_t fixType,
                                 uint8_t battPct,
                                 float hdop,
                                 uint8_t numSats,
                                 RadioUplinkKind kind);

const char* radio_manager_mode_label();
