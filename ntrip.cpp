/*
 * ntrip.cpp — WiFi NTRIP client
 *
 * State machine:
 *   WIFI_DISCONNECTED → WIFI_CONNECTING → WIFI_CONNECTED →
 *   NTRIP_CONNECTING → NTRIP_STREAMING
 *
 * If WiFi or NTRIP fails, retries periodically without blocking.
 * When RTCM data arrives, it's forwarded to the LG290P via gnss_send_rtcm().
 */

#include "ntrip.h"
#include "config.h"
#include "app_log.h"
#include "gnss.h"
#include "runtime_config.h"
#include <WiFi.h>
#include <WiFiClient.h>
#include <math.h>

// ── State machine ──────────────────────────────────────────────
enum NtripState {
  ST_WIFI_DISCONNECTED,
  ST_WIFI_CONNECTING,
  ST_WIFI_CONNECTED,
  ST_NTRIP_CONNECTING,
  ST_NTRIP_STREAMING,
};

static NtripState state = ST_WIFI_DISCONNECTED;
static WiFiClient client;
static unsigned long lastAttemptMs = 0;
static unsigned long lastStaRetryMs = 0;
static unsigned long totalBytes = 0;
static unsigned long lastRtcmMs = 0;
static unsigned long lastStatusMs = 0;
static unsigned long lastGgaMs = 0;
static unsigned long streamStartMs = 0;
static unsigned long streamBytes = 0;
static unsigned long ggaSentCount = 0;
static unsigned long upstreamBytes = 0;
static unsigned long requestBytes = 0;
static unsigned long ggaBytes = 0;
static unsigned long lastZeroRtcmLogMs = 0;
static int lastSocketAvailable = -1;
static char lastRtcmSampleHex[80] = "";
static char lastGgaSource[12] = "none";
static char lastGgaPreview[128] = "";
static char casterLine[160] = "";
static size_t casterLineLen = 0;
static bool casterFirstLineSeen = false;
static bool casterHttpResponse = false;

// ── RTCM buffer ────────────────────────────────────────────────
#define RTCM_BUF_SIZE 1024
static uint8_t rtcmBuf[RTCM_BUF_SIZE];

static void sendGgaToCaster(bool force = false);
static void printNtripStatus(bool force = false);

static void beginWifiAttempt(const char* reason) {
  if (!runtime_config_has_wifi()) {
    return;
  }

  if (runtime_setup_scan_active()) {
    unsigned long now = millis();
    lastAttemptMs = now;
    lastStaRetryMs = now;
    app_log_line("[NTRIP] STA retry deferred while setup WiFi scan is active");
    return;
  }

  if (runtime_setup_mode_active()) {
    unsigned long now = millis();
    lastAttemptMs = now;
    lastStaRetryMs = now;
    app_log_line("[NTRIP] STA retry deferred while setup/offline AP is active");
    return;
  }

  if (!runtime_wifi_begin_sta(reason)) {
    return;
  }
  lastAttemptMs = millis();
  lastStaRetryMs = lastAttemptMs;
  DEBUG_SERIAL.printf("[NTRIP] WiFi connecting to: %s (%s)\n",
                      runtime_wifi_ssid(),
                      reason == nullptr ? "retry" : reason);
  app_log_printf("[NTRIP] WiFi retry: %s",
                 reason == nullptr ? "retry" : reason);
}

static void printCounted(const char* text) {
  client.print(text);
  size_t len = strlen(text);
  upstreamBytes += len;
  requestBytes += len;
}

static void printlnCounted(const char* text = "") {
  client.println(text);
  size_t len = strlen(text) + 2;
  upstreamBytes += len;
  requestBytes += len;
}

