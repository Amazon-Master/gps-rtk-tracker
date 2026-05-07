/*
 * gnss.cpp — NMEA parser and RTCM forwarder
 *
 * Parses GGA, RMC, GSV, and GSA from the LG290P on UART1 (460800 bps).
 * Uses fixed char buffers — no heap allocation, no String objects.
 * Forwards RTCM3 correction bytes out the same UART TX.
 */

#include "gnss.h"
#include "config.h"
#include <stdlib.h>

// ── UART instances ─────────────────────────────────────────────
static HardwareSerial GnssSerial(GNSS_UART_NUM);

// ── Receive buffer ─────────────────────────────────────────────
#define BUF_SIZE 160   // max NMEA sentence is ~82 chars, but RTCM can be longer
static char buf[BUF_SIZE];
static int  idx = 0;

// ── Parsed state ───────────────────────────────────────────────
static GnssData gd = {};
static GnssSatellite satellites[GNSS_MAX_SATELLITES];
static char latestGga[BUF_SIZE] = "";
static unsigned long latestGgaMs = 0;

struct UsedSatellite {
  char talker[3];
  uint16_t prn;
};

static UsedSatellite usedSatellites[GNSS_MAX_SATELLITES];
static int usedSatelliteCount = 0;
static unsigned long lastGsaMs = 0;

static const unsigned long SATELLITE_STALE_MS = 15000;
static const unsigned long GSA_EPOCH_GAP_MS = 500;
static const unsigned long GSA_STALE_MS = 15000;

// ── Helpers ────────────────────────────────────────────────────

static bool nmeaToDecimal(const char* field, char hemi, double* out) {
  char* end = nullptr;
  double raw = strtod(field, &end);
  if (end == field || *end != '\0') return false;

  int deg = (int)(raw / 100.0);
  double mins = raw - (deg * 100.0);
  double dec = deg + (mins / 60.0);
  *out = (hemi == 'S' || hemi == 'W') ? -dec : dec;
  return true;
}

// Split a null-terminated sentence by comma/asterisk into fields[]
// Returns number of fields found
static int splitFields(char* sentence, char** fields, int maxFields) {
  if (maxFields <= 0) return 0;

  int count = 1;
  fields[0] = sentence;

  for (char* p = sentence; *p != '\0'; ++p) {
    if (*p == '*') {
      *p = '\0';
      break;
    }

    if (*p == ',') {
      *p = '\0';
      if (count < maxFields) {
        fields[count++] = p + 1;
      }
    }
  }

  return count;
}

static bool isSentenceType(const char* sentence, const char* type) {
  return sentence[0] == '$' &&
         sentence[3] == type[0] &&
         sentence[4] == type[1] &&
         sentence[5] == type[2];
}

static void sentenceTalker(const char* sentence, char* out) {
  out[0] = sentence[1];
  out[1] = sentence[2];
  out[2] = '\0';
}

static void normalizeTalker(char* talker) {
  if (talker[0] == 'B' && talker[1] == 'D') {
    talker[0] = 'G';
    talker[1] = 'B';
  }
}

static void sentenceTalkerNormalized(const char* sentence, char* out) {
  sentenceTalker(sentence, out);
  normalizeTalker(out);
}

static int parseOptionalInt(const char* field) {
  if (field == nullptr || field[0] == '\0') return -1;
  return atoi(field);
}

static bool satelliteFresh(const GnssSatellite& sat, unsigned long now) {
  return sat.prn > 0 && sat.last_seen_ms > 0 && (now - sat.last_seen_ms) <= SATELLITE_STALE_MS;
}

static bool sameTalker(const char* a, const char* b) {
  return a[0] == b[0] && a[1] == b[1];
}

static bool isUsedSatellite(const char* talker, uint16_t prn) {
  if (lastGsaMs == 0 || (millis() - lastGsaMs) > GSA_STALE_MS) {
    return false;
  }

  for (int i = 0; i < usedSatelliteCount; i++) {
    if (usedSatellites[i].prn != prn) continue;
    if (sameTalker(usedSatellites[i].talker, talker)) {
      return true;
    }
  }
  return false;
}

