"""Check R05 build artifacts without reading, erasing or programming a device."""

import hashlib, json, subprocess, sys, struct
from pathlib import Path

dest = Path(sys.argv[1] if len(sys.argv) > 1 else "build")
cfg = json.loads((dest / "config/sdkconfig.json").read_text())
assert cfg["IDF_TARGET"] == "esp32s3" and cfg["ESPTOOLPY_FLASHSIZE"] == "8MB"
assert cfg["TINYUSB_MSC_ENABLED"] and cfg["ESP_CONSOLE_SECONDARY_NONE"]
assert not any(
    cfg.get(k)
    for k in [

        "LWIP_IPV6",
        "LWIP_IP_FORWARD",
        "LWIP_IPV4_NAPT",
        "ESP_WIFI_NVS_ENABLED",
    ]
)
pins = {k: cfg["NH_" + k] for k in ["CLK", "CMD", "D0", "D1", "D2", "D3"]}
outputs = list(pins.values())[:6 if cfg.get("NH_FOUR_BIT") else 3] + [cfg["NH_STORAGE_LED"],cfg["NH_NETWORK_LED"]]
assert len(set(outputs)) == len(outputs), "Duplicate GPIO"
assert not set(outputs).intersection({19,20,22,23,24,25,26,27,28,29,30,31,32,46}), "Reserved or invalid GPIO"
assert not (cfg.get("SPIRAM_MODE_OCT") and set(outputs).intersection(range(33,38)))
assert cfg["TINYUSB_MSC_BUFSIZE"] % 512 == 0
assert not cfg.get("NH_USE_PSRAM") or cfg.get("SPIRAM")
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
    "take_volume", "pause_usb", "resume_usb", "nh_msc_between_commands",
]:
    assert " T " + name + "\n" in names, name
for name in [
    "f_mkfs",
    "f_fdisk",
    "nvs_flash_erase",
    "sdmmc_erase_sectors",
    "merge_jobs", "apply_deletes",
    "queue_config",
    "esp_netif_create_default_wifi_ap",
]:
    assert " T " + name + "\n" not in names, name
image = (dest / "wireless_USB.bin").read_bytes()
assert (
    len(image) < 0x1A9000
    and b"R05" in image
    and b"/api/network" not in image
    and b"/settings" not in image
)
import re
sizes = subprocess.check_output(["xtensa-esp32s3-elf-nm","-S",str(dest/"wireless_USB.elf")],text=True)
m = re.search(r"\b([0-9a-f]+) [bd] _mscd_epbuf$", sizes, re.M)
assert m and int(m[1],16) == cfg["TINYUSB_MSC_BUFSIZE"] * (2 if cfg.get("NH_DOUBLE") else 1)
assert "开始上传".encode() in image and b"transfer/begin" in image
print("R05",pins,"PSRAM buffers",bool(cfg.get("NH_USE_PSRAM")),"MSC DMA bytes",int(m[1],16))
print("application",len(image),"bytes, SHA256",hashlib.sha256(image).hexdigest())
