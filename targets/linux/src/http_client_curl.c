/* esp_http_client on libcurl. HTTPS uses the system CA store.
 *
 * For tests without internet, RWD_HTTP_REWRITE="https://api.open-meteo.com=http://127.0.0.1:8099"
 * replaces a URL prefix (several pairs separated by ';'). */
#include <curl/curl.h>
#include <errno.h>
#include <time.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"

static const char *TAG = "http";

struct esp_http_client {
  esp_http_client_config_t config;
  char *url;
  long status;
  int64_t content_length;
  bool aborted;
  esp_http_client_method_t method;
  struct curl_slist *headers;
  const char *post_data;   /* not copied, like on the ESP32: must stay valid until perform */
  int post_len;
  struct stream *stream;   /* open/read/close mode */
};

esp_err_t esp_crt_bundle_attach(void *conf)
{
  (void) conf;
  return ESP_OK;
}

static pthread_once_t s_curl_once = PTHREAD_ONCE_INIT;

static void curl_init_once(void)
{
  curl_global_init(CURL_GLOBAL_DEFAULT);
}

static char *rewrite_url(const char *url)
{
  const char *rules = getenv("RWD_HTTP_REWRITE");
  if (rules != NULL) {
    char *copy = strdup(rules);
    for (char *save = NULL, *rule = strtok_r(copy, ";", &save); rule; rule = strtok_r(NULL, ";", &save)) {
      char *eq = strchr(rule, '=');
      if (eq == NULL) continue;
      *eq = '\0';
      size_t from_len = strlen(rule);
      if (strncmp(url, rule, from_len) == 0) {
        size_t len = strlen(eq + 1) + strlen(url + from_len) + 1;
        char *out = malloc(len);
        snprintf(out, len, "%s%s", eq + 1, url + from_len);
        free(copy);
        return out;
      }
    }
    free(copy);
  }
  return strdup(url);
}

esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *config)
{
  if (config == NULL || config->url == NULL) {
    return NULL;
  }
  pthread_once(&s_curl_once, curl_init_once);
  esp_http_client_handle_t client = calloc(1, sizeof(*client));
  if (client == NULL) {
    return NULL;
  }
  client->config = *config;
  client->url = rewrite_url(config->url);
  client->content_length = -1;
  client->method = config->method;
  return client;
}

static size_t on_data(char *ptr, size_t size, size_t nmemb, void *userdata)
{
  esp_http_client_handle_t client = userdata;
  size_t len = size * nmemb;
  if (client->config.event_handler != NULL && len > 0) {
    esp_http_client_event_t evt = {
      .event_id = HTTP_EVENT_ON_DATA,
      .client = client,
      .data = ptr,
      .data_len = (int) len,
      .user_data = client->config.user_data,
    };
    if (client->config.event_handler(&evt) != ESP_OK) {
      client->aborted = true;
      return 0;   /* makes curl stop with a write error */
    }
  }
  return len;
}

esp_err_t esp_http_client_set_method(esp_http_client_handle_t client, esp_http_client_method_t method)
{
  if (client == NULL) return ESP_ERR_INVALID_ARG;
  client->method = method;
  return ESP_OK;
}

esp_err_t esp_http_client_set_header(esp_http_client_handle_t client, const char *key, const char *value)
{
  if (client == NULL || key == NULL || value == NULL) return ESP_ERR_INVALID_ARG;
  size_t len = strlen(key) + strlen(value) + 3;
  char *line = malloc(len);
  if (line == NULL) return ESP_ERR_NO_MEM;
  snprintf(line, len, "%s: %s", key, value);
  struct curl_slist *next = curl_slist_append(client->headers, line);
  free(line);
  if (next == NULL) return ESP_ERR_NO_MEM;
  client->headers = next;
  return ESP_OK;
}

esp_err_t esp_http_client_set_post_field(esp_http_client_handle_t client, const char *data, int len)
{
  if (client == NULL) return ESP_ERR_INVALID_ARG;
  client->post_data = data;
  client->post_len = data != NULL ? len : 0;
  return ESP_OK;
}