static size_t base64Encode(const uint8_t* in, size_t inLen, char* out, size_t outSize) {
  static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  size_t pos = 0;
  for (size_t i = 0; i < inLen; i += 3) {
    uint32_t v = ((uint32_t)in[i]) << 16;
    bool have2 = i + 1 < inLen;
    bool have3 = i + 2 < inLen;
    if (have2) v |= ((uint32_t)in[i + 1]) << 8;
    if (have3) v |= in[i + 2];
    if (pos + 4 >= outSize) break;
    out[pos++] = alphabet[(v >> 18) & 0x3F];
    out[pos++] = alphabet[(v >> 12) & 0x3F];
    out[pos++] = have2 ? alphabet[(v >> 6) & 0x3F] : '=';
    out[pos++] = have3 ? alphabet[v & 0x3F] : '=';
  }
  if (outSize > 0) out[pos < outSize ? pos : outSize - 1] = '\0';
  return pos;
}

// ── Build NTRIP request ────────────────────────────────────────
static void sendNtripRequest() {
  // NTRIP v1 HTTP GET request
  char credentials[140];
  snprintf(credentials, sizeof(credentials), "%s:%s", runtime_ntrip_user(), runtime_ntrip_pass());
  char auth[192];
  base64Encode((const uint8_t*)credentials, strlen(credentials), auth, sizeof(auth));

  printCounted("GET /");
  printCounted(runtime_ntrip_mount());
  printlnCounted(" HTTP/1.0");
  printCounted("Host: ");
  printlnCounted(runtime_ntrip_host());
  printlnCounted("Ntrip-Version: Ntrip/1.0");
  printCounted("Authorization: Basic ");
  printlnCounted(auth);
  printlnCounted("User-Agent: ESP32_RTK_Tracker/1.0");
  printlnCounted("Accept: */*");
  printlnCounted();
}

static void clearStreamDiagnostics() {
  streamStartMs = 0;
  streamBytes = 0;
  lastZeroRtcmLogMs = 0;
  lastSocketAvailable = -1;
}

static void resetCasterResponseParser() {
  casterLine[0] = '\0';
  casterLineLen = 0;
  casterFirstLineSeen = false;
  casterHttpResponse = false;
}

static void enterStreaming() {
  state = ST_NTRIP_STREAMING;
  lastGgaMs = 0;
  streamStartMs = millis();
  streamBytes = 0;
  lastZeroRtcmLogMs = 0;
  lastSocketAvailable = client.available();
  DEBUG_SERIAL.println("[NTRIP] Stream active — receiving RTCM");
  app_log_line("[NTRIP] Stream active - receiving RTCM");
  sendGgaToCaster(true);
  printNtripStatus(true);
}

static bool processCasterLine(const char* line) {
  if (!casterFirstLineSeen) {
    casterFirstLineSeen = true;
    casterHttpResponse = strncmp(line, "HTTP/", 5) == 0;
    DEBUG_SERIAL.printf("[NTRIP] Caster response: %s\n", line);
    app_log_printf("[NTRIP] Caster response: %s", line);
    if (strstr(line, "200") == nullptr) {
      client.stop();
      state = ST_WIFI_CONNECTED;
      lastAttemptMs = millis();
      return true;
    }

    if (!casterHttpResponse) {
      enterStreaming();
      return true;
    }
    return false;
  }

  if (casterHttpResponse && line[0] == '\0') {
    enterStreaming();
    return true;
  }

  return false;
}

static bool serviceCasterResponseParser() {
  while (client.available() && state == ST_NTRIP_CONNECTING) {
    int b = client.read();
    if (b < 0) break;
    if (b == '\r') continue;
    if (b == '\n') {
      casterLine[casterLineLen] = '\0';
      bool done = processCasterLine(casterLine);
      casterLineLen = 0;
      casterLine[0] = '\0';
      if (done) return true;
      continue;
    }

    if (casterLineLen + 1 < sizeof(casterLine)) {
      casterLine[casterLineLen++] = (char)b;
      casterLine[casterLineLen] = '\0';
    }
  }
  return false;
}

