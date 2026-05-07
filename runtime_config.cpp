#include "runtime_config.h"
#include "config.h"
#include "app_log.h"
#include <Preferences.h>
#include <WiFi.h>
#include <DNSServer.h>
#include <string.h>

static const char* SETUP_AP_SSID = "GPS-RTK-Setup";
static const char* PREF_NAMESPACE = "gpsrtk";
static const uint32_t SETUP_SCAN_MAX_MS_PER_CHANNEL = 250;
static const unsigned long SCAN_AP_DROP_DELAY_MS = 700;
static const unsigned long SCAN_TIMEOUT_MS = 12000;

static bool initialized = false;
static bool hasSavedWifi = false;
static bool setupApActive = false;
static bool setupModeActive = false;
static DNSServer dnsServer;
static bool dnsServerActive = false;

enum SetupScanState : uint8_t {
  SETUP_SCAN_IDLE,
  SETUP_SCAN_PENDING_AP_STOP,
  SETUP_SCAN_RUNNING,
  SETUP_SCAN_READY,
  SETUP_SCAN_ERROR,
};

static SetupScanState scanState = SETUP_SCAN_IDLE;
static RuntimeWifiScanNetwork scanNetworks[RUNTIME_WIFI_SCAN_MAX_NETWORKS];
static uint8_t scanCount = 0;
static int scanCode = WIFI_SCAN_FAILED;
static bool scanRestartSetupAp = false;
static unsigned long scanRequestedMs = 0;
static unsigned long scanStartedMs = 0;
static unsigned long scanFinishedMs = 0;
static char scanMessage[120] = "No WiFi scan has run yet.";

struct StoredWifiProfile {
  char ssid[33];
  char pass[65];
  bool enabled;
  uint32_t lastSuccessMs;
};

static StoredWifiProfile wifiProfiles[RUNTIME_WIFI_PROFILE_MAX_COUNT];
static uint8_t wifiProfileCount = 0;
static int selectedWifiProfile = -1;

static char wifiSsid[33] = "";
static char wifiPass[65] = "";
static char ntripHost[65] = "";
static char ntripMount[65] = "";
static char ntripUser[65] = "";
static char ntripPass[65] = "";
static int ntripPort = NTRIP_PORT;
static RuntimeRadioMode radioMode = RADIO_MODE_P2P;
static bool p2pTxEnabled = (ENABLE_LORA_TX != 0);
static char ttnDevEui[17] = "";
static char ttnJoinEui[17] = "";
static char ttnAppKey[33] = "";
static int ttnUs915Subband = 2;
static uint32_t ttnBreadcrumbIntervalS = 900;
static bool ttnSendMarkedPoints = true;
static bool ttnSendBreadcrumbs = true;

static void clear_scan_results();
static void set_scan_message(const char* message);
static void cache_scan_results(int count);

static int run_blocking_scan_with_radio_reset(const char* label) {
  clear_scan_results();
  WiFi.scanDelete();
  for (uint8_t attempt = 1; attempt <= 3; attempt++) {
    WiFi.disconnect(true, false);
    WiFi.mode(WIFI_OFF);
    delay(180 + attempt * 120);
    WiFi.mode(WIFI_STA);
    WiFi.setSleep(false);
    WiFi.disconnect(false, false);
    delay(180 + attempt * 120);

    scanStartedMs = millis();
    scanRequestedMs = scanStartedMs;
    scanFinishedMs = 0;
    scanState = SETUP_SCAN_RUNNING;
    DEBUG_SERIAL.printf("[SETUP] %s WiFi scan attempt %u\n", label, attempt);
    app_log_printf("[SETUP] %s WiFi scan attempt %u", label, attempt);
    int result = WiFi.scanNetworks(false, true, false, SETUP_SCAN_MAX_MS_PER_CHANNEL);
    scanFinishedMs = millis();
    scanCode = result;
    if (result >= 0) {
      cache_scan_results(result);
      scanState = SETUP_SCAN_READY;
      if (scanCount > 0) {
        set_scan_message("WiFi scan complete. Choose a network, enter its password, then save and reboot.");
      } else {
        set_scan_message("Scan complete but no networks were found. Type the SSID manually or move closer to the hotspot.");
      }
      WiFi.scanDelete();
      return result;
    }
    WiFi.scanDelete();
    DEBUG_SERIAL.printf("[SETUP] WiFi scan attempt %u failed: %d\n", attempt, result);
    app_log_printf("[SETUP] WiFi scan attempt %u failed: %d", attempt, result);
  }

  scanState = SETUP_SCAN_ERROR;
  set_scan_message("WiFi scan failed after radio reset attempts. Manual SSID entry is still available.");
  return scanCode;
}

