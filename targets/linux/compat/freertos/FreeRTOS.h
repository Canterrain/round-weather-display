#pragma once
/* The few FreeRTOS types and macros the shared sources use, on POSIX.
 * One tick is one millisecond. */
#include <stdint.h>

typedef uint32_t TickType_t;
typedef int BaseType_t;
typedef unsigned int UBaseType_t;

#define pdTRUE  1
#define pdFALSE 0
#define pdPASS  1
#define pdFAIL  0
#define portMAX_DELAY 0xffffffffu
#define portTICK_PERIOD_MS 1
#define pdMS_TO_TICKS(ms) ((TickType_t) (ms))
#define configTICK_RATE_HZ 1000

TickType_t xTaskGetTickCount(void);
