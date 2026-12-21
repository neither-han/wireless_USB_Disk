"""Opt-in R05 batch verification using local files and a trusted test board."""
import argparse
import hashlib
import http.client
import ipaddress
import json
import secrets
import time
from pathlib import Path
from urllib.parse import urlsplit

p = argparse.ArgumentParser(description=__doc__)
p.add_argument("url")
p.add_argument("samples", type=Path, nargs="+")
p.add_argument("--write-test-only", action="store_true", required=True,
               help="Allow USB disconnect and creation/removal of unique test files")
p.add_argument("--large",action="store_true",help="Include one sample above 20 MiB")
args = p.parse_args()
url = urlsplit(args.url)
assert url.scheme == "http" and not url.port and not url.username and not url.password
ip = ipaddress.IPv4Address(url.hostname)
assert ip.is_private and not ip.is_loopback
origin = "http://" + str(ip)


def access(path, headers=None, data=None):
    conn = http.client.HTTPConnection(str(ip), timeout=1800)
    try:
        conn.request("POST" if headers else "GET", path, body=data,
                     headers={"Origin": origin, "Connection": "close", **(headers or {})})
        r = conn.getresponse()
        if not 200 <= r.status < 300:
            raise RuntimeError(f"{path}: HTTP {r.status}")
        if path.startswith("/files/"):
            digest = hashlib.sha256()
            size = 0
            while block := r.read(65536):
                digest.update(block)
                size += len(block)
            return size, digest.hexdigest()
        return json.loads(r.read())
    finally:
        conn.close()


def idle():
    # Poll status only. Never replay a POST or force an active host offline.
    s = access("/api/status")
    until = time.monotonic()+20
    while s["busy"] and not s["offline"] and time.monotonic() < until:
        time.sleep(0.5)
        s = access("/api/status")
    if s["busy"] or not (s["upload"] and s["remove"]):
        raise RuntimeError("Wait for an idle device and enable both test permissions.")
    return {"X-NH-Token": s["token"]}


samples = {}
large = False
for path in args.samples:
    size = path.stat().st_size
    if size > 20*1024**2:
        if not args.large or large:
            continue
        large = True
    if path.suffix.lower() not in (".bin", ".mat", ".png", ".jpg", ".csv") or not size:
        raise ValueError("Expected a non-empty file in a supported test format")
    name = "R05_" + secrets.token_hex(7) + path.suffix.lower()
    with path.open("rb") as f:
        samples[name] = path, size, hashlib.file_digest(f, "sha256").hexdigest()
if not samples:
    p.error("No small samples selected. Use --large for one large file.")
headers = idle()
result = access("/api/transfer/begin", {**headers, "X-NH-Confirm": "upload"})
headers["X-NH-Session"] = result["session"]
complete = False
try:
    for name, (path, size, sha) in samples.items():
        print("Test file:", name, flush=True)
        t = time.monotonic()
        with path.open("rb") as f:
            receipt = access("/upload/" + name, {**headers, "Content-Length": str(size),
                             "X-NH-Upload":"1","Content-Type":"application/octet-stream"}, f)
        if (receipt["size"],receipt["sha256"]) != (size,sha):
            raise ValueError("Receipt mismatch")
        print("Saved", size, round(time.monotonic()-t, 3), "s", sha)
    complete = True
finally:
    access("/api/transfer/" + ("end" if complete else "cancel"),headers)

for name, (_,size,sha) in samples.items():
    time.sleep(4)
    idle()
    access("/api/files")
    time.sleep(2)
    info = access("/api/files")
    if not any(f["name"]==name and f["size"]==size and f["state"]=="ready" for f in info["files"]):
        raise ValueError("Refresh device and review test file")
    t = time.monotonic()
    if access("/files/"+name) != (size,sha):
        raise ValueError("Download mismatch, file retained")
    print("Read back",size,round(time.monotonic()-t, 3),"s",sha)
    access("/delete/"+name,{**idle(),"X-NH-Version":str(info["epoch"]),"X-NH-Confirm":"delete"})
    time.sleep(2)
    if any(f["name"]==name for f in access("/api/files")["files"]):
        raise ValueError("Delete verification failed")
    print("Verified cleanup",name)
