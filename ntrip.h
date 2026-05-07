#pragma once
/*
 * ntrip.h — WiFi NTRIP client for RTK corrections
 *
 * Connects to a public NTRIP caster (e.g. rtk2go.com) over WiFi,
 * receives RTCM3 correction data, and forwards it to the LG290P
 * via gnss_send_rtcm(). Falls back gracefully if WiFi unavailable.
 */

#include <Arduino.h>

// Initialize WiFi and start NTRIP connection attempt
void ntrip_init();

// Call every loop() — manages WiFi connection, NTRIP stream, RTCM forwarding
void ntrip_update();

// Is WiFi connected?
bool ntrip_wifi_connected();

// Is NTRIP stream active (receiving corrections)?
bool ntrip_stream_active();

// Manually disconnect and stop
void ntrip_stop();

// Defer WiFi reconnect attempts while setup AP work is in progress.
void ntrip_defer_wifi_retry(unsigned long quietMs);

// Get stats
unsigned long ntrip_bytes_received();
unsigned long ntrip_last_rtcm_age_ms();
unsigned long ntrip_current_stream_bytes();
unsigned long ntrip_stream_age_ms();
unsigned long ntrip_gga_sent_count();
unsigned long ntrip_last_gga_age_ms();
int ntrip_socket_available();
const char* ntrip_state_label();
const char* ntrip_host();
int ntrip_port();
const char* ntrip_mount();
const char* ntrip_last_rtcm_sample_hex();
const char* ntrip_last_gga_source();
const char* ntrip_last_gga_preview();
unsigned long ntrip_upstream_bytes_sent();
unsigned long ntrip_request_bytes_sent();
unsigned long ntrip_gga_bytes_sent();
unsigned long ntrip_estimated_correction_data_bytes();
