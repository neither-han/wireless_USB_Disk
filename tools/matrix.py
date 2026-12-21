"""Stream R02 samples. Host tests pass a loopback server; real runs must specify addresses."""

import argparse, csv, hashlib, http.client, time, urllib.parse, uuid, datetime, json, statistics, re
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
    p.add_argument("--ap", required=True)
    p.add_argument("--sta", required=True)
    p.add_argument("--prefix", default=uuid.uuid4().hex[:8])
    p.add_argument(
        "--part",
        choices=["all", "upload-ap", "upload-sta", "download-ap", "download-sta"],
        default="all",
    )
    p.add_argument("--rounds", type=int, default=3)
    p.add_argument("--timeout", type=int, default=180)
    p.add_argument(
        "--out",
        type=Path,
        default=Path("reports") / datetime.datetime.now().strftime("%Y%m%d-%H%M%S"),
    )
    args = p.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_-]{1,32}", args.prefix) or args.rounds < 1:
        p.error("Use a 1-32 character test prefix and at least one round")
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


def request(addr, method, uri, timeout, path=None):
    u = urllib.parse.urlsplit(addr)
    if (
        u.scheme != "http"
        or u.username
        or u.password
        or u.query
        or u.path not in ("", "/")
    ):
        raise ValueError("Use plain http://IP:port, no credentials")
    conn = http.client.HTTPConnection(u.hostname, u.port, timeout=timeout)
    try:
        if path:
            with path.open("rb") as f:
                conn.request(
                    method,
                    uri,
                    body=f,
                    headers={
                        "Content-Length": str(path.stat().st_size),
                        "Content-Type": "application/octet-stream",
                        "X-NH-Upload": "1",
                    },
                )
        else:
            conn.request(method, uri)
        res = conn.getresponse()
        if res.status not in (200, 201):
            return res.status, 0, "", {}
        if method == "POST":
            j = json.loads(res.read(4096))
            return res.status, j["size"], j["sha256"], j
        h = hashlib.sha256()
        n = 0
        while b := res.read(65536):
            n += len(b)
            h.update(b)
        return res.status, n, h.hexdigest(), {}
    finally:
        conn.close()


def run(a, label="device"):
    rows = samples(a)
    a.out.mkdir(exist_ok=True, parents=True)
    print("Verified all 7 original SHA-256 values. Prefix", a.prefix, flush=True)
    report = a.out / (label + "-" + a.prefix + "-" + a.part + ".csv")
    addresses = {"ap": a.ap, "sta": a.sta}
    fail = 0
    rates = {}
    with report.open("x", encoding="utf-8-sig", newline="") as f:
        w = csv.writer(f)
        w.writerow(
            [
                "mode",
                "side",
                "operation",
                "name",
                "status",
                "bytes",
                "sha256",
                "seconds",
                "MiB/s",
                "result",
                "error",
            ]
        )
        for turn in range(1, a.rounds + 1):
            for row in rows:
                if turn > 1 and not row["filename"].lower().endswith(".mat"):
                    continue
                for origin in addresses:
                    name = f"{a.prefix}-{origin}-{turn}-{row['filename']}"
                    ref = a.out / (name + ".json")
                    for side, op in [
                        (origin, "upload"),
                        ("ap", "download"),
                        ("sta", "download"),
                    ]:
                        if a.part not in ("all", op + "-" + side):
                            continue
                        t = time.monotonic()
                        code = 0
                        n = 0
                        sha = ""
                        err = ""
                        try:
                            if op == "upload":
                                code, n, sha, j = request(
                                    addresses[side],
                                    "POST",
                                    "/upload/" + urllib.parse.quote(name),
                                    a.timeout,
                                    row["path"],
                                )
                                if code == 201:
                                    if j["name"] != name or j["state"] != "queued":
                                        raise ValueError("Name or queue state mismatch")
                                    with ref.open("x", encoding="utf8") as r:
                                        json.dump({"id": j["id"], "name": name}, r)
                            else:
                                j = json.loads(ref.read_text(encoding="utf8"))
                                if j["name"] != name:
                                    raise ValueError("Record mismatch")
                                code, n, sha, _ = request(
                                    addresses[side],
                                    "GET",
                                    "/pending/" + j["id"],
                                    a.timeout,
                                )
                            if (
                                code != (201 if op == "upload" else 200)
                                or n != int(row["bytes"])
                                or sha != row["sha256"]
                            ):
                                raise ValueError("Status, size or hash mismatch")
                        except Exception as e:
                            err = type(e).__name__ + " " + str(e)[:140]
                            fail += 1
                        sec = time.monotonic() - t
                        rate = n / 1048576 / sec
                        if not err and n >= 240000000:
                            rates.setdefault((side, op), []).append(rate)
                        w.writerow(
                            [
                                label,
                                side,
                                op,
                                name,
                                code,
                                n,
                                sha,
                                round(sec, 4),
                                round(rate, 3),
                                "FAIL" if err else "PASS",
                                err,
                            ]
                        )
                        f.flush()
                        if err:
                            print(name, err, flush=True)
    print("Report", report, "failures", fail, flush=True)
    for k, v in rates.items():
        print(
            k, "MAT median/min MiB/s", round(statistics.median(v), 3), round(min(v), 3)
        )
    if fail:
        raise SystemExit(1)


if __name__ == "__main__":
    run(options())
