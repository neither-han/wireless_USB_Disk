#pragma once
#include "nh.h"
#include "esp_netif.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
typedef struct {
    bool ap;
    esp_netif_t *net;
    struct ifreq iface;
    uint16_t port;
} Endpoint;
extern Endpoint endpoints[2];
extern char admin_key[25];
extern _Atomic uint32_t worst_us;
bool card_init(void);
void install_usb(void);
bool usb_attached(void);
void start_network(void);
bool get_address(Endpoint *side, char *dst);
void serve(Endpoint *side);
const char *station_state(void);