static void saveRtcmSampleHex(const uint8_t* data, int len) {
  int count = min(len, 24);
  size_t pos = 0;
  for (int i = 0; i < count && pos + 4 < sizeof(lastRtcmSampleHex); i++) {
    int written = snprintf(lastRtcmSampleHex + pos,
                           sizeof(lastRtcmSampleHex) - pos,
                           "%s%02X",
                           i == 0 ? "" : " ",
                           (unsigned)data[i]);
    if (written < 0) break;
    pos += (size_t)written;
  }
  lastRtcmSampleHex[pos] = '\0';
}

static const char* ntripStateLabel(NtripState s) {
  switch (s) {
    case ST_WIFI_DISCONNECTED: return "WIFI_DISCONNECTED";
    case ST_WIFI_CONNECTING:   return "WIFI_CONNECTING";
    case ST_WIFI_CONNECTED:    return "WIFI_CONNECTED";
    case ST_NTRIP_CONNECTING:  return "NTRIP_CONNECTING";
    case ST_NTRIP_STREAMING:   return "NTRIP_STREAMING";
    default:                   return "UNKNOWN";
  }
}

static const char* wifiStatusLabel(int s) {
  switch (s) {
    case WL_IDLE_STATUS:      return "IDLE";
    case WL_NO_SSID_AVAIL:    return "NO_SSID";
    case WL_SCAN_COMPLETED:   return "SCAN_DONE";
    case WL_CONNECTED:        return "CONNECTED";
    case WL_CONNECT_FAILED:   return "CONNECT_FAILED";
    case WL_CONNECTION_LOST:  return "CONNECTION_LOST";
    case WL_DISCONNECTED:     return "DISCONNECTED";
    default:                  return "UNKNOWN";
  }
}

static void formatNmeaCoord(double decimalDeg, bool isLat, char* out, size_t outSize, char* hemi) {
  double absDeg = fabs(decimalDeg);
  int wholeDeg = (int)absDeg;
  double minutes = (absDeg - wholeDeg) * 60.0;

  if (isLat) {
    snprintf(out, outSize, "%02d%09.6f", wholeDeg, minutes);
    *hemi = (decimalDeg < 0.0) ? 'S' : 'N';
  } else {
    snprintf(out, outSize, "%03d%09.6f", wholeDeg, minutes);
    *hemi = (decimalDeg < 0.0) ? 'W' : 'E';
  }
}

static uint8_t nmeaChecksum(const char* body) {
  uint8_t checksum = 0;
  while (*body) {
    checksum ^= (uint8_t)*body++;
  }
  return checksum;
}

static bool buildSyntheticGgaSentence(char* out, size_t outSize) {
  const GnssData& g = gnss_get_data();
  if (!g.fixValid) {
    return false;
  }

  char lat[16];
  char lon[16];
  char latHemi;
  char lonHemi;
  formatNmeaCoord(g.lat, true, lat, sizeof(lat), &latHemi);
  formatNmeaCoord(g.lon, false, lon, sizeof(lon), &lonHemi);

  char body[100];
  snprintf(body, sizeof(body),
           "GPGGA,000000.00,%s,%c,%s,%c,%u,%02d,%.1f,%.1f,M,0.0,M,,",
           lat,
           latHemi,
           lon,
           lonHemi,
           (unsigned)g.fixType,
           g.numSats,
           g.hdop,
           g.alt);

  uint8_t checksum = nmeaChecksum(body);
  return snprintf(out, outSize, "$%s*%02X\r\n", body, checksum) < (int)outSize;
}

static void rememberGga(const char* gga, const char* source) {
  strncpy(lastGgaSource, source, sizeof(lastGgaSource) - 1);
  lastGgaSource[sizeof(lastGgaSource) - 1] = '\0';
  strncpy(lastGgaPreview, gga, sizeof(lastGgaPreview) - 1);
  lastGgaPreview[sizeof(lastGgaPreview) - 1] = '\0';
  for (char* p = lastGgaPreview; *p != '\0'; p++) {
    if (*p == '\r' || *p == '\n') {
      *p = '\0';
      break;
    }
  }
}

