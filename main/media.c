#include "device.h"
#include "diskio_impl.h"
#include "sdmmc_cmd.h"
#include "driver/sdmmc_host.h"
#include "esp_timer.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "tinyusb.h"
#include "tusb.h"
#include <stdatomic.h>
static sdmmc_card_t card;
static uint64_t blocks_read, read_us;
static atomic_uint usb_write_bytes, writes, max_write;
void transfer_stats(void) {
    bus_lock(false);
    uint64_t bytes = blocks_read * 512, us = read_us;
    bus_unlock();
    ESP_LOGI("R04", "read_bytes=%llu sd_read_us=%llu usb_wr_bytes=%lu writes=%lu peak=%lu",
             (unsigned long long)bytes, (unsigned long long)us, (unsigned long)usb_write_bytes,
             (unsigned long)writes, (unsigned long)max_write);
}

static SemaphoreHandle_t mutex;
static atomic_bool usb_wait;
static bool ejected, installed;
_Atomic uint32_t worst_us;
uint32_t random_id(void) { return esp_random(); }
uint32_t now_ms(void) { return esp_timer_get_time() / 1000; }
void bus_lock(bool usb) {
    if (usb)
        usb_wait = true;
    else
        while (usb_wait)
            vTaskDelay(1);
    xSemaphoreTake(mutex, portMAX_DELAY);
    if (usb)
        usb_wait = false;
}
void bus_unlock(void) { xSemaphoreGive(mutex); }
bool hw_rw(uint32_t lba, void *buf, uint32_t n, bool wr) {
    int64_t start = esp_timer_get_time();
    esp_err_t r = wr ? sdmmc_write_sectors(&card, buf, lba, n) : sdmmc_read_sectors(&card, buf, lba, n);
    uint32_t elapsed = esp_timer_get_time() - start;
    if (!wr && r == ESP_OK) {
        blocks_read += n;
        read_us += elapsed;
    }
    if (wr && elapsed > worst_us)
        worst_us = elapsed;
    return r == ESP_OK;
}
void register_drives(void) {
    static const ff_diskio_impl_t driver = {.init = media_status,
                                            .status = media_status,
                                            .read = media_read,
                                            .write = media_write,
                                            .ioctl = media_ioctl};
    ff_diskio_register(0, &driver);
    ff_diskio_register(1, &driver);
}
bool card_init(void) {
    mutex = xSemaphoreCreateMutex();
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = 4;
    slot.d1 = CONFIG_NH_D1;
    slot.d2 = CONFIG_NH_D2;
    slot.d3 = CONFIG_NH_D3;
#if CONFIG_NH_SD_FAST
    host.max_freq_khz = SDMMC_FREQ_HIGHSPEED;
#endif
    slot.clk = CONFIG_NH_CLK;
    slot.cmd = CONFIG_NH_CMD;
    slot.d0 = CONFIG_NH_D0;
    if (!mutex || host.init() != ESP_OK || sdmmc_host_init_slot(host.slot, &slot) != ESP_OK)
        return false;
    esp_err_t err = sdmmc_card_init(&host, &card);
    if (err != ESP_OK && host.max_freq_khz > SDMMC_FREQ_DEFAULT) {
        host.max_freq_khz = SDMMC_FREQ_DEFAULT;
        err = sdmmc_card_init(&host, &card);
    }
    if (err != ESP_OK || card.csd.sector_size != 512)
        return false;
    ESP_LOGI("R04", "SDMMC width=%d clock=%d kHz", sdmmc_host_get_slot_width(host.slot), card.real_freq_khz);
    return disk_start(card.csd.capacity);
}
void install_usb(void) {
    give_to_usb();
    static char serial[13];
    static const char *strings[] = {"\x09\x04", "NH", "Wireless Disk", serial, "SD Storage"};
    uint8_t mac[6];
    if (esp_read_mac(mac, ESP_MAC_WIFI_STA) != ESP_OK)
        return;
    for (int i = 0; i < 6; i++)
        sprintf(serial + 2 * i, "%02X", mac[i]);
    const tinyusb_config_t cfg = {.string_descriptor = strings, .string_descriptor_count = 5};
    installed = tinyusb_driver_install(&cfg) == ESP_OK;
    if (!installed)
        ESP_LOGE("MSC", "USB init failed");
}
bool usb_attached(void) { return installed && tud_mounted(); }
void tud_mount_cb(void) { ejected = false; }
void tud_msc_inquiry_cb(uint8_t lun, uint8_t vendor[8], uint8_t product[16], uint8_t rev[4]) {
    memcpy(vendor, "NH      ", 8);
    memcpy(product, "Wireless Disk   ", 16);
    memcpy(rev, "0400", 4);
}
bool tud_msc_test_unit_ready_cb(uint8_t lun) {
    if (lun || ejected || !capacity()) {
        tud_msc_set_sense(lun, SCSI_SENSE_NOT_READY, 0x3a, 0);
        return false;
    }
    return true;
}
void tud_msc_capacity_cb(uint8_t lun, uint32_t *blocks, uint16_t *size) {
    *blocks = lun ? 0 : capacity();
    *size = 512;
}
bool tud_msc_is_writable_cb(uint8_t lun) { return !lun && !ejected && capacity(); }
static bool flush(uint8_t lun) {
    if (lun || !capacity())
        return false;
    bus_lock(true);
    bool ok = sdmmc_get_status(&card) == ESP_OK;
    bus_unlock();
    if (!ok)
        tud_msc_set_sense(lun, SCSI_SENSE_MEDIUM_ERROR, 0x0c, 0);
    return ok;
}
bool tud_msc_start_stop_cb(uint8_t lun, uint8_t power, bool start, bool load_eject) {
    if (!flush(lun))
        return false;
    if (load_eject)
        ejected = !start;
    return true;
}
static int32_t transfer(uint8_t lun, uint32_t lba, uint32_t off, void *buf, uint32_t n, bool wr) {
    if (!tud_msc_test_unit_ready_cb(lun))
        return -1;
    if (wr) {
        writes++;
        usb_write_bytes += n;
        if (n > max_write)
            max_write = n;
    }
    activity(false);
    if (usb_blocks(lba, off, buf, n, wr))
        return n;
    tud_msc_set_sense(lun, SCSI_SENSE_MEDIUM_ERROR, wr ? 0x0c : 0x11, 0);
    return -1;
}
int32_t tud_msc_read10_cb(uint8_t lun, uint32_t lba, uint32_t off, void *buf, uint32_t n) {
    return transfer(lun, lba, off, buf, n, false);
}
int32_t tud_msc_write10_cb(uint8_t lun, uint32_t lba, uint32_t off, uint8_t *buf, uint32_t n) {
    return transfer(lun, lba, off, buf, n, true);
}
int32_t tud_msc_scsi_cb(uint8_t lun, const uint8_t cmd[16], void *buf, uint16_t n) {
    if (cmd[0] == 0x35)
        return flush(lun) ? 0 : -1;
    if (cmd[0] == 0x1e && !lun)
        return 0;
    tud_msc_set_sense(lun, SCSI_SENSE_ILLEGAL_REQUEST, 0x20, 0);
    return -1;
}
