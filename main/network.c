#include "device.h"
#include "esp_wifi.h"
#include "driver/gpio.h"
#include "freertos/event_groups.h"
#include "esp_event.h"
#include "esp_timer.h"
#include "lwip/inet.h"
#include "lwip/opt.h"
#include <stdatomic.h>
#if IP_FORWARD || LWIP_IPV6 || LWIP_IPV6_FORWARD || defined(CONFIG_LWIP_IPV4_NAPT)
#error NH requires isolated IPv4-only networks with no forwarding or NAPT
#endif
Endpoint endpoints[2] = {{.ap = true, .port = 80}, {.port = 8080}};
enum { OFF, CONNECTING, ONLINE, OVERLAP, INVALID };
static atomic_int state;
static esp_timer_handle_t retry;
static EventGroupHandle_t started;
static atomic_uint wait_sec = 1;
const char *station_state(void) {
    static const char *s[] = {"off", "connecting", "online", "overlap", "invalid"};
    return s[atomic_load(&state)];
}
bool get_address(Endpoint *side, char *dst) {
    esp_netif_ip_info_t info;
    if (!side->net || (!side->ap && state != ONLINE) || esp_netif_get_ip_info(side->net, &info) != ESP_OK ||
        !info.ip.addr)
        return false;
    if (!side->ap && overlaps(ntohl(info.ip.addr), ntohl(info.netmask.addr), &active))
        return false;
    snprintf(dst, 16, IPSTR, IP2STR(&info.ip));
    return true;
}
static void schedule(void) {
    if (state != CONNECTING)
        return;
    esp_timer_start_once(retry, wait_sec * 1000000ULL);
    if (wait_sec < 32)
        wait_sec *= 2;
}
static void reconnect(void *arg) {
    if (state == CONNECTING && esp_wifi_connect() != ESP_OK)
        schedule();
}
static void events(void *arg, esp_event_base_t base, int32_t id, void *data) {
    if (base == WIFI_EVENT) {
        if (id == WIFI_EVENT_AP_START) {
            gpio_set_level(GPIO_NUM_1, 1);
            xEventGroupSetBits(started, 1);
        }
        if (id == WIFI_EVENT_AP_STOP)
            gpio_set_level(GPIO_NUM_1, 0);
        if (id == WIFI_EVENT_STA_STOP || id == WIFI_EVENT_STA_DISCONNECTED)
            gpio_set_level(GPIO_NUM_2, 0);
        if (id == WIFI_EVENT_STA_START)
            xEventGroupSetBits(started, 2);
        if (id == WIFI_EVENT_STA_START && *active.sta && state != OVERLAP && state != INVALID) {
            state = CONNECTING;
            reconnect(NULL);
        } else if (id == WIFI_EVENT_STA_DISCONNECTED && state != OVERLAP && state != INVALID && *active.sta) {
            state = CONNECTING;
            schedule();
        } else if (id == WIFI_EVENT_STA_CONNECTED) {
            ESP_LOGI("net", "STA associated, channel %d", ((wifi_event_sta_connected_t *)data)->channel);
        }
    } else if (id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = data;
        if (event->esp_netif != endpoints[1].net)
            return;
        esp_netif_ip_info_t ip = event->ip_info;
        esp_timer_stop(retry);
        if (overlaps(ntohl(ip.ip.addr), ntohl(ip.netmask.addr), &active)) {
            state = OVERLAP;
            gpio_set_level(GPIO_NUM_2, 0);
            esp_wifi_disconnect();
            esp_netif_dhcpc_stop(endpoints[1].net);
            esp_netif_ip_info_t zero = {0};
            esp_netif_set_ip_info(endpoints[1].net, &zero);
            ESP_LOGW("net", "STA subnet rejected");
            return;
        }
        wait_sec = 1;
        state = ONLINE;
        gpio_set_level(GPIO_NUM_2, 1);
        ESP_LOGI("net", "STA " IPSTR ":8080", IP2STR(&ip.ip));
    } else if (id == IP_EVENT_STA_LOST_IP && state == ONLINE) {
        gpio_set_level(GPIO_NUM_2, 0);
        state = CONNECTING;
        esp_wifi_disconnect();
        schedule();
    }
}
static bool set_ip(esp_netif_t *net, bool ap) {
    esp_err_t err = ap ? esp_netif_dhcps_stop(net) : esp_netif_dhcpc_stop(net);
    if (err != ESP_OK && err != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED)
        return false;
    esp_netif_ip_info_t info = {0};
    info.ip.addr = inet_addr(ap ? active.ip : active.addr);
    info.netmask.addr = inet_addr(ap ? active.mask : active.netmask);
    info.gw.addr = inet_addr(ap ? active.ip : active.gw);
    // IDF 6.1 dhcps computes its default lease range from the new server address and mask.
    return esp_netif_set_ip_info(net, &info) == ESP_OK && (!ap || esp_netif_dhcps_start(net) == ESP_OK);
}
void start_network(void) {
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    endpoints[0].net = esp_netif_create_default_wifi_ap();
    endpoints[1].net = esp_netif_create_default_wifi_sta();
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    init.nvs_enable = 0;
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    esp_timer_create_args_t timer = {.callback = reconnect, .name = "sta-retry"};
    ESP_ERROR_CHECK(esp_timer_create(&timer, &retry));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, events, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, events, NULL));
    if (!set_ip(endpoints[0].net, true)) {
        ESP_LOGE("net", "AP address failure");
        return;
    }
    wifi_config_t a = {0};
    a.ap.ssid_len = strlen(active.ap);
    memcpy(a.ap.ssid, active.ap, a.ap.ssid_len);
    memcpy(a.ap.password, active.key, strlen(active.key));
    a.ap.max_connection = 4;
    a.ap.channel = 1;
    a.ap.authmode = *active.key ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &a));
    if (*active.sta) {
        wifi_config_t s = {0};
        memcpy(s.sta.ssid, active.sta, strlen(active.sta));
        memcpy(s.sta.password, active.pass, strlen(active.pass));
        s.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
        if ((!strcmp(active.mode, "static") && !set_ip(endpoints[1].net, false)) ||
            esp_wifi_set_config(WIFI_IF_STA, &s) != ESP_OK) {
            ESP_LOGW("net", "STA configuration failed");
            state = INVALID;
        }
    }
    started = xEventGroupCreate();
    if (!started)
        return;
    ESP_ERROR_CHECK(esp_wifi_start());
    esp_wifi_set_ps(WIFI_PS_NONE);

    // The default event handlers add each interface to lwIP on WIFI_EVENT_*_START.
    EventBits_t bits = xEventGroupWaitBits(started, 3, pdFALSE, pdTRUE, pdMS_TO_TICKS(5000));
    ESP_LOGI("nh-state", "AP %s, STA configured=%d, LED1=%d LED2=%d", *active.key ? "WPA2" : "open",
             !!*active.sta, gpio_get_level(GPIO_NUM_1), gpio_get_level(GPIO_NUM_2));
    if (bits & 1)
        serve(&endpoints[0]);
    if (bits & 2)
        serve(&endpoints[1]);
}
