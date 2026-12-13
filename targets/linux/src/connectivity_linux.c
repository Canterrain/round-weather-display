/* connectivity.h on Linux. Wi-Fi goes through NetworkManager (nmcli), which
 * Raspberry Pi OS uses by default; the clock itself is set by systemd. */
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "connectivity.h"
#include "esp_log.h"
#include "freertos/task.h"
#include "nvs.h"

#include "platform.h"

static const char *TAG = "connectivity";

/* Runs a program without a shell (so SSIDs and passwords need no quoting)
 * and returns its exit code; its output goes to `out` (may be NULL). */
static int run(char *const argv[], char *out, size_t out_size)
{
  int pipefd[2];
  if (pipe(pipefd) != 0) return -1;
  pid_t pid = fork();
  if (pid < 0) {
    close(pipefd[0]);
    close(pipefd[1]);
    return -1;
  }
  if (pid == 0) {
    dup2(pipefd[1], STDOUT_FILENO);
    dup2(pipefd[1], STDERR_FILENO);
    close(pipefd[0]);
    close(pipefd[1]);
    setenv("LC_ALL", "C", 1);
    execvp(argv[0], argv);
    _exit(127);
  }
  close(pipefd[1]);
  size_t used = 0;
  char sink[512];
  for (;;) {
    char *dst = out != NULL && used + 1 < out_size ? out + used : sink;
    size_t room = out != NULL && used + 1 < out_size ? out_size - 1 - used : sizeof(sink);
    ssize_t n = read(pipefd[0], dst, room);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) break;
    if (dst != sink) used += (size_t) n;
  }
  if (out != NULL && out_size > 0) out[used] = '\0';
  close(pipefd[0]);
  int status = 0;
  while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
  }
  return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

/* Splits one line of `nmcli -t` output: fields are separated by ':' and a
 * literal ':' or '\' in a value is escaped with '\'. */
static int split_terse(char *line, char **fields, int max_fields)
{
  int count = 0;
  char *w = line;
  fields[count++] = w;
  for (char *r = line; *r; ++r) {
    if (*r == '\\' && r[1]) {
      *w++ = *++r;
    } else if (*r == ':' && count < max_fields) {
      *w++ = '\0';
      fields[count++] = w;
    } else {
      *w++ = *r;
    }
  }
  *w = '\0';
  return count;
}

esp_err_t connectivity_scan_networks(connectivity_scan_result_t *results, size_t max_results,
                                     size_t *out_result_count)
{
  *out_result_count = 0;
  char *argv[] = { "nmcli", "-t", "-f", "SSID,SIGNAL,SECURITY", "device", "wifi", "list",
                   "--rescan", "yes", NULL };
  static char out[16384];
  int rc = run(argv, out, sizeof(out));
  if (rc != 0) {
    /* A rescan can be refused (permissions, scanning too often): use the last list. */
    char *argv_cached[] = { "nmcli", "-t", "-f", "SSID,SIGNAL,SECURITY", "device", "wifi", "list",
                            "--rescan", "no", NULL };
    rc = run(argv_cached, out, sizeof(out));
  }
  if (rc != 0) {
    ESP_LOGW(TAG, "Wi-Fi scan failed (is NetworkManager running?): %.120s", out);
    return rc == 127 ? ESP_ERR_NOT_SUPPORTED : ESP_FAIL;
  }

  size_t n = 0;
  for (char *save = NULL, *line = strtok_r(out, "\n", &save); line && n < max_results;
       line = strtok_r(NULL, "\n", &save)) {
    char *f[3] = { 0 };
    if (split_terse(line, f, 3) < 3 || f[0][0] == '\0') continue;   /* hidden network */
    bool duplicate = false;
    for (size_t i = 0; i < n && !duplicate; ++i) {
      duplicate = strcmp(results[i].ssid, f[0]) == 0;   /* same name, other access point */
    }
    if (duplicate) continue;
    snprintf(results[n].ssid, sizeof(results[n].ssid), "%s", f[0]);
    int signal = atoi(f[1]);                                 /* 0..100 % */
    results[n].rssi = (int8_t) (signal / 2 - 100);           /* rough dBm, like the ESP32 shows */
    results[n].requires_password = f[2][0] != '\0' && strcmp(f[2], "--") != 0;
    ++n;
  }
  *out_result_count = n;
  return ESP_OK;
}

