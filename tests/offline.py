"""Run firmware storage C code on a private temporary image. No access to physical disks."""

import os, sys, ctypes as c, hashlib, io, csv
from pathlib import Path

sys.path.insert(0, str(Path("tools").resolve()))
import matrix, stage

libdir = os.add_dll_directory(r"D:\msys64\ucrt64\bin")
d = c.CDLL("./build-host/r04.dll")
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
d.usb_version.restype = c.c_uint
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


def stable():
    d.advance()
    assert d.view()
    d.observed()
    d.advance()
    assert d.observed()


def check():
    d.init_disk(bytes(stage.header()))
    assert d.has_stage()
    for bad in (
        "WIFI.TXT",
        "wifi.txt",
        "%57ifi%2Etxt",
        "WiFi~1.TXT",
        "wifi.tmp",
        "WIFI.BAK",
        "NHCFG/abc",
        "nhstage.bin",
        "NHSTAG~1.BIN",
        "../file",
        "%252e%252e",
        "a%2fb",
        "a%5cb",
        "x%20",
        "bad%",
        "folder/../WIFI.TXT",
        "%c0%af",
    ):
        assert not path(bad), bad
    assert path("%E4%B8%AD%20%2B%25.txt") == "中 +%.txt".encode()
    cfg = "version=1\n[sta]\nssid=Lab\npassword=test-only\nmode=dhcp\nip=\nnetmask=\ngateway=\n"
    static = cfg.replace(
        "mode=dhcp\nip=\nnetmask=\ngateway=",
        "mode=static\nip=192.168.1.80\nnetmask=255.255.255.0\ngateway=192.168.1.1",
    )
    for valid in [
        cfg,
        static,
        cfg.replace("[sta]", "[ap]\nssid=old\n[sta]"),
        "\ufeff" + cfg.replace("\n", "\r\n"),
    ]:
        assert d.validate_text(c.create_string_buffer(valid.encode()))
    for bad in [
        cfg + "ip=\n",
        cfg.replace("Lab", ""),
        cfg.replace("test-only", "short"),
        static.replace("1.80", "1.255"),
        static.replace("1.80", "2.80"),
    ]:
        assert not d.validate_text(c.create_string_buffer(bad.encode()))
    assert not d.valid_card_config()
    assert d.simulate_host(b"0:/WIFI.TXT", cfg.encode())
    stable()
    assert d.valid_card_config()
    for n in [b"WIFI.TXT", b"NHSTAGE.BIN", b"NHCFG/WIFI.TXT"]:
        assert fetch(n, False, lambda b: None) == 403
        assert upload(n, 3, io.BytesIO(b"abc"))[0] == 403
        assert d.remove_file(n, False, d.usb_version()) == 403
    assert upload(b"empty", 0, io.BytesIO())[0] == 413
    d.set_full(1)
    assert upload(b"full", 1, io.BytesIO(b"x"))[0] == 507
    d.set_full(0)
    assert upload(b"dropped", 4, io.BytesIO(b"a"))[0] == 408

    class Concurrent(io.BytesIO):
        def read(self, n):
            d.interrupt_usb()
            return super().read(n)

    code, j = upload(b"to-cancel.txt", 32768, Concurrent(b"a" * 32768))
    assert code == 201
    assert d.remove_file(j["id"].encode(), True, 0) == 200
    assert fetch(j["id"].encode(), True, lambda b: None) == 404
    for n in [16383, 16384, 16385]:
        data = os.urandom(n)
        name = f"中文 +% {n}.txt".encode()
        code, j = upload(name, n, io.BytesIO(data))
        assert code == 201 and j["sha256"] == hashlib.sha256(data).hexdigest()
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
        stable()
        assert d.remove_file(name, False, d.usb_version() - 2) == 409
        assert d.remove_file(name, False, d.usb_version()) == 202
        assert d.cancel_delete(name) == 200
        assert d.remove_file(name, False, d.usb_version()) == 202
        d.reboot_disk(0)
        assert fetch(name, False, lambda b: None) == 200
        d.reboot_disk(1 << 20)
        assert fetch(name, False, lambda b: None) == 404
    assert d.simulate_host(b"0:/CONFLICT.TXT", b"test-A")
    stable()
    assert d.remove_file(b"CONFLICT.TXT", False, d.usb_version()) == 202
    assert d.simulate_host(b"0:/CONFLICT.TXT", b"test-B")
    d.reboot_disk(1 << 20)
    out = io.BytesIO()
    assert (
        fetch(b"CONFLICT.TXT", False, out.write) == 200 and out.getvalue() == b"test-B"
    )
    code, j = upload(b"COLLIDE.TXT", 3, io.BytesIO(b"web"))
    assert code == 201 and d.simulate_host(b"0:/COLLIDE.TXT", b"usb")
    d.reboot_disk(1 << 20)
    entries = {}

    @visit
    def see(_, ptr):
        entries[ptr.contents.name] = ptr.contents.state
        return True

    assert (
        d.list_files(b"", see, None) == 200
        and b"WIFI.TXT" not in entries
        and b"NHSTAGE.BIN" not in entries
    )
    out = io.BytesIO()
    assert fetch(b"COLLIDE.TXT", False, out.write) == 200 and out.getvalue() == b"usb"
    assert d.remove_file(j["id"].encode(), True, 0) == 200
    assert d.simulate_host(b"0:/SHORT.JPG", b"not a jpeg")
    stable()
    assert fetch(b"SHORT.JPG", False, lambda b: None) == 409
    assert d.simulate_host(b"0:/LIVE.TXT", b"A" * 32768)
    stable()
    assert fetch(b"LIVE.TXT", False, lambda b: d.replace_live()) == 409
    stable()
    d.corrupt_chain()
    stable()
    assert fetch(b"LIVE.TXT", False, lambda b: None) == 409
    d.stage_usb_override()
    assert upload(b"blocked.txt", 1, io.BytesIO(b"x"))[0] == 503
    d.reboot_disk(0)
    assert d.has_stage()
    print(
        "PASS single public FAT, container, config, reserved names, conflict, delete, undo, cancellation, full, disconnect, USB invalidation, FAT loop",
        flush=True,
    )


