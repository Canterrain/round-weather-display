/* NVS on plain files: <data dir>/nvs/<namespace>/<key>, raw value bytes.
 * Writes go to a temporary file first and are renamed, so a power cut never
 * leaves a half-written setting. The data dir is $RWD_DATA_DIR, else
 * $XDG_DATA_HOME/round-weather-clock, else ~/.local/share/round-weather-clock. */
#include <dirent.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "nvs.h"
#include "nvs_flash.h"

#define MAX_HANDLES 32
#define NVS_KEY_MAX 16

static char s_root[512];
static struct {
  bool used;
  bool writable;
  char ns[NVS_KEY_MAX];
} s_handles[MAX_HANDLES];

static void mkdirs(const char *path)
{
  char tmp[600];
  snprintf(tmp, sizeof(tmp), "%s", path);
  for (char *p = tmp + 1; *p; ++p) {
    if (*p == '/') {
      *p = '\0';
      mkdir(tmp, 0755);
      *p = '/';
    }
  }
  mkdir(tmp, 0755);
}

static const char *root(void)
{
  if (s_root[0] == '\0') {
    const char *dir = getenv("RWD_DATA_DIR");
    const char *xdg = getenv("XDG_DATA_HOME");
    const char *home = getenv("HOME");
    if (dir != NULL && dir[0]) {
      snprintf(s_root, sizeof(s_root), "%s/nvs", dir);
    } else if (xdg != NULL && xdg[0]) {
      snprintf(s_root, sizeof(s_root), "%s/round-weather-clock/nvs", xdg);
    } else {
      snprintf(s_root, sizeof(s_root), "%s/.local/share/round-weather-clock/nvs", home ? home : ".");
    }
  }
  return s_root;
}

const char *nvs_file_root(void)
{
  return root();
}

esp_err_t nvs_flash_init(void)
{
  mkdirs(root());
  return ESP_OK;
}

static void remove_tree(const char *path)
{
  DIR *dir = opendir(path);
  if (dir == NULL) {
    unlink(path);
    return;
  }
  struct dirent *e;
  while ((e = readdir(dir)) != NULL) {
    if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
    char child[1024];
    snprintf(child, sizeof(child), "%s/%s", path, e->d_name);
    remove_tree(child);
  }
  closedir(dir);
  rmdir(path);
}

esp_err_t nvs_flash_erase(void)
{
  remove_tree(root());
  mkdirs(root());
  return ESP_OK;
}

static bool valid_name(const char *s)
{
  if (s == NULL || s[0] == '\0' || strlen(s) >= NVS_KEY_MAX) return false;
  for (const char *p = s; *p; ++p) {
    if (*p == '/' || *p == '.') return false;
  }
  return true;
}

esp_err_t nvs_open(const char *name, nvs_open_mode_t mode, nvs_handle_t *out_handle)
{
  if (!valid_name(name) || out_handle == NULL) return ESP_ERR_INVALID_ARG;
  for (int i = 0; i < MAX_HANDLES; ++i) {
    if (!s_handles[i].used) {
      s_handles[i].used = true;
      s_handles[i].writable = mode == NVS_READWRITE;
      snprintf(s_handles[i].ns, sizeof(s_handles[i].ns), "%s", name);
      *out_handle = (nvs_handle_t) (i + 1);
      return ESP_OK;
    }
  }
  return ESP_ERR_NO_MEM;
}

void nvs_close(nvs_handle_t handle)
{
  if (handle >= 1 && handle <= MAX_HANDLES) {
    s_handles[handle - 1].used = false;
  }
}

esp_err_t nvs_commit(nvs_handle_t handle)
{
  (void) handle;   /* every set is written immediately */
  return ESP_OK;
}

static bool key_path(nvs_handle_t handle, const char *key, char *out, size_t size)
{
  if (handle < 1 || handle > MAX_HANDLES || !s_handles[handle - 1].used || !valid_name(key)) {
    return false;
  }
  snprintf(out, size, "%s/%s/%s", root(), s_handles[handle - 1].ns, key);
  return true;
}

