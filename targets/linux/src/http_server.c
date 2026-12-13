#define _GNU_SOURCE
/* esp_http_server on POSIX sockets: enough for the clock's web page and its
 * message / settings / radio APIs. One server thread handles one request at a
 * time (like the ESP32's httpd task), then closes the connection. */
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "esp_http_server.h"
#include "esp_log.h"

static const char *TAG = "httpd";

#define HDR_BUF_SIZE   8192
#define MAX_HEADERS    40
#define MAX_RESP_HDRS  8
#define FALLBACK_PORT  8080

typedef struct {
  int listen_fd;
  uint16_t port;
  httpd_config_t config;
  httpd_uri_t *handlers;
  int handler_count;
  pthread_t thread;
} server_t;

typedef struct {
  int fd;
  char buf[HDR_BUF_SIZE];
  size_t buf_len;            /* bytes in buf */
  size_t body_start;         /* first body byte in buf */
  size_t body_read;          /* body bytes handed out so far */
  char *header_names[MAX_HEADERS];
  char *header_values[MAX_HEADERS];
  int header_count;
  const char *query;         /* inside req->uri, after '?', or NULL */
  /* response */
  char status[48];
  char type[64];
  char resp_hdr_names[MAX_RESP_HDRS][48];
  char resp_hdr_values[MAX_RESP_HDRS][160];
  int resp_hdr_count;
  bool responded;
} req_aux_t;

static uint16_t s_port;

uint16_t httpd_linux_port(void)
{
  return s_port;
}

/* ---- matching ---------------------------------------------------------------- */

bool httpd_uri_match_wildcard(const char *template, const char *uri, size_t len)
{
  const size_t tpl_len = strlen(template);
  size_t exact_len = tpl_len;
  bool question = false, asterisk = false;
  if (tpl_len > 0 && template[tpl_len - 1] == '?') {
    question = true;
    exact_len--;
  }
  if (exact_len > 0 && template[exact_len - 1] == '*') {
    asterisk = true;
    exact_len--;
  }
  if (asterisk) {
    if (len < exact_len) {
      /* "/path/*" also matches "/path" and "/path/" when '?' follows */
      return question && len + 1 >= exact_len && strncmp(template, uri, len) == 0;
    }
    return strncmp(template, uri, exact_len) == 0;
  }
  if (question) {
    /* the character before '?' is optional */
    if (len == exact_len && strncmp(template, uri, len) == 0) return true;
    return len + 1 == exact_len && strncmp(template, uri, len) == 0;
  }
  return len == exact_len && strncmp(template, uri, len) == 0;
}

/* ---- server -------------------------------------------------------------------- */

static int open_listen_socket(uint16_t port)
{
  int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd < 0) return -1;
  int one = 1;
  setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
  struct sockaddr_in addr = { .sin_family = AF_INET, .sin_port = htons(port), .sin_addr.s_addr = htonl(INADDR_ANY) };
  if (bind(fd, (struct sockaddr *) &addr, sizeof(addr)) != 0 || listen(fd, 16) != 0) {
    int saved = errno;
    close(fd);
    errno = saved;
    return -1;
  }
  return fd;
}

static ssize_t read_more(req_aux_t *aux)
{
  if (aux->buf_len >= sizeof(aux->buf) - 1) return -1;
  ssize_t n;
  do {
    n = recv(aux->fd, aux->buf + aux->buf_len, sizeof(aux->buf) - 1 - aux->buf_len, 0);
  } while (n < 0 && errno == EINTR);
  if (n > 0) {
    aux->buf_len += (size_t) n;
    aux->buf[aux->buf_len] = '\0';
  }
  return n;
}

static int method_from_name(const char *m)
{
  static const struct { const char *name; int method; } map[] = {
    { "GET", HTTP_GET }, { "POST", HTTP_POST }, { "PUT", HTTP_PUT }, { "DELETE", HTTP_DELETE },
    { "HEAD", HTTP_HEAD }, { "OPTIONS", HTTP_OPTIONS }, { "PATCH", HTTP_PATCH },
  };
  for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); ++i) {
    if (strcmp(m, map[i].name) == 0) return map[i].method;
  }
  return -1;
}

