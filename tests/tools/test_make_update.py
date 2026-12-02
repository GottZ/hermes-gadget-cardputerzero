"""tools/make-update.py against the SDK's own code for update images (plugin/ota.py at the
pinned submodule): its HGIMG1 output is byte for byte what `ota.pack_image` (the SDK's
`hermes-gadget pack-update`) writes, it refuses what pack_image refuses, and the plugin's
`inspect_image` reads the version and board back from both formats.

    python3 -I tests/tools/test_make_update.py [third_party/hermes-gadget-sdk]

Run by ctest (cz_make_update). Plain asserts, no test framework: the SDK's plugin package is
loaded from the submodule by path, so no virtual environment is needed.
"""

from __future__ import annotations

import importlib.util
import os
import random
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def load(name: str, path: Path, package_dir: Path | None = None):
    spec = importlib.util.spec_from_file_location(
        name, path, submodule_search_locations=[str(package_dir)] if package_dir else None)
    mod = importlib.util.module_from_spec(spec)
    sys.modules[name] = mod
    spec.loader.exec_module(mod)
    return mod


def main() -> int:
    sdk = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "third_party/hermes-gadget-sdk"
    load("hermes_gadget_plugin", sdk / "plugin/__init__.py", sdk / "plugin")
    ota = load("hermes_gadget_plugin.ota", sdk / "plugin/ota.py")
    mk = load("make_update", ROOT / "tools/make-update.py")
    rnd = random.Random(5)
    elf = b"\x7fELF" + rnd.randbytes(70_000)
    checks = 0

    # HGIMG1: the same bytes as the SDK's writer, for ordinary and edge-length fields.
    cases = [
        ("0.1.5", "cardputer-zero", elf),
        ("0.1.5-β", "cardputer-zero", elf),          # UTF-8 beyond ASCII
        ("9" * 31, "cardputer-zero", elf),               # the longest version the field holds
        ("0.2.0", "b" * 63, b"\x7fELF"),                 # the longest board, a tiny payload
    ]
    for version, board, payload in cases:
        ours = mk.hgimg1(version, board, payload)
        sdks = ota.pack_image(payload, version=version, board=board)
        assert ours == sdks, f"HGIMG1 differs from pack_image for {version!r}/{board!r}"
        img = ota.inspect_image(ours)
        assert (img.version, img.board) == (version, board), (img.version, img.board)
        checks += 2

    # What pack_image refuses, make-update refuses too.
    refused = [("9" * 32, "cardputer-zero", elf), ("", "cardputer-zero", elf), ("0.2.0", "", elf),
               ("0.2.0", "b" * 64, elf), ("0.2\0.1", "cardputer-zero", elf), ("0.2.0", "cardputer-zero", b"")]
    for version, board, payload in refused:
        try:
            ota.pack_image(payload, version=version, board=board)
            sdk_refuses = False
        except ota.UpdateError:
            sdk_refuses = True
        try:
            mk.hgimg1(version, board, payload)
            we_refuse = False
        except ValueError:
            we_refuse = True
        assert sdk_refuses and we_refuse, (version[:40], board[:70], len(payload), sdk_refuses, we_refuse)
        checks += 1

    # The command line: --format hgimg1 writes pack_image's bytes; the default writes the envelope,
    # which the plugin (this one and every release before it) reads as this board's firmware.
    with tempfile.TemporaryDirectory(dir=os.getcwd()) as tmp:
        binary = Path(tmp) / "hermes-gadget"
        binary.write_bytes(elf)
        out = Path(tmp) / "img.bin"
        assert mk.main([str(binary), "0.1.5", "--format", "hgimg1", "-o", str(out)]) == 0
        assert out.read_bytes() == ota.pack_image(elf, version="0.1.5", board="cardputer-zero")
        assert mk.main([str(binary), "0.1.5", "-o", str(out)]) == 0
        env = out.read_bytes()
        assert env[0] == 0xE9 and not env.startswith(ota.HGIMG_MAGIC)
        img = ota.inspect_image(env)
        assert (img.version, img.board) == ("0.1.5", "cardputer-zero"), (img.version, img.board)
        assert mk.main([str(binary), "0.1.5", "--format", "hgimg1", "--board", "b" * 64, "-o", str(out)]) == 1
        checks += 4

    print(f"make-update: {checks} checks against the SDK's plugin/ota.py, 0 failed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
