"""Run firmware storage C code on a private temporary image. No access to physical disks."""

import os, sys, ctypes as c, threading, json, hashlib, io, csv
from pathlib import Path
from http.server import BaseHTTPRequestHandler, HTTPServer

sys.path.insert(0, str(Path("tools").resolve()))
import matrix

libdir = os.add_dll_directory(r"D:\msys64\ucrt64\bin")
d = c.CDLL("./build-host/nh.dll")
stream = c.CFUNCTYPE(c.c_int, c.c_void_p, c.c_void_p, c.c_int)


class E(c.Structure):
    _fields_ = [
        ("name", c.c_char * 256),
        ("state", c.c_char * 16),
        ("id", c.c_char * 9),
        ("size", c.c_uint32),
    ]


visit = c.CFUNCTYPE(c.c_bool, c.c_void_p, c.POINTER(E))
d.decode.restype = d.view.restype = d.observed.restype = d.job_status.restype = c.c_bool
d.selected.restype = d.pending_state.restype = c.c_char_p
d.reboot_disk.argtypes = [c.c_uint64]


def path(uri):
    b = c.create_string_buffer(384)
    if d.decode(uri.encode(), b, 0):
        return b.value


def upload(name, n, body):
    @stream
    def read(_, ptr, count):
        b = body.read(count)
        c.memmove(ptr, b, len(b))
        return len(b)

    e = E()
    h = c.create_string_buffer(65)
    status = d.upload(name, n, read, None, c.byref(e), h)
    return status, dict(
        name=e.name.decode(),
        state=e.state.decode(),
        size=e.size,
        id=e.id.decode(),
        sha256=h.value.decode(),
    )


def fetch(name, staged, write):
    @stream
    def send(_, ptr, count):
        write(c.string_at(ptr, count))
        return count

    return d.download(name, int(staged), send, None)