static void send_all(int fd, const char *data, size_t len)
{
  while (len > 0) {
    ssize_t n = send(fd, data, len, MSG_NOSIGNAL);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) return;
    data += n;
    len -= (size_t) n;
  }
}

static void simple_response(int fd, const char *status, const char *msg)
{
  char out[512];
  int n = snprintf(out, sizeof(out),
                   "HTTP/1.1 %s\r\nContent-Type: text/plain\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n%s",
                   status, strlen(msg), msg);
  send_all(fd, out, (size_t) n);
}

static void handle_connection(server_t *srv, int fd)
{
  req_aux_t *aux = calloc(1, sizeof(*aux));
  httpd_req_t *req = calloc(1, sizeof(*req));
  if (aux == NULL || req == NULL) {
    free(aux);
    free(req);
    return;
  }
  aux->fd = fd;
  snprintf(aux->status, sizeof(aux->status), "200 OK");
  snprintf(aux->type, sizeof(aux->type), "text/html");

  /* Read the request head. */
  char *head_end = NULL;
  while ((head_end = strstr(aux->buf, "\r\n\r\n")) == NULL) {
    if (read_more(aux) <= 0) {
      if (aux->buf_len >= sizeof(aux->buf) - 1) {
        simple_response(fd, "431 Request Header Fields Too Large", "Headers too large");
      }
      goto done;
    }
  }
  *head_end = '\0';
  aux->body_start = (size_t) (head_end + 4 - aux->buf);

  /* Request line */
  char *line_end = strstr(aux->buf, "\r\n");
  if (line_end) *line_end = '\0';
  char *method = aux->buf;
  char *uri = strchr(method, ' ');
  if (uri == NULL) {
    simple_response(fd, "400 Bad Request", "Bad request");
    goto done;
  }
  *uri++ = '\0';
  char *version = strchr(uri, ' ');
  if (version) *version = '\0';
  if (strlen(uri) > HTTPD_MAX_URI_LEN) {
    simple_response(fd, "414 URI Too Long", "URI too long");
    goto done;
  }
  req->method = method_from_name(method);
  snprintf((char *) req->uri, sizeof(req->uri), "%s", uri);
  char *q = strchr((char *) req->uri, '?');
  aux->query = q ? q + 1 : NULL;

  /* Headers */
  char *p = line_end ? line_end + 2 : NULL;
  while (p && *p && aux->header_count < MAX_HEADERS) {
    char *next = strstr(p, "\r\n");
    if (next) *next = '\0';
    char *colon = strchr(p, ':');
    if (colon) {
      *colon = '\0';
      char *value = colon + 1;
      while (*value == ' ' || *value == '\t') value++;
      aux->header_names[aux->header_count] = p;
      aux->header_values[aux->header_count] = value;
      aux->header_count++;
      if (strcasecmp(p, "Content-Length") == 0) {
        req->content_len = (size_t) strtoul(value, NULL, 10);
      }
    }
    p = next ? next + 2 : NULL;
  }

  req->handle = srv;
  req->aux = aux;

  /* Find the handler. */
  size_t path_len = q ? (size_t) (q - req->uri) : strlen(req->uri);
  httpd_uri_match_func_t match = srv->config.uri_match_fn;
  const httpd_uri_t *found = NULL;
  bool path_matched = false;
  for (int i = 0; i < srv->handler_count; ++i) {
    const httpd_uri_t *h = &srv->handlers[i];
    bool ok = match ? match(h->uri, req->uri, path_len)
                    : (strlen(h->uri) == path_len && strncmp(h->uri, req->uri, path_len) == 0);
    if (!ok) continue;
    path_matched = true;
    if ((int) h->method == req->method || h->method == HTTP_ANY) {
      found = h;
      break;
    }
  }
  if (found == NULL) {
    if (path_matched) {
      simple_response(fd, "405 Method Not Allowed", "Method not allowed");
    } else {
      simple_response(fd, "404 Not Found", "Not found");
    }
    goto done;
  }

  req->user_ctx = found->user_ctx;
  esp_err_t err = found->handler(req);
  if (!aux->responded) {
    if (err != ESP_OK) {
      simple_response(fd, "500 Internal Server Error", "Server error");
    } else {
      httpd_resp_send(req, "", 0);
    }
  }

done:
  free(aux);
  free(req);
}

