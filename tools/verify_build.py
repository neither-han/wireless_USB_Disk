"""Check all configured local build directories. No flashing."""

from pathlib import Path
import hashlib, json, os, subprocess, sys, re

idf = Path(os.environ["IDF_PATH"])
root = Path(__file__).resolve().parents[1]
os.chdir(root)
(root / "reports/R03").mkdir(parents=True, exist_ok=True)
for name, flash in [("build", "4MB"), ("build-n16", "16MB"), ("build-mini", "8MB")]:
    dest = Path(name)
    print("Building", name, flush=True)
    with (dest / "verify.log").open("wb") as log:
        subprocess.run(
            [
                sys.executable,
                str(idf / "tools/idf.py"),
                "-B",
                name,
                "build",
                "size",
                "size-components",
            ],
            stdout=log,
            stderr=subprocess.STDOUT,
            check=True,
        )
    report = (dest / "verify.log").read_text(encoding="utf8", errors="replace")
    config = json.loads((dest / "config/sdkconfig.json").read_text())
    assert config["IDF_TARGET"] == "esp32s3" and config["ESPTOOLPY_FLASHSIZE"] == flash
    assert config["ESP_CONSOLE_SECONDARY_NONE"] and config["TINYUSB_MSC_ENABLED"]
    assert not any(
        config.get(k)
        for k in ["SPIRAM", "LWIP_IPV6", "LWIP_IP_FORWARD", "LWIP_IPV4_NAPT"]
    )
    names = subprocess.check_output(
        ["xtensa-esp32s3-elf-nm", str(dest / "wireless_USB.elf")], text=True
    )
    for fn in [
        "tud_msc_read10_cb",
        "tud_msc_write10_cb",
        "tud_msc_capacity_cb",
        "tud_msc_scsi_cb",
    ]:
        assert " T " + fn + "\n" in names
    for fn in [
        "f_mkfs",
        "f_fdisk",
        "nvs_flash_erase",
        "sdmmc_erase_sectors",
        "tud_disconnect",
    ]:
        assert " T " + fn + "\n" not in names, fn
    binary = (dest / "wireless_USB.bin").read_bytes()
    lines = list(
        dict.fromkeys(
            (
                "DIRAM used / percent / remaining / total = "
                + " / ".join(re.findall(r"[0-9]+(?:\.[0-9]+)?", line))
                if "DIRAM " in line
                else line.strip()
            )
            for line in report.splitlines()
            if re.match(
                r"^(wireless_USB.bin binary size|Bootloader binary size|Total image size)",
                line,
            )
            or "DIRAM " in line
        )
    )[:4]
    print(name, flash, len(binary), hashlib.sha256(binary).hexdigest(), flush=True)
    print("\n".join(lines), flush=True)
    (root / "reports" / "R03" / (name + ".txt")).write_text(
        "\n".join(
            [
                "ESP-IDF 6.1.1 ESP32-S3 " + flash + " PSRAM disabled",
                "IPv4 only, forwarding disabled, MSC callbacks linked",
                "SHA256 " + hashlib.sha256(binary).hexdigest(),
                *lines,
            ]
        )
        + "\n",
        encoding="utf8",
    )