static int run_connected_sta_scan(const char* label) {
  clear_scan_results();
  WiFi.scanDelete();
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);

  scanStartedMs = millis();
  scanRequestedMs = scanStartedMs;
  scanFinishedMs = 0;
  scanState = SETUP_SCAN_RUNNING;
  DEBUG_SERIAL.printf("[SETUP] %s WiFi scan while station mode is active\n", label);
  app_log_printf("[SETUP] %s WiFi scan while station mode is active", label);

  int result = WiFi.scanNetworks(false, true, false, SETUP_SCAN_MAX_MS_PER_CHANNEL);
  scanFinishedMs = millis();
  scanCode = result;
  if (result >= 0) {
    cache_scan_results(result);
    scanState = SETUP_SCAN_READY;
    if (scanCount > 0) {
      set_scan_message("WiFi scan complete. Choose a network, enter its password if needed, then save and reboot.");
    } else {
      set_scan_message("Scan complete but no named WiFi networks were found. Hidden SSIDs are filtered; type the SSID manually if needed.");
    }
  } else {
    scanState = SETUP_SCAN_ERROR;
    set_scan_message("Online WiFi scan failed while the station radio was busy. Wait a few seconds or use setup/offline mode for a stronger scan.");
    DEBUG_SERIAL.printf("[SETUP] %s WiFi scan failed: %d\n", label, result);
    app_log_printf("[SETUP] %s WiFi scan failed: %d", label, result);
  }

  WiFi.scanDelete();
  return result;
}

static void copy_cstr(char* dst, size_t dstSize, const char* src) {
  if (dstSize == 0) return;
  if (src == nullptr) src = "";
  strncpy(dst, src, dstSize - 1);
  dst[dstSize - 1] = '\0';
}

static void clear_wifi_profiles() {
  wifiProfileCount = 0;
  selectedWifiProfile = -1;
  for (uint8_t i = 0; i < RUNTIME_WIFI_PROFILE_MAX_COUNT; i++) {
    wifiProfiles[i].ssid[0] = '\0';
    wifiProfiles[i].pass[0] = '\0';
    wifiProfiles[i].enabled = true;
    wifiProfiles[i].lastSuccessMs = 0;
  }
}

static int find_wifi_profile(const char* ssid) {
  if (ssid == nullptr || ssid[0] == '\0') return -1;
  for (uint8_t i = 0; i < wifiProfileCount; i++) {
    if (strcmp(wifiProfiles[i].ssid, ssid) == 0) return i;
  }
  return -1;
}

static bool apply_selected_wifi_profile() {
  if (selectedWifiProfile < 0 || selectedWifiProfile >= (int)wifiProfileCount) {
    hasSavedWifi = false;
    return false;
  }
  StoredWifiProfile& profile = wifiProfiles[selectedWifiProfile];
  if (!profile.enabled || profile.ssid[0] == '\0') {
    hasSavedWifi = false;
    return false;
  }
  copy_cstr(wifiSsid, sizeof(wifiSsid), profile.ssid);
  copy_cstr(wifiPass, sizeof(wifiPass), profile.pass);
  hasSavedWifi = true;
  return true;
}

static bool upsert_wifi_profile(const char* ssid, const char* pass, bool replaceBlankPassword) {
  if (ssid == nullptr || ssid[0] == '\0') return false;
  int idx = find_wifi_profile(ssid);
  if (idx < 0) {
    if (wifiProfileCount >= RUNTIME_WIFI_PROFILE_MAX_COUNT) {
      idx = RUNTIME_WIFI_PROFILE_MAX_COUNT - 1;
    } else {
      idx = wifiProfileCount++;
    }
    wifiProfiles[idx].lastSuccessMs = 0;
  }
  copy_cstr(wifiProfiles[idx].ssid, sizeof(wifiProfiles[idx].ssid), ssid);
  if (pass != nullptr && (pass[0] != '\0' || replaceBlankPassword)) {
    copy_cstr(wifiProfiles[idx].pass, sizeof(wifiProfiles[idx].pass), pass);
  }
  wifiProfiles[idx].enabled = true;
  selectedWifiProfile = idx;
  return true;
}

static void save_wifi_profiles(Preferences& prefs) {
  prefs.putUChar("wp_count", wifiProfileCount);
  prefs.putInt("wp_selected", selectedWifiProfile);
  char key[20];
  for (uint8_t i = 0; i < RUNTIME_WIFI_PROFILE_MAX_COUNT; i++) {
    snprintf(key, sizeof(key), "wp%u_ssid", i);
    prefs.putString(key, i < wifiProfileCount ? wifiProfiles[i].ssid : "");
    snprintf(key, sizeof(key), "wp%u_pass", i);
    prefs.putString(key, i < wifiProfileCount ? wifiProfiles[i].pass : "");
    snprintf(key, sizeof(key), "wp%u_en", i);
    prefs.putBool(key, i < wifiProfileCount ? wifiProfiles[i].enabled : false);
    snprintf(key, sizeof(key), "wp%u_last", i);
    prefs.putUInt(key, i < wifiProfileCount ? wifiProfiles[i].lastSuccessMs : 0);
  }
}

