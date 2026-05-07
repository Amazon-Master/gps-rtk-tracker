#pragma once
/*
 * web_dashboard.h — ESP32-hosted status dashboard
 */

#include <Arduino.h>

void web_dashboard_init();
void web_dashboard_update();
void web_dashboard_clear();
void web_dashboard_clear_history();
