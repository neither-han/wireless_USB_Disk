"""R04 reference files and integrity baselines. No device writes."""

import argparse, csv, hashlib, datetime
from pathlib import Path


def options():
    p = argparse.ArgumentParser()
    p.add_argument(
        "--source",
        type=Path,
        default=Path(r"E:\Project\ESP32_wireless_usb\软件相关\参考传输文件"),
    )
    p.add_argument(
        "--handoff",
        type=Path,
        default=Path(r"E:\OpenAI\Project\NH-Wireless_usb_disk\Web_R02"),
    )
    p.add_argument("--rounds", type=int, default=3)
    p.add_argument(
        "--out",
        type=Path,
        default=Path("reports") / datetime.datetime.now().strftime("%Y%m%d-%H%M%S"),
    )
    args = p.parse_args()
    if args.rounds < 1:
        p.error("Use at least one round")
    return args


def samples(a):
    with (a.handoff / "NH_SHA256_R01.csv").open(encoding="utf-8-sig") as f:
        rows = list(csv.DictReader(f))
    if len(rows) != 7:
        raise ValueError("Invalid baseline count")
    for r in rows:
        p = (a.source if r["source"] == "reference" else a.handoff) / r["filename"]
        with p.open("rb") as fp:
            sha = hashlib.file_digest(fp, "sha256").hexdigest()
        if p.stat().st_size != int(r["bytes"]) or sha != r["sha256"]:
            raise ValueError("Baseline changed: " + p.name)
        r["path"] = p
    return rows


if __name__ == "__main__":
    print("Verified reference samples:", len(samples(options())))
