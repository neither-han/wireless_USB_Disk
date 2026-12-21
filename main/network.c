#include "device.h"
#include "esp_event.h"
#include "esp_wifi.h"
#include "lwip/inet.h"
#include "lwip/opt.h"
#if IP_FORWARD || LWIP_IPV6 || LWIP_IPV6_FORWARD || defined(CONFIG_LWIP_IPV4_NAPT)
#error R05 requires isolated IPv4-only networks
#endif

static Endpoint station = {.port = 80};
static atomic_bool connected, ready, joining;
static Network active;
bool online(void) { return connected; }
bool configured(void) { return ready; }
bool get_address(Endpoint *side, char *dst) {
    esp_netif_ip_info_t info;
    if (!connected || !side->net || esp_netif_get_ip_info(side->net, &info) != ESP_OK || !info.ip.addr)
        return false;
    snprintf(dst, 16, IPSTR, IP2STR(&info.ip));
    return true;
}
static void events(void *arg, esp_event_base_t base, int32_t id, void *data) {
    if (base == WIFI_EVENT) {
        if (id == WIFI_EVENT_STA_DISCONNECTED || id == WIFI_EVENT_STA_STOP) {
            connected = false;
            joining = false;
        }
    } else if (id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *ev = data;
        if (ev->esp_netif != station.net || !ready)
            return;
        connected = true;
        joining = false;
        ESP_LOGI("R05", "STA " IPSTR ":80", IP2STR(&ev->ip_info.ip));
    } else if (id == IP_EVENT_STA_LOST_IP) {
        connected = false;
        joining = false;
        esp_wifi_disconnect();
    }
}
static bool configure(const Network *cfg) {
    ready = false;
    connected = false;
    joining = false;
    if (active.sta[0]) {
        esp_wifi_stop();
        memset(&active, 0, sizeof(active));
    }
    esp_err_t r = esp_netif_dhcpc_stop(station.net);
    if (r != ESP_OK && r != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED)
        return false;
    esp_netif_ip_info_t ip = {0};
    bool dhcp = !strcmp(cfg->mode, "dhcp");
    if (!dhcp) {
        ip.ip.addr = inet_addr(cfg->addr);
        ip.netmask.addr = inet_addr(cfg->netmask);
        ip.gw.addr = inet_addr(cfg->gw);
    }
    if (esp_netif_set_ip_info(station.net, &ip) != ESP_OK)
        return false;
    if (dhcp) {
        r = esp_netif_dhcpc_start(station.net);
        if (r != ESP_OK && r != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STARTED)
            return false;
    }
    wifi_config_t s = {0};
    memcpy(s.sta.ssid, cfg->sta, strlen(cfg->sta));
    memcpy(s.sta.password, cfg->pass, strlen(cfg->pass));
    s.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    if (esp_wifi_set_config(WIFI_IF_STA, &s) != ESP_OK || esp_wifi_start() != ESP_OK)
        return false;
    esp_wifi_set_ps(WIFI_PS_NONE);
    active = *cfg;
    ready = true;
    return true;
}
void start_network(void) {
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    station.net = esp_netif_create_default_wifi_sta();
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    init.nvs_enable = 0;
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, events, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, events, NULL));

    unsigned checked = 0, candidate_epoch = 0;
    Network candidate = {0};
    bool listening = false;
    uint32_t retry = 0, delay = 1000;
    for (;;) {
        if (xSemaphoreTake(exclusive, 0) == pdTRUE) {
            expire_transfer();
            xSemaphoreGive(exclusive);
        }
        unsigned epoch = usb_version();
        if (available && epoch != checked && !(epoch & 1) && (!checked || usb_quiet()) &&
            xSemaphoreTake(exclusive, 0) == pdTRUE) {
            if (transfer_active()) {
                xSemaphoreGive(exclusive);
                vTaskDelay(pdMS_TO_TICKS(250));
                continue;
            }
            Network cfg;
            if (!read_network(&cfg) || epoch != usb_version()) {
                candidate_epoch = 0;
            } else if (candidate_epoch != epoch || memcmp(&candidate, &cfg, sizeof(cfg))) {
                candidate = cfg;
                candidate_epoch = epoch;
            } else if (!memcmp(&active.sta, &cfg.sta, sizeof(cfg) - offsetof(Network, sta)) ||
                       configure(&cfg)) {
                checked = epoch;
                delay = 1000;
                retry = now_ms();
                ESP_LOGI("R05", "STA configuration verified");
            }
            xSemaphoreGive(exclusive);
        }
        uint32_t now = now_ms();
        if (connected) {
            if (!listening)
                listening = serve(&station);
            delay = 1000;
            retry = now;
        } else if (ready && (int32_t)(now - retry) >= 0) {
            if (joining)
                esp_wifi_disconnect();
            joining = esp_wifi_connect() == ESP_OK;
            retry = now + (joining ? 15000 : delay);
            if (delay < 32000)
                delay *= 2;
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