static bool buildGgaSentence(char* out, size_t outSize) {
  char raw[120];
  unsigned long rawAge = 0;
  if (gnss_latest_gga(raw, sizeof(raw), &rawAge)) {
    int written = snprintf(out, outSize, "%s\r\n", raw);
    if (written > 0 && (size_t)written < outSize) {
      rememberGga(out, "raw");
      return true;
    }
  }

  if (buildSyntheticGgaSentence(out, outSize)) {
    rememberGga(out, "synthetic");
    return true;
  }

  return false;
}

static void sendGgaToCaster(bool force) {
  if (state != ST_NTRIP_STREAMING || !client.connected()) {
    return;
  }

  unsigned long now = millis();
  if (!force && (now - lastGgaMs) < NTRIP_GGA_SEND_MS) {
    return;
  }

  char gga[120];
  if (!buildGgaSentence(gga, sizeof(gga))) {
    if (force) {
      DEBUG_SERIAL.println("[NTRIP] No valid GNSS fix yet; not sending GGA to caster");
    }
    return;
  }

  client.print(gga);
  size_t len = strlen(gga);
  upstreamBytes += len;
  ggaBytes += len;
  lastGgaMs = now;
  ggaSentCount++;
  DEBUG_SERIAL.print("[NTRIP] Sent rover GGA to caster: ");
  DEBUG_SERIAL.print(gga);
}

static void maybeLogSilentStream(unsigned long now) {
  if (state != ST_NTRIP_STREAMING || streamBytes > 0) {
    return;
  }
  if (lastZeroRtcmLogMs != 0 && (now - lastZeroRtcmLogMs) < 30000UL) {
    return;
  }
  lastZeroRtcmLogMs = now;

  unsigned long streamAge = streamStartMs == 0 ? 0 : (now - streamStartMs);
  unsigned long ggaAge = lastGgaMs == 0 ? 0 : (now - lastGgaMs);
  DEBUG_SERIAL.printf("[NTRIP] Diagnostic: streaming with 0 RTCM bytes for %lus, socket_connected=%d available=%d gga_sent=%lu last_gga=%lus\n",
                      streamAge / 1000UL,
                      client.connected() ? 1 : 0,
                      lastSocketAvailable,
                      ggaSentCount,
                      ggaAge / 1000UL);
  app_log_printf("[NTRIP] Diagnostic: stream 0B age=%lus avail=%d gga=%lu",
                 streamAge / 1000UL,
                 lastSocketAvailable,
                 ggaSentCount);
}

static void printNtripStatus(bool force) {
  unsigned long now = millis();
  if (!force && (now - lastStatusMs) < NTRIP_DEBUG_STATUS_MS) {
    return;
  }
  lastStatusMs = now;

  const GnssData& g = gnss_get_data();
  int wifiStatus = WiFi.status();

  DEBUG_SERIAL.printf("[NTRIP] Status: state=%s wifi=%s",
                      ntripStateLabel(state), wifiStatusLabel(wifiStatus));

  if (wifiStatus == WL_CONNECTED) {
    DEBUG_SERIAL.printf(" ip=%s rssi=%d",
                        WiFi.localIP().toString().c_str(),
                        WiFi.RSSI());
  }

  if (runtime_setup_ap_active()) {
    IPAddress apIp = runtime_setup_ap_ip();
    DEBUG_SERIAL.printf(" setup_ap=active ap_ip=%u.%u.%u.%u",
                        apIp[0], apIp[1], apIp[2], apIp[3]);
  } else {
    DEBUG_SERIAL.print(" setup_ap=inactive");
  }

  DEBUG_SERIAL.printf(" caster=%s:%d/%s stream=%s rtcm=%luB",
                      strlen(runtime_ntrip_host()) > 0 ? runtime_ntrip_host() : "(unset)",
                      runtime_ntrip_port(),
                      strlen(runtime_ntrip_mount()) > 0 ? runtime_ntrip_mount() : "(unset)",
                      ntrip_stream_active() ? "active" : "inactive",
                      totalBytes);

  if (lastRtcmMs == 0) {
    DEBUG_SERIAL.print(" last_rtcm=never");
  } else {
    DEBUG_SERIAL.printf(" last_rtcm=%lus", (now - lastRtcmMs) / 1000UL);
  }

  DEBUG_SERIAL.printf(" gnss=%s valid=%d sats=%d hdop=%.1f rtk_pin=%d\n",
                      gnss_fix_label(g.fixType),
                      g.fixValid ? 1 : 0,
                      g.numSats,
                      g.hdop,
                      gnss_rtk_stat_pin() ? 1 : 0);
}

