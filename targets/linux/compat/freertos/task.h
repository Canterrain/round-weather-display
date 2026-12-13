#pragma once
#include "freertos/FreeRTOS.h"

typedef void (*TaskFunction_t)(void *);
typedef void *TaskHandle_t;

/* Runs `fn` on its own detached thread; stack size and priority are ignored. */
BaseType_t xTaskCreate(TaskFunction_t fn, const char *name, uint32_t stack_depth,
                       void *arg, UBaseType_t priority, TaskHandle_t *out_handle);
BaseType_t xTaskCreatePinnedToCore(TaskFunction_t fn, const char *name, uint32_t stack_depth,
                       void *arg, UBaseType_t priority, TaskHandle_t *out_handle, BaseType_t core);
typedef uint8_t StackType_t;
typedef struct { int unused; } StaticTask_t;
/* The stack and TCB are not used: the task gets a normal thread. */
TaskHandle_t xTaskCreateStatic(TaskFunction_t fn, const char *name, uint32_t stack_depth, void *arg,
                               UBaseType_t priority, StackType_t *stack, StaticTask_t *tcb);
/* Only vTaskDelete(NULL) (a task ending itself) is supported. */
void vTaskDelete(TaskHandle_t task);
void vTaskDelay(TickType_t ticks);