static RuntimeRadioMode parse_radio_mode(const char* value) {
  if (value == nullptr) return RADIO_MODE_P2P;
  if (strcmp(value, "off") == 0) return RADIO_MODE_OFF;
  if (strcmp(value, "ttn") == 0) return RADIO_MODE_TTN;
  return RADIO_MODE_P2P;
}

const char* runtime_wifi_mode_label(int mode) {
  switch ((wifi_mode_t)mode) {
    case WIFI_OFF: return "off";
    case WIFI_STA: return "sta";
    case WIFI_AP: return "ap";
    case WIFI_AP_STA: return "ap_sta";
    default: return "unknown";
  }
}

const char* runtime_wifi_status_label(int status) {
  switch (status) {
    case WL_IDLE_STATUS: return "idle";
    case WL_NO_SSID_AVAIL: return "no_ssid";
    case WL_SCAN_COMPLETED: return "scan_done";
    case WL_CONNECTED: return "connected";
    case WL_CONNECT_FAILED: return "connect_failed";
    case WL_CONNECTION_LOST: return "connection_lost";
    case WL_DISCONNECTED: return "disconnected";
    default: return "unknown";
  }
}

const char* runtime_wifi_scan_code_label(int code) {
  if (code >= 0) return "complete";
  switch (code) {
    case WIFI_SCAN_RUNNING: return "running";
    case WIFI_SCAN_FAILED: return "failed";
    default: return "unavailable";
  }
}

static const char* radio_mode_to_string(RuntimeRadioMode mode) {
  switch (mode) {
    case RADIO_MODE_OFF: return "off";
    case RADIO_MODE_TTN: return "ttn";
    case RADIO_MODE_P2P:
    default: return "p2p";
  }
}

static bool hex_string_has_len(const char* value, size_t len) {
  if (value == nullptr || strlen(value) != len) return false;
  for (size_t i = 0; i < len; i++) {
    char c = value[i];
    bool ok = (c >= '0' && c <= '9') ||
              (c >= 'a' && c <= 'f') ||
              (c >= 'A' && c <= 'F');
    if (!ok) return false;
  }
  return true;
}

void runtime_config_init() {
  if (initialized) return;
  initialized = true;

  copy_cstr(wifiSsid, sizeof(wifiSsid), WIFI_SSID);
  copy_cstr(wifiPass, sizeof(wifiPass), WIFI_PASS);
  copy_cstr(ntripHost, sizeof(ntripHost), NTRIP_HOST);
  copy_cstr(ntripMount, sizeof(ntripMount), NTRIP_MOUNT);
  copy_cstr(ntripUser, sizeof(ntripUser), NTRIP_USER);
  copy_cstr(ntripPass, sizeof(ntripPass), NTRIP_PASS);
  ntripPort = NTRIP_PORT;
  clear_wifi_profiles();

  Preferences prefs;
  if (prefs.begin(PREF_NAMESPACE, true)) {
    wifiProfileCount = prefs.getUChar("wp_count", 0);
    if (wifiProfileCount > RUNTIME_WIFI_PROFILE_MAX_COUNT) wifiProfileCount = RUNTIME_WIFI_PROFILE_MAX_COUNT;
    selectedWifiProfile = prefs.getInt("wp_selected", -1);
    char key[20];
    for (uint8_t i = 0; i < wifiProfileCount; i++) {
      snprintf(key, sizeof(key), "wp%u_ssid", i);
      copy_cstr(wifiProfiles[i].ssid, sizeof(wifiProfiles[i].ssid), prefs.getString(key, "").c_str());
      snprintf(key, sizeof(key), "wp%u_pass", i);
      copy_cstr(wifiProfiles[i].pass, sizeof(wifiProfiles[i].pass), prefs.getString(key, "").c_str());
      snprintf(key, sizeof(key), "wp%u_en", i);
      wifiProfiles[i].enabled = prefs.getBool(key, true);
      snprintf(key, sizeof(key), "wp%u_last", i);
      wifiProfiles[i].lastSuccessMs = prefs.getUInt(key, 0);
    }

    String legacySsid = prefs.getString("wifi_ssid", "");
    if (wifiProfileCount == 0 && legacySsid.length() > 0) {
      upsert_wifi_profile(legacySsid.c_str(), prefs.getString("wifi_pass", "").c_str(), true);
    }
    apply_selected_wifi_profile();

    copy_cstr(ntripHost, sizeof(ntripHost), prefs.getString("ntrip_host", NTRIP_HOST).c_str());
    copy_cstr(ntripMount, sizeof(ntripMount), prefs.getString("ntrip_mount", NTRIP_MOUNT).c_str());
    copy_cstr(ntripUser, sizeof(ntripUser), prefs.getString("ntrip_user", NTRIP_USER).c_str());
    copy_cstr(ntripPass, sizeof(ntripPass), prefs.getString("ntrip_pass", NTRIP_PASS).c_str());
    ntripPort = prefs.getInt("ntrip_port", NTRIP_PORT);
    radioMode = parse_radio_mode(prefs.getString("radio_mode", "p2p").c_str());
    p2pTxEnabled = prefs.getBool("p2p_tx", (ENABLE_LORA_TX != 0));
    copy_cstr(ttnDevEui, sizeof(ttnDevEui), prefs.getString("ttn_dev_eui", "").c_str());
    copy_cstr(ttnJoinEui, sizeof(ttnJoinEui), prefs.getString("ttn_join_eui", "").c_str());
    copy_cstr(ttnAppKey, sizeof(ttnAppKey), prefs.getString("ttn_app_key", "").c_str());
    ttnUs915Subband = prefs.getInt("ttn_subband", 2);
    if (ttnUs915Subband < 1 || ttnUs915Subband > 8) ttnUs915Subband = 2;
    ttnBreadcrumbIntervalS = prefs.getUInt("ttn_bread_s", 900);
    if (ttnBreadcrumbIntervalS < 300) ttnBreadcrumbIntervalS = 300;
    ttnSendMarkedPoints = prefs.getBool("ttn_send_mark", true);
    ttnSendBreadcrumbs = prefs.getBool("ttn_send_bread", true);
    prefs.end();
  }

  if (!hasSavedWifi && strlen(wifiSsid) > 0) {
    upsert_wifi_profile(wifiSsid, wifiPass, true);
    apply_selected_wifi_profile();
  }

  app_log_printf("[SETUP] Runtime config: wifi=%s source=%s profiles=%u radio=%s",
                 strlen(wifiSsid) > 0 ? wifiSsid : "(none)",
                 hasSavedWifi ? "saved" : "compiled",
                 (unsigned)wifiProfileCount,
                 radio_mode_to_string(radioMode));
}

