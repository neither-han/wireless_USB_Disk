#include "device.h"
#include "esp_system.h"
#include "nvs_flash.h"
#include "driver/gpio.h"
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
        gpio_set_level(GPIO_NUM_1, disk);
        gpio_set_level(GPIO_NUM_2, wifi);
        vTaskDelay(pdMS_TO_TICKS(60));
    }
}
void app_main(void) {
    if (psa_crypto_init() != PSA_SUCCESS)
        return;
    if (nvs_flash_init() != ESP_OK)
        ESP_LOGW("R04", "NVS unavailable, no erase attempted");
    const gpio_config_t leds = {.pin_bit_mask = (1ULL << 1) | (1ULL << 2), .mode = GPIO_MODE_OUTPUT};
    ESP_ERROR_CHECK(gpio_config(&leds));
    exclusive = xSemaphoreCreateMutex();
    if (card_init()) {
        // Commit only before USB is exposed, after a real power-on and clean shutdown.
        if (staged && clean_public && esp_reset_reason() == ESP_RST_POWERON) {
            apply_deletes();
            merge_jobs(UINT64_MAX);
        }
    }
    install_usb();
    ESP_LOGI("R04", "stage=%d clean=%d sectors=%lu", staged, clean_public, (unsigned long)capacity());
    xTaskCreate(lights, "lights", 2048, NULL, 1, NULL);
    if (available && exclusive)
        start_network();
}
