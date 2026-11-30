#!/usr/bin/env python3
"""Wraps a hermes-gadget-cz binary in the update envelope the Hermes plugin
accepts (`hermes gadget update <device> --file update.bin`, or the SDK
devserver's `update <path>`): an ESP32-style image header with the app
description (project "hermes_gadget", the version) and an HGBOARD= tag, then
the binary. src/port/updater.cpp builds and checks the same bytes.

    tools/make-update.py build/arm64/hermes-gadget-cz 0.1.1 -o out/hermes-gadget-cz-0.1.1.update.bin
"""

import argparse
import struct
import sys
from pathlib import Path


def envelope(version: str, board: str, payload: bytes) -> bytes:
    head = bytearray(32 + 256)
    head[0] = 0xE9
    struct.pack_into("<I", head, 32, 0xABCD5432)
    v = version.encode()[:31]
    head[48:48 + len(v)] = v
    p = b"hermes_gadget"
    head[80:80 + len(p)] = p
    tail = b"HGBOARD=" + board.encode() + b"\0" + b"CZPAYLOAD1\0" + struct.pack("<Q", len(payload))
    return bytes(head) + tail + payload


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("binary")
    ap.add_argument("version")
    ap.add_argument("-o", "--out", required=True)
    ap.add_argument("--board", default="cardputer-zero")
    a = ap.parse_args()
    payload = Path(a.binary).read_bytes()
    if payload[:4] != b"\x7fELF":
        print("not an ELF binary", file=sys.stderr)
        return 1
    Path(a.out).write_bytes(envelope(a.version, a.board, payload))
    print(f"{a.out}: {a.version} for {a.board}, {len(payload)} bytes of app")
    return 0


if __name__ == "__main__":
    sys.exit(main())