const char* runtime_wifi_ssid() { runtime_config_init(); return wifiSsid; }
const char* runtime_wifi_pass() { runtime_config_init(); return wifiPass; }
const char* runtime_ntrip_host() { runtime_config_init(); return ntripHost; }
int runtime_ntrip_port() { runtime_config_init(); return ntripPort; }
const char* runtime_ntrip_mount() { runtime_config_init(); return ntripMount; }
const char* runtime_ntrip_user() { runtime_config_init(); return ntripUser; }
const char* runtime_ntrip_pass() { runtime_config_init(); return ntripPass; }
RuntimeRadioMode runtime_radio_mode() { runtime_config_init(); return radioMode; }
const char* runtime_radio_mode_label() { runtime_config_init(); return radio_mode_to_string(radioMode); }
void runtime_config_force_radio_mode(RuntimeRadioMode mode) {
  runtime_config_init();
  radioMode = mode;
  if (mode != RADIO_MODE_P2P) {
    p2pTxEnabled = false;
  }
  app_log_printf("[SETUP] Runtime radio mode forced for this boot: %s",
                 radio_mode_to_string(radioMode));
}
bool runtime_p2p_tx_enabled() { runtime_config_init(); return p2pTxEnabled; }
const char* runtime_ttn_dev_eui() { runtime_config_init(); return ttnDevEui; }
const char* runtime_ttn_join_eui() { runtime_config_init(); return ttnJoinEui; }
const char* runtime_ttn_app_key() { runtime_config_init(); return ttnAppKey; }
int runtime_ttn_us915_subband() { runtime_config_init(); return ttnUs915Subband; }
uint32_t runtime_ttn_breadcrumb_interval_s() { runtime_config_init(); return ttnBreadcrumbIntervalS; }
bool runtime_ttn_send_marked_points() { runtime_config_init(); return ttnSendMarkedPoints; }
bool runtime_ttn_send_breadcrumbs() { runtime_config_init(); return ttnSendBreadcrumbs; }
bool runtime_config_has_saved_wifi() { runtime_config_init(); return hasSavedWifi; }

bool runtime_ttn_configured() {
  runtime_config_init();
  return hex_string_has_len(ttnDevEui, 16) &&
         hex_string_has_len(ttnJoinEui, 16) &&
         hex_string_has_len(ttnAppKey, 32);
}

bool runtime_config_has_wifi() {
  runtime_config_init();
  return strlen(wifiSsid) > 0 && strcmp(wifiSsid, "YOUR_WIFI_SSID") != 0;
}

bool runtime_setup_ap_active() {
  return setupApActive;
}

bool runtime_setup_mode_active() {
  return setupModeActive;
}

const char* runtime_setup_ap_ssid() {
  return SETUP_AP_SSID;
}

