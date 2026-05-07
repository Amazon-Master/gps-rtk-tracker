/*
 * lora_p2p.cpp — Direct LoRa P2P using Heltec V4 radio driver
 *
 * Radio startup is controlled separately from packet transmission:
 *   ENABLE_LORA_RADIO = 1 attempts manual SX1262 startup in lora_p2p_init()
 *   ENABLE_LORA_TX    = 1 allows outgoing packets
 *
 * This avoids the fatal Heltec.begin(..., LoRaEnable=true, ...) path, which
 * hard-stops the whole board if LoRa.begin() fails.
 */

#include "lora_p2p.h"
#include "config.h"
#include "app_log.h"
#include "runtime_config.h"
#include <heltec.h>
#include <LoRaWan_APP.h>
#include <SPI.h>

static uint8_t seqCounter = 0;
static unsigned long lastTxMs = 0;
static bool loraReady = false;
static bool txDisabledWarned = false;
static bool txBusy = false;
static volatile bool rxPending = false;
static uint8_t rxBuffer[64];
static uint16_t rxBufferLen = 0;
static int16_t lastRssi = 0;
static int8_t lastSnr = 0;
static RadioEvents_t RadioEvents;

static uint8_t bandwidth_to_enum() {
  if (LORA_BW <= 125000) return 0;
  if (LORA_BW <= 250000) return 1;
  return 2;
}

static uint8_t coding_rate_to_enum() {
  switch (LORA_CR) {
    case 5: return 1;
    case 6: return 2;
    case 7: return 3;
    case 8: return 4;
    default: return 1;
  }
}

static void pulse_lora_reset() {
  DEBUG_SERIAL.printf("[LoRa] Reset pulse on RST_LoRa=%d\n", RST_LoRa);
  pinMode(RST_LoRa, OUTPUT);
  digitalWrite(RST_LoRa, HIGH);
  delay(5);
  digitalWrite(RST_LoRa, LOW);
  delay(15);
  digitalWrite(RST_LoRa, HIGH);
  delay(20);
}

static void onTxDone(void) {
  txBusy = false;
  Radio.Rx(0);
  DEBUG_SERIAL.println("[LoRa] TX done");
  app_log_line("[LoRa] TX done");
}

static void onTxTimeout(void) {
  txBusy = false;
  Radio.Sleep();
  Radio.Rx(0);
  DEBUG_SERIAL.println("[LoRa] TX timeout");
  app_log_line("[LoRa] TX timeout");
}

static void onRxDone(uint8_t *payload, uint16_t size, int16_t rssi, int8_t snr) {
  rxBufferLen = (size > sizeof(rxBuffer)) ? sizeof(rxBuffer) : size;
  memcpy(rxBuffer, payload, rxBufferLen);
  lastRssi = rssi;
  lastSnr = snr;
  rxPending = true;
  Radio.Sleep();
  Radio.Rx(0);
  DEBUG_SERIAL.printf("[LoRa] RX callback: %u bytes RSSI=%d SNR=%d\n",
                      (unsigned)rxBufferLen, lastRssi, (int)lastSnr);
}