// ── Public API ─────────────────────────────────────────────────

void ntrip_init() {
  runtime_config_init();
  // Don't block here — WiFi connection happens in ntrip_update()

  // Only attempt if credentials are configured
  if (runtime_config_has_wifi()) {
    beginWifiAttempt("boot");
    state = ST_WIFI_CONNECTING;
    DEBUG_SERIAL.printf("[NTRIP] Caster configured: %s:%d/%s user=%s\n",
                        strlen(runtime_ntrip_host()) > 0 ? runtime_ntrip_host() : "(unset)",
                        runtime_ntrip_port(),
                        strlen(runtime_ntrip_mount()) > 0 ? runtime_ntrip_mount() : "(unset)",
                        strlen(runtime_ntrip_user()) > 0 ? runtime_ntrip_user() : "(none)");
    app_log_printf("[NTRIP] WiFi connecting to: %s", runtime_wifi_ssid());
    app_log_printf("[NTRIP] Caster configured: %s:%d/%s",
                   strlen(runtime_ntrip_host()) > 0 ? runtime_ntrip_host() : "(unset)",
                   runtime_ntrip_port(),
                   strlen(runtime_ntrip_mount()) > 0 ? runtime_ntrip_mount() : "(unset)");
    printNtripStatus(true);
  } else {
    state = ST_WIFI_DISCONNECTED;
    DEBUG_SERIAL.println("[NTRIP] No WiFi configured — running standalone");
    app_log_line("[NTRIP] No WiFi configured - running standalone");
    runtime_enter_setup_mode("no wifi configured");
    printNtripStatus(true);
  }
}

