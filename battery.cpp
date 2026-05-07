/*
 * battery.cpp — Battery voltage ADC reader
 *
 * The custom PCB provides a switched external divider into GPIO6 / ADC1_CH5.
 * The ideal divider math is corrected by VBAT_CALIBRATION_SCALE from config.h.
 * GPIO37 drives the divider switch HIGH while reading.
 * GPIO1 is intentionally unused here to avoid the Heltec onboard VBAT_Read path.
 */

#include "battery.h"
#include "config.h"

static float lastVoltage = 0.0f;
static float lastAdcVoltage = 0.0f;
static int lastPercent = 0;
static int lastRawAdc = 0;
static unsigned long lastReadMs = 0;
#define BATT_READ_INTERVAL_MS 5000  // Only read every 5 seconds
#define BATT_SETTLE_MS 25           // Let high-value divider / ADC node settle

static int voltage_to_percent(float v) {
  // Simple linear mapping: 3.0V = 0%, 4.2V = 100%
  if (v >= 4.2f) return 100;
  if (v <= 3.0f) return 0;
  return (int)((v - 3.0f) / 1.2f * 100.0f);
}

void battery_init() {
  pinMode(VBAT_ADC_CTRL_PIN, OUTPUT);
  digitalWrite(VBAT_ADC_CTRL_PIN, LOW);  // ADC divider off by default
  analogReadResolution(12);
#if defined(ARDUINO_ARCH_ESP32)
  analogSetPinAttenuation(VBAT_ADC_PIN, ADC_11db);
#endif
}

float battery_read_voltage() {
  // Rate-limit reads to avoid unnecessary ADC/divider wakeups.
  if (millis() - lastReadMs < BATT_READ_INTERVAL_MS && lastVoltage > 0) {
    return lastVoltage;
  }

  // 1. Enable the voltage divider
  digitalWrite(VBAT_ADC_CTRL_PIN, HIGH);
  delay(BATT_SETTLE_MS);

  // 2. Configure battery sense ADC as analog input and read
  pinMode(VBAT_ADC_PIN, INPUT);
  int raw = analogRead(VBAT_ADC_PIN);

  // 3. Disable the divider
  digitalWrite(VBAT_ADC_CTRL_PIN, LOW);

  // 4. Convert: ESP32-S3 ADC is 12-bit (0-4095), reference ~3.3V
  // ADC voltage = raw / 4095 * 3.3
  // VBAT = ADC_voltage * divider_ratio
  lastRawAdc = raw;
  lastAdcVoltage = (float)raw / 4095.0f * 3.3f;
  lastVoltage = lastAdcVoltage * VBAT_DIVIDER_RATIO * VBAT_CALIBRATION_SCALE;
  lastPercent = voltage_to_percent(lastVoltage);
  lastReadMs = millis();

  return lastVoltage;
}

int battery_percent() {
  float v = battery_read_voltage();
  lastPercent = voltage_to_percent(v);
  return lastPercent;
}

float battery_last_voltage() {
  return lastVoltage;
}

int battery_last_percent() {
  return lastPercent;
}

int battery_last_raw_adc() {
  return lastRawAdc;
}

float battery_last_adc_voltage() {
  return lastAdcVoltage;
}
