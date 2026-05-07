/*
 * app_log.cpp - Fixed-memory firmware log ring.
 */

#include "app_log.h"
#include "config.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#if ENABLE_WEB_DASHBOARD

static char logLines[WEB_LOG_MAX_LINES][WEB_LOG_LINE_LEN];
static uint32_t totalLines = 0;
static const char emptyLine[] = "";

void app_log_clear() {
  totalLines = 0;
  for (uint16_t i = 0; i < WEB_LOG_MAX_LINES; i++) {
    logLines[i][0] = '\0';
  }
}

void app_log_init() {
  app_log_clear();
}

void app_log_line(const char* line) {
  if (line == nullptr) {
    line = "";
  }

  uint16_t slot = (uint16_t)(totalLines % WEB_LOG_MAX_LINES);
  size_t i = 0;
  while (i + 1 < WEB_LOG_LINE_LEN && line[i] != '\0' && line[i] != '\r' && line[i] != '\n') {
    logLines[slot][i] = line[i];
    i++;
  }
  logLines[slot][i] = '\0';
  totalLines++;
}

void app_log_printf(const char* fmt, ...) {
  char line[WEB_LOG_LINE_LEN];
  if (fmt == nullptr) {
    app_log_line("");
    return;
  }

  va_list args;
  va_start(args, fmt);
  vsnprintf(line, sizeof(line), fmt, args);
  va_end(args);

  line[WEB_LOG_LINE_LEN - 1] = '\0';
  app_log_line(line);
}

uint16_t app_log_count() {
  return (totalLines < WEB_LOG_MAX_LINES) ? (uint16_t)totalLines : (uint16_t)WEB_LOG_MAX_LINES;
}

const char* app_log_get(uint16_t index) {
  uint16_t count = app_log_count();
  if (index >= count) {
    return emptyLine;
  }

  uint32_t first = (totalLines >= WEB_LOG_MAX_LINES) ? (totalLines % WEB_LOG_MAX_LINES) : 0;
  uint16_t slot = (uint16_t)((first + index) % WEB_LOG_MAX_LINES);
  return logLines[slot];
}

#else

static const char emptyLine[] = "";

void app_log_clear() {}
void app_log_init() {}
void app_log_line(const char* line) {
  (void)line;
}

void app_log_printf(const char* fmt, ...) {
  (void)fmt;
}

uint16_t app_log_count() {
  return 0;
}

const char* app_log_get(uint16_t index) {
  (void)index;
  return emptyLine;
}

#endif