if __name__ == "__main__":
    check()
    if "--check" in sys.argv:
        sys.exit()
    a = matrix.options()
    samples = matrix.samples(a)
    baseline = {r["filename"]: r["sha256"] for r in samples}
    a.out.mkdir(exist_ok=True, parents=True)
    with (a.out / "host.csv").open("w", encoding="utf-8-sig", newline="") as f:
        w = csv.writer(f)
        w.writerow(["file", "bytes", "sha256", "staged", "merged", "deleted"])
        for t in range(a.rounds):
            for ref in samples:
                if t and not ref["filename"].lower().endswith(".mat"):
                    continue
                name = ref["filename"].encode()
                n = int(ref["bytes"])
                with ref["path"].open("rb") as inp:
                    code, j = upload(name, n, inp)
                assert code == 201 and j["sha256"] == ref["sha256"], (name, code)
                d.reboot_disk(0)
                h = hashlib.sha256()
                assert (
                    fetch(j["id"].encode(), True, h.update) == 200
                    and h.hexdigest() == ref["sha256"]
                )
                d.reboot_disk(1 << 34)
                h = hashlib.sha256()
                assert (
                    fetch(name, False, h.update) == 200
                    and h.hexdigest() == ref["sha256"]
                )
                assert d.remove_file(name, False, d.usb_version()) == 202
                d.reboot_disk(1 << 34)
                assert fetch(name, False, lambda b: None) == 404
                w.writerow([ref["filename"], n, h.hexdigest(), "PASS", "PASS", "PASS"])
                print(
                    "PASS upload, readback, merge, delete",
                    ref["path"].suffix,
                    n,
                    flush=True,
                )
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
