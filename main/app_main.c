#include "device.h"
#include "driver/gpio.h"
#include "esp_system.h"
#include "nvs_flash.h"
#include "psa/crypto.h"

static atomic_uint last_transfer[2];
void activity(bool wifi) { last_transfer[wifi] = now_ms(); }
static void lights(void *arg) {
    for (;;) {
        uint32_t t = now_ms();
        bool blink = (t / 125) & 1;
        bool disk = !available ? blink : t - last_transfer[0] < 180 ? blink : true;
        bool wifi = !configured()                ? blink
                    : !online()                  ? (t / 500) & 1
                    : t - last_transfer[1] < 180 ? blink
                                                 : true;
#if CONFIG_NH_LED_LOW
        disk = !disk;
        wifi = !wifi;
#endif
        gpio_set_level(CONFIG_NH_STORAGE_LED, disk);
        gpio_set_level(CONFIG_NH_NETWORK_LED, wifi);
        vTaskDelay(pdMS_TO_TICKS(60));
    }
}
void app_main(void) {
    if (psa_crypto_init() != PSA_SUCCESS)
        return;
    if (nvs_flash_init() != ESP_OK)
        ESP_LOGW("R05", "NVS unavailable, no erase attempted");
    const gpio_config_t leds = {.pin_bit_mask =
                                    (1ULL << CONFIG_NH_STORAGE_LED) | (1ULL << CONFIG_NH_NETWORK_LED),
                                .mode = GPIO_MODE_OUTPUT};
    ESP_ERROR_CHECK(gpio_config(&leds));
    exclusive = xSemaphoreCreateMutex();
    if (card_init()) {
        unsigned pending = orphan_count();
        if (pending)
            ESP_LOGW("R05", "Found %u possible interrupted uploads. Inspect via USB.", pending);
    }
    install_usb();
    ESP_LOGI("R05", "MSC ready, card=%d", available);
    xTaskCreate(lights, "lights", 2048, NULL, 1, NULL);
    if (available && exclusive) {
        if (buffers_init())
            start_network();
        else
            ESP_LOGE("R05", "HTTP buffers unavailable, keeping USB only");
    }
}
