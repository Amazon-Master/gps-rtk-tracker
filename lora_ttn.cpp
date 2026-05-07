/*
 * lora_ttn.cpp — TTN LoRaWAN uplinks
 */

#include "lora_ttn.h"
#include "config.h"
#include "runtime_config.h"
#include "app_log.h"
#include <LoRaWan_APP.h>
#include <string.h>

uint8_t devEui[] = {0, 0, 0, 0, 0, 0, 0, 0};
uint8_t appEui[] = {0, 0, 0, 0, 0, 0, 0, 0};
uint8_t appKey[] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
uint8_t nwkSKey[] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
uint8_t appSKey[] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
uint32_t devAddr = 0;
uint16_t userChannelsMask[6] = {0xFF00, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000};
LoRaMacRegion_t loraWanRegion = ACTIVE_REGION;
DeviceClass_t loraWanClass = CLASS_A;
uint32_t appTxDutyCycle = 900000;
bool overTheAirActivation = true;
bool loraWanAdr = true;
bool isTxConfirmed = false;
uint8_t appPort = 2;
uint8_t confirmedNbTrials = 1;
bool keepNet = false;

struct PendingTtnUplink {
  bool queued;
  uint8_t kind;
  double lat;
  double lon;
  float alt;
  uint8_t fixType;
  uint8_t battPct;
  float hdop;
  uint8_t numSats;
};

static PendingTtnUplink pending = {};
static bool configured = false;
static bool initialized = false;
static bool joined = false;
static bool readyForPayload = false;
static bool warnedNoConfig = false;
static uint32_t uplinkCount = 0;
static uint8_t seqCounter = 0;
static uint8_t lastPayloadSize = 0;
static unsigned long lastUplinkMs = 0;
static unsigned long lastJoinCheckMs = 0;
static unsigned long nextSendAllowedMs = 0;
static unsigned long lastMacRetryLogMs = 0;
static char statusLabel[24] = "not started";

static const char* region_label(LoRaMacRegion_t region) {
  switch (region) {
    case LORAMAC_REGION_AS923: return "AS923";
    case LORAMAC_REGION_AU915: return "AU915";
    case LORAMAC_REGION_CN470: return "CN470";
    case LORAMAC_REGION_CN779: return "CN779";
    case LORAMAC_REGION_EU433: return "EU433";
    case LORAMAC_REGION_EU868: return "EU868";
    case LORAMAC_REGION_KR920: return "KR920";
    case LORAMAC_REGION_IN865: return "IN865";
    case LORAMAC_REGION_US915: return "US915";
    case LORAMAC_REGION_US915_HYBRID: return "US915_HYBRID";
    default: return "unknown";
  }
}

static int hex_nibble(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
  if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
  return -1;
}

static bool parse_hex_bytes(const char* text, uint8_t* out, size_t outLen) {
  if (text == nullptr || strlen(text) != outLen * 2) return false;
  for (size_t i = 0; i < outLen; i++) {
    int hi = hex_nibble(text[i * 2]);
    int lo = hex_nibble(text[i * 2 + 1]);
    if (hi < 0 || lo < 0) return false;
    out[i] = (uint8_t)((hi << 4) | lo);
  }
  return true;
}

static void configure_us915_subband(int subband) {
  if (subband < 1 || subband > 8) subband = 2;
  memset(userChannelsMask, 0, sizeof(userChannelsMask));
  uint8_t first125kChannel = (uint8_t)((subband - 1) * 8);
  uint8_t word = first125kChannel / 16;
  uint8_t bit = first125kChannel % 16;
  userChannelsMask[word] = (uint16_t)(0x00FFu << bit);

  // TTN US915 FSB2 uses eight 125 kHz uplinks plus the paired 500 kHz uplink.
  uint8_t channel500k = (uint8_t)(64 + (subband - 1));
  userChannelsMask[channel500k / 16] |= (uint16_t)(1u << (channel500k % 16));
}

static void log_lorawan_build() {
  DEBUG_SERIAL.printf("[TTN] Build region=%s (%d), runtime region=%s (%d)\n",
                      region_label(ACTIVE_REGION),
                      (int)ACTIVE_REGION,
                      region_label(loraWanRegion),
                      (int)loraWanRegion);
  DEBUG_SERIAL.printf("[TTN] Channel mask: %04X %04X %04X %04X %04X %04X\n",
                      userChannelsMask[0],
                      userChannelsMask[1],
                      userChannelsMask[2],
                      userChannelsMask[3],
                      userChannelsMask[4],
                      userChannelsMask[5]);
  app_log_printf("[TTN] Region %s mask %04X %04X %04X %04X %04X %04X",
                 region_label(loraWanRegion),
                 userChannelsMask[0],
                 userChannelsMask[1],
                 userChannelsMask[2],
                 userChannelsMask[3],
                 userChannelsMask[4],
                 userChannelsMask[5]);
}

