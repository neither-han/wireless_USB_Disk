#include "device.h"
#include "lwip/sockets.h"
#include "lwip/inet.h"
#include "esp_heap_caps.h"
#include <ctype.h>
#include <stdlib.h>
static SemaphoreHandle_t exclusive;
static uint32_t issued;
static char csrf[33];
extern const uint8_t ap_html[] asm("_binary_ap_html_start");
extern const uint8_t sta_html[] asm("_binary_sta_html_start");
extern const uint8_t settings_html[] asm("_binary_settings_html_start");
static esp_err_t error(httpd_req_t *r, int code) {
    const char *s;
    switch (code) {
    case 400:
        s = "400 Bad Request";
        break;
    case 403:
        s = "403 Forbidden";
        break;
    case 404:
        s = "404 Not Found";
        break;
    case 408:
        s = "408 Request Timeout";
        break;
    case 409:
        s = "409 Conflict";
        break;
    case 413:
        s = "413 Payload Too Large";
        break;
    case 507:
        s = "507 Insufficient Storage";
        break;
    case 503:
        s = "503 Service Unavailable";
        break;
    default:
        s = "500 Internal Server Error";
    }
    httpd_resp_set_type(r, "text/plain");
    httpd_resp_set_status(r, s);
    httpd_resp_set_hdr(r, "Connection", "close");
    httpd_resp_sendstr(r, s);
    return ESP_FAIL; // never drain an arbitrary rejected upload
}
static bool local(Endpoint *ep, int fd) {
    struct sockaddr_in addr;
    socklen_t len = sizeof(addr);
    char ip[16];
    return get_address(ep, ip) && !getsockname(fd, (struct sockaddr *)&addr, &len) &&
           addr.sin_family == AF_INET && addr.sin_addr.s_addr == inet_addr(ip) &&
           ntohs(addr.sin_port) == ep->port;
}
static esp_err_t accept_client(httpd_handle_t hd, int fd) {
    return local(httpd_get_global_user_ctx(hd), fd) ? ESP_OK : ESP_FAIL;
}
static bool header(httpd_req_t *r, const char *key, const char *value) {
    char buf[96];
    return httpd_req_get_hdr_value_str(r, key, buf, sizeof(buf)) == ESP_OK && !strcmp(buf, value);
}
static bool ap_host(httpd_req_t *r) {
    char host[24];
    snprintf(host, sizeof(host), "%s:80", active.ip);
    return header(r, "Host", active.ip) || header(r, "Host", host);
}
static bool authorize(httpd_req_t *r) {
    char origin[48];
    snprintf(origin, sizeof(origin), "http://%s", active.ip);
    if (!csrf[0] || now_ms() - issued > 300000 || !header(r, "Origin", origin) || !ap_host(r) ||
        !header(r, "X-NH-Token", csrf) || !header(r, "X-NH-Admin", admin_key))
        return false;
    csrf[0] = 0;
    return true;
}
static void json_string(char *dst, const char *s) {
    while (*s) {
        if (*s == '"' || *s == '\\')
            *dst++ = '\\';
        *dst++ = *s++;
    }
    *dst = 0;
}
static esp_err_t network_info(httpd_req_t *r) {
    char a[66], s[66], ip[16] = {0};
    json_string(a, active.ap);
    json_string(s, active.sta);
    get_address(&endpoints[1], ip);
    for (int i = 0; i < 4; i++)
        sprintf(csrf + i * 8, "%08lx", (unsigned long)random_id());
    issued = now_ms();
    snprintf((char *)data_buf, CHUNK,
             "{\"ap\":\"%s\",\"ip\":\"%s\",\"mask\":\"%s\",\"sta\":\"%s\",\"mode\":\"%s\",\"addr\":\"%s\","
             "\"netmask\":\"%s\",\"gw\":\"%s\",\"actual\":\"%s\",\"connection\":\"%s\",\"source\":\"%s\","
             "\"status\":\"%s\",\"token\":\"%s\",\"stage\":%s,\"editable\":%s,\"open\":%s,\"savedPass\":%s}",
             a, active.ip, active.mask, s, active.mode, active.addr, active.netmask, active.gw, ip,
             station_state(), source, config_status, csrf, staged ? "true" : "false",
             can_configure() ? "true" : "false", *active.key ? "false" : "true",
             *active.pass ? "true" : "false");
    return httpd_resp_sendstr(r, (char *)data_buf);
}
static esp_err_t change(httpd_req_t *r) {
    if (!authorize(r))
        return error(r, 403);
    bool open = header(r, "X-NH-Open", "1");
    if (!header(r, "X-NH-Open", "0") && !open)
        return error(r, 400);
    if (!r->content_len || r->content_len > 768 ||
        (!header(r, "Content-Type", "text/plain") && !header(r, "Content-Type", "text/plain;charset=UTF-8")))
        return error(r, 400);
    char body[769];
    int p = 0;
    while (p < r->content_len) {
        int n = httpd_req_recv(r, body + p, r->content_len - p);
        if (n <= 0)
            return error(r, 408);
        p += n;
    }
    if (memchr(body, 0, p))
        return error(r, 400);
    body[p] = 0;
    Network next = active;
    char *v[] = {next.ap,   next.key,  next.ip,   next.mask,    next.sta,
                 next.pass, next.mode, next.addr, next.netmask, next.gw};
    const int cap[] = {33, 64, 16, 16, 33, 64, 7, 16, 16, 16};
    char *field = body;
    for (int i = 0; i < 10; i++) {
        char *line = strchr(field, '\n');
        if ((i < 9) != !!line)
            return error(r, 400);
        if (line)
            *line = 0;
        if (strlen(field) >= cap[i] || !utf8(field))
            return error(r, 400);
        if (*field || (i != 1 && i != 5))
            strcpy(v[i], field);
        if (line)
            field = line + 1;
    }
    if (open)
        memset(next.key, 0, sizeof(next.key));
    else if (!*next.key)
        return error(r, 400);
    if (!*next.sta)
        memset(next.pass, 0, sizeof(next.pass));
    int status = queue_config(&next);
    if (status == 200)
        return httpd_resp_sendstr(r, "{\"state\":\"unchanged\"}");
    if (status != 202)
        return error(r, status);
    httpd_resp_set_status(r, "202 Accepted");
    return httpd_resp_sendstr(r, "{\"state\":\"pending\"}");
}
typedef struct {
    httpd_req_t *req;
    bool started, failed;
} Response;
static bool emit(void *ctx, const Entry *e) {
    Response *res = ctx;
    char text[768], name[512];
    json_string(name, e->name);
    snprintf(text, sizeof(text), "%s{\"name\":\"%s\",\"state\":\"%s\",\"id\":\"%s\",\"size\":%lu}",
             res->started ? "," : "{\"files\":[", name, e->state, e->id, (unsigned long)e->size);
    res->started = true;
    res->failed = httpd_resp_sendstr_chunk(res->req, text) != ESP_OK;
    return !res->failed;
}
static esp_err_t listing(httpd_req_t *r, Endpoint *side, const char *uri) {
    char path[PATH_LEN], ip[16] = {0}, tail[320];
    Response res = {.req = r};
    if (!decode(uri, path, true))
        return error(r, 403);
    int code = available ? list_files(path, emit, &res) : 200;
    if (res.failed)
        return ESP_FAIL;
    if (code != 200)
        return res.started ? ESP_FAIL : error(r, code);
    if (!get_address(side, ip))
        return ESP_FAIL;
    snprintf(tail, sizeof(tail),
             "%s],\"ip\":\"%s\",\"port\":%u,\"card\":%s,\"usb\":%s,\"stage\":%s,\"free\":%llu}",
             res.started ? "" : "{\"files\":[", ip, side->port, available ? "true" : "false",
             usb_attached() ? "true" : "false", staged ? "true" : "false", (unsigned long long)space_left());
    if (httpd_resp_sendstr_chunk(r, tail) != ESP_OK)
        return ESP_FAIL;
    return httpd_resp_send_chunk(r, NULL, 0);
}
static int receive(void *ctx, uint8_t *buf, int n) { return httpd_req_recv(ctx, (char *)buf, n); }
static int transmit(void *ctx, uint8_t *buf, int n) {
    Response *res = ctx;
    res->started = true;
    return httpd_resp_send_chunk(res->req, (char *)buf, n) == ESP_OK ? n : -1;
}
static esp_err_t receipt(httpd_req_t *r, Entry *e, const char *hash) {
    char escaped[512], msg[840];
    json_string(escaped, e->name);
    snprintf(msg, sizeof(msg),
             "{\"id\":\"%s\",\"name\":\"%s\",\"state\":\"%s\",\"size\":%lu,\"sha256\":\"%s\"}", e->id,
             escaped, e->state, (unsigned long)e->size, hash);
    return httpd_resp_sendstr(r, msg);
}
static esp_err_t transfer(httpd_req_t *r, const char *raw, bool private) {
    char path[PATH_LEN];
    Entry job = {0};
    char hash[65];
    if (!decode(raw, path, false))
        return error(r, 403);
    if (r->method == HTTP_POST) {
        if (!header(r, "X-NH-Upload", "1"))
            return error(r, 403);
        if (!r->content_len || r->content_len > UP_LIMIT)
            return error(r, 413);
        int status = upload(path, r->content_len, receive, r, &job, hash);
        if (status != 201)
            return error(r, status);
        httpd_resp_set_status(r, "201 Created");
        return receipt(r, &job, hash);
    }
    if (private && !job_status(path, &job))
        return error(r, 404);
    const char *name = private ? job.name : strrchr(path, '/');
    if (!private)
        name = name ? name + 1 : path;
    char cd[840] = "attachment; filename*=UTF-8''";
    char *q = cd + strlen(cd);
    while (*name) {
        sprintf(q, "%%%02X", (unsigned char)*name++);
        q += 3;
    }
    httpd_resp_set_hdr(r, "Content-Disposition", cd);
    httpd_resp_set_type(r, "application/octet-stream");
    Response res = {.req = r};
    int code = download(path, private, transmit, &res);
    // A missing final chunk is a failed HTTP transfer, even after the last payload byte.
    if (code != 200)
        return res.started ? ESP_FAIL : error(r, code);
    return httpd_resp_send_chunk(r, NULL, 0);
}
static esp_err_t route(httpd_req_t *r, Endpoint *ep) {
    const char *u = r->uri;
    bool get = r->method == HTTP_GET;
    httpd_resp_set_type(r, "application/json");
    if (ep->ap) {
        if (!strcmp(u, "/api/network"))
            return !ap_host(r) ? error(r, 403) : get ? network_info(r) : change(r);
    }
    if (get && !strcmp(u, "/api/files"))
        return listing(r, ep, "");
    if (get && !strncmp(u, "/api/files/", 11))
        return listing(r, ep, u + 11);
    if (!get && !strncmp(u, "/upload/", 8))
        return transfer(r, u + 8, false);
    if (get && !strncmp(u, "/files/", 7))
        return transfer(r, u + 7, false);
    if (get && !strncmp(u, "/pending/", 9))
        return transfer(r, u + 9, true);
    if (get && !strncmp(u, "/api/transfers/", 15)) {
        Entry e = {0};
        if (!view() || !job_status(u + 15, &e))
            return error(r, 404);
        return receipt(r, &e, "");
    }
    return error(r, 404);
}
static esp_err_t handler(httpd_req_t *r) {
    Endpoint *ep = r->user_ctx;
    if (!local(ep, httpd_req_to_sockfd(r)))
        return error(r, 403);
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    httpd_resp_set_hdr(r, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_hdr(r, "X-Frame-Options", "DENY");
    httpd_resp_set_hdr(r, "Referrer-Policy", "no-referrer");
    if (strchr(r->uri, '?') || strchr(r->uri, '#'))
        return error(r, 400);
    bool settings = ep->ap && !strcmp(r->uri, "/settings");
    if (r->method == HTTP_GET && (settings || !strcmp(r->uri, "/"))) {
        httpd_resp_set_type(r, "text/html; charset=utf-8");
        return httpd_resp_sendstr(r, (const char *)(settings ? settings_html : ep->ap ? ap_html : sta_html));
    }
    if (xSemaphoreTake(exclusive, 0) != pdTRUE)
        return error(r, 503);
    esp_err_t result = route(r, ep);
    xSemaphoreGive(exclusive);
    ESP_LOGI("http", "min_internal=%u largest=%u stack=%u max_sd_write_us=%lu",
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)uxTaskGetStackHighWaterMark(NULL), (unsigned long)worst_us);
    return result;
}
static void keep_static(void *ctx) {}
void serve(Endpoint *ep) {
    if (!exclusive)
        exclusive = xSemaphoreCreateMutex();
    if (!exclusive || esp_netif_get_netif_impl_name(ep->net, ep->iface.ifr_name) != ESP_OK ||
        !ep->iface.ifr_name[0])
        return;
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.if_name = &ep->iface;
    config.server_port = ep->port;
    config.ctrl_port = ep->ap ? 32768 : 32769;
    config.global_user_ctx = ep;
    config.global_user_ctx_free_fn = keep_static;
    config.open_fn = accept_client;
    config.stack_size = 14336;
    config.max_open_sockets = 3;
    config.lru_purge_enable = true;
    config.task_priority = 4;
    config.uri_match_fn = httpd_uri_match_wildcard;
    config.recv_wait_timeout = 20;
    config.send_wait_timeout = 20;
    httpd_handle_t hd = NULL;
    if (httpd_start(&hd, &config) != ESP_OK) {
        ESP_LOGE("http", "Interface binding failed");
        return;
    }
    httpd_uri_t uri = {.uri = "/*", .handler = handler, .method = HTTP_GET, .user_ctx = ep};
    esp_err_t result = httpd_register_uri_handler(hd, &uri);
    uri.method = HTTP_POST;
    if (result != ESP_OK || httpd_register_uri_handler(hd, &uri) != ESP_OK)
        httpd_stop(hd);
}
