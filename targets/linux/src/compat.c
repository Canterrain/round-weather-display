/* ESP-IDF / FreeRTOS / BSP functions used by the shared UI, on POSIX. */
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/random.h>
#include <unistd.h>

#include "esp_err.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "bsp/esp32_p4_wifi6_touch_lcd_xc.h"
#include "bsp_shims.h"

#include "platform.h"

/* ---- errors & logging ---------------------------------------------------- */

const char *esp_err_to_name(esp_err_t code)
{
  switch (code) {
    case ESP_OK: return "ESP_OK";
    case ESP_FAIL: return "ESP_FAIL";
    case ESP_ERR_NO_MEM: return "ESP_ERR_NO_MEM";
    case ESP_ERR_INVALID_ARG: return "ESP_ERR_INVALID_ARG";
    case ESP_ERR_INVALID_STATE: return "ESP_ERR_INVALID_STATE";
    case ESP_ERR_INVALID_SIZE: return "ESP_ERR_INVALID_SIZE";
    case ESP_ERR_NOT_FOUND: return "ESP_ERR_NOT_FOUND";
    case ESP_ERR_NOT_SUPPORTED: return "ESP_ERR_NOT_SUPPORTED";
    case ESP_ERR_TIMEOUT: return "ESP_ERR_TIMEOUT";
    case ESP_ERR_INVALID_RESPONSE: return "ESP_ERR_INVALID_RESPONSE";
    case ESP_ERR_NVS_NOT_FOUND: return "ESP_ERR_NVS_NOT_FOUND";
    default: return "ESP_ERR_UNKNOWN";
  }
}

void compat_fatal_error(const char *file, int line, const char *expr, esp_err_t err)
{
  fprintf(stderr, "FATAL %s:%d: %s failed: %s\n", file, line, expr, esp_err_to_name(err));
  platform_shutdown();
  exit(1);
}

static char s_log_level = 'W';

void platform_set_log_level(char level)
{
  s_log_level = level;
}

int compat_log_enabled(char level)
{
  static const char order[] = "EWIDV";
  const char *want = strchr(order, s_log_level);
  const char *have = strchr(order, level);
  return want != NULL && have != NULL && have <= want;
}

/* ---- time ---------------------------------------------------------------- */

static int64_t monotonic_us(void)
{
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t) ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

static int64_t s_start_us;

__attribute__((constructor)) static void compat_init_clock(void)
{
  s_start_us = monotonic_us();
}

int64_t esp_timer_get_time(void)
{
  return monotonic_us() - s_start_us;
}

TickType_t xTaskGetTickCount(void)
{
  return (TickType_t) (esp_timer_get_time() / 1000);
}

uint32_t platform_millis(void)
{
  return (uint32_t) (esp_timer_get_time() / 1000);
}

/* ---- restart ------------------------------------------------------------- */

static char **s_argv;

void platform_set_argv(char **argv)
{
  s_argv = argv;
}

void esp_restart(void)
{
  ESP_LOGI("compat", "Restarting");
  platform_shutdown();
  fflush(NULL);
  if (s_argv != NULL) {
    execv("/proc/self/exe", s_argv);
    perror("execv");
  }
  exit(0);
}

/* ---- tasks --------------------------------------------------------------- */

typedef struct {
  TaskFunction_t fn;
  void *arg;
} task_start_t;

static void *task_trampoline(void *p)
{
  task_start_t start = *(task_start_t *) p;
  free(p);
  start.fn(start.arg);
  return NULL;
}

BaseType_t xTaskCreate(TaskFunction_t fn, const char *name, uint32_t stack_depth,
                       void *arg, UBaseType_t priority, TaskHandle_t *out_handle)
{
  (void) name;
  (void) stack_depth;
  (void) priority;
  task_start_t *start = malloc(sizeof(*start));
  if (start == NULL) {
    return pdFAIL;
  }
  start->fn = fn;
  start->arg = arg;

  pthread_attr_t attr;
  pthread_attr_init(&attr);
  pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
  pthread_t thread;
  int rc = pthread_create(&thread, &attr, task_trampoline, start);
  pthread_attr_destroy(&attr);
  if (rc != 0) {
    free(start);
    return pdFAIL;
  }
  if (out_handle != NULL) {
    *out_handle = (TaskHandle_t) (uintptr_t) thread;
  }
  return pdPASS;
}

BaseType_t xTaskCreatePinnedToCore(TaskFunction_t fn, const char *name, uint32_t stack_depth,
                                   void *arg, UBaseType_t priority, TaskHandle_t *out_handle,
                                   BaseType_t core)
{
  (void) core;
  return xTaskCreate(fn, name, stack_depth, arg, priority, out_handle);
}