void connectivity_current_ssid(char *out, size_t out_size)
{
  out[0] = '\0';
  char *argv[] = { "nmcli", "-t", "-f", "ACTIVE,SSID", "device", "wifi", "list", "--rescan", "no", NULL };
  char buf[8192];
  if (run(argv, buf, sizeof(buf)) != 0) return;
  for (char *save = NULL, *line = strtok_r(buf, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
    char *f[2] = { 0 };
    if (split_terse(line, f, 2) == 2 && strcmp(f[0], "yes") == 0) {
      snprintf(out, out_size, "%s", f[1]);
      return;
    }
  }
}

bool connectivity_get_local_ipv4(char *buffer, size_t buffer_size)
{
  struct ifaddrs *list;
  bool found = false;
  if (getifaddrs(&list) != 0) {
    return false;
  }
  for (struct ifaddrs *a = list; a != NULL && !found; a = a->ifa_next) {
    if (a->ifa_addr == NULL || a->ifa_addr->sa_family != AF_INET) continue;
    if ((a->ifa_flags & IFF_LOOPBACK) || !(a->ifa_flags & IFF_UP)) continue;
    if (strncmp(a->ifa_name, "docker", 6) == 0 || strncmp(a->ifa_name, "veth", 4) == 0) continue;
    struct sockaddr_in *sin = (struct sockaddr_in *) a->ifa_addr;
    found = inet_ntop(AF_INET, &sin->sin_addr, buffer, (socklen_t) buffer_size) != NULL;
  }
  freeifaddrs(list);
  return found;
}

bool connectivity_is_wifi_connected(void)
{
  char ip[INET_ADDRSTRLEN];
  return connectivity_get_local_ipv4(ip, sizeof(ip));
}

bool connectivity_is_time_valid(void)
{
  return time(NULL) > 1700000000;   /* systemd-timesyncd keeps the clock right */
}

void connectivity_apply_timezone(const char *timezone)
{
  /* Linux understands the IANA names (Europe/Amsterdam) directly. */
  if (timezone != NULL && timezone[0]) {
    setenv("TZ", timezone, 1);
  } else {
    unsetenv("TZ");
  }
  tzset();
  ESP_LOGI(TAG, "Applied timezone '%s'", timezone ? timezone : "");
}

/* ---- joining the network chosen on the clock ------------------------------------- */

/* The clock only switches Wi-Fi when its setting was changed on the clock (or
 * its web page). The last network it handed to NetworkManager is remembered,
 * so a network chosen elsewhere on the Pi is never overruled at start-up. */
#define LINUX_NVS_NS   "rwd_linux"
#define LINUX_WIFI_KEY "wifi_done"

static device_config_t s_wifi_target;

static void remember_applied_ssid(const char *ssid)
{
  nvs_handle_t h;
  if (nvs_open(LINUX_NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
    nvs_set_str(h, LINUX_WIFI_KEY, ssid);
    nvs_commit(h);
    nvs_close(h);
  }
}

static bool read_applied_ssid(char *out, size_t size)
{
  nvs_handle_t h;
  bool found = false;
  if (nvs_open(LINUX_NVS_NS, NVS_READONLY, &h) == ESP_OK) {
    size_t len = size;
    found = nvs_get_str(h, LINUX_WIFI_KEY, out, &len) == ESP_OK;
    nvs_close(h);
  }
  return found;
}

static void wifi_apply_task(void *arg)
{
  (void) arg;
  char current[64];
  connectivity_current_ssid(current, sizeof(current));
  if (strcmp(current, s_wifi_target.wifi_ssid) == 0) {
    ESP_LOGI(TAG, "Already on Wi-Fi '%s'", current);
    vTaskDelete(NULL);
    return;
  }

  ESP_LOGW(TAG, "Joining Wi-Fi '%s' (now: '%s')", s_wifi_target.wifi_ssid, current);
  char out[512];
  int rc;
  if (s_wifi_target.wifi_password[0] != '\0') {
    char *argv[] = { "nmcli", "--wait", "45", "device", "wifi", "connect", s_wifi_target.wifi_ssid,
                     "password", s_wifi_target.wifi_password, NULL };
    rc = run(argv, out, sizeof(out));
  } else {
    char *argv[] = { "nmcli", "--wait", "45", "device", "wifi", "connect", s_wifi_target.wifi_ssid, NULL };
    rc = run(argv, out, sizeof(out));
  }
  memset(s_wifi_target.wifi_password, 0, sizeof(s_wifi_target.wifi_password));
  out[strcspn(out, "\n")] = '\0';
  remember_applied_ssid(s_wifi_target.wifi_ssid);   /* also after a failure: try once per change */
  if (rc == 0) {
    ESP_LOGW(TAG, "Joined Wi-Fi '%s'", s_wifi_target.wifi_ssid);
  } else if (strstr(out, "Not authorized") != NULL || strstr(out, "Insufficient privileges") != NULL) {
    ESP_LOGE(TAG, "Not allowed to change Wi-Fi: %s. Run the clock as a user in the 'netdev' "
             "group, or see targets/linux/README.md", out);
  } else {
    ESP_LOGE(TAG, "Joining Wi-Fi '%s' failed: %s", s_wifi_target.wifi_ssid, out);
  }
  vTaskDelete(NULL);
}

void connectivity_linux_apply_wifi(const device_config_t *config)
{
  if (config->wifi_ssid[0] == '\0') {
    return;
  }
  char applied[DEVICE_CONFIG_WIFI_LEN] = "";
  if (!read_applied_ssid(applied, sizeof(applied))) {
    remember_applied_ssid(config->wifi_ssid);   /* first start: nothing was changed on the clock */
    return;
  }
  if (strcmp(applied, config->wifi_ssid) == 0) {
    return;
  }
  s_wifi_target = *config;
  xTaskCreate(wifi_apply_task, "wifi_apply", 8192, NULL, 5, NULL);
}