IPAddress runtime_setup_ap_ip() {
  return WiFi.softAPIP();
}

uint8_t runtime_setup_ap_client_count() {
  return WiFi.softAPgetStationNum();
}

static void clear_scan_results() {
  scanCount = 0;
  scanCode = WIFI_SCAN_FAILED;
  for (uint8_t i = 0; i < RUNTIME_WIFI_SCAN_MAX_NETWORKS; i++) {
    scanNetworks[i].ssid[0] = '\0';
    scanNetworks[i].rssi = 0;
    scanNetworks[i].secure = false;
  }
}

static void set_scan_message(const char* message) {
  copy_cstr(scanMessage, sizeof(scanMessage), message);
}

static void cache_scan_results(int count);

static void stop_setup_ap_for_scan() {
  if (setupApActive) {
    DEBUG_SERIAL.println("[SETUP] Temporarily stopping setup AP for WiFi scan");
    app_log_line("[SETUP] Temporarily stopping setup AP for WiFi scan");
  }
  if (dnsServerActive) {
    dnsServer.stop();
    dnsServerActive = false;
  }
  WiFi.softAPdisconnect(true);
  setupApActive = false;
}

static void perform_setup_prescan() {
  set_scan_message("Scanning nearby WiFi networks before starting setup AP.");
  DEBUG_SERIAL.println("[SETUP] Pre-scanning WiFi before setup AP");
  app_log_line("[SETUP] Pre-scanning WiFi before setup AP");

  int result = run_blocking_scan_with_radio_reset("Startup");
  if (result >= 0) {
    DEBUG_SERIAL.printf("[SETUP] Scan complete: %d networks cached\n", result);
    app_log_printf("[SETUP] Scan complete: %d networks cached", result);
  } else {
    DEBUG_SERIAL.printf("[SETUP] Scan failed before setup AP: %d\n", result);
    app_log_printf("[SETUP] Scan failed before setup AP: %d", result);
  }
}

void runtime_start_setup_ap() {
  wifi_mode_t mode = WiFi.getMode();
  IPAddress existingIp = WiFi.softAPIP();
  bool modeHasAp = (mode == WIFI_AP || mode == WIFI_AP_STA);
  bool ipValid = !(existingIp[0] == 0 && existingIp[1] == 0 && existingIp[2] == 0 && existingIp[3] == 0);
  if (setupApActive && modeHasAp && ipValid) return;

  setupApActive = false;
  WiFi.mode(WIFI_AP);
  WiFi.setSleep(false);
  IPAddress ip(192, 168, 4, 1);
  IPAddress gateway(192, 168, 4, 1);
  IPAddress subnet(255, 255, 255, 0);
  WiFi.softAPConfig(ip, gateway, subnet);
  if (WiFi.softAP(SETUP_AP_SSID, nullptr, 6, false, 2)) {
    setupApActive = true;
    ip = WiFi.softAPIP();
    if (!dnsServerActive) {
      dnsServerActive = dnsServer.start(53, "*", ip);
    }
    DEBUG_SERIAL.printf("[SETUP] AP active: %s at %u.%u.%u.%u\n",
                        SETUP_AP_SSID, ip[0], ip[1], ip[2], ip[3]);
    DEBUG_SERIAL.println("[SETUP] Captive/offline setup page: http://192.168.4.1/setup");
    app_log_printf("[SETUP] AP active: %s", SETUP_AP_SSID);
  } else {
    DEBUG_SERIAL.println("[SETUP] AP start failed");
    app_log_line("[SETUP] AP start failed");
  }
}

void runtime_enter_setup_mode(const char* reason) {
  runtime_config_init();
  if (setupModeActive && setupApActive) return;
  setupModeActive = true;
  DEBUG_SERIAL.printf("[SETUP] Entering setup/offline AP mode: %s\n",
                      reason == nullptr ? "requested" : reason);
  app_log_printf("[SETUP] Entering setup/offline AP mode: %s",
                 reason == nullptr ? "requested" : reason);
  stop_setup_ap_for_scan();
  perform_setup_prescan();
  runtime_start_setup_ap();
}

void runtime_maintain_setup_ap() {
  if (!setupModeActive) {
    if (setupApActive) {
      DEBUG_SERIAL.println("[SETUP] Stopping setup AP outside setup/offline mode");
      app_log_line("[SETUP] Stopping setup AP outside setup/offline mode");
      stop_setup_ap_for_scan();
      WiFi.mode(WIFI_STA);
      WiFi.setSleep(false);
    }
    return;
  }
  if (dnsServerActive) dnsServer.processNextRequest();
  if (!setupApActive) return;

  wifi_mode_t mode = WiFi.getMode();
  if (mode != WIFI_AP && mode != WIFI_AP_STA) {
    WiFi.mode(WIFI_AP);
  }
  IPAddress ip = WiFi.softAPIP();
  if (ip[0] == 0 && ip[1] == 0 && ip[2] == 0 && ip[3] == 0) {
    setupApActive = false;
    runtime_start_setup_ap();
  }
}