TaskHandle_t xTaskCreateStatic(TaskFunction_t fn, const char *name, uint32_t stack_depth, void *arg,
                               UBaseType_t priority, StackType_t *stack, StaticTask_t *tcb)
{
  (void) stack;
  (void) tcb;
  TaskHandle_t handle = NULL;
  return xTaskCreate(fn, name, stack_depth, arg, priority, &handle) == pdPASS ? handle : NULL;
}

void vTaskDelete(TaskHandle_t task)
{
  if (task == NULL) {
    pthread_exit(NULL);
  }
  ESP_LOGW("compat", "vTaskDelete of another task is not supported");
}

void vTaskDelay(TickType_t ticks)
{
  struct timespec ts = { .tv_sec = ticks / 1000, .tv_nsec = (long) (ticks % 1000) * 1000000L };
  while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
  }
}

/* ---- semaphores (mutexes only) -------------------------------------------- */

struct compat_semaphore {
  pthread_mutex_t mutex;
};

static bool timed_lock(pthread_mutex_t *mutex, uint32_t timeout_ms)
{
  if (timeout_ms == portMAX_DELAY) {
    return pthread_mutex_lock(mutex) == 0;
  }
  struct timespec deadline;
  clock_gettime(CLOCK_REALTIME, &deadline);
  deadline.tv_sec += timeout_ms / 1000;
  deadline.tv_nsec += (long) (timeout_ms % 1000) * 1000000L;
  if (deadline.tv_nsec >= 1000000000L) {
    deadline.tv_sec += 1;
    deadline.tv_nsec -= 1000000000L;
  }
  return pthread_mutex_timedlock(mutex, &deadline) == 0;
}

static SemaphoreHandle_t create_mutex(void)
{
  SemaphoreHandle_t sem = calloc(1, sizeof(*sem));
  if (sem == NULL) {
    return NULL;
  }
  pthread_mutexattr_t attr;
  pthread_mutexattr_init(&attr);
  pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
  pthread_mutex_init(&sem->mutex, &attr);
  pthread_mutexattr_destroy(&attr);
  return sem;
}

SemaphoreHandle_t xSemaphoreCreateMutex(void) { return create_mutex(); }
SemaphoreHandle_t xSemaphoreCreateRecursiveMutex(void) { return create_mutex(); }

BaseType_t xSemaphoreTake(SemaphoreHandle_t sem, TickType_t ticks)
{
  return (sem != NULL && timed_lock(&sem->mutex, ticks)) ? pdTRUE : pdFALSE;
}

BaseType_t xSemaphoreGive(SemaphoreHandle_t sem)
{
  return (sem != NULL && pthread_mutex_unlock(&sem->mutex) == 0) ? pdTRUE : pdFALSE;
}

void vSemaphoreDelete(SemaphoreHandle_t sem)
{
  if (sem != NULL) {
    pthread_mutex_destroy(&sem->mutex);
    free(sem);
  }
}

/* ---- display lock & backlight (BSP) --------------------------------------- */

static pthread_mutex_t s_display_mutex;

__attribute__((constructor)) static void compat_init_display_lock(void)
{
  pthread_mutexattr_t attr;
  pthread_mutexattr_init(&attr);
  pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
  pthread_mutex_init(&s_display_mutex, &attr);
  pthread_mutexattr_destroy(&attr);
}

esp_err_t bsp_display_lock(uint32_t timeout_ms)
{
  return timed_lock(&s_display_mutex, timeout_ms == 0 ? portMAX_DELAY : timeout_ms)
    ? ESP_OK : ESP_ERR_TIMEOUT;
}

void bsp_display_unlock(void)
{
  pthread_mutex_unlock(&s_display_mutex);
}

/* HDMI screens have no backlight we can drive, so the brightness is applied to
 * the picture itself (round_sim.c). Night shift then looks like on the clock. */
static volatile int s_brightness = 100;

esp_err_t bsp_display_brightness_init(void) { return ESP_OK; }

esp_err_t bsp_display_brightness_set(int brightness_percent)
{
  if (brightness_percent < 0) brightness_percent = 0;
  if (brightness_percent > 100) brightness_percent = 100;
  s_brightness = brightness_percent;
  platform_request_redraw();
  return ESP_OK;
}

int bsp_display_brightness_get(void) { return s_brightness; }
esp_err_t bsp_display_backlight_on(void) { return bsp_display_brightness_set(100); }
esp_err_t bsp_display_backlight_off(void) { return bsp_display_brightness_set(0); }

/* ---- esp_timer (one thread per timer) ---------------------------------------- */