static void set_status(const char* label) {
  strncpy(statusLabel, label, sizeof(statusLabel) - 1);
  statusLabel[sizeof(statusLabel) - 1] = '\0';
}

static bool network_joined() {
  MibRequestConfirm_t mibReq;
  mibReq.Type = MIB_NETWORK_JOINED;
  if (LoRaMacMibGetRequestConfirm(&mibReq) != LORAMAC_STATUS_OK) return false;
  return mibReq.Param.IsNetworkJoined;
}

static void write_i32(uint8_t* dst, int32_t value) {
  dst[0] = (uint8_t)(value >> 24);
  dst[1] = (uint8_t)(value >> 16);
  dst[2] = (uint8_t)(value >> 8);
  dst[3] = (uint8_t)value;
}

static void write_i16(uint8_t* dst, int16_t value) {
  dst[0] = (uint8_t)(value >> 8);
  dst[1] = (uint8_t)value;
}

static void prepare_pending_payload() {
  int32_t lat = (int32_t)(pending.lat * 10000000.0);
  int32_t lon = (int32_t)(pending.lon * 10000000.0);
  float altDmF = pending.alt * 10.0f;
  int16_t altDm;
  if (altDmF < -32768.0f) {
    altDm = -32768;
  } else if (altDmF > 32767.0f) {
    altDm = 32767;
  } else {
    altDm = (int16_t)altDmF;
  }

  appDataSize = 16;
  appData[0] = pending.kind;
  appData[1] = seqCounter++;
  write_i32(&appData[2], lat);
  write_i32(&appData[6], lon);
  write_i16(&appData[10], altDm);
  appData[12] = pending.fixType;
  appData[13] = pending.battPct;
  appData[14] = pending.hdop > 25.5f ? 255 : (uint8_t)(pending.hdop * 10.0f);
  appData[15] = pending.numSats;
  lastPayloadSize = appDataSize;
}

static unsigned long gap_after_kind(uint8_t kind) {
  if (kind == 2) return TTN_MARK_MIN_GAP_MS;
  unsigned long configuredMs = runtime_ttn_breadcrumb_interval_s() * 1000UL;
  return configuredMs < TTN_BREADCRUMB_MIN_GAP_MS ? TTN_BREADCRUMB_MIN_GAP_MS : configuredMs;
}

void lora_ttn_init() {
  configured = runtime_ttn_configured();
  if (!configured) {
    set_status("not configured");
    if (!warnedNoConfig) {
      DEBUG_SERIAL.println("[TTN] Missing DevEUI/JoinEUI/AppKey; configure in dashboard Setup");
      app_log_line("[TTN] Missing DevEUI/JoinEUI/AppKey; configure in dashboard Setup");
      warnedNoConfig = true;
    }
    return;
  }

  if (!parse_hex_bytes(runtime_ttn_dev_eui(), devEui, sizeof(devEui)) ||
      !parse_hex_bytes(runtime_ttn_join_eui(), appEui, sizeof(appEui)) ||
      !parse_hex_bytes(runtime_ttn_app_key(), appKey, sizeof(appKey))) {
    configured = false;
    set_status("bad credentials");
    DEBUG_SERIAL.println("[TTN] Credential parse failed; expected hex DevEUI/JoinEUI/AppKey");
    app_log_line("[TTN] Credential parse failed");
    return;
  }

  configure_us915_subband(runtime_ttn_us915_subband());
  log_lorawan_build();

#if !defined(REGION_US915) && !defined(REGION_US915_HYBRID)
  configured = false;
  set_status("wrong region");
  DEBUG_SERIAL.println("[TTN] ERROR: firmware was not compiled for US915. Rebuild with Tools > LoRaWan Region > REGION_US915.");
  app_log_line("[TTN] Wrong LoRaWAN build region; rebuild with REGION_US915");
  return;
#endif

  appTxDutyCycle = runtime_ttn_breadcrumb_interval_s() * 1000UL;
  overTheAirActivation = true;
  loraWanAdr = true;
  isTxConfirmed = false;
  confirmedNbTrials = 1;
  appPort = 2;

#if TTN_CALL_MCU_BEGIN
  DEBUG_SERIAL.println("[TTN] Calling Mcu.begin() for Heltec LoRaWAN radio init");
  app_log_line("[TTN] Calling Mcu.begin() for LoRaWAN init");
  Mcu.begin(HELTEC_BOARD, SLOW_CLK_TPYE);
  DEBUG_SERIAL.println("[TTN] Mcu.begin() returned");
  app_log_line("[TTN] Mcu.begin() returned");
#else
  DEBUG_SERIAL.println("[TTN] Skipping Mcu.begin(); Heltec.begin() already initialized board");
  app_log_line("[TTN] Skipping Mcu.begin(); board already initialized");
#endif
  deviceState = DEVICE_STATE_INIT;
  initialized = true;
  joined = false;
  readyForPayload = false;
  set_status("starting");
  DEBUG_SERIAL.printf("[TTN] Starting OTAA, US915 subband %d, breadcrumb %lus\n",
                      runtime_ttn_us915_subband(),
                      (unsigned long)runtime_ttn_breadcrumb_interval_s());
  app_log_printf("[TTN] Starting OTAA, subband %d", runtime_ttn_us915_subband());
}