esp_err_t esp_http_client_perform(esp_http_client_handle_t client)
{
  if (client == NULL) {
    return ESP_ERR_INVALID_ARG;
  }
  CURL *curl = curl_easy_init();
  if (curl == NULL) {
    return ESP_ERR_NO_MEM;
  }
  long timeout_ms = client->config.timeout_ms > 0 ? client->config.timeout_ms : 10000;
  curl_easy_setopt(curl, CURLOPT_URL, client->url);
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, on_data);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, client);
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, timeout_ms);
  curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, timeout_ms * 3);
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, client->config.disable_auto_redirect ? 0L : 1L);
  curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");   /* gzip if the server offers it */
  curl_easy_setopt(curl, CURLOPT_USERAGENT,
                   client->config.user_agent ? client->config.user_agent : "round-weather-clock/linux");

  static const char *const method_names[] = { "GET", "POST", "PUT", "PATCH", "DELETE", "HEAD" };
  if (client->post_data != NULL || client->method == HTTP_METHOD_POST) {
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, client->post_data ? client->post_data : "");
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, (long) client->post_len);
  }
  if (client->method == HTTP_METHOD_HEAD) {
    curl_easy_setopt(curl, CURLOPT_NOBODY, 1L);
  } else if (client->method != HTTP_METHOD_GET && client->method != HTTP_METHOD_POST
             && (unsigned) client->method < sizeof(method_names) / sizeof(method_names[0])) {
    curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, method_names[client->method]);
  } else if (client->method == HTTP_METHOD_GET && client->post_data != NULL) {
    curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "GET");
  }
  if (client->headers != NULL) {
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, client->headers);
  }

  CURLcode rc = curl_easy_perform(curl);
  curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &client->status);
  curl_off_t length = -1;
  if (curl_easy_getinfo(curl, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &length) == CURLE_OK) {
    client->content_length = (int64_t) length;
  }
  curl_easy_cleanup(curl);

  if (rc != CURLE_OK) {
    if (!client->aborted) {
      ESP_LOGW(TAG, "GET %s failed: %s", client->url, curl_easy_strerror(rc));
    }
    return client->aborted ? ESP_ERR_NO_MEM : ESP_FAIL;
  }
  return ESP_OK;
}

int esp_http_client_get_status_code(esp_http_client_handle_t client)
{
  return client != NULL ? (int) client->status : -1;
}

int64_t esp_http_client_get_content_length(esp_http_client_handle_t client)
{
  return client != NULL ? client->content_length : -1;
}

esp_err_t esp_http_client_close(esp_http_client_handle_t client);

esp_err_t esp_http_client_cleanup(esp_http_client_handle_t client)
{
  if (client != NULL) {
    esp_http_client_close(client);
    curl_slist_free_all(client->headers);
    free(client->url);
    free(client);
  }
  return ESP_OK;
}

/* ---- streaming: a worker thread runs curl into a ring buffer -------------------- */

#define STREAM_BUF_SIZE (256 * 1024)

struct stream {
  pthread_t thread;
  pthread_mutex_t mutex;
  pthread_cond_t cond;
  CURL *curl;
  char *buf;
  size_t head, len;          /* ring buffer */
  bool headers_done;         /* final (non-redirect) response headers received */
  bool finished;             /* transfer ended (EOF or error) */
  bool stop;                 /* close() asked the worker to end */
  CURLcode result;
  long status;
  int64_t content_length;
  int timeout_ms;
};

static void deadline_after_ms(struct timespec *ts, int ms)
{
  clock_gettime(CLOCK_REALTIME, ts);
  ts->tv_sec += ms / 1000;
  ts->tv_nsec += (long) (ms % 1000) * 1000000L;
  if (ts->tv_nsec >= 1000000000L) {
    ts->tv_sec += 1;
    ts->tv_nsec -= 1000000000L;
  }
}

