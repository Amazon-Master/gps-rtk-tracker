#include "radio_manager.h"
#include "runtime_config.h"
#include "lora_p2p.h"
#include "lora_ttn.h"
#include "app_log.h"
#include "config.h"

static RuntimeRadioMode activeMode = RADIO_MODE_OFF;

void radio_manager_init() {
  activeMode = runtime_radio_mode();

  switch (activeMode) {
    case RADIO_MODE_P2P:
      DEBUG_SERIAL.println("[RADIO] Mode: P2P LoRa");
      app_log_line("[RADIO] Mode: P2P LoRa");
      lora_p2p_init();
      break;
    case RADIO_MODE_TTN:
      DEBUG_SERIAL.println("[RADIO] Mode: TTN LoRaWAN");
      app_log_line("[RADIO] Mode: TTN LoRaWAN");
      lora_ttn_init();
      break;
    case RADIO_MODE_OFF:
    default:
      DEBUG_SERIAL.println("[RADIO] Mode: off");
      app_log_line("[RADIO] Mode: off");
      break;
  }
}

void radio_manager_update() {
  switch (activeMode) {
    case RADIO_MODE_P2P:
      lora_p2p_update();
      break;
    case RADIO_MODE_TTN:
      lora_ttn_update();
      break;
    case RADIO_MODE_OFF:
    default:
      break;
  }
}

bool radio_manager_send_position(double lat,
                                 double lon,
                                 float alt,
                                 uint8_t fixType,
                                 uint8_t battPct,
                                 float hdop,
                                 uint8_t numSats,
                                 RadioUplinkKind kind) {
  switch (activeMode) {
    case RADIO_MODE_P2P:
      if (kind != RADIO_UPLINK_BREADCRUMB) return false;
      return lora_p2p_send_position(lat, lon, alt, fixType, battPct, hdop);
    case RADIO_MODE_TTN:
      return lora_ttn_queue_position(lat, lon, alt, fixType, battPct, hdop, numSats, (uint8_t)kind);
    case RADIO_MODE_OFF:
    default:
      return false;
  }
}

const char* radio_manager_mode_label() {
  return runtime_radio_mode_label();
}
