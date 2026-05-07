#pragma once
/*
 * battery.h — Battery voltage reading via the custom PCB external divider
 *
 * Current pin map:
 *   VBAT_ADC_PIN      = GPIO6 / ADC1_CH5
 *   VBAT_ADC_CTRL_PIN = GPIO37
 *
 * GPIO1 is intentionally unused here to avoid the Heltec onboard VBAT_Read path.
 */

#include <Arduino.h>

// Initialize ADC pins
void battery_init();

// Read battery voltage (returns volts, e.g. 3.85)
float battery_read_voltage();

// Approximate battery percentage (linear estimate, not super accurate)
int battery_percent();

// Last cached readings without waking the ADC divider
float battery_last_voltage();
int battery_last_percent();
int battery_last_raw_adc();
float battery_last_adc_voltage();
