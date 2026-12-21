#include "device.h"
#include "esp_heap_caps.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include <ctype.h>
#include <stdlib.h>
SemaphoreHandle_t exclusive;
static char nonce[33], session[33];
static uint32_t touched;
extern const uint8_t upload_html[] asm("_binary_upload_html_start");
bool transfer_active(void) { return session[0] != 0; }
static void release(void) {
    session[0] = 0;
    resume_usb();
}
void expire_transfer(void) {
    if (transfer_active() && now_ms() - touched >= CONFIG_NH_TIMEOUT * 1000)
        release();
}
static Network rights(void) {
    Network cfg = {0};
    if (!read_network(&cfg))
        memset(&cfg, 0, sizeof(cfg));
    return cfg;
}
static const char *flag(bool on) { return on ? "true" : "false"; }

extern const uint8_t sta_html[] asm("_binary_sta_html_start");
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
    case 423:
        s = "423 Locked";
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
static bool write_allowed(httpd_req_t *r, Endpoint *ep) {
    char ip[16], origin[40], host[24];
    if (!get_address(ep, ip))
        return false;
    snprintf(origin, sizeof(origin), "http://%s", ip);
    snprintf(host, sizeof(host), "%s:80", ip);
    return (header(r, "Host", ip) || header(r, "Host", host)) && header(r, "Origin", origin) &&
           header(r, "X-NH-Token", nonce);
}
static void json_string(char *dst, const char *s) {
    while (*s) {
        if (*s == '"' || *s == '\\')
            *dst++ = '\\';
        *dst++ = *s++;
    }
    *dst = 0;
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
    Network cfg = rights();
    int code = available ? list_files(path, emit, &res) : 200;
    if (res.failed)
        return ESP_FAIL;
    if (code != 200)
        return res.started ? ESP_FAIL : error(r, code);
    if (!get_address(side, ip))
        return ESP_FAIL;
    unsigned epoch = version_id();
    snprintf(tail, sizeof(tail),
             "%s],\"ip\":\"%s\",\"port\":%u,\"card\":%s,\"usb\":%s,\"upload\":%s,\"remove\":%s,\"token\":"
             "\"%s\",\"epoch\":%u}",
             res.started ? "" : "{\"files\":[", ip, side->port, flag(available), flag(usb_attached()),
             flag(cfg.upload), flag(cfg.delete_files), nonce, epoch);
    if (httpd_resp_sendstr_chunk(r, tail) != ESP_OK)
        return ESP_FAIL;
    return httpd_resp_send_chunk(r, NULL, 0);
}
static int receive(void *ctx, uint8_t *buf, int n) {
    activity(true);
    int got = httpd_req_recv(ctx, (char *)buf, n);
    if (got > 0)
        touched = now_ms();
    return got;
}
static int transmit(void *ctx, uint8_t *buf, int n) {
    Response *res = ctx;
    activity(true);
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
static esp_err_t transfer(httpd_req_t *r, const char *raw) {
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
    const char *name = strrchr(path, '/');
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
    int code = download(path, transmit, &res);
    // A missing final chunk is a failed HTTP transfer, even after the last payload byte.
    if (code != 200)
        return res.started ? ESP_FAIL : error(r, code);
    return httpd_resp_send_chunk(r, NULL, 0);
}
static esp_err_t route(httpd_req_t *r, Endpoint *ep) {
    const char *u = r->uri;
    bool get = r->method == HTTP_GET;
    httpd_resp_set_type(r, "application/json");
    if (!get && !write_allowed(r, ep))
        return error(r, 403);
    expire_transfer();
#if CONFIG_NH_STATS
    if (get && !strcmp(u, "/api/stats")) {
        char stats[224];
        usb_stats(stats, sizeof(stats));
        return httpd_resp_sendstr(r, stats);
    }
#endif
    if (get && !strcmp(u, "/api/status")) {
        Network cfg = {0};
        if (!transfer_active())
            cfg = rights();
        char msg[256];
        snprintf(msg, sizeof(msg),
                 "{\"upload\":%s,\"remove\":%s,\"busy\":%s,\"offline\":%s,\"usb\":%s,\"token\":\"%s\","
                 "\"idle_ms\":%u}",
                 flag(cfg.upload), flag(cfg.delete_files), flag(transfer_active() || !usb_quiet()),
                 flag(transfer_active()), flag(usb_attached()), nonce, CONFIG_NH_USB_IDLE_MS);
        return httpd_resp_sendstr(r, msg);
    }
    if (transfer_active()) {
        if (get || !header(r, "X-NH-Session", session))
            return error(r, 423);
        if (!r->content_len && (!strcmp(u, "/api/transfer/end") || !strcmp(u, "/api/transfer/cancel"))) {
            release();
            return httpd_resp_sendstr(r, "{\"ok\":true}");
        }
        if (!strncmp(u, "/upload/", 8)) {
            esp_err_t rc = transfer(r, u + 8);
            if (rc != ESP_OK)
                release();
            else
                touched = now_ms();
            return rc;
        }
        return error(r, 409);
    }
    if (!get && !strcmp(u, "/api/transfer/begin")) {
        if (r->content_len || !header(r, "X-NH-Confirm", "upload"))
            return error(r, 400);
        if (!usb_quiet())
            return error(r, 423);
        if (!rights().upload)
            return error(r, 403);
        if (!pause_usb())
            return error(r, usb_quiet() ? 503 : 423);
        if (!rights().upload) {
            release();
            return error(r, 403);
        }
        for (int i = 0; i < 4; i++)
            sprintf(session + i * 8, "%08lx", (unsigned long)random_id());
        touched = now_ms();
        char msg[96];
        snprintf(msg, sizeof(msg), "{\"session\":\"%s\"}", session);
        esp_err_t rc = httpd_resp_sendstr(r, msg);
        if (rc != ESP_OK)
            release();
        return rc;
    }
    if (!get && !strncmp(u, "/delete/", 8)) {
        char path[PATH_LEN], epoch[16];
        if (r->content_len || !header(r, "X-NH-Confirm", "delete") || !decode(u + 8, path, false))
            return error(r, 403);
        unsigned version = usb_version();
        snprintf(epoch, sizeof(epoch), "%u", version);
        if (!header(r, "X-NH-Version", epoch))
            return error(r, 409);
        if (!usb_quiet())
            return error(r, 423);
        if (!rights().delete_files)
            return error(r, 403);
        if (!pause_usb())
            return error(r, usb_quiet() ? 503 : 423);
        int status = rights().delete_files ? remove_file(path, version) : 403;
        release();
        if (status != 200)
            return error(r, status);
        return httpd_resp_sendstr(r, "{\"state\":\"removed\"}");
    }
    if (!get && !strncmp(u, "/upload/", 8))
        return error(r, 403);
    if (get && !strcmp(u, "/api/files"))
        return listing(r, ep, "");
    if (get && !strncmp(u, "/api/files/", 11))
        return listing(r, ep, u + 11);
    if (get && !strncmp(u, "/files/", 7))
        return transfer(r, u + 7);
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
    if (r->method == HTTP_GET && !strcmp(r->uri, "/")) {
        httpd_resp_set_type(r, "text/html; charset=utf-8");
        return httpd_resp_sendstr(r, (const char *)sta_html);
    }
    if (r->method == HTTP_GET && !strcmp(r->uri, "/upload.html")) {
        httpd_resp_set_type(r, "text/html; charset=utf-8");
        return httpd_resp_sendstr(r, (const char *)upload_html);
    }
    // A brief network configuration read must not turn into a spurious HTTP 503.
    // The 3-second media gate is still checked once, without queuing user operations.
    if (xSemaphoreTake(exclusive, pdMS_TO_TICKS(250)) != pdTRUE)
        return error(r, 503);
    uint32_t start = now_ms();
    (void)start;
    esp_err_t result = route(r, ep);
    xSemaphoreGive(exclusive);
#if CONFIG_NH_STATS
    ESP_LOGI("http", "min_internal=%u largest=%u stack=%u max_sd_write_us=%lu request_ms=%lu",
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)uxTaskGetStackHighWaterMark(NULL), (unsigned long)worst_us,
             (unsigned long)(now_ms() - start));
    if (now_ms() - start > 150)
        transfer_stats();
#endif
    return result;
}
static void keep_static(void *ctx) {}
bool serve(Endpoint *ep) {
    for (int i = 0; i < 4; i++)
        sprintf(nonce + i * 8, "%08lx", (unsigned long)random_id());
    if (!exclusive || esp_netif_get_netif_impl_name(ep->net, ep->iface.ifr_name) != ESP_OK ||
        !ep->iface.ifr_name[0])
        return false;
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.if_name = &ep->iface;
    config.server_port = ep->port;
    config.ctrl_port = 32769;
    config.global_user_ctx = ep;
    config.global_user_ctx_free_fn = keep_static;
    config.open_fn = accept_client;
    config.stack_size = 16384;
    config.max_open_sockets = 3;
    config.lru_purge_enable = true;
    config.task_priority = 4;
    config.uri_match_fn = httpd_uri_match_wildcard;
    config.recv_wait_timeout = CONFIG_NH_TIMEOUT;
    config.send_wait_timeout = 20;
    httpd_handle_t hd = NULL;
    if (httpd_start(&hd, &config) != ESP_OK) {
        ESP_LOGE("http", "Interface binding failed");
        return false;
    }
    httpd_uri_t uri = {.uri = "/*", .handler = handler, .method = HTTP_GET, .user_ctx = ep};
    esp_err_t result = httpd_register_uri_handler(hd, &uri);
    uri.method = HTTP_POST;
    if (result != ESP_OK || httpd_register_uri_handler(hd, &uri) != ESP_OK) {
        httpd_stop(hd);
        return false;
    }
    ESP_LOGI("R05", "HTTP STA ready on port 80");
    return true;
}
