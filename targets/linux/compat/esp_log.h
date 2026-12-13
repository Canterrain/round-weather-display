#pragma once
#include <stdio.h>

int compat_log_enabled(char level);
#define COMPAT_LOG_(lvl, tag, fmt, ...) do { if (compat_log_enabled(lvl)) \
  fprintf(stderr, "%c (%s) " fmt "\n", lvl, tag, ##__VA_ARGS__); } while (0)
#define ESP_LOGE(tag, fmt, ...) COMPAT_LOG_('E', tag, fmt, ##__VA_ARGS__)
#define ESP_LOGW(tag, fmt, ...) COMPAT_LOG_('W', tag, fmt, ##__VA_ARGS__)
#define ESP_LOGI(tag, fmt, ...) COMPAT_LOG_('I', tag, fmt, ##__VA_ARGS__)
#define ESP_LOGD(tag, fmt, ...) COMPAT_LOG_('D', tag, fmt, ##__VA_ARGS__)
#define ESP_LOGV(tag, fmt, ...) COMPAT_LOG_('V', tag, fmt, ##__VA_ARGS__)
