#pragma once
/*
 * app_log.h - Fixed-memory firmware log ring for dashboard/debug consumers.
 */

#include <Arduino.h>

void app_log_init();
void app_log_line(const char* line);
void app_log_printf(const char* fmt, ...);
uint16_t app_log_count();
const char* app_log_get(uint16_t index);
void app_log_clear();