static void *server_thread(void *arg)
{
  server_t *srv = arg;
  for (;;) {
    int fd = accept4(srv->listen_fd, NULL, NULL, SOCK_CLOEXEC);
    if (fd < 0) {
      if (errno == EINTR || errno == ECONNABORTED) continue;
      if (errno == EBADF || errno == EINVAL) break;
      usleep(100000);
      continue;
    }
    struct timeval tv = { .tv_sec = srv->config.recv_wait_timeout ? srv->config.recv_wait_timeout : 5 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    tv.tv_sec = srv->config.send_wait_timeout ? srv->config.send_wait_timeout : 5;
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    handle_connection(srv, fd);
    shutdown(fd, SHUT_WR);
    close(fd);
  }
  return NULL;
}

esp_err_t httpd_start(httpd_handle_t *handle, const httpd_config_t *config)
{
  server_t *srv = calloc(1, sizeof(*srv));
  if (srv == NULL) return ESP_ERR_NO_MEM;
  srv->config = *config;
  srv->handlers = calloc(config->max_uri_handlers ? config->max_uri_handlers : 8, sizeof(httpd_uri_t));

  const char *env_port = getenv("RWD_HTTP_PORT");
  uint16_t port = env_port ? (uint16_t) atoi(env_port) : config->server_port;
  srv->listen_fd = open_listen_socket(port);
  if (srv->listen_fd < 0 && errno == EACCES && port < 1024) {
    ESP_LOGW(TAG, "Port %u needs permission; using %u. To use %u (needed to share messages with "
             "other clocks), run once: echo 'net.ipv4.ip_unprivileged_port_start=80' | "
             "sudo tee /etc/sysctl.d/90-round-weather-clock.conf && sudo sysctl --system",
             port, FALLBACK_PORT, port);
    port = FALLBACK_PORT;
    srv->listen_fd = open_listen_socket(port);
  }
  if (srv->listen_fd < 0) {
    ESP_LOGE(TAG, "Web server could not listen on port %u: %s", port, strerror(errno));
    free(srv->handlers);
    free(srv);
    return ESP_FAIL;
  }
  srv->port = port;
  s_port = port;
  if (pthread_create(&srv->thread, NULL, server_thread, srv) != 0) {
    close(srv->listen_fd);
    free(srv->handlers);
    free(srv);
    return ESP_FAIL;
  }
  pthread_detach(srv->thread);
  ESP_LOGI(TAG, "Web server on port %u", port);
  *handle = srv;
  return ESP_OK;
}

esp_err_t httpd_stop(httpd_handle_t handle)
{
  server_t *srv = handle;
  if (srv == NULL) return ESP_ERR_INVALID_ARG;
  shutdown(srv->listen_fd, SHUT_RDWR);
  close(srv->listen_fd);
  return ESP_OK;
}

esp_err_t httpd_register_uri_handler(httpd_handle_t handle, const httpd_uri_t *uri_handler)
{
  server_t *srv = handle;
  if (srv == NULL || uri_handler == NULL) return ESP_ERR_INVALID_ARG;
  int max = srv->config.max_uri_handlers ? srv->config.max_uri_handlers : 8;
  if (srv->handler_count >= max) {
    ESP_LOGW(TAG, "No room for handler %s (max_uri_handlers=%d)", uri_handler->uri, max);
    return ESP_ERR_NO_MEM;
  }
  srv->handlers[srv->handler_count++] = *uri_handler;
  return ESP_OK;
}

/* ---- request ------------------------------------------------------------------- */

int httpd_req_recv(httpd_req_t *r, char *buf, size_t buf_len)
{
  req_aux_t *aux = r->aux;
  size_t remaining = r->content_len - aux->body_read;
  if (remaining == 0 || buf_len == 0) return 0;
  if (buf_len > remaining) buf_len = remaining;

  size_t buffered = aux->buf_len > aux->body_start ? aux->buf_len - aux->body_start : 0;
  if (buffered > 0) {
    size_t n = buffered < buf_len ? buffered : buf_len;
    memcpy(buf, aux->buf + aux->body_start, n);
    aux->body_start += n;
    aux->body_read += n;
    return (int) n;
  }
  ssize_t n;
  do {
    n = recv(aux->fd, buf, buf_len, 0);
  } while (n < 0 && errno == EINTR);
  if (n < 0) {
    return (errno == EAGAIN || errno == EWOULDBLOCK) ? HTTPD_SOCK_ERR_TIMEOUT : HTTPD_SOCK_ERR_FAIL;
  }
  if (n == 0) return HTTPD_SOCK_ERR_FAIL;   /* closed before the whole body arrived */
  aux->body_read += (size_t) n;
  return (int) n;
}

int httpd_req_to_sockfd(httpd_req_t *r)
{
  return r && r->aux ? ((req_aux_t *) r->aux)->fd : -1;
}

static const char *find_header(httpd_req_t *r, const char *field)
{
  req_aux_t *aux = r->aux;
  for (int i = 0; i < aux->header_count; ++i) {
    if (strcasecmp(aux->header_names[i], field) == 0) return aux->header_values[i];
  }
  return NULL;
}

size_t httpd_req_get_hdr_value_len(httpd_req_t *r, const char *field)
{
  const char *v = find_header(r, field);
  return v ? strlen(v) : 0;
}

esp_err_t httpd_req_get_hdr_value_str(httpd_req_t *r, const char *field, char *val, size_t val_size)
{
  const char *v = find_header(r, field);
  if (v == NULL) return ESP_ERR_NOT_FOUND;
  if (val == NULL || val_size == 0) return ESP_ERR_INVALID_ARG;
  snprintf(val, val_size, "%s", v);
  return strlen(v) < val_size ? ESP_OK : ESP_ERR_INVALID_SIZE;   /* ESP_ERR_HTTPD_RESULT_TRUNC */
}

size_t httpd_req_get_url_query_len(httpd_req_t *r)
{
  const char *q = ((req_aux_t *) r->aux)->query;
  return q ? strlen(q) : 0;
}

esp_err_t httpd_req_get_url_query_str(httpd_req_t *r, char *buf, size_t buf_len)
{
  const char *q = ((req_aux_t *) r->aux)->query;
  if (q == NULL) return ESP_ERR_NOT_FOUND;
  if (buf == NULL || buf_len == 0) return ESP_ERR_INVALID_ARG;
  snprintf(buf, buf_len, "%s", q);
  return strlen(q) < buf_len ? ESP_OK : ESP_ERR_INVALID_SIZE;
}

esp_err_t httpd_query_key_value(const char *qry, const char *key, char *val, size_t val_size)
{
  if (qry == NULL || key == NULL || val == NULL || val_size == 0) return ESP_ERR_INVALID_ARG;
  size_t key_len = strlen(key);
  const char *p = qry;
  while (*p) {
    const char *amp = strchr(p, '&');
    size_t seg_len = amp ? (size_t) (amp - p) : strlen(p);
    if (seg_len > key_len && strncmp(p, key, key_len) == 0 && p[key_len] == '=') {
      size_t vlen = seg_len - key_len - 1;
      size_t copy = vlen < val_size - 1 ? vlen : val_size - 1;
      memcpy(val, p + key_len + 1, copy);
      val[copy] = '\0';
      return vlen < val_size ? ESP_OK : ESP_ERR_INVALID_SIZE;
    }
    if (!amp) break;
    p = amp + 1;
  }
  return ESP_ERR_NOT_FOUND;
}

/* ---- response ------------------------------------------------------------------ */

esp_err_t httpd_resp_set_status(httpd_req_t *r, const char *status)
{
  snprintf(((req_aux_t *) r->aux)->status, sizeof(((req_aux_t *) r->aux)->status), "%s", status);
  return ESP_OK;
}

esp_err_t httpd_resp_set_type(httpd_req_t *r, const char *type)
{
  snprintf(((req_aux_t *) r->aux)->type, sizeof(((req_aux_t *) r->aux)->type), "%s", type);
  return ESP_OK;
}

esp_err_t httpd_resp_set_hdr(httpd_req_t *r, const char *field, const char *value)
{
  req_aux_t *aux = r->aux;
  if (aux->resp_hdr_count >= MAX_RESP_HDRS) return ESP_ERR_NO_MEM;
  snprintf(aux->resp_hdr_names[aux->resp_hdr_count], sizeof(aux->resp_hdr_names[0]), "%s", field);
  snprintf(aux->resp_hdr_values[aux->resp_hdr_count], sizeof(aux->resp_hdr_values[0]), "%s", value);
  aux->resp_hdr_count++;
  return ESP_OK;
}

esp_err_t httpd_resp_send(httpd_req_t *r, const char *buf, ssize_t buf_len)
{
  req_aux_t *aux = r->aux;
  if (aux->responded) return ESP_ERR_INVALID_STATE;
  if (buf == NULL) buf_len = 0;
  else if (buf_len == HTTPD_RESP_USE_STRLEN) buf_len = (ssize_t) strlen(buf);

  char head[1536];
  int n = snprintf(head, sizeof(head), "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %zd\r\n",
                   aux->status, aux->type, buf_len);
  for (int i = 0; i < aux->resp_hdr_count && n < (int) sizeof(head); ++i) {
    n += snprintf(head + n, sizeof(head) - (size_t) n, "%s: %s\r\n", aux->resp_hdr_names[i],
                  aux->resp_hdr_values[i]);
  }
  if (n < (int) sizeof(head)) {
    n += snprintf(head + n, sizeof(head) - (size_t) n, "Connection: close\r\n\r\n");
  }
  if (n >= (int) sizeof(head)) n = (int) sizeof(head) - 1;
  send_all(aux->fd, head, (size_t) n);
  if (buf_len > 0 && r->method != HTTP_HEAD) {
    send_all(aux->fd, buf, (size_t) buf_len);
  }
  aux->responded = true;
  return ESP_OK;
}

esp_err_t httpd_resp_send_err(httpd_req_t *req, httpd_err_code_t error, const char *msg)
{
  static const struct { httpd_err_code_t code; const char *status; const char *text; } map[] = {
    { HTTPD_500_INTERNAL_SERVER_ERROR, "500 Internal Server Error", "Server has encountered an unexpected error" },
    { HTTPD_501_METHOD_NOT_IMPLEMENTED, "501 Method Not Implemented", "Server does not support this method" },
    { HTTPD_505_VERSION_NOT_SUPPORTED, "505 Version Not Supported", "HTTP version not supported by server" },
    { HTTPD_400_BAD_REQUEST, "400 Bad Request", "Bad request syntax" },
    { HTTPD_401_UNAUTHORIZED, "401 Unauthorized", "No permission -- see authorization schemes" },
    { HTTPD_403_FORBIDDEN, "403 Forbidden", "Request forbidden -- authorization will not help" },
    { HTTPD_404_NOT_FOUND, "404 Not Found", "Nothing matches the given URI" },
    { HTTPD_405_METHOD_NOT_ALLOWED, "405 Method Not Allowed", "Specified method is invalid for this resource" },
    { HTTPD_408_REQ_TIMEOUT, "408 Request Timeout", "Server closed this connection" },
    { HTTPD_411_LENGTH_REQUIRED, "411 Length Required", "Client must specify Content-Length" },
    { HTTPD_414_URI_TOO_LONG, "414 URI Too Long", "URI is too long" },
    { HTTPD_431_REQ_HDR_FIELDS_TOO_LARGE, "431 Request Header Fields Too Large", "Header fields are too long" },
  };
  const char *status = "500 Internal Server Error", *text = "Server error";
  for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); ++i) {
    if (map[i].code == error) {
      status = map[i].status;
      text = map[i].text;
      break;
    }
  }
  httpd_resp_set_status(req, status);
  httpd_resp_set_type(req, "text/html");
  return httpd_resp_send(req, msg ? msg : text, HTTPD_RESP_USE_STRLEN);
}