static int findSatelliteSlot(const char* talker, uint16_t prn, unsigned long now) {
  int emptySlot = -1;
  int staleSlot = -1;
  int oldestSlot = 0;
  unsigned long oldestMs = satellites[0].last_seen_ms;

  for (int i = 0; i < GNSS_MAX_SATELLITES; i++) {
    GnssSatellite& sat = satellites[i];
    if (sat.prn == prn && sameTalker(sat.talker, talker)) return i;
    if (emptySlot < 0 && sat.prn == 0) emptySlot = i;
    if (staleSlot < 0 && sat.prn > 0 && !satelliteFresh(sat, now)) staleSlot = i;
    if (sat.last_seen_ms < oldestMs) {
      oldestMs = sat.last_seen_ms;
      oldestSlot = i;
    }
  }

  if (emptySlot >= 0) return emptySlot;
  if (staleSlot >= 0) return staleSlot;
  return oldestSlot;
}

static void clearUsedSatellites() {
  usedSatelliteCount = 0;
  for (int i = 0; i < GNSS_MAX_SATELLITES; i++) {
    satellites[i].used_in_fix = false;
  }
}

static void addUsedSatellite(const char* talker, uint16_t prn) {
  if (prn == 0) return;

  for (int i = 0; i < usedSatelliteCount; i++) {
    if (usedSatellites[i].prn == prn && sameTalker(usedSatellites[i].talker, talker)) {
      return;
    }
  }

  if (usedSatelliteCount >= GNSS_MAX_SATELLITES) return;

  usedSatellites[usedSatelliteCount].talker[0] = talker[0];
  usedSatellites[usedSatelliteCount].talker[1] = talker[1];
  usedSatellites[usedSatelliteCount].talker[2] = '\0';
  usedSatellites[usedSatelliteCount].prn = prn;
  usedSatelliteCount++;
}

static void markExistingUsedSatellites(const char* talker, uint16_t prn) {
  for (int i = 0; i < GNSS_MAX_SATELLITES; i++) {
    if (satellites[i].prn != prn) continue;
    if (sameTalker(satellites[i].talker, talker)) {
      satellites[i].used_in_fix = true;
    }
  }
}

static void systemIdToTalker(const char* systemId, char* out) {
  out[0] = '\0';
  out[1] = '\0';
  out[2] = '\0';

  switch (atoi(systemId)) {
    case 1: out[0] = 'G'; out[1] = 'P'; break;
    case 2: out[0] = 'G'; out[1] = 'L'; break;
    case 3: out[0] = 'G'; out[1] = 'A'; break;
    case 4: out[0] = 'G'; out[1] = 'B'; break;
    case 5: out[0] = 'G'; out[1] = 'Q'; break;
    default: break;
  }
}

// ── GGA parser ─────────────────────────────────────────────────
// $GNGGA,hhmmss.ss,llll.ll,a,yyyyy.yy,a,q,ss,h.h,aa.a,M,...
static void parseGGA(const char* sentence) {
  char work[BUF_SIZE];
  strncpy(work, sentence, sizeof(work) - 1);
  work[sizeof(work) - 1] = '\0';

  char* f[20];
  int n = splitFields(work, f, 20);
  if (n <= 6) return;

  int q = atoi(f[6]);

  if (n > 7 && strlen(f[7]) > 0) {
    gd.numSats = atoi(f[7]);
  }
  if (n > 8 && strlen(f[8]) > 0) {
    gd.hdop = atof(f[8]);
  }

  if (q <= 0) {
    gd.fixValid = false;
    gd.fixType = FIX_NONE;
    return;
  }

  double lat = 0.0;
  double lon = 0.0;
  if (n <= 9 ||
      strlen(f[2]) == 0 || strlen(f[3]) == 0 ||
      strlen(f[4]) == 0 || strlen(f[5]) == 0 ||
      !nmeaToDecimal(f[2], f[3][0], &lat) ||
      !nmeaToDecimal(f[4], f[5][0], &lon)) {
    gd.fixValid = false;
    gd.fixType = FIX_NONE;
    return;
  }

  gd.alt       = atof(f[9]);
  gd.lat       = lat;
  gd.lon       = lon;
  gd.fixValid  = true;
  gd.fixType   = (GnssFixType)q;
  gd.lastFixMs = millis();

  strncpy(latestGga, sentence, sizeof(latestGga) - 1);
  latestGga[sizeof(latestGga) - 1] = '\0';
  latestGgaMs = gd.lastFixMs;
}

// ── RMC parser ─────────────────────────────────────────────────
// $GNRMC,hhmmss.ss,A,llll.ll,a,yyyyy.yy,a,speed,course,ddmmyy,...
static void parseRMC(const char* sentence) {
  char work[BUF_SIZE];
  strncpy(work, sentence, sizeof(work) - 1);
  work[sizeof(work) - 1] = '\0';

  char* f[20];
  int n = splitFields(work, f, 20);
  if (n < 8) return;

  // f[2]=status A=active V=void
  if (f[2][0] != 'A') return;

  gd.speed_knots = atof(f[7]);
  if (n > 8 && strlen(f[8]) > 0) {
    gd.course_deg = atof(f[8]);
  }
}