def check():
    d.init_disk()
    for bad in [
        "WIFI.TXT",
        "wifi.txt",
        "%57ifi%2Etxt",
        "WIFI.BAK",
        "wifi.new",
        "wifi.txt.bak",
        "WiFi~1.TXT",
        "NHCFG/WIFI.TXT",
        "nhcfg./a",
        "%4ehCfG/a",
        "NHCFG~1/WIFI.BAK",
        "../a",
        "a/%2e%2E",
        "%252e%252e",
        "a%00b",
        "a%2fb",
        "a%5cb",
        "a//b",
        "/a",
        "a.",
        "x%20",
        "%c0%af",
        "bad%",
        "a:b",
        "x" * 256,
    ]:
        assert not path(bad), bad
    assert path("%E4%B8%AD%20%2B%25.txt") == "中 +%.txt".encode()
    cfg = "version=1\n[ap]\nssid=Test\npassword=Dummy#=+&%\nip=192.168.4.1\nnetmask=255.255.255.0\n[sta]\nssid=\npassword=\nmode=dhcp\nip=\nnetmask=\ngateway=\n"

    def buf(s):
        return c.create_string_buffer(s.encode())

    assert d.no_card_defaults()
    assert d.validate_text(buf(cfg.replace("Dummy#=+&%", "")))
    assert d.validate_text(buf(cfg.replace("password=Dummy#=+&%\n", "")))
    assert not d.validate_text(buf(cfg.replace("Dummy#=+&%", "short")))
    assert d.validate_text(buf("\ufeff" + cfg.replace("\n", "\r\n")))
    for x in [
        cfg + "ip=\n",
        cfg.replace("Test", "X" * 33),
        cfg.replace("dhcp", "static"),
        cfg.replace("version=1", "version=2"),
        cfg.replace("255.255.255.0", "255.0.255.0"),
        cfg.replace("Test", "T\x01"),
    ]:
        assert not d.validate_text(buf(x))
    static = cfg.replace(
        "ssid=\npassword=\nmode=dhcp\nip=\nnetmask=\ngateway=",
        "ssid=STA\npassword=test-only\nmode=static\nip=192.168.1.80\nnetmask=255.255.255.0\ngateway=192.168.1.1",
    )
    assert d.validate_text(buf(static))
    assert not d.validate_text(buf(static.replace("192.168.1.", "192.168.4.")))
    assert not d.validate_text(buf(static.replace("1.80", "1.255")))
    assert d.queue_text(buf(cfg)) == 202
    d.reboot_disk(0)
    assert d.selected() == b"Test"
    assert d.queue_text(buf(cfg.replace("Test", "Updated"))) == 202
    d.reboot_disk(0)
    assert d.selected() == b"Updated"
    assert d.queue_text(buf(cfg)) == 202
    assert d.simulate_host(b"0:/OTHER.TXT", b"ok")
    d.reboot_disk(0)
    assert d.selected() == b"Test"
    assert fetch(b"NHCFG/WIFI.TXT", False, lambda b: None) == 403
    assert upload(b"empty", 0, io.BytesIO())[0] == 413
    d.set_full(1)
    assert upload(b"full", 1, io.BytesIO(b"x"))[0] == 507
    d.set_full(0)

    class Simultaneous(io.BytesIO):
        def read(self, n):
            d.interrupt_usb()
            return super().read(n)

    assert upload(b"USB-running.txt", 32768, Simultaneous(b"a" * 32768))[0] == 201
    assert upload(b"drop", 4, io.BytesIO(b"a"))[0] == 408
    for n in [16383, 16384, 16385]:
        data = os.urandom(n)
        name = f"中文 +% {n}.txt".encode()
        code, j = upload(name, n, io.BytesIO(data))
        assert code == 201, (code, j)
        assert upload(name, n, io.BytesIO(data))[0] == 409
        d.reboot_disk(0)
        out = io.BytesIO()
        assert (
            fetch(j["id"].encode(), True, out.write) == 200 and out.getvalue() == data
        )
        d.reboot_disk(1 << 20)
        out = io.BytesIO()
        assert fetch(name, False, out.write) == 200 and out.getvalue() == data
        assert fetch(name, False, lambda b: d.interrupt_usb()) == 409
        assert fetch(name, False, lambda b: None) == 409
        d.advance()
        assert d.view()
        d.observed()
        d.advance()
        assert fetch(name, False, lambda b: None) == 200
    assert upload(b"OTHER.TXT", 5, io.BytesIO(b"other"))[0] == 409
    code, j = upload(b"conflict.txt", 3, io.BytesIO(b"web"))
    assert code == 201
    assert d.simulate_host(b"0:/CONFLICT.TXT", b"usb")
    d.reboot_disk(1 << 20)
    out = io.BytesIO()
    assert fetch(b"CONFLICT.TXT", False, out.write) == 200 and out.getvalue() == b"usb"
    out = io.BytesIO()
    assert fetch(j["id"].encode(), True, out.write) == 200 and out.getvalue() == b"web"
    entries = {}

    @visit
    def see(_, ptr):
        e = ptr.contents
        entries[e.name] = e.state
        return True

    assert (
        d.list_files(b"", see, None) == 200
        and b"NHCFG" not in entries
        and entries[b"conflict.txt"] == b"conflict"
    )

    # Actual MSC sector path, without releasing the volume or rebooting between web requests.
    def stable():
        assert d.view()
        assert not d.observed()
        d.advance()
        assert d.view() and d.observed()

    assert d.simulate_host(b"0:/LIVE.TXT", b"A" * 16384)
    stable()
    out = io.BytesIO()

    def rewrite(b):
        out.write(b)
        d.replace_live()

    assert fetch(b"LIVE.TXT", False, rewrite) == 409 and len(out.getvalue()) == 8192
    stable()
    out = io.BytesIO()
    assert (
        fetch(b"LIVE.TXT", False, out.write) == 200 and out.getvalue() == b"B" * 16384
    )
    d.corrupt_chain()
    stable()
    assert fetch(b"LIVE.TXT", False, lambda b: None) == 409
    assert d.simulate_host(b"0:/SHORT.JPG", b"not a jpeg")
    stable()
    assert fetch(b"SHORT.JPG", False, lambda b: None) == 409
    code, j = upload(b"Interrupted.txt", 8, io.BytesIO(b"complete"))
    assert code == 201
    assert d.simulate_host(b"0:/NHCFG/" + j["id"].encode() + b".TMP", b"part")
    d.reboot_disk(1000000)
    out = io.BytesIO()
    assert (
        fetch(b"Interrupted.txt", False, out.write) == 200
        and out.getvalue() == b"complete"
    )
    assert d.queue_text(buf(cfg.replace("Test", "Pending"))) == 202
    assert d.simulate_host(
        b"0:/NHCFG/WIFI.TXT", cfg.replace("Test", "Computer").encode()
    )
    d.reboot_disk(0)
    assert d.selected() == b"Computer" and d.pending_state() == b"conflict"
    assert d.simulate_host(b"0:/NHCFG/WIFI.TXT", b"broken")
    d.reboot_disk(0)
    assert d.selected() == b"Updated" and d.pending_state() == b"invalid"
    assert d.simulate_host(
        b"0:/WIFI.TXT", cfg.replace("Test", "RootAP").replace("Dummy#=+&%", "").encode()
    )
    d.single_boot(1, 1)
    assert d.selected() == b"RootAP" and d.config_at_root()
    entries.clear()
    assert d.list_files(b"", see, None) == 200 and b"WIFI.TXT" not in entries
    assert fetch(b"WIFI.TXT", False, lambda b: None) == 403
    assert upload(b"wifi.txt", 3, io.BytesIO(b"abc"))[0] == 403
    assert d.queue_text(buf(cfg.replace("Test", "NewAP"))) == 202
    d.single_boot(1, 0)
    assert d.selected() == b"RootAP" and d.pending_state() == b"pending"
    d.single_boot(2, 1)
    assert d.selected() == b"RootAP" and d.pending_state() == b"none"
    d.single_boot(1, 1)
    assert d.selected() == b"NewAP" and d.pending_state() == b"applied"
    assert d.queue_text(buf(cfg.replace("Test", "NewAP"))) == 200
    # Verify persisted fields after AP/STA password, mode and address changes.
    secured = static.replace("ssid=STA", "ssid=测试路由器").replace(
        "test-only", "test#=1+2"
    )
    assert d.queue_text(buf(secured)) == 202
    assert d.queue_text(buf(cfg)) == 409
    d.single_boot(1, 1)
    assert d.matches_active(buf(secured))
    opened = secured.replace("Dummy#=+&%", "")
    assert d.queue_text(buf(opened)) == 202
    d.single_boot(1, 1)
    assert d.matches_active(buf(opened))
    assert upload(b"user.csv", 3, io.BytesIO(b"abc"))[0] == 503
    for secret in [
        b"WIFI.BAK",
        b"WIFI.NEW",
        b"NHCFG/WIFI.TXT",
        b"wifi.txt",
        b"WIFI.TXT",
    ]:
        assert fetch(secret, False, lambda b: None) == 403
        assert upload(secret, 3, io.BytesIO(b"abc"))[0] == 403
    print(
        "PASS single-volume STA UTF-8, static IP, password and open AP changes, reserved paths",
        flush=True,
    )
    assert d.queue_text(buf(cfg)) == 202
    assert d.simulate_host(b"0:/WIFI.TXT", cfg.replace("Test", "PC").encode())
    d.single_boot(1, 1)
    assert d.selected() == b"PC" and d.pending_state() == b"conflict"
    print(
        "PASS root WIFI.TXT, open AP, device defaults, single-volume queue, different CID, USB precedence",
        flush=True,
    )
    d.reboot_disk(0)
    print(
        "PASS layout, ownership, USB overwrite mid-stream, FAT loop, incomplete JPG, queue, config conflict and backup, paths, interrupted merge",
        flush=True,
    )