void lora_p2p_init() {
#if ENABLE_LORA_RADIO
  DEBUG_SERIAL.printf("[LoRa] config: RADIO=%d TX=%d band=%.0f SF=%d BW=%.0fkHz CR=4/%d TXPWR=%d\n",
                      ENABLE_LORA_RADIO,
                      ENABLE_LORA_TX,
                      (double)LORA_BAND,
                      LORA_SF,
                      LORA_BW / 1000.0,
                      LORA_CR,
                      LORA_TX_POWER);
  DEBUG_SERIAL.printf("[LoRa] pins: SCK=%d MISO=%d MOSI=%d SS=%d RST=%d DIO0=%d\n",
                      SCK, MISO, MOSI, SS, RST_LoRa, DIO0);

  DEBUG_SERIAL.println("[LoRa] Starting SPI bus...");
  SPI.begin(SCK, MISO, MOSI, SS);
  pinMode(SS, OUTPUT);
  digitalWrite(SS, HIGH);
  delay(5);

  pulse_lora_reset();

  DEBUG_SERIAL.println("[LoRa] Installing radio callbacks...");
  RadioEvents.TxDone = onTxDone;
  RadioEvents.TxTimeout = onTxTimeout;
  RadioEvents.RxDone = onRxDone;

  DEBUG_SERIAL.println("[LoRa] Calling Radio.Init()...");
  Radio.Init(&RadioEvents);
  DEBUG_SERIAL.println("[LoRa] Radio.Init() returned");

  DEBUG_SERIAL.println("[LoRa] Configuring channel...");
  Radio.SetChannel((uint32_t)LORA_BAND);

  DEBUG_SERIAL.println("[LoRa] Configuring TX...\n[LoRa]   mode=MODEM_LORA");
  Radio.SetTxConfig(MODEM_LORA,
                    LORA_TX_POWER,
                    0,
                    bandwidth_to_enum(),
                    LORA_SF,
                    coding_rate_to_enum(),
                    LORA_PREAMBLE,
                    false,
                    true,
                    0,
                    0,
                    false,
                    3000);

  DEBUG_SERIAL.println("[LoRa] Configuring RX...");
  Radio.SetRxConfig(MODEM_LORA,
                    bandwidth_to_enum(),
                    LORA_SF,
                    coding_rate_to_enum(),
                    0,
                    LORA_PREAMBLE,
                    0,
                    false,
                    0,
                    true,
                    0,
                    0,
                    false,
                    true);

  DEBUG_SERIAL.println("[LoRa] Entering RX mode...");
  Radio.Rx(0);
  loraReady = true;
  txBusy = false;

  DEBUG_SERIAL.printf("[LoRa] Radio driver configured: SF%d BW%.0fkHz TX%ddBm\n",
                      LORA_SF, LORA_BW / 1000.0, LORA_TX_POWER);
  app_log_printf("[LoRa] Radio driver configured: SF%d BW%.0fkHz TX%ddBm",
                 LORA_SF, LORA_BW / 1000.0, LORA_TX_POWER);
#else
  loraReady = false;
  DEBUG_SERIAL.println("[LoRa] Radio disabled in config.h for bring-up/testing");
  app_log_line("[LoRa] Radio disabled in config.h for bring-up/testing");
#endif
}

void lora_p2p_update() {
#if ENABLE_LORA_RADIO
  if (loraReady) {
    Radio.IrqProcess();
  }
#endif
}

bool lora_p2p_is_ready() {
  return loraReady;
}

bool lora_p2p_send_position(double lat, double lon, float alt,
                             uint8_t fixType, uint8_t battPct, float hdop) {
  if (!loraReady || txBusy) {
    return false;
  }

  if (!runtime_p2p_tx_enabled()) {
    if (!txDisabledWarned) {
      DEBUG_SERIAL.println("[LoRa] P2P TX disabled in dashboard setup, packets will not be sent");
      app_log_line("[LoRa] P2P TX disabled in dashboard setup, packets will not be sent");
      txDisabledWarned = true;
    }
    return false;
  }

  uint8_t pkt[14];

  int32_t lat_i = (int32_t)(lat * 1e7);
  int32_t lon_i = (int32_t)(lon * 1e7);
  memcpy(&pkt[0], &lat_i, 4);
  memcpy(&pkt[4], &lon_i, 4);

  float alt_cm_f = alt * 100.0f;
  uint16_t alt_cm;
  if (alt_cm_f <= 0.0f) {
    alt_cm = 0;
  } else if (alt_cm_f >= 65535.0f) {
    alt_cm = 65535;
  } else {
    alt_cm = (uint16_t)alt_cm_f;
  }
  memcpy(&pkt[8], &alt_cm, 2);

  pkt[10] = fixType;
  pkt[11] = battPct;
  pkt[12] = seqCounter++;

  uint8_t hdop_10 = (uint8_t)(hdop * 10.0f);
  if (hdop > 25.5f) hdop_10 = 255;
  pkt[13] = hdop_10;

  txBusy = true;
  DEBUG_SERIAL.printf("[LoRa] Sending %u-byte packet...\n", (unsigned)sizeof(pkt));
  Radio.Send(pkt, sizeof(pkt));
  lastTxMs = millis();

  DEBUG_SERIAL.printf("[LoRa] TX queued #%d: %.6f, %.6f alt=%.1fm fix=%d\n",
                      pkt[12], lat, lon, alt, fixType);
  return true;
}

int lora_p2p_receive(uint8_t* buf, size_t maxLen) {
  if (!loraReady || !rxPending) return 0;

  uint16_t n = (rxBufferLen > maxLen) ? maxLen : rxBufferLen;
  memcpy(buf, rxBuffer, n);
  rxPending = false;

  DEBUG_SERIAL.printf("[LoRa] RX fetch: %u bytes, RSSI=%d, SNR=%d\n",
                      (unsigned)n, lastRssi, (int)lastSnr);
  return (int)n;
}

unsigned long lora_p2p_last_tx_age() {
  if (lastTxMs == 0) return UINT32_MAX;
  return millis() - lastTxMs;
}
