#include "device.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "driver/gpio.h"
#include "psa/crypto.h"
#include "provision.h"
char admin_key[25];
static void recovery(void) {
    uint8_t mac[6];
    char id[13], input[96], key[65];
    ESP_ERROR_CHECK(esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP));
    for (int i = 0; i < 6; i++)
        sprintf(id + i * 2, "%02X", mac[i]);
    defaults_for_device(&active, id);
    snprintf(input, sizeof(input), "%s/ADMIN/%s", NH_SEED, id);
    digest(input, strlen(input), key);
    memcpy(admin_key, key, 24);
    // The ID is also the recovery passphrase. Do not send it to the console.
}
void app_main(void) {
    if (psa_crypto_init() != PSA_SUCCESS) {
        ESP_LOGE("NH", "Crypto init failed");
        return;
    }
    recovery();
    if (nvs_flash_init() != ESP_OK)
        ESP_LOGW("NH", "NVS unavailable, no format attempted");
    const gpio_config_t lights = {.pin_bit_mask = (1ULL << GPIO_NUM_1) | (1ULL << GPIO_NUM_2),
                                  .mode = GPIO_MODE_INPUT_OUTPUT};
    ESP_ERROR_CHECK(gpio_config(&lights));
    gpio_set_level(GPIO_NUM_1, 0);
    gpio_set_level(GPIO_NUM_2, 0);
    if (card_init()) {
        bool cold = clean_public && esp_reset_reason() == ESP_RST_POWERON;
        boot_config(cold);
        if (cold) {
            char request[7] = {0};
            size_t len;
            bool full = staged && read_small("1:/SYNC.ALL", request, 6, &len) && len == 6 &&
                        !memcmp(request, "NH-R02", 6);
            merge_jobs((full || (staged && !strcmp(config_status, "applied"))) ? UINT64_MAX : 1024 * 1024);
            if (full)
                f_unlink("1:/SYNC.ALL");
        }
    } else
        ESP_LOGW("NH", "No supported volume, retaining AP");
    install_usb();

    ESP_LOGI("NH", "source=%s stage=%d public_sectors=%lu", source, staged, (unsigned long)capacity());
    start_network();
}