void ntrip_update() {
  switch (state) {

    case ST_WIFI_DISCONNECTED:
      // Do nothing — no WiFi configured or permanently failed
      break;

    case ST_WIFI_CONNECTING:
      if (WiFi.status() == WL_CONNECTED) {
        state = ST_WIFI_CONNECTED;
        lastAttemptMs = 0;  // connect to the caster immediately after WiFi comes up
        IPAddress ipAddr = WiFi.localIP();
        char ip[16];
        snprintf(ip, sizeof(ip), "%u.%u.%u.%u", ipAddr[0], ipAddr[1], ipAddr[2], ipAddr[3]);
        DEBUG_SERIAL.printf("[NTRIP] WiFi connected, IP: %s\n", ip);
        app_log_printf("[NTRIP] WiFi connected, IP: %s", ip);
        runtime_wifi_note_success();
        printNtripStatus(true);
      }
      else if (millis() - lastAttemptMs > NTRIP_TIMEOUT_MS) {
        DEBUG_SERIAL.printf("[NTRIP] WiFi connection timeout (%s) — will retry\n",
                            wifiStatusLabel(WiFi.status()));
        app_log_printf("[NTRIP] WiFi connection timeout (%s) - will retry",
                       wifiStatusLabel(WiFi.status()));
        unsigned long now = millis();
        if (!runtime_setup_mode_active()) {
          runtime_enter_setup_mode("wifi connection timeout");
          client.stop();
          state = ST_WIFI_DISCONNECTED;
          lastAttemptMs = now;
          lastStaRetryMs = now;
        } else {
          lastAttemptMs = now;
        }
      }
      break;

    case ST_WIFI_CONNECTED:
      // WiFi is up but NTRIP not yet connected — attempt connection
      if (millis() - lastAttemptMs > (NTRIP_RECONNECT_S * 1000UL) || lastAttemptMs == 0) {
        DEBUG_SERIAL.printf("[NTRIP] Connecting to %s:%d/%s\n",
                           runtime_ntrip_host(), runtime_ntrip_port(), runtime_ntrip_mount());
        app_log_printf("[NTRIP] Connecting to %s:%d/%s",
                       runtime_ntrip_host(), runtime_ntrip_port(), runtime_ntrip_mount());
        if (client.connect(runtime_ntrip_host(), runtime_ntrip_port())) {
          DEBUG_SERIAL.println("[NTRIP] TCP connected, sending NTRIP request");
          app_log_line("[NTRIP] TCP connected, sending NTRIP request");
          requestBytes = 0;
          resetCasterResponseParser();
          sendNtripRequest();
          state = ST_NTRIP_CONNECTING;
          lastAttemptMs = millis();
        } else {
          DEBUG_SERIAL.println("[NTRIP] Connection failed — will retry");
          app_log_line("[NTRIP] Connection failed - will retry");
          lastAttemptMs = millis();
        }
      }

      // Check if WiFi dropped
      if (WiFi.status() != WL_CONNECTED) {
        DEBUG_SERIAL.printf("[NTRIP] WiFi dropped (%s) — reconnecting\n",
                            wifiStatusLabel(WiFi.status()));
        app_log_printf("[NTRIP] WiFi dropped (%s) - reconnecting",
                       wifiStatusLabel(WiFi.status()));
        state = ST_WIFI_CONNECTING;
        if (runtime_setup_scan_active() || runtime_setup_mode_active()) {
          lastAttemptMs = millis();
          lastStaRetryMs = lastAttemptMs;
        } else {
          beginWifiAttempt("wifi_drop");
        }
      }
      break;

    case ST_NTRIP_CONNECTING:
      // Wait for server response
      serviceCasterResponseParser();
      if (state != ST_NTRIP_CONNECTING) {
        break;
      }
      if (millis() - lastAttemptMs > NTRIP_TIMEOUT_MS) {
        DEBUG_SERIAL.println("[NTRIP] No server response — timeout");
        app_log_line("[NTRIP] No server response - timeout");
        client.stop();
        state = ST_WIFI_CONNECTED;
        lastAttemptMs = millis();
      }
      break;

    case ST_NTRIP_STREAMING:
      sendGgaToCaster();
      lastSocketAvailable = client.connected() ? client.available() : -1;
      maybeLogSilentStream(millis());

      // Forward any incoming RTCM data to the GNSS module
      if (client.connected() && lastSocketAvailable > 0) {
        int bytesAvail = lastSocketAvailable;
        int toRead = min(bytesAvail, (int)RTCM_BUF_SIZE);
        int bytesRead = client.read(rtcmBuf, toRead);
        if (bytesRead > 0) {
          gnss_send_rtcm(rtcmBuf, bytesRead);
          totalBytes += bytesRead;
          streamBytes += bytesRead;
          lastRtcmMs = millis();
          saveRtcmSampleHex(rtcmBuf, bytesRead);
          if (totalBytes == (unsigned long)bytesRead) {
            DEBUG_SERIAL.printf("[NTRIP] First RTCM bytes received: %d bytes forwarded to GNSS\n",
                                bytesRead);
          }
        }
      }

      // Check if connection dropped
      if (!client.connected()) {
        DEBUG_SERIAL.println("[NTRIP] Stream disconnected — will reconnect");
        app_log_line("[NTRIP] Stream disconnected - will reconnect");
        client.stop();
        state = ST_WIFI_CONNECTED;
        clearStreamDiagnostics();
        lastAttemptMs = millis();
      }

      // Check WiFi
      if (WiFi.status() != WL_CONNECTED) {
        DEBUG_SERIAL.printf("[NTRIP] WiFi dropped while streaming (%s) — reconnecting\n",
                            wifiStatusLabel(WiFi.status()));
        app_log_printf("[NTRIP] WiFi dropped while streaming (%s) - reconnecting",
                       wifiStatusLabel(WiFi.status()));
        client.stop();
        state = ST_WIFI_CONNECTING;
        clearStreamDiagnostics();
        if (runtime_setup_scan_active() || runtime_setup_mode_active()) {
          lastAttemptMs = millis();
          lastStaRetryMs = lastAttemptMs;
        } else {
          beginWifiAttempt("wifi_drop_streaming");
        }
      }
      break;
  }

  printNtripStatus();
}