bool runtime_wifi_begin_sta(const char* reason) {
  if (!runtime_config_has_wifi()) return false;
  if (setupModeActive || runtime_setup_scan_active()) {
    app_log_printf("[SETUP] STA connect deferred during setup scan: %s",
                   reason == nullptr ? "retry" : reason);
    return false;
  }

  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.setAutoReconnect(true);
  WiFi.disconnect(false, false);
  delay(20);
  WiFi.begin(runtime_wifi_ssid(), runtime_wifi_pass());
  return true;
}

void runtime_wifi_disconnect_sta() {
  WiFi.disconnect(false, false);
  runtime_maintain_setup_ap();
}

static void cache_scan_results(int count) {
  scanCount = 0;
  for (int i = 0; i < count; i++) {
    String ssid = WiFi.SSID(i);
    ssid.trim();
    if (ssid.length() == 0) {
      continue;  // hidden SSID; it cannot be selected usefully from the dashboard.
    }

    int rssi = WiFi.RSSI(i);
    bool secure = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;
    int existing = -1;
    for (uint8_t j = 0; j < scanCount; j++) {
      if (strcmp(scanNetworks[j].ssid, ssid.c_str()) == 0) {
        existing = j;
        break;
      }
    }

    if (existing >= 0) {
      if (rssi > scanNetworks[existing].rssi) {
        scanNetworks[existing].rssi = rssi;
        scanNetworks[existing].secure = secure;
      }
      continue;
    }

    if (scanCount >= RUNTIME_WIFI_SCAN_MAX_NETWORKS) {
      int weakest = 0;
      for (uint8_t j = 1; j < scanCount; j++) {
        if (scanNetworks[j].rssi < scanNetworks[weakest].rssi) weakest = j;
      }
      if (rssi <= scanNetworks[weakest].rssi) continue;
      copy_cstr(scanNetworks[weakest].ssid, sizeof(scanNetworks[weakest].ssid), ssid.c_str());
      scanNetworks[weakest].rssi = rssi;
      scanNetworks[weakest].secure = secure;
      continue;
    }

    copy_cstr(scanNetworks[scanCount].ssid, sizeof(scanNetworks[scanCount].ssid), ssid.c_str());
    scanNetworks[scanCount].rssi = rssi;
    scanNetworks[scanCount].secure = secure;
    scanCount++;
  }

  for (uint8_t i = 0; i < scanCount; i++) {
    for (uint8_t j = i + 1; j < scanCount; j++) {
      if (scanNetworks[j].rssi > scanNetworks[i].rssi) {
        RuntimeWifiScanNetwork tmp = scanNetworks[i];
        scanNetworks[i] = scanNetworks[j];
        scanNetworks[j] = tmp;
      }
    }
  }
}

bool runtime_setup_scan_request() {
  if (scanState == SETUP_SCAN_PENDING_AP_STOP || scanState == SETUP_SCAN_RUNNING) {
    return true;
  }
  scanRequestedMs = millis();
  scanStartedMs = 0;
  scanFinishedMs = 0;
  scanRestartSetupAp = setupModeActive || setupApActive;
  scanState = SETUP_SCAN_PENDING_AP_STOP;
  if (scanRestartSetupAp) {
    set_scan_message("Rescan requested. GPS-RTK-Setup will disappear briefly, then return with fresh cached results.");
    app_log_line("[SETUP] WiFi rescan requested; setup AP will restart after scan");
  } else {
    set_scan_message("Online WiFi scan requested. The tracker will stay on station WiFi and cache fresh results.");
    app_log_line("[SETUP] Online WiFi scan requested");
  }
  return true;
}

void runtime_setup_scan_update() {
  if (scanState == SETUP_SCAN_PENDING_AP_STOP) {
    bool restartAp = scanRestartSetupAp;
    if (restartAp && millis() - scanRequestedMs < SCAN_AP_DROP_DELAY_MS) {
      runtime_maintain_setup_ap();
      return;
    }
    if (restartAp) {
      stop_setup_ap_for_scan();
    }
    int result = restartAp
      ? run_blocking_scan_with_radio_reset("Manual rescan")
      : run_connected_sta_scan("Online dashboard");
    if (result >= 0) {
      app_log_printf("[SETUP] WiFi scan complete: %d raw networks, %u named cached",
                     result,
                     (unsigned)scanCount);
    } else {
      app_log_printf("[SETUP] WiFi scan failed: %d", result);
    }
    if (restartAp && setupModeActive) {
      runtime_start_setup_ap();
    }
    scanRestartSetupAp = false;
    return;
  }

  if (scanState == SETUP_SCAN_RUNNING && millis() - scanStartedMs > SCAN_TIMEOUT_MS) {
    scanState = SETUP_SCAN_ERROR;
    scanFinishedMs = millis();
    set_scan_message("WiFi scan timed out. Manual SSID entry is still available.");
    WiFi.scanDelete();
    if (scanRestartSetupAp && setupModeActive) {
      runtime_start_setup_ap();
    }
    return;
  }

  runtime_maintain_setup_ap();
}

