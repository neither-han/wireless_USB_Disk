"""Provision one new ordinary file. Does not open a raw disk or change a partition."""

from pathlib import Path
import struct, os, shutil, argparse

SIZE = 260 * 1024 * 1024
NAME = "NHSTAGE.BIN"
MARK = b"NH-R04-STAGE-1"


def header():
    # FAT16 image, 8 KiB clusters, 8 reserved sectors, two FATs, 512 root entries.
    p = bytearray(320 * 512)
    p[:11] = b"\xeb\x3c\x90NHSTAGE4"
    struct.pack_into(
        "<HBHBHHBHHHII", p, 11, 512, 16, 8, 2, 512, 0, 248, 132, 63, 255, 0, SIZE // 512
    )
    p[36:62] = b"\x80\x00\x29NH04NHSTAGE    FAT16   "
    p[510:512] = b"\x55\xaa"
    for sector in (8, 140):
        struct.pack_into("<HHH", p, sector * 512, 0xFFF8, 0xFFFF, 0xFFFF)
    r = 272 * 512
    p[r : r + 12] = b"NHSTAGE ID " + b"\x20"
    struct.pack_into("<HI", p, r + 26, 2, len(MARK))
    p[304 * 512 : 304 * 512 + len(MARK)] = MARK
    assert len(p) == 320 * 512
    return p


def create(folder):
    if not folder.is_dir() or shutil.disk_usage(folder).free < SIZE + 32 * 1024 * 1024:
        raise RuntimeError("Insufficient free space or invalid directory")
    target = folder / NAME
    zero = bytes(1024 * 1024)
    with target.open("xb") as f:
        for i in range(260):
            f.write(zero)
            if i % 32 == 31:
                print("Reserved", i + 1, "MiB", flush=True)
        f.flush()
        os.fsync(f.fileno())
        # Publish the volume signature last. Incomplete files are not mounted.
        f.seek(0)
        f.write(header())
        f.flush()
        os.fsync(f.fileno())
    with target.open("rb") as f:
        if f.read(320 * 512) != header() or target.stat().st_size != SIZE:
            raise RuntimeError("Header readback failed")
    print("PASS stage file created, header verified")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "folder", type=Path, help="Root of an authorized card, or a test directory"
    )
    parser.add_argument(
        "--create",
        action="store_true",
        required=True,
        help="Reserve 260 MiB in a new NHSTAGE.BIN",
    )
    create(parser.parse_args().folder)