bool ntrip_wifi_connected() {
  return WiFi.status() == WL_CONNECTED;
}

bool ntrip_stream_active() {
  return state == ST_NTRIP_STREAMING && client.connected();
}

void ntrip_stop() {
  client.stop();
  runtime_wifi_disconnect_sta();
  state = ST_WIFI_DISCONNECTED;
  DEBUG_SERIAL.println("[NTRIP] Stopped");
}

void ntrip_defer_wifi_retry(unsigned long quietMs) {
  unsigned long now = millis();
  lastAttemptMs = now;
  if (quietMs >= NTRIP_SETUP_AP_STA_RETRY_MS) {
    lastStaRetryMs = now;
  } else {
    unsigned long offset = NTRIP_SETUP_AP_STA_RETRY_MS - quietMs;
    lastStaRetryMs = now >= offset ? now - offset : 0;
  }
  app_log_printf("[SETUP] WiFi retry deferred for %lus", quietMs / 1000UL);
}

unsigned long ntrip_bytes_received() {
  return totalBytes;
}

unsigned long ntrip_last_rtcm_age_ms() {
  if (lastRtcmMs == 0) return UINT32_MAX;
  return millis() - lastRtcmMs;
}

unsigned long ntrip_current_stream_bytes() {
  return streamBytes;
}

unsigned long ntrip_stream_age_ms() {
  if (state != ST_NTRIP_STREAMING || streamStartMs == 0) return UINT32_MAX;
  return millis() - streamStartMs;
}

unsigned long ntrip_gga_sent_count() {
  return ggaSentCount;
}

unsigned long ntrip_last_gga_age_ms() {
  if (lastGgaMs == 0) return UINT32_MAX;
  return millis() - lastGgaMs;
}

int ntrip_socket_available() {
  return lastSocketAvailable;
}

const char* ntrip_state_label() {
  return ntripStateLabel(state);
}

const char* ntrip_host() {
  return strlen(runtime_ntrip_host()) > 0 ? runtime_ntrip_host() : "";
}

int ntrip_port() {
  return runtime_ntrip_port();
}

const char* ntrip_mount() {
  return strlen(runtime_ntrip_mount()) > 0 ? runtime_ntrip_mount() : "";
}

const char* ntrip_last_rtcm_sample_hex() {
  return lastRtcmSampleHex;
}

const char* ntrip_last_gga_source() {
  return lastGgaSource;
}

const char* ntrip_last_gga_preview() {
  return lastGgaPreview;
}

unsigned long ntrip_upstream_bytes_sent() {
  return upstreamBytes;
}

unsigned long ntrip_request_bytes_sent() {
  return requestBytes;
}

unsigned long ntrip_gga_bytes_sent() {
  return ggaBytes;
}

unsigned long ntrip_estimated_correction_data_bytes() {
  return totalBytes + upstreamBytes;
}
