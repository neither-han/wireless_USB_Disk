#include "device.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "psa/crypto.h"
#include "provision.h"
char admin_key[25];
static void recovery(void) {
    uint8_t mac[6];
    char id[13], input[96], key[65];
    ESP_ERROR_CHECK(esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP));
    for (int i = 0; i < 6; i++)
        sprintf(id + i * 2, "%02X", mac[i]);
    snprintf(active.ap, sizeof(active.ap), "NH-%s", id);
    strcpy(active.ip, "192.168.4.1");
    strcpy(active.mask, "255.255.255.0");
    strcpy(active.mode, "dhcp");
    snprintf(input, sizeof(input), "%s/AP/%s", NH_SEED, id);
    digest(input, strlen(input), key);
    memcpy(active.key, key, 16);
    snprintf(input, sizeof(input), "%s/ADMIN/%s", NH_SEED, id);
    digest(input, strlen(input), key);
    memcpy(admin_key, key, 24);
    ESP_LOGI("NH", "Provisioning ID %s", id);
}
void app_main(void) {
    if (psa_crypto_init() != PSA_SUCCESS) {
        ESP_LOGE("NH", "Crypto init failed");
        return;
    }
    recovery();
    nvs_handle_t h = 0;
    if (nvs_flash_init() == ESP_OK && nvs_open("nh_r02", NVS_READWRITE, &h) == ESP_OK) {
        Network saved;
        size_t len = sizeof(saved);
        if (nvs_get_blob(h, "last", &saved, &len) == ESP_OK && len == sizeof(saved) && terminated(&saved) &&
            validate(&saved)) {
            active = saved;
            source = "NVS";
        }
    }
    if (card_init()) {
        bool cold = clean_public && esp_reset_reason() == ESP_RST_POWERON;
        boot_config(cold);
        if (cold) {
            char request[7] = {0};
            size_t len;
            bool full = staged && read_small("1:/SYNC.ALL", request, 6, &len) && len == 6 &&
                        !memcmp(request, "NH-R02", 6);
            merge_jobs(full ? UINT64_MAX : 1024 * 1024);
            if (full)
                f_unlink("1:/SYNC.ALL");
        }
    } else
        ESP_LOGW("NH", "No supported volume, retaining AP");
    install_usb();
    if (h) {
        if (!strcmp(source, "SD") || !strcmp(source, "backup")) {
            if (nvs_set_blob(h, "last", &active, sizeof(active)) != ESP_OK || nvs_commit(h) != ESP_OK)
                ESP_LOGW("NH", "NVS save failed");
        }
        nvs_close(h);
    }
    ESP_LOGI("NH", "source=%s stage=%d public_sectors=%lu", source, staged, (unsigned long)capacity());
    start_network();
}
