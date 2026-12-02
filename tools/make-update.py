#!/usr/bin/env python3
"""Wraps a hermes-gadget binary in an update image for `hermes gadget update
<device> <image>` (or the SDK devserver's `update <path>`). Two formats; the
app takes both from 0.1.5 on (src/port/updater.cpp):

  esp32   (default) the envelope every released Hermes plugin accepts: an
          ESP32-style image header with the app description (project
          "hermes_gadget", the version) and an HGBOARD= tag, then the binary.
          The only format an app up to 0.1.4 installs.
  hgimg1  the SDK's format for devices that are not ESP32s (docs/protocol.md,
          "Update images"): "HGIMG1\\0\\0", the version in 32 bytes, the board in
          64, the payload length as u32 LE, then the binary. The same bytes as
          the SDK's `hermes-gadget pack-update`. Only a plugin from the SDK
          release after 0.6.0 on accepts it, and only an app from 0.1.5 on
          installs it.

    tools/make-update.py build/arm64/hermes-gadget 0.1.5 -o out/hermes-gadget-0.1.5.update.bin
    tools/make-update.py build/arm64/hermes-gadget 0.1.5 --format hgimg1 -o out/hermes-gadget-0.1.5.hgimg1.bin
"""

import argparse
import struct
import sys
from pathlib import Path

HGIMG_MAGIC = b"HGIMG1\0\0"
HGIMG_HEADER = struct.Struct("<8s32s64sI")  # magic, version, board, payload length (plugin/ota.py)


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


def _hgimg_field(text: str, size: int, what: str) -> bytes:
    """A text field as the plugin reads it: UTF-8, not empty, no zero byte in it, and room for the
    zero byte after it."""
    try:
        raw = text.encode("utf-8")
    except UnicodeEncodeError:
        raise ValueError(f"the {what} isn't UTF-8") from None
    if not raw:
        raise ValueError(f"no {what}")
    if b"\0" in raw:
        raise ValueError(f"the {what} holds a zero byte")
    if len(raw) > size - 1:
        raise ValueError(f"the {what} is longer than {size - 1} bytes")
    return raw


def hgimg1(version: str, board: str, payload: bytes) -> bytes:
    if not payload:
        raise ValueError("no payload")
    return HGIMG_HEADER.pack(HGIMG_MAGIC, _hgimg_field(version, 32, "version"), _hgimg_field(board, 64, "board"),
                             len(payload)) + bytes(payload)


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("binary")
    ap.add_argument("version")
    ap.add_argument("-o", "--out", required=True)
    ap.add_argument("--board", default="cardputer-zero")
    ap.add_argument("--format", choices=("esp32", "hgimg1"), default="esp32",
                    help="esp32: the envelope every plugin takes (default); hgimg1: the SDK's format, "
                         "for plugins after SDK 0.6.0 and apps from 0.1.5 on")
    a = ap.parse_args(argv)
    payload = Path(a.binary).read_bytes()
    if payload[:4] != b"\x7fELF":
        print("not an ELF binary", file=sys.stderr)
        return 1
    try:
        image = hgimg1(a.version, a.board, payload) if a.format == "hgimg1" else envelope(a.version, a.board, payload)
    except ValueError as exc:
        print(f"cannot make the image: {exc}", file=sys.stderr)
        return 1
    Path(a.out).write_bytes(image)
    print(f"{a.out}: {a.format}, {a.version} for {a.board}, {len(payload)} bytes of app")
    return 0


if __name__ == "__main__":
    sys.exit(main())