static size_t stream_on_header(char *ptr, size_t size, size_t nmemb, void *userdata)
{
  struct stream *st = userdata;
  size_t len = size * nmemb;
  if (len <= 2 && (ptr[0] == '\r' || ptr[0] == '\n')) {   /* end of one response's headers */
    long code = 0;
    curl_easy_getinfo(st->curl, CURLINFO_RESPONSE_CODE, &code);
    if (code < 300 || code >= 400) {   /* 3xx: curl follows the redirect itself */
      curl_off_t cl = -1;
      curl_easy_getinfo(st->curl, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &cl);
      pthread_mutex_lock(&st->mutex);
      st->status = code;
      st->content_length = (int64_t) cl;
      st->headers_done = true;
      pthread_cond_broadcast(&st->cond);
      pthread_mutex_unlock(&st->mutex);
    }
  }
  return len;
}

static size_t stream_on_data(char *ptr, size_t size, size_t nmemb, void *userdata)
{
  struct stream *st = userdata;
  size_t total = size * nmemb, done = 0;
  pthread_mutex_lock(&st->mutex);
  if (!st->headers_done) {   /* e.g. an ICY response without a blank-line callback */
    long code = 0;
    curl_easy_getinfo(st->curl, CURLINFO_RESPONSE_CODE, &code);
    st->status = code ? code : 200;
    st->headers_done = true;
    pthread_cond_broadcast(&st->cond);
  }
  while (done < total && !st->stop) {
    while (st->len == STREAM_BUF_SIZE && !st->stop) {
      pthread_cond_wait(&st->cond, &st->mutex);   /* reader is behind: wait, like TCP would */
    }
    if (st->stop) break;
    size_t tail = (st->head + st->len) % STREAM_BUF_SIZE;
    size_t room = STREAM_BUF_SIZE - st->len;
    size_t contiguous = STREAM_BUF_SIZE - tail;
    size_t n = total - done;
    if (n > room) n = room;
    if (n > contiguous) n = contiguous;
    memcpy(st->buf + tail, ptr + done, n);
    st->len += n;
    done += n;
    pthread_cond_broadcast(&st->cond);
  }
  bool stop = st->stop;
  pthread_mutex_unlock(&st->mutex);
  return stop ? 0 : total;
}

static int stream_on_progress(void *userdata, curl_off_t a, curl_off_t b, curl_off_t c, curl_off_t d)
{
  (void) a; (void) b; (void) c; (void) d;
  struct stream *st = userdata;
  return st->stop ? 1 : 0;   /* non-zero aborts the transfer */
}

static void *stream_thread(void *arg)
{
  struct stream *st = arg;
  CURLcode rc = curl_easy_perform(st->curl);
  pthread_mutex_lock(&st->mutex);
  st->result = rc;
  st->finished = true;
  if (!st->headers_done) {
    long code = 0;
    curl_easy_getinfo(st->curl, CURLINFO_RESPONSE_CODE, &code);
    st->status = code;
    st->headers_done = true;
  }
  pthread_cond_broadcast(&st->cond);
  pthread_mutex_unlock(&st->mutex);
  return NULL;
}