bool runtime_setup_scan_active() {
  return scanState == SETUP_SCAN_PENDING_AP_STOP || scanState == SETUP_SCAN_RUNNING;
}

bool runtime_setup_scan_has_result() {
  return scanState == SETUP_SCAN_READY || scanState == SETUP_SCAN_ERROR;
}

const char* runtime_setup_scan_status() {
  switch (scanState) {
    case SETUP_SCAN_PENDING_AP_STOP: return "restarting_ap_for_scan";
    case SETUP_SCAN_RUNNING: return "scanning";
    case SETUP_SCAN_READY: return "ready";
    case SETUP_SCAN_ERROR: return "error";
    case SETUP_SCAN_IDLE:
    default: return "idle";
  }
}

const char* runtime_setup_scan_message() {
  return scanMessage;
}

int runtime_setup_scan_code() {
  return scanCode;
}

unsigned long runtime_setup_scan_elapsed_ms() {
  if (scanStartedMs == 0) {
    return scanRequestedMs == 0 ? 0 : millis() - scanRequestedMs;
  }
  if (scanFinishedMs != 0) {
    return scanFinishedMs - scanStartedMs;
  }
  return millis() - scanStartedMs;
}

uint8_t runtime_setup_scan_count() {
  return scanCount;
}

bool runtime_setup_scan_get(uint8_t index, RuntimeWifiScanNetwork* out) {
  if (out == nullptr || index >= scanCount) return false;
  *out = scanNetworks[index];
  return true;
}

uint8_t runtime_wifi_profile_count() {
  runtime_config_init();
  return wifiProfileCount;
}

int runtime_wifi_profile_selected() {
  runtime_config_init();
  return selectedWifiProfile;
}

bool runtime_wifi_profile_get(uint8_t index, RuntimeWifiProfile* out) {
  runtime_config_init();
  if (out == nullptr || index >= wifiProfileCount) return false;
  copy_cstr(out->ssid, sizeof(out->ssid), wifiProfiles[index].ssid);
  out->enabled = wifiProfiles[index].enabled;
  out->lastSuccessMs = wifiProfiles[index].lastSuccessMs;
  return true;
}

bool runtime_wifi_profile_select(uint8_t index) {
  runtime_config_init();
  if (index >= wifiProfileCount || !wifiProfiles[index].enabled) return false;
  selectedWifiProfile = index;
  if (!apply_selected_wifi_profile()) return false;
  Preferences prefs;
  if (!prefs.begin(PREF_NAMESPACE, false)) return false;
  save_wifi_profiles(prefs);
  prefs.putString("wifi_ssid", wifiSsid);
  prefs.putString("wifi_pass", wifiPass);
  prefs.end();
  app_log_printf("[SETUP] Selected WiFi profile: %s", wifiSsid);
  return true;
}

bool runtime_wifi_profile_forget(uint8_t index) {
  runtime_config_init();
  if (index >= wifiProfileCount) return false;
  for (uint8_t i = index; i + 1 < wifiProfileCount; i++) {
    wifiProfiles[i] = wifiProfiles[i + 1];
  }
  wifiProfileCount--;
  if (selectedWifiProfile == (int)index) selectedWifiProfile = wifiProfileCount > 0 ? 0 : -1;
  else if (selectedWifiProfile > (int)index) selectedWifiProfile--;
  apply_selected_wifi_profile();
  Preferences prefs;
  if (!prefs.begin(PREF_NAMESPACE, false)) return false;
  save_wifi_profiles(prefs);
  prefs.putString("wifi_ssid", wifiSsid);
  prefs.putString("wifi_pass", wifiPass);
  prefs.end();
  app_log_line("[SETUP] WiFi profile removed");
  return true;
}

void runtime_wifi_note_success() {
  runtime_config_init();
  if (selectedWifiProfile < 0 || selectedWifiProfile >= (int)wifiProfileCount) return;
  wifiProfiles[selectedWifiProfile].lastSuccessMs = millis();
  Preferences prefs;
  if (!prefs.begin(PREF_NAMESPACE, false)) return;
  save_wifi_profiles(prefs);
  prefs.end();
}