struct esp_timer {
  esp_timer_create_args_t args;
  pthread_mutex_t mutex;
  pthread_cond_t cond;
  bool armed;
  bool deleted;
  uint64_t period_us;          /* 0 = one-shot */
  struct timespec deadline;    /* CLOCK_MONOTONIC */
};

static void deadline_from_now(struct timespec *ts, uint64_t us)
{
  clock_gettime(CLOCK_MONOTONIC, ts);
  ts->tv_sec += (time_t) (us / 1000000);
  ts->tv_nsec += (long) (us % 1000000) * 1000;
  if (ts->tv_nsec >= 1000000000L) {
    ts->tv_sec += 1;
    ts->tv_nsec -= 1000000000L;
  }
}

static void *timer_thread(void *p)
{
  struct esp_timer *t = p;
  pthread_mutex_lock(&t->mutex);
  while (!t->deleted) {
    if (!t->armed) {
      pthread_cond_wait(&t->cond, &t->mutex);
      continue;
    }
    int rc = pthread_cond_timedwait(&t->cond, &t->mutex, &t->deadline);
    if (rc == ETIMEDOUT && t->armed && !t->deleted) {
      if (t->period_us > 0) {
        deadline_from_now(&t->deadline, t->period_us);
      } else {
        t->armed = false;
      }
      pthread_mutex_unlock(&t->mutex);
      t->args.callback(t->args.arg);
      pthread_mutex_lock(&t->mutex);
    }
  }
  pthread_mutex_unlock(&t->mutex);
  pthread_mutex_destroy(&t->mutex);
  pthread_cond_destroy(&t->cond);
  free(t);
  return NULL;
}

esp_err_t esp_timer_create(const esp_timer_create_args_t *args, esp_timer_handle_t *out_handle)
{
  if (args == NULL || args->callback == NULL || out_handle == NULL) return ESP_ERR_INVALID_ARG;
  struct esp_timer *t = calloc(1, sizeof(*t));
  if (t == NULL) return ESP_ERR_NO_MEM;
  t->args = *args;
  pthread_mutex_init(&t->mutex, NULL);
  pthread_condattr_t ca;
  pthread_condattr_init(&ca);
  pthread_condattr_setclock(&ca, CLOCK_MONOTONIC);
  pthread_cond_init(&t->cond, &ca);
  pthread_condattr_destroy(&ca);
  pthread_t thread;
  if (pthread_create(&thread, NULL, timer_thread, t) != 0) {
    free(t);
    return ESP_ERR_NO_MEM;
  }
  pthread_detach(thread);
  *out_handle = t;
  return ESP_OK;
}

static esp_err_t timer_arm(esp_timer_handle_t t, uint64_t us, uint64_t period)
{
  if (t == NULL) return ESP_ERR_INVALID_ARG;
  pthread_mutex_lock(&t->mutex);
  esp_err_t err = t->armed ? ESP_ERR_INVALID_STATE : ESP_OK;
  if (err == ESP_OK) {
    t->armed = true;
    t->period_us = period;
    deadline_from_now(&t->deadline, us);
    pthread_cond_signal(&t->cond);
  }
  pthread_mutex_unlock(&t->mutex);
  return err;
}

esp_err_t esp_timer_start_once(esp_timer_handle_t timer, uint64_t timeout_us)
{
  return timer_arm(timer, timeout_us, 0);
}

esp_err_t esp_timer_start_periodic(esp_timer_handle_t timer, uint64_t period_us)
{
  return timer_arm(timer, period_us, period_us);
}

esp_err_t esp_timer_stop(esp_timer_handle_t t)
{
  if (t == NULL) return ESP_ERR_INVALID_ARG;
  pthread_mutex_lock(&t->mutex);
  esp_err_t err = t->armed ? ESP_OK : ESP_ERR_INVALID_STATE;
  t->armed = false;
  pthread_cond_signal(&t->cond);
  pthread_mutex_unlock(&t->mutex);
  return err;
}

esp_err_t esp_timer_delete(esp_timer_handle_t t)
{
  if (t == NULL) return ESP_ERR_INVALID_ARG;
  pthread_mutex_lock(&t->mutex);
  t->deleted = true;
  pthread_cond_signal(&t->cond);
  pthread_mutex_unlock(&t->mutex);
  return ESP_OK;
}

/* ---- esp_random ---------------------------------------------------------------- */

uint32_t esp_random(void)
{
  uint32_t value;
  if (getrandom(&value, sizeof(value), 0) != (ssize_t) sizeof(value)) {
    value = (uint32_t) random() ^ (uint32_t) esp_timer_get_time();
  }
  return value;
}