// ── GSV parser ─────────────────────────────────────────────────
// $GPGSV,total_msgs,msg_num,total_sats,prn,elev,az,snr,...
static void parseGSV(const char* sentence) {
  char work[BUF_SIZE];
  strncpy(work, sentence, sizeof(work) - 1);
  work[sizeof(work) - 1] = '\0';

  char* f[24];
  int n = splitFields(work, f, 24);
  if (n <= 4) return;

  char talker[3];
  sentenceTalkerNormalized(sentence, talker);
  unsigned long now = millis();
  int signalId = -1;
  int satFieldEnd = n;
  int fieldsAfterHeader = n - 4;
  if (fieldsAfterHeader > 0 && (fieldsAfterHeader % 4) == 1) {
    signalId = parseOptionalInt(f[n - 1]);
    satFieldEnd = n - 1;
  }

  for (int i = 4; i + 3 < satFieldEnd; i += 4) {
    int prn = parseOptionalInt(f[i]);
    if (prn <= 0) continue;

    int slot = findSatelliteSlot(talker, (uint16_t)prn, now);
    GnssSatellite& sat = satellites[slot];
    sat.talker[0] = talker[0];
    sat.talker[1] = talker[1];
    sat.talker[2] = '\0';
    sat.prn = (uint16_t)prn;
    sat.elevation_deg = (int16_t)parseOptionalInt(f[i + 1]);
    sat.azimuth_deg = (int16_t)parseOptionalInt(f[i + 2]);
    sat.snr_dbhz = (int16_t)parseOptionalInt(f[i + 3]);
    sat.signal_id = (int16_t)signalId;
    sat.used_in_fix = isUsedSatellite(talker, sat.prn);
    sat.last_seen_ms = now;
  }
}

// ── GSA parser ─────────────────────────────────────────────────
// $GPGSA,mode,fix,sv1,...,sv12,pdop,hdop,vdop[,system_id]
static void parseGSA(const char* sentence) {
  char work[BUF_SIZE];
  strncpy(work, sentence, sizeof(work) - 1);
  work[sizeof(work) - 1] = '\0';

  char* f[24];
  int n = splitFields(work, f, 24);
  if (n <= 3) return;

  unsigned long now = millis();
  if ((now - lastGsaMs) > GSA_EPOCH_GAP_MS) {
    clearUsedSatellites();
  }
  lastGsaMs = now;

  char talker[3];
  sentenceTalkerNormalized(sentence, talker);

  if (sameTalker(talker, "GN") && n > 18 && f[18][0] != '\0') {
    char systemTalker[3];
    systemIdToTalker(f[18], systemTalker);
    if (systemTalker[0] != '\0') {
      talker[0] = systemTalker[0];
      talker[1] = systemTalker[1];
      talker[2] = '\0';
    }
  }
  int end = n < 15 ? n : 15;
  for (int i = 3; i < end; i++) {
    int prn = parseOptionalInt(f[i]);
    if (prn <= 0) continue;
    addUsedSatellite(talker, (uint16_t)prn);
    markExistingUsedSatellites(talker, (uint16_t)prn);
  }
}

// ── Process one complete sentence ──────────────────────────────
static void processSentence(const char* sentence) {
  if (PRINT_RAW_NMEA) {
    DEBUG_SERIAL.println(sentence);
  }

  if (isSentenceType(sentence, "GGA")) {
    parseGGA(sentence);
  }
  else if (isSentenceType(sentence, "RMC")) {
    parseRMC(sentence);
  }
  else if (isSentenceType(sentence, "GSV")) {
    parseGSV(sentence);
  }
  else if (isSentenceType(sentence, "GSA")) {
    parseGSA(sentence);
  }
}

// ── Public API ─────────────────────────────────────────────────