esp_err_t esp_http_client_open(esp_http_client_handle_t client, int write_len)
{
  (void) write_len;
  if (client == NULL) return ESP_ERR_INVALID_ARG;
  if (client->stream != NULL) esp_http_client_close(client);

  struct stream *st = calloc(1, sizeof(*st));
  if (st == NULL) return ESP_ERR_NO_MEM;
  st->buf = malloc(STREAM_BUF_SIZE);
  st->curl = curl_easy_init();
  if (st->buf == NULL || st->curl == NULL) {
    free(st->buf);
    if (st->curl) curl_easy_cleanup(st->curl);
    free(st);
    return ESP_ERR_NO_MEM;
  }
  pthread_mutex_init(&st->mutex, NULL);
  pthread_cond_init(&st->cond, NULL);
  st->content_length = -1;
  st->timeout_ms = client->config.timeout_ms > 0 ? client->config.timeout_ms : 5000;

  CURL *curl = st->curl;
  curl_easy_setopt(curl, CURLOPT_URL, client->url);
  curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, stream_on_header);
  curl_easy_setopt(curl, CURLOPT_HEADERDATA, st);
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, stream_on_data);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, st);
  curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, stream_on_progress);
  curl_easy_setopt(curl, CURLOPT_XFERINFODATA, st);
  curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, (long) st->timeout_ms);
  curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);    /* a stalled stream counts as ended */
  curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 15L);
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(curl, CURLOPT_HTTP09_ALLOWED, 1L);     /* old SHOUTcast "ICY 200 OK" servers */
  curl_easy_setopt(curl, CURLOPT_USERAGENT,
                   client->config.user_agent ? client->config.user_agent : "round-weather-clock/linux");
  if (client->headers != NULL) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, client->headers);

  if (pthread_create(&st->thread, NULL, stream_thread, st) != 0) {
    curl_easy_cleanup(curl);
    free(st->buf);
    free(st);
    return ESP_FAIL;
  }
  client->stream = st;
  return ESP_OK;
}

int64_t esp_http_client_fetch_headers(esp_http_client_handle_t client)
{
  struct stream *st = client ? client->stream : NULL;
  if (st == NULL) return -1;
  struct timespec deadline;
  deadline_after_ms(&deadline, st->timeout_ms * 3);
  pthread_mutex_lock(&st->mutex);
  while (!st->headers_done) {
    if (pthread_cond_timedwait(&st->cond, &st->mutex, &deadline) == ETIMEDOUT) break;
  }
  client->status = st->headers_done ? st->status : -1;
  client->content_length = st->content_length;
  if (st->finished && st->result != CURLE_OK && st->len == 0) {
    ESP_LOGW(TAG, "Stream %s failed: %s", client->url, curl_easy_strerror(st->result));
  }
  pthread_mutex_unlock(&st->mutex);
  return client->content_length;
}

int esp_http_client_read(esp_http_client_handle_t client, char *buffer, int len)
{
  struct stream *st = client ? client->stream : NULL;
  if (st == NULL || buffer == NULL || len <= 0) return -1;
  struct timespec deadline;
  deadline_after_ms(&deadline, st->timeout_ms);
  pthread_mutex_lock(&st->mutex);
  while (st->len == 0 && !st->finished) {
    if (pthread_cond_timedwait(&st->cond, &st->mutex, &deadline) == ETIMEDOUT) {
      pthread_mutex_unlock(&st->mutex);
      return -1;   /* ESP_ERR_HTTP_EAGAIN-like: nothing arrived within the timeout */
    }
  }
  size_t n = (size_t) len < st->len ? (size_t) len : st->len;
  size_t first = STREAM_BUF_SIZE - st->head;
  if (first > n) first = n;
  memcpy(buffer, st->buf + st->head, first);
  memcpy(buffer + first, st->buf, n - first);
  st->head = (st->head + n) % STREAM_BUF_SIZE;
  st->len -= n;
  pthread_cond_broadcast(&st->cond);
  pthread_mutex_unlock(&st->mutex);
  return (int) n;   /* 0 = stream ended */
}

esp_err_t esp_http_client_close(esp_http_client_handle_t client)
{
  struct stream *st = client ? client->stream : NULL;
  if (st == NULL) return ESP_OK;
  pthread_mutex_lock(&st->mutex);
  st->stop = true;
  pthread_cond_broadcast(&st->cond);
  pthread_mutex_unlock(&st->mutex);
  pthread_join(st->thread, NULL);
  curl_easy_cleanup(st->curl);
  pthread_mutex_destroy(&st->mutex);
  pthread_cond_destroy(&st->cond);
  free(st->buf);
  free(st);
  client->stream = NULL;
  return ESP_OK;
}

esp_err_t esp_http_client_set_redirection(esp_http_client_handle_t client)
{
  (void) client;   /* curl already followed the redirect */
  return ESP_OK;
}
