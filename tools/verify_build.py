"""Check R04 build artifacts without reading, erasing or programming a device."""

import hashlib, json, subprocess, sys, struct
from pathlib import Path

dest = Path(sys.argv[1] if len(sys.argv) > 1 else "build-r04")
cfg = json.loads((dest / "config/sdkconfig.json").read_text())
assert cfg["IDF_TARGET"] == "esp32s3" and cfg["ESPTOOLPY_FLASHSIZE"] == "8MB"
assert cfg["TINYUSB_MSC_ENABLED"] and cfg["ESP_CONSOLE_SECONDARY_NONE"]
assert not any(
    cfg.get(k)
    for k in [
        "SPIRAM",
        "LWIP_IPV6",
        "LWIP_IP_FORWARD",
        "LWIP_IPV4_NAPT",
        "ESP_WIFI_NVS_ENABLED",
    ]
)
pins = {k: cfg["NH_" + k] for k in ["CLK", "CMD", "D0", "D1", "D2", "D3"]}
assert list(pins.values()) == [36, 35, 37, 38, 33, 34]
table = (dest / "partition_table/partition-table.bin").read_bytes()
assert struct.unpack_from("<HBBII", table, 64) == (0x50AA, 0, 0, 0x10000, 0x1A9000)
assert struct.unpack_from("<HBBII", table, 96) == (0x50AA, 1, 129, 0x1B9000, 0x177000)
names = subprocess.check_output(
    ["xtensa-esp32s3-elf-nm", str(dest / "wireless_USB.elf")], text=True
)
for name in [
    "tud_msc_read10_cb",
    "tud_msc_write10_cb",
    "tud_msc_capacity_cb",
    "tud_msc_scsi_cb",
    "remove_file",
    "apply_deletes",
]:
    assert " T " + name + "\n" in names, name
for name in [
    "f_mkfs",
    "f_fdisk",
    "nvs_flash_erase",
    "sdmmc_erase_sectors",
    "tud_disconnect",
    "queue_config",
    "esp_netif_create_default_wifi_ap",
]:
    assert " T " + name + "\n" not in names, name
image = (dest / "wireless_USB.bin").read_bytes()
assert (
    len(image) < 0x1A9000
    and b"R04" in image
    and b"/api/network" not in image
    and b"/settings" not in image
)
data = "\n".join(
    [
        "R04 ESP32-S3 8MB STA only, PSRAM and forwarding disabled",
        str(pins),
        "Application size " + str(len(image)),
        "SHA256 " + hashlib.sha256(image).hexdigest(),
        *(
            k + " = " + str(cfg.get(k, False))
            for k in [
                "ESP_DEFAULT_CPU_FREQ_MHZ",
                "TINYUSB_MSC_BUFSIZE",
                "LWIP_TCP_SND_BUF_DEFAULT",
                "LWIP_TCP_WND_DEFAULT",
                "ESP_WIFI_DYNAMIC_TX_BUFFER_NUM",
                "NH_SD_FAST",
                "NH_PIPELINE",
                "NH_CHUNK_KB",
            ]
        ),
    ]
)
print(data)
report = Path("reports/R04")
report.mkdir(exist_ok=True, parents=True)
(report / (dest.name + ".txt")).write_text(data + "\n", encoding="utf8")