static esp_err_t write_value(nvs_handle_t handle, const char *key, const void *data, size_t len)
{
  char path[700];
  if (!key_path(handle, key, path, sizeof(path))) return ESP_ERR_INVALID_ARG;
  if (!s_handles[handle - 1].writable) return ESP_ERR_INVALID_STATE;

  char dir[600];
  snprintf(dir, sizeof(dir), "%s/%s", root(), s_handles[handle - 1].ns);
  mkdirs(dir);

  char tmp[720];
  snprintf(tmp, sizeof(tmp), "%s.tmp", path);
  FILE *f = fopen(tmp, "wb");
  if (f == NULL) return ESP_FAIL;
  bool ok = fwrite(data, 1, len, f) == len;
  ok = (fflush(f) == 0) && ok;
  fsync(fileno(f));
  ok = (fclose(f) == 0) && ok;
  if (!ok || rename(tmp, path) != 0) {
    unlink(tmp);
    return ESP_FAIL;
  }
  return ESP_OK;
}

/* Reads the value; *len in = buffer size, out = value size. out may be NULL
 * to ask for the size only. */
static esp_err_t read_value(nvs_handle_t handle, const char *key, void *out, size_t *len)
{
  char path[700];
  if (!key_path(handle, key, path, sizeof(path)) || len == NULL) return ESP_ERR_INVALID_ARG;
  FILE *f = fopen(path, "rb");
  if (f == NULL) return ESP_ERR_NVS_NOT_FOUND;
  fseek(f, 0, SEEK_END);
  long size = ftell(f);
  fseek(f, 0, SEEK_SET);
  if (size < 0) {
    fclose(f);
    return ESP_FAIL;
  }
  if (out == NULL) {
    *len = (size_t) size;
    fclose(f);
    return ESP_OK;
  }
  if ((size_t) size > *len) {
    fclose(f);
    return ESP_ERR_INVALID_SIZE;   /* ESP_ERR_NVS_INVALID_LENGTH on the ESP32 */
  }
  size_t got = fread(out, 1, (size_t) size, f);
  fclose(f);
  if (got != (size_t) size) return ESP_FAIL;
  *len = got;
  return ESP_OK;
}

esp_err_t nvs_erase_key(nvs_handle_t handle, const char *key)
{
  char path[700];
  if (!key_path(handle, key, path, sizeof(path))) return ESP_ERR_INVALID_ARG;
  return unlink(path) == 0 ? ESP_OK : ESP_ERR_NVS_NOT_FOUND;
}

esp_err_t nvs_erase_all(nvs_handle_t handle)
{
  if (handle < 1 || handle > MAX_HANDLES || !s_handles[handle - 1].used) return ESP_ERR_INVALID_ARG;
  char dir[600];
  snprintf(dir, sizeof(dir), "%s/%s", root(), s_handles[handle - 1].ns);
  remove_tree(dir);
  return ESP_OK;
}

esp_err_t nvs_set_str(nvs_handle_t h, const char *key, const char *value)
{
  return write_value(h, key, value, strlen(value) + 1);
}

esp_err_t nvs_get_str(nvs_handle_t h, const char *key, char *out, size_t *length)
{
  return read_value(h, key, out, length);
}

esp_err_t nvs_set_blob(nvs_handle_t h, const char *key, const void *value, size_t length)
{
  return write_value(h, key, value, length);
}

esp_err_t nvs_get_blob(nvs_handle_t h, const char *key, void *out, size_t *length)
{
  return read_value(h, key, out, length);
}

#define NVS_INT(suffix, type) \
  esp_err_t nvs_set_##suffix(nvs_handle_t h, const char *key, type value) \
  { return write_value(h, key, &value, sizeof(value)); } \
  esp_err_t nvs_get_##suffix(nvs_handle_t h, const char *key, type *out) \
  { \
    type v; size_t len = sizeof(v); \
    esp_err_t err = read_value(h, key, &v, &len); \
    if (err == ESP_OK && len != sizeof(v)) err = ESP_ERR_INVALID_SIZE; \
    if (err == ESP_OK && out != NULL) *out = v; \
    return err; \
  }

NVS_INT(u8, uint8_t)
NVS_INT(u32, uint32_t)
NVS_INT(i32, int32_t)
