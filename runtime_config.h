#pragma once

#include <Arduino.h>
#include <IPAddress.h>

enum RuntimeRadioMode : uint8_t {
  RADIO_MODE_OFF = 0,
  RADIO_MODE_P2P = 1,
  RADIO_MODE_TTN = 2,
};

#define RUNTIME_WIFI_SCAN_MAX_NETWORKS 18
#define RUNTIME_WIFI_PROFILE_MAX_COUNT 6

struct RuntimeWifiScanNetwork {
  char ssid[33];
  int rssi;
  bool secure;
};

struct RuntimeWifiProfile {
  char ssid[33];
  bool enabled;
  uint32_t lastSuccessMs;
};

void runtime_config_init();

const char* runtime_wifi_ssid();
const char* runtime_wifi_pass();
const char* runtime_ntrip_host();
int runtime_ntrip_port();
const char* runtime_ntrip_mount();
const char* runtime_ntrip_user();
const char* runtime_ntrip_pass();

RuntimeRadioMode runtime_radio_mode();
const char* runtime_radio_mode_label();
void runtime_config_force_radio_mode(RuntimeRadioMode mode);
bool runtime_p2p_tx_enabled();
const char* runtime_ttn_dev_eui();
const char* runtime_ttn_join_eui();
const char* runtime_ttn_app_key();
int runtime_ttn_us915_subband();
uint32_t runtime_ttn_breadcrumb_interval_s();
bool runtime_ttn_send_marked_points();
bool runtime_ttn_send_breadcrumbs();
bool runtime_ttn_configured();

bool runtime_config_has_saved_wifi();
bool runtime_config_has_wifi();
bool runtime_setup_ap_active();
bool runtime_setup_mode_active();
const char* runtime_setup_ap_ssid();
IPAddress runtime_setup_ap_ip();
uint8_t runtime_setup_ap_client_count();
void runtime_start_setup_ap();
void runtime_enter_setup_mode(const char* reason);
void runtime_maintain_setup_ap();
bool runtime_wifi_begin_sta(const char* reason);
void runtime_wifi_disconnect_sta();
bool runtime_setup_scan_request();
void runtime_setup_scan_update();
bool runtime_setup_scan_active();
bool runtime_setup_scan_has_result();
const char* runtime_setup_scan_status();
const char* runtime_setup_scan_message();
int runtime_setup_scan_code();
unsigned long runtime_setup_scan_elapsed_ms();
uint8_t runtime_setup_scan_count();
bool runtime_setup_scan_get(uint8_t index, RuntimeWifiScanNetwork* out);
const char* runtime_wifi_mode_label(int mode);
const char* runtime_wifi_status_label(int status);
const char* runtime_wifi_scan_code_label(int code);

uint8_t runtime_wifi_profile_count();
int runtime_wifi_profile_selected();
bool runtime_wifi_profile_get(uint8_t index, RuntimeWifiProfile* out);
bool runtime_wifi_profile_select(uint8_t index);
bool runtime_wifi_profile_forget(uint8_t index);
void runtime_wifi_note_success();

bool runtime_config_save(const char* wifiSsid,
                         const char* wifiPass,
                         const char* ntripHost,
                         int ntripPort,
                         const char* ntripMount,
                         const char* ntripUser,
                         const char* ntripPass);

bool runtime_config_save_full(const char* wifiSsid,
                              const char* wifiPass,
                              const char* ntripHost,
                              int ntripPort,
                              const char* ntripMount,
                              const char* ntripUser,
                              const char* ntripPass,
                              RuntimeRadioMode radioMode,
                              bool p2pTxEnabled,
                              const char* ttnDevEui,
                              const char* ttnJoinEui,
                              const char* ttnAppKey,
                              int ttnUs915Subband,
                              uint32_t ttnBreadcrumbIntervalS,
                              bool ttnSendMarkedPoints,
                              bool ttnSendBreadcrumbs);