class Bridge(BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def do_POST(self):
        if not self.path.startswith("/upload/"):
            return self.send_error(404)
        code, job = upload(
            path(self.path[8:]), int(self.headers["Content-Length"]), self.rfile
        )
        self.send_response(code)
        self.end_headers()
        self.wfile.write(json.dumps(job).encode())

    def do_GET(self):
        sent = False

        def write(b):
            nonlocal sent
            if not sent:
                self.send_response(200)
                self.end_headers()
                sent = True
            self.wfile.write(b)

        code = fetch(self.path[9:].encode(), True, write)
        if not sent:
            self.send_error(code)


if __name__ == "__main__":
    check()
    if "--check" in sys.argv:
        sys.exit()
    servers = [HTTPServer(("127.0.0.1", 0), Bridge) for _ in range(2)]
    for s in servers:
        threading.Thread(target=s.serve_forever, daemon=True).start()
    sys.argv += [
        "--ap",
        "http://127.0.0.1:" + str(servers[0].server_port),
        "--sta",
        "http://127.0.0.1:" + str(servers[1].server_port),
    ]
    a = matrix.options()
    baseline = {r["filename"]: r["sha256"] for r in matrix.samples(a)}
    matrix.run(a, "host")
    for s in servers:
        s.shutdown()
    d.reboot_disk(1 << 34)
    public = []
    for ref in a.out.glob(a.prefix + "-*.json"):
        name = json.loads(ref.read_text())["name"]
        h = hashlib.sha256()
        assert fetch(name.encode(), False, h.update) == 200, name
        assert (
            h.hexdigest() == baseline[name[len(a.prefix) + 1 :].split("-", 2)[2]]
        ), name
        public.append([name, h.hexdigest(), "PASS"])
    assert len(public) == 14 + 4 * (a.rounds - 1)
    with (a.out / ("public-" + a.prefix + ".csv")).open(
        "x", encoding="utf-8-sig", newline=""
    ) as f:
        w = csv.writer(f)
        w.writerow(["file", "sha256", "result"])
        w.writerows(public)
    print("PASS public volume after merge", flush=True)
    remote = b"Scope/Live.mat"

    def pc_save(channel, overwrite):
        name = f"SDS2504X Plus_Matlab_C{channel}_1.mat"
        with (a.source / name).open("rb") as f:

            @stream
            def receive(_, ptr, n):
                b = f.read(n)
                c.memmove(ptr, b, len(b))
                return len(b)

            d.capture_mat(receive, 240000400, overwrite)

    def stable_capture():
        assert d.view() and not d.observed()
        d.advance()
        assert d.view() and d.observed()

    def confirm(channel):
        h = hashlib.sha256()
        assert fetch(remote, False, h.update) == 200
        assert h.hexdigest() == baseline[f"SDS2504X Plus_Matlab_C{channel}_1.mat"]
        print("PASS USB virtual capture", channel, 240000400, h.hexdigest(), flush=True)

    pc_save(1, 0)
    stable_capture()
    confirm(1)
    received = 0

    def concurrent(block):
        global received
        received += len(block)
        if received == 1048576:
            pc_save(3, 1)

    assert fetch(remote, False, concurrent) == 409 and received == 1048576
    print(
        "PASS C1 interrupted at 1 MiB by same-length USB C3 write, no remount by host",
        flush=True,
    )
    stable_capture()
    confirm(3)