void gnss_init() {
  // Primary GNSS UART (UART1)
  GnssSerial.begin(GNSS_BAUD, SERIAL_8N1, GNSS_RX_PIN, GNSS_TX_PIN);

  // GNSS reset pin (drives NPN transistor Q1)
  pinMode(GNSS_RST_PIN, OUTPUT);
  digitalWrite(GNSS_RST_PIN, LOW);  // LOW = Q1 off = RST idle (pulled high by LG290P internal pullup)

  // PPS input
  pinMode(GNSS_PPS_PIN, INPUT);

  // RTK_STAT input
  pinMode(RTK_STAT_PIN, INPUT);

  // Initialize state
  memset(&gd, 0, sizeof(gd));
  memset(satellites, 0, sizeof(satellites));
  for (int i = 0; i < GNSS_MAX_SATELLITES; i++) {
    satellites[i].signal_id = -1;
  }
  memset(usedSatellites, 0, sizeof(usedSatellites));
  usedSatelliteCount = 0;
  lastGsaMs = 0;
  gd.hdop = 99.9f;

  DEBUG_SERIAL.println("[GNSS] UART1 started at 460800 bps");
}

void gnss_update() {
  while (GnssSerial.available()) {
    char c = (char)GnssSerial.read();

    if (c == '\n') {
      // Strip trailing CR
      if (idx > 0 && buf[idx - 1] == '\r') idx--;
      buf[idx] = '\0';

      if (idx > 6) {
        processSentence(buf);
      }
      idx = 0;

    } else if (c != '\r') {
      if (idx < BUF_SIZE - 1) {
        buf[idx++] = c;
      } else {
        idx = 0;  // overrun — discard and resync on next $
      }
    }
  }

  // Mark fix stale if no GGA received in 5 seconds
  if (gd.fixValid && (millis() - gd.lastFixMs) > 5000) {
    gd.fixValid = false;
    gd.fixType = FIX_NONE;
    clearUsedSatellites();
  }

  if (lastGsaMs > 0 && (millis() - lastGsaMs) > GSA_STALE_MS) {
    clearUsedSatellites();
    lastGsaMs = 0;
  }
}

const GnssData& gnss_get_data() {
  return gd;
}

int gnss_satellite_count() {
  unsigned long now = millis();
  int count = 0;
  for (int i = 0; i < GNSS_MAX_SATELLITES; i++) {
    if (satelliteFresh(satellites[i], now)) count++;
  }
  return count;
}

int gnss_used_satellite_count() {
  unsigned long now = millis();
  int count = 0;
  for (int i = 0; i < GNSS_MAX_SATELLITES; i++) {
    if (satelliteFresh(satellites[i], now) && satellites[i].used_in_fix) count++;
  }
  return count;
}

bool gnss_get_satellite(int index, GnssSatellite* out) {
  if (index < 0 || out == nullptr) return false;

  unsigned long now = millis();
  int current = 0;
  for (int i = 0; i < GNSS_MAX_SATELLITES; i++) {
    if (!satelliteFresh(satellites[i], now)) continue;
    if (current == index) {
      *out = satellites[i];
      return true;
    }
    current++;
  }

  return false;
}

bool gnss_latest_gga(char* out, size_t outSize, unsigned long* ageMs) {
  if (out == nullptr || outSize == 0) return false;
  out[0] = '\0';
  if (latestGgaMs == 0 || latestGga[0] == '\0') return false;

  unsigned long age = millis() - latestGgaMs;
  if (age > 5000UL) return false;

  strncpy(out, latestGga, outSize - 1);
  out[outSize - 1] = '\0';
  if (ageMs != nullptr) *ageMs = age;
  return true;
}

const char* gnss_fix_label(GnssFixType fix) {
  switch (fix) {
    case FIX_NONE:      return "NO FIX";
    case FIX_3D:        return "3D FIX";
    case FIX_DGPS_SBAS: return "SBAS";
    case FIX_PPS:       return "PPS";
    case FIX_RTK_FIXED: return "RTK FIX";
    case FIX_RTK_FLOAT: return "RTK FLT";
    case FIX_PPP_HAS:   return "PPP/HAS";
    default:            return "UNK";
  }
}

void gnss_send_rtcm(const uint8_t* data, size_t len) {
  GnssSerial.write(data, len);
}

void gnss_reset() {
  DEBUG_SERIAL.println("[GNSS] Resetting module...");
  digitalWrite(GNSS_RST_PIN, HIGH);  // Q1 on → RST pulled LOW
  delay(150);                         // hold for 150 ms (spec says ≥100 ms)
  digitalWrite(GNSS_RST_PIN, LOW);   // Q1 off → RST returns HIGH
  DEBUG_SERIAL.println("[GNSS] Reset complete");
}

bool gnss_rtk_stat_pin() {
  return digitalRead(RTK_STAT_PIN) == HIGH;
}