bool runtime_config_save(const char* newWifiSsid,
                         const char* newWifiPass,
                         const char* newNtripHost,
                         int newNtripPort,
                         const char* newNtripMount,
                         const char* newNtripUser,
                         const char* newNtripPass) {
  return runtime_config_save_full(newWifiSsid,
                                  newWifiPass,
                                  newNtripHost,
                                  newNtripPort,
                                  newNtripMount,
                                  newNtripUser,
                                  newNtripPass,
                                  runtime_radio_mode(),
                                  runtime_p2p_tx_enabled(),
                                  runtime_ttn_dev_eui(),
                                  runtime_ttn_join_eui(),
                                  runtime_ttn_app_key(),
                                  runtime_ttn_us915_subband(),
                                  runtime_ttn_breadcrumb_interval_s(),
                                  runtime_ttn_send_marked_points(),
                                  runtime_ttn_send_breadcrumbs());
}

bool runtime_config_save_full(const char* newWifiSsid,
                              const char* newWifiPass,
                              const char* newNtripHost,
                              int newNtripPort,
                              const char* newNtripMount,
                              const char* newNtripUser,
                              const char* newNtripPass,
                              RuntimeRadioMode newRadioMode,
                              bool newP2pTxEnabled,
                              const char* newTtnDevEui,
                              const char* newTtnJoinEui,
                              const char* newTtnAppKey,
                              int newTtnUs915Subband,
                              uint32_t newTtnBreadcrumbIntervalS,
                              bool newTtnSendMarkedPoints,
                              bool newTtnSendBreadcrumbs) {
  Preferences prefs;
  if (!prefs.begin(PREF_NAMESPACE, false)) {
    return false;
  }

  if (newWifiSsid != nullptr && newWifiSsid[0] != '\0') {
    upsert_wifi_profile(newWifiSsid, newWifiPass == nullptr ? "" : newWifiPass, false);
    apply_selected_wifi_profile();
  } else {
    clear_wifi_profiles();
    wifiSsid[0] = '\0';
    wifiPass[0] = '\0';
    hasSavedWifi = false;
  }
  save_wifi_profiles(prefs);
  prefs.putString("wifi_ssid", wifiSsid);
  prefs.putString("wifi_pass", wifiPass);
  prefs.putString("ntrip_host", newNtripHost == nullptr ? "" : newNtripHost);
  prefs.putInt("ntrip_port", newNtripPort > 0 ? newNtripPort : NTRIP_PORT);
  prefs.putString("ntrip_mount", newNtripMount == nullptr ? "" : newNtripMount);
  prefs.putString("ntrip_user", newNtripUser == nullptr ? "" : newNtripUser);
  prefs.putString("ntrip_pass", newNtripPass == nullptr ? "" : newNtripPass);
  prefs.putString("radio_mode", radio_mode_to_string(newRadioMode));
  prefs.putBool("p2p_tx", newP2pTxEnabled);
  prefs.putString("ttn_dev_eui", newTtnDevEui == nullptr ? "" : newTtnDevEui);
  prefs.putString("ttn_join_eui", newTtnJoinEui == nullptr ? "" : newTtnJoinEui);
  prefs.putString("ttn_app_key", newTtnAppKey == nullptr ? "" : newTtnAppKey);
  prefs.putInt("ttn_subband", newTtnUs915Subband);
  prefs.putUInt("ttn_bread_s", newTtnBreadcrumbIntervalS);
  prefs.putBool("ttn_send_mark", newTtnSendMarkedPoints);
  prefs.putBool("ttn_send_bread", newTtnSendBreadcrumbs);
  prefs.end();

  copy_cstr(ntripHost, sizeof(ntripHost), newNtripHost);
  copy_cstr(ntripMount, sizeof(ntripMount), newNtripMount);
  copy_cstr(ntripUser, sizeof(ntripUser), newNtripUser);
  copy_cstr(ntripPass, sizeof(ntripPass), newNtripPass);
  ntripPort = newNtripPort > 0 ? newNtripPort : NTRIP_PORT;
  hasSavedWifi = strlen(wifiSsid) > 0;
  radioMode = newRadioMode;
  p2pTxEnabled = newP2pTxEnabled;
  copy_cstr(ttnDevEui, sizeof(ttnDevEui), newTtnDevEui);
  copy_cstr(ttnJoinEui, sizeof(ttnJoinEui), newTtnJoinEui);
  copy_cstr(ttnAppKey, sizeof(ttnAppKey), newTtnAppKey);
  ttnUs915Subband = newTtnUs915Subband;
  if (ttnUs915Subband < 1 || ttnUs915Subband > 8) ttnUs915Subband = 2;
  ttnBreadcrumbIntervalS = newTtnBreadcrumbIntervalS < 300 ? 300 : newTtnBreadcrumbIntervalS;
  ttnSendMarkedPoints = newTtnSendMarkedPoints;
  ttnSendBreadcrumbs = newTtnSendBreadcrumbs;

  app_log_printf("[SETUP] Saved runtime config: wifi=%s radio=%s",
                 strlen(wifiSsid) > 0 ? wifiSsid : "(none)",
                 radio_mode_to_string(radioMode));
  return true;
}