void lora_ttn_update() {
  if (!initialized || !configured) return;

  Mcu.timerhandler();
  Radio.IrqProcess();

  unsigned long now = millis();
  if (now - lastJoinCheckMs > 1000UL) {
    lastJoinCheckMs = now;
    joined = network_joined();
    if (joined && strcmp(statusLabel, "joined") != 0 && !pending.queued) {
      set_status("joined");
    }
  }

  switch (deviceState) {
    case DEVICE_STATE_INIT:
      set_status("init");
      LoRaWAN.init(loraWanClass, loraWanRegion);
      LoRaWAN.setDefaultDR(3);
      break;
    case DEVICE_STATE_JOIN:
      set_status("joining");
      LoRaWAN.join();
      break;
    case DEVICE_STATE_SEND:
      joined = network_joined();
      if (!pending.queued || !joined || now < nextSendAllowedMs) {
        if (pending.queued && joined && now < nextSendAllowedMs) {
          set_status("rate wait");
        }
        deviceState = DEVICE_STATE_SLEEP;
        break;
      }
      prepare_pending_payload();
      set_status("sending");
      // Use SendFrame() directly so we can tell whether the LoRaWAN MAC really
      // accepted the frame. LoRaWAN.send() hides that return value, which made
      // quick second survey marks look "sent" even when the MAC was still busy.
      if (SendFrame()) {
        set_status("mac busy");
        if (now - lastMacRetryLogMs > 5000UL) {
          lastMacRetryLogMs = now;
          app_log_printf("[TTN] MAC busy; retry pending kind=%u", pending.kind);
        }
        deviceState = DEVICE_STATE_SLEEP;
        break;
      }
      pending.queued = false;
      uplinkCount++;
      lastUplinkMs = now;
      nextSendAllowedMs = now + gap_after_kind(appData[0]);
      deviceState = DEVICE_STATE_SLEEP;
      app_log_printf("[TTN] Uplink accepted by MAC: kind=%u size=%u next_gap=%lus",
                     appData[0],
                     appDataSize,
                     (unsigned long)(gap_after_kind(appData[0]) / 1000UL));
      break;
    case DEVICE_STATE_CYCLE:
      deviceState = DEVICE_STATE_SLEEP;
      break;
    case DEVICE_STATE_SLEEP:
      if (pending.queued && joined && now >= nextSendAllowedMs) {
        deviceState = DEVICE_STATE_SEND;
      }
      break;
    default:
      deviceState = DEVICE_STATE_INIT;
      break;
  }

  readyForPayload = joined && !pending.queued && now >= nextSendAllowedMs;
}

bool lora_ttn_queue_position(double lat,
                             double lon,
                             float alt,
                             uint8_t fixType,
                             uint8_t battPct,
                             float hdop,
                             uint8_t numSats,
                             uint8_t kind) {
  if (!initialized || !configured) return false;
  if (kind == 1 && !runtime_ttn_send_breadcrumbs()) return false;
  if (kind == 2 && !runtime_ttn_send_marked_points()) return false;

  unsigned long now = millis();
  if (kind == 1) {
    unsigned long minGapMs = runtime_ttn_breadcrumb_interval_s() * 1000UL;
    if (minGapMs < TTN_BREADCRUMB_MIN_GAP_MS) minGapMs = TTN_BREADCRUMB_MIN_GAP_MS;
    if (lastUplinkMs != 0 && now - lastUplinkMs < minGapMs) return false;
  }
  if (pending.queued) {
    app_log_printf("[TTN] Replacing pending uplink kind=%u with kind=%u", pending.kind, kind);
  }

  pending.queued = true;
  pending.kind = kind;
  pending.lat = lat;
  pending.lon = lon;
  pending.alt = alt;
  pending.fixType = fixType;
  pending.battPct = battPct;
  pending.hdop = hdop;
  pending.numSats = numSats;
  set_status(joined ? "queued" : "waiting join");
  return true;
}

bool lora_ttn_is_configured() {
  return configured;
}

bool lora_ttn_is_joined() {
  return joined;
}

bool lora_ttn_is_ready() {
  return readyForPayload;
}

const char* lora_ttn_status_label() {
  return statusLabel;
}

uint32_t lora_ttn_uplink_count() {
  return uplinkCount;
}

uint32_t lora_ttn_last_uplink_age_ms() {
  if (lastUplinkMs == 0) return UINT32_MAX;
  return millis() - lastUplinkMs;
}

uint32_t lora_ttn_next_allowed_age_ms() {
  unsigned long now = millis();
  if (now >= nextSendAllowedMs) return 0;
  return nextSendAllowedMs - now;
}

uint8_t lora_ttn_last_payload_size() {
  return lastPayloadSize;
}
