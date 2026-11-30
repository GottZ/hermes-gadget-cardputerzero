#!/usr/bin/env python3
"""Presses keys on the CardputerZero's own keyboard device, for tests run over SSH.

Writing input events to an evdev node hands them to every reader of that
device, exactly as if the key matrix had produced them: the launcher and the
app both see them, nothing is grabbed, and no virtual device is created.
Needs write access to the node (root).

    inject-keys.py RIGHT RIGHT ENTER          tap keys (names from linux/input-event-codes.h without KEY_)
    inject-keys.py ESC:3500                   hold ESC for 3.5 s (the launcher's exit gesture)
    inject-keys.py LEFTCTRL+N                 a chord
    inject-keys.py --device /dev/input/event3 --gap 0.3 TAB:2000

Runs with the system Python only (no third-party modules).
"""

import argparse
import os
import struct
import sys
import time

CODES = {
    "ESC": 1, "1": 2, "2": 3, "3": 4, "4": 5, "5": 6, "6": 7, "7": 8, "8": 9, "9": 10, "0": 11,
    "BACKSPACE": 14, "TAB": 15, "Q": 16, "W": 17, "E": 18, "R": 19, "T": 20, "Y": 21, "U": 22, "I": 23,
    "O": 24, "P": 25, "ENTER": 28, "LEFTCTRL": 29, "A": 30, "S": 31, "D": 32, "F": 33, "G": 34, "H": 35,
    "J": 36, "K": 37, "L": 38, "LEFTSHIFT": 42, "Z": 44, "X": 45, "C": 46, "V": 47, "B": 48, "N": 49,
    "M": 50, "LEFTALT": 56, "SPACE": 57, "F1": 59, "F2": 60, "F3": 61, "F4": 62, "F5": 63, "F6": 64,
    "F7": 65, "F8": 66, "F9": 67, "F10": 68, "F11": 87, "F12": 88, "SYSRQ": 99, "HOME": 102, "UP": 103,
    "PAGEUP": 104, "LEFT": 105, "RIGHT": 106, "END": 107, "DOWN": 108, "PAGEDOWN": 109, "INSERT": 110,
    "DELETE": 111, "MUTE": 113, "VOLUMEDOWN": 114, "VOLUMEUP": 115, "HELP": 138, "PLAYPAUSE": 164,
    "BRIGHTNESSDOWN": 224, "BRIGHTNESSUP": 225, "PRINT": 210,
}
EV_SYN, EV_KEY, EV_MSC, MSC_SCAN = 0, 1, 4, 4


def event(fd, etype, code, value):
    t = time.time()
    os.write(fd, struct.pack("llHHi", int(t), int((t % 1) * 1e6), etype, code, value))


def key(fd, code, down):
    event(fd, EV_KEY, code, 1 if down else 0)
    event(fd, EV_SYN, 0, 0)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--device", default="/dev/input/cardputer-zero-internal")
    ap.add_argument("--gap", type=float, default=0.25, help="seconds between keys")
    ap.add_argument("--hold", type=int, default=60, help="default hold in ms")
    ap.add_argument("keys", nargs="+")
    a = ap.parse_args()
    fd = os.open(a.device, os.O_WRONLY)
    try:
        for spec in a.keys:
            name, _, hold = spec.partition(":")
            names = name.upper().split("+")
            try:
                codes = [CODES[n] if n in CODES else int(n) for n in names]
            except (KeyError, ValueError):
                print(f"unknown key {name}", file=sys.stderr)
                return 2
            for c in codes:
                key(fd, c, True)
            time.sleep((int(hold) if hold else a.hold) / 1000)
            for c in reversed(codes):
                key(fd, c, False)
            time.sleep(a.gap)
    finally:
        os.close(fd)
    return 0


if __name__ == "__main__":
    sys.exit(main())
