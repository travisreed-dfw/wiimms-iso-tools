#!/usr/bin/env python3
"""Create a tiny extracted Wii disc (an "FST" directory) for tests.

wit composes this into a fake-signed Wii image, so the test suite can run
real disc conversions without any copyrighted game data. The directory
contains only the files wit requires (sys/boot.bin, bi2.bin, apploader.img,
main.dol) plus a few data files; wit generates ticket, TMD and certificates.

Usage: make-test-disc.py DIR [ID6]
"""
import os
import struct
import sys

WII_MAGIC = 0x5D1C9EA3


def write(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data)


def main():
    if len(sys.argv) not in (2, 3):
        sys.exit(__doc__)
    root = sys.argv[1]
    disc_id = (sys.argv[2] if len(sys.argv) == 3 else "WTST01").encode()
    if len(disc_id) != 6:
        sys.exit("ID6 must have 6 characters")

    boot = bytearray(0x440)
    boot[0:6] = disc_id
    struct.pack_into(">I", boot, 0x18, WII_MAGIC)
    boot[0x20:0x20 + 23] = b"WIT synthetic test disc"
    write(f"{root}/sys/boot.bin", boot)
    write(f"{root}/sys/bi2.bin", bytes(0x2000))

    # apploader: date, entry point, size, trailer size, then the code
    apl = bytearray(0x20 + 0x100)
    apl[0:10] = b"2026/12/01"
    struct.pack_into(">III", apl, 0x10, 0x81200000, 0x100, 0)
    write(f"{root}/sys/apploader.img", apl)

    # DOL with one 0x40 byte text section at 0x80004000
    dol = bytearray(0x100 + 0x40)
    struct.pack_into(">I", dol, 0x00, 0x100)        # text0 file offset
    struct.pack_into(">I", dol, 0x48, 0x80004000)   # text0 address
    struct.pack_into(">I", dol, 0x90, 0x40)         # text0 size
    struct.pack_into(">I", dol, 0xE0, 0x80004000)   # entry point
    dol[0x100:0x140] = bytes(range(0x40))
    write(f"{root}/sys/main.dol", dol)

    write(f"{root}/files/hello.txt", b"hello from the wit test suite\n")
    write(f"{root}/files/sub/data.bin", bytes((i * 7) & 0xFF for i in range(300000)))


if __name__ == "__main__":
    main()
