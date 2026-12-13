/* esp_http_client (GET only) on libcurl. HTTPS uses the system CA store.
 *
 * For tests without internet, RWD_HTTP_REWRITE="https://api.open-meteo.com=http://127.0.0.1:8099"
 * replaces a URL prefix (several pairs separated by ';'). */
#include <curl/curl.h>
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

esp_err_t esp_http_client_cleanup(esp_http_client_handle_t client)
{
  if (client != NULL) {
    free(client->url);
    free(client);
  }
  return ESP_OK;
}
