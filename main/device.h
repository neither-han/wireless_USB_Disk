#pragma once
#include "nh.h"
#include "esp_netif.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
typedef struct {
    esp_netif_t *net;
    struct ifreq iface;
    uint16_t port;
} Endpoint;
extern _Atomic uint32_t worst_us;
extern SemaphoreHandle_t exclusive;
bool card_init(void);
void install_usb(void);
bool usb_attached(void);
void start_network(void);
bool get_address(Endpoint *side, char *dst);
bool serve(Endpoint *side);
void transfer_stats(void);
void activity(bool wifi);
bool online(void);
bool configured(void);
