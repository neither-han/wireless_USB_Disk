"""R04 board acceptance for a dedicated, authorized test directory on the PC.
Only creates random names. Delete requests require an earlier receipt, exact
name, length and SHA-256 match on this device. Never accepts deletion paths.
"""

import argparse, csv, hashlib, http.client, json, time, sys, re, secrets, ipaddress
from pathlib import Path
from urllib.parse import quote, urlsplit

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from matrix import samples

p = argparse.ArgumentParser()
p.add_argument("url")
p.add_argument("phase", choices=["upload", "check", "remove", "gone"])
p.add_argument("--source", type=Path, required=True)
p.add_argument("--handoff", type=Path, required=True)
p.add_argument("--out", type=Path, required=True)
p.add_argument("--write-test-only", action="store_true")
p.add_argument("--small", action="store_true")
a = p.parse_args()
u = urlsplit(a.url)
if (
    u.scheme != "http"
    or not u.hostname
    or not ipaddress.IPv4Address(u.hostname).is_private
    or a.url != "http://" + u.hostname
    or not __debug__
):
    p.error(
        "Use http://<local STA IPv4> without credentials, port or slash; enable assertions"
    )
if a.phase in ("upload", "remove") and not a.write_test_only:
    p.error("An authorized test card and --write-test-only are required")
a.out.mkdir(parents=True, exist_ok=True)
manifest = a.out / "receipts.json"
if a.phase == "upload" and not manifest.exists():
    with manifest.open("x") as f:
        json.dump(
            dict(prefix="NH04_" + secrets.token_hex(5), ip=u.hostname, jobs={}), f
        )
m = json.loads(manifest.read_text())
assert m["ip"] == u.hostname and re.fullmatch("NH04_[0-9a-f]{10}", m["prefix"])
refs = sorted(
    [
        s
        for s in samples(a)
        if "_C3_" not in s["filename"] and (not a.small or int(s["bytes"]) < 1000000)
    ],
    key=lambda row: int(row["bytes"]),
)
records = a.out / "transfers.csv"
if not records.exists():
    with records.open("x", newline="") as f:
        csv.writer(f).writerow(
            ["operation", "type", "bytes", "sha256", "seconds", "MiB/s", "result"]
        )


def exchange(path, method="GET", headers=None, body=None, stream=False, expected=200):
    conn = http.client.HTTPConnection(u.hostname, timeout=600)
    try:
        conn.request(method, path, headers=headers or {}, body=body)
        r = conn.getresponse()
        if r.status != expected:
            raise RuntimeError(f"Expected HTTP {expected}, got {r.status}")
        if stream:
            assert "attachment" in r.getheader("Content-Disposition", "")
            h = hashlib.sha256()
            n = 0
            while block := r.read(65536):
                n += len(block)
                h.update(block)
                if n % (64 * 1048576) == 0:
                    print("received", n, flush=True)
            return n, h.hexdigest()
        return r.read()
    finally:
        conn.close()


def listing():
    for _ in range(6):
        data = json.loads(exchange("/api/files"))
        assert (
            data["card"] and data["stage"] and data["usb"] and data["ip"] == u.hostname
        )
        assert not any(
            i["name"].upper().startswith(("NHSTAG", "WIFI.TXT", "NHCFG"))
            for i in data["files"]
        )
        if all(i["state"] != "busy" for i in data["files"]):
            return data
        time.sleep(2)
    raise RuntimeError("USB busy")


def save():
    tmp = manifest.with_suffix(".new")
    tmp.write_text(json.dumps(m, indent=2))
    tmp.replace(manifest)


def record(op, start, n, h, ref):
    elapsed = time.monotonic() - start
    assert n == int(ref["bytes"]) and h == ref["sha256"]
    row = [
        op,
        ref["path"].suffix,
        n,
        h,
        round(elapsed, 3),
        round(n / elapsed / 1048576, 3),
        "PASS",
    ]
    print(
        op,
        ref["path"].suffix,
        n,
        "SHA256 OK",
        row[-3],
        "s",
        row[-2],
        "MiB/s",
        flush=True,
    )
    with records.open("a", newline="") as f:
        csv.writer(f).writerow(row)


assert b"R04" in exchange("/")
for ref in refs:
    key = ref["path"].suffix
    name = m["prefix"] + key
    job = m["jobs"].get(key)
    ls = listing()
    matches = [f for f in ls["files"] if f["name"] == name]
    headers = {
        "Origin": a.url,
        "X-NH-Token": ls["token"],
        "X-NH-Version": str(ls["epoch"]),
        "X-NH-Confirm": "delete",
    }
    if a.phase == "upload":
        if not job:
            assert not matches
            n = int(ref["bytes"])
            headers.update(
                {
                    "X-NH-Upload": "1",
                    "Content-Type": "application/octet-stream",
                    "Content-Length": str(n),
                }
            )
            start = time.monotonic()
            with ref["path"].open("rb") as f:
                job = json.loads(
                    exchange("/upload/" + quote(name), "POST", headers, f, expected=201)
                )
            assert (
                job["name"] == name
                and job["state"] == "queued"
                and re.fullmatch("[A-F0-9]{8}", job["id"])
            )
            record("upload", start, job["size"], job["sha256"], ref)
            m["jobs"][key] = job
            save()
        start = time.monotonic()
        n, h = exchange("/pending/" + job["id"], stream=True)
        record("pending", start, n, h, ref)
        continue
    assert (
        job
        and job["name"] == name
        and job["sha256"] == ref["sha256"]
        and job["size"] == int(ref["bytes"])
    )
    if a.phase == "gone":
        assert not matches and job.get("deleting")
        print("PASS removed", key)
        continue
    assert (
        len(matches) == 1 and not matches[0]["id"] and matches[0]["size"] == job["size"]
    )
    if (
        a.phase == "remove"
        and matches[0]["state"] == "deleting"
        and job.get("deleting")
    ):
        continue
    assert matches[0]["state"] == "ready"
    start = time.monotonic()
    n, h = exchange("/files/" + quote(name), stream=True)
    record("public", start, n, h, ref)
    if a.phase == "remove":
        assert job["sha256"] == h and n == job["size"]
        for action in (["delete", "undo", "delete"] if key == ".csv" else ["delete"]):
            exchange(
                "/" + action + "/" + quote(name),
                "POST",
                headers,
                b"",
                expected=202 if action == "delete" else 200,
            )
            print("PASS", action, key, flush=True)
        job["deleting"] = True
        save()
print("PASS", a.phase, len(refs), flush=True)
