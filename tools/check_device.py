"""Read-only R03 acceptance checks from a client attached to the selected device network."""

import argparse, hashlib, http.client, json, time, urllib.parse
from pathlib import Path


def main():
    p = argparse.ArgumentParser()
    p.add_argument("url", help="http://<AP-IP> or http://<STA-IP>:8080")
    p.add_argument("--role", choices=["ap", "sta"], required=True)
    p.add_argument(
        "--remote", help="exact public filename, optionally with subdirectories"
    )
    p.add_argument(
        "--original", type=Path, help="local, independent baseline for --remote"
    )
    p.add_argument("--timeout", type=int, default=30)
    a = p.parse_args()
    u = urllib.parse.urlsplit(a.url)
    if (
        u.scheme != "http"
        or not u.hostname
        or u.username
        or u.password
        or u.path not in ("", "/")
        or u.query
        or u.fragment
    ):
        p.error("Give the device HTTP address only")

    def get(path, deny=False, download=False):
        conn = http.client.HTTPConnection(u.hostname, u.port, timeout=a.timeout)
        try:
            conn.request("GET", path)
            r = conn.getresponse()
            if deny:
                if r.status not in (400, 403, 404):
                    raise RuntimeError(
                        f"Unexpected status {r.status} for restricted route"
                    )
                return
            if r.status != 200:
                raise RuntimeError(f"HTTP {r.status}")
            if download:
                if "attachment" not in r.getheader("Content-Disposition", ""):
                    raise RuntimeError("Not an attachment")
                h = hashlib.sha256()
                n = 0
                while block := r.read(65536):
                    h.update(block)
                    n += len(block)
                return n, h.hexdigest()
            return r.read()
        finally:
            conn.close()

    page = get("/")
    if b"NH WIRELESS DISK" not in page or b"R03" not in page:
        raise RuntimeError("Expected local NH R03 device")
    if a.role == "sta":
        assert b"/settings" not in page and b"/api/network" not in page
        for item in ("/settings", "/api/network", "/api/sync"):
            get(item, deny=True)
    else:
        assert b"/settings" in page
        info = json.loads(get("/api/network"))
        assert not set(info) & {"key", "pass", "password", "admin", "secret"}
    listing = json.loads(get("/api/files"))
    if not listing["card"]:
        raise RuntimeError("No supported card")
    assert not any(
        x["name"].upper().startswith(("NHCFG", "WIFI.TXT", "WIFI.BAK", "WIFI.NEW"))
        for x in listing["files"]
    )
    for item in [
        "/api/files/NHCFG",
        "/files/nhcfg/WIFI.TXT",
        "/files/WIFI.TXT",
        "/files/%77ifi.txt",
        "/files/%4EHCFG/WIFI.BAK",
        "/files/NHCFG~1/WIFI.TXT",
        "/files/%252e%252e/WIFI.TXT",
        "/files/NHCFG%2FWIFI.TXT",
        "/settings.html",
    ]:
        get(item, deny=True)
    print(
        "PASS read-only role and reserved path checks",
        a.role,
        "stage",
        listing["stage"],
        "USB",
        listing["usb"],
    )
    if a.remote:
        if not a.original:
            p.error("--original is required for byte and SHA-256 verification")
        parts = a.remote.split("/")
        if any(s in ("", ".", "..") or s.upper().startswith("NHCFG") for s in parts):
            p.error("Invalid path")
        name = "/".join(urllib.parse.quote(part, safe="") for part in parts)
        time.sleep(2)
        get("/api/files")
        t = time.monotonic()
        n, sha = get("/files/" + name, download=True)
        duration = time.monotonic() - t
        with a.original.open("rb") as f:
            expected = hashlib.file_digest(f, "sha256").hexdigest()
        if sha != expected or n != a.original.stat().st_size:
            raise RuntimeError("Download mismatch")
        print(
            "PASS",
            n,
            sha,
            round(duration, 3),
            "seconds",
            round(n / 1048576 / duration, 3),
            "MiB/s",
        )


if __name__ == "__main__":
    main()
