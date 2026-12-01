"""First-run setup on a CardputerZero, with the keyboard only.

The app is started from the launcher with no configuration; the setup screen
is filled in with key events written to the device's keyboard node (the codes
its TCA8418 driver reports, the Sym-layer codes for : / . included), tested
against a wrong port, a name that does not resolve and the right hub, saved,
paired; then the hub is stopped to see the way out (F2), and started again.

The configuration that was there before is set aside and put back byte for
byte afterwards, and the app is started again with it.

    python tests/e2e/setup_e2e.py --target ssh:USER@DEVICE --listen ADDR --port 18766 \\
        --remote-dir /home/USER/hgcz-test --out docs/screenshots/device-setup
"""

from __future__ import annotations

import argparse
import asyncio
import json
import shlex
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import e2e  # noqa: E402
from hermes_gadget_plugin.hub import DeviceHub  # noqa: E402
from hermes_gadget_plugin.store import DeviceStore  # noqa: E402

CONFIG = "~/.config/hermes-gadget/config.json"
STATE = "~/.local/state/hermes-gadget"
SOCK = "~/.local/state/hermes-gadget/control.sock"
# 0.1.0 kept its directories under the package's old name; the app takes them
# over when the new ones are missing, so they go aside with the others.
LEGACY = ("~/.config/hermes-gadget-cz", "~/.local/state/hermes-gadget-cz")
LEGACY_ASIDE = "".join(f"test -d {d} && mv {d} {d}.aside; " for d in LEGACY)
LEGACY_BACK = "".join(f"test -d {d}.aside && mv {d}.aside {d}; " for d in LEGACY)


def keys_for(text: str) -> list[str]:
    out = []
    for ch in text:
        if ch in e2e.KEY_OF:
            out.append(e2e.KEY_OF[ch])
        elif ch.isupper():
            out.append("LEFTSHIFT+" + ch)
        elif ch.isalnum():
            out.append(ch.upper())
        else:
            raise ValueError(ch)
    return out


async def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--target", required=True)
    ap.add_argument("--listen", required=True)
    ap.add_argument("--port", type=int, default=18766)
    ap.add_argument("--remote-dir", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--work", default="build/setup-e2e")
    a = ap.parse_args()
    work, out = Path(a.work).resolve(), Path(a.out)
    work.mkdir(parents=True, exist_ok=True)
    out.mkdir(parents=True, exist_ok=True)
    dest = a.target.split(":", 1)[1]
    brain = e2e.Recorder()
    hub = DeviceHub(DeviceStore(work / "hub"), brain, host=a.listen, port=a.port, path="/gadget")
    brain.hub = hub
    home = subprocess_out(dest, "echo $HOME")
    sock = SOCK.replace("~", home)
    t = e2e.SshTarget(dest, sock, a.remote_dir + "/shots", start_cmd="launcher", stop_cmd="")
    run = e2e.Run(t, hub, brain, out)
    results = []

    def step(name, ok, detail=""):
        results.append((name, ok, detail))
        print(f"[{' ok ' if ok else 'FAIL'}] {name} {detail}")

    async def overlay() -> str:
        return await asyncio.to_thread(t.ctl, "overlay")

    async def wait_status(fragment: str, timeout: float = 20) -> str:
        end = time.monotonic() + timeout
        o = ""
        while time.monotonic() < end:
            o = await overlay()
            if fragment in o:
                return o
            await asyncio.sleep(0.4)
        raise AssertionError(f"waited for {fragment!r}; overlay says {o!r}")

    def inject(*specs, gap=0.12):
        t.inject(*specs, gap=gap)

    t.ssh(f"mkdir -p {a.remote_dir}/shots")
    # Aside: the configuration in use (kept byte for byte), and the running app (ended the user's way).
    t.ssh(f"pidof hermes-gadget >/dev/null && python3 {a.remote_dir}/inject-keys.py ESC:3600; sleep 1.5; "
          f"test -f {CONFIG} && mv {CONFIG} {CONFIG}.aside; test -d {STATE} && mv {STATE} {STATE}.aside; {LEGACY_ASIDE}true")
    try:
        await hub.start()
        # The launcher with the app's tile, then start it the way a user does.
        await asyncio.to_thread(t.launch_from_launcher)
        for _ in range(40):
            if t.ssh(f"test -S {shlex.quote(sock)} && echo y") == "y":
                break
            await asyncio.sleep(0.5)
        o = await wait_status("@overlay setup", 15)
        step("first start opens the setup", True, o)
        await run.shot("setup-first-start")
        # A wrong port: nothing answers.
        inject(*keys_for(f"{a.listen}:18799"), gap=0.08)
        await asyncio.sleep(0.4)
        await run.shot("setup-typed-address")
        inject("ENTER", "ENTER", "ENTER", "ENTER")  # name, token, Test, run it
        o = await wait_status("Nothing answers", 20)
        step("wrong port is named", True, o)
        await run.shot("setup-error-refused")
        # A name that does not resolve.
        inject("UP", "UP", "UP", "LEFTCTRL+U")
        inject(*keys_for("nosuchhost.invalid"), gap=0.08)
        inject("DOWN", "DOWN", "DOWN", "ENTER")
        o = await wait_status("does not resolve", 20)
        step("unknown name is named", True, o)
        # The hub.
        inject("UP", "UP", "UP", "LEFTCTRL+U")
        inject(*keys_for(f"{a.listen}:{a.port}"), gap=0.08)
        inject("DOWN", "DOWN", "DOWN", "ENTER")
        o = await wait_status("OK", 20)
        step("the hub answers", True, o)
        await run.shot("setup-test-ok")
        inject("ENTER")  # Save (focus moved there)
        await run.wait_screen("pairing", timeout=20)
        code = run.status().get("pairing_code", "")
        await run.shot("setup-then-pairing")
        cfg = t.ssh(f"cat {CONFIG}; stat -c %a {CONFIG}")
        step("saved to the configuration file", f"ws://{a.listen}:{a.port}/gadget" in cfg and cfg.endswith("600"), cfg)
        assert await brain.approve(code)
        await run.wait_screen("ready", timeout=20)
        step("paired after setup", True, f"code {code}")
        # The hub goes away: the screen offers the way out.
        await hub.stop()
        await run.wait_screen("connecting", "offline", "error", timeout=60)
        await asyncio.sleep(13)
        await run.shot("hub-away-hint")
        inject("F2")
        o = await wait_status("@overlay menu", 8)
        await run.shot("app-menu")
        step("F2 opens the app menu while the hub is away", True, o)
        inject("ENTER")  # Hermes connection
        o = await wait_status("@overlay setup", 8)
        await run.shot("setup-from-menu")
        inject("ESC")
        await hub.start()
        await run.wait_screen("ready", timeout=90)
        step("back online when the hub returns", True)
        inject("F2", "DOWN", "DOWN", "ENTER")  # Forget pairing: asks first
        await asyncio.sleep(0.6)
        await run.shot("forget-pairing-question")
        inject("ESC")
        o = await overlay()
        step("forget pairing asks, ESC keeps it", "@overlay menu" in o and run.status().get("paired"), o)
        inject("ESC")
    except Exception as exc:  # noqa: BLE001
        step("run", False, f"{type(exc).__name__}: {exc}")
    finally:
        # End the test app the user's way, put the configuration back, start the app again with it.
        t.ssh(f"pidof hermes-gadget >/dev/null && python3 {a.remote_dir}/inject-keys.py ESC:3600; sleep 1.5; "
              f"rm -rf {CONFIG} {STATE}; test -f {CONFIG}.aside && mv {CONFIG}.aside {CONFIG}; "
              f"test -d {STATE}.aside && mv {STATE}.aside {STATE}; {LEGACY_BACK}true")
        await asyncio.sleep(1.0)
        shot = out / "launcher.png"
        e2e_fb = subprocess_out(dest, "head -c 108800 /dev/fb_lcd | base64 -w0")
        save_fb(e2e_fb, shot)
        await hub.stop()
    ok = sum(1 for r in results if r[1])
    print(f"{ok} of {len(results)} checks passed")
    (work / "report.json").write_text(json.dumps(results, indent=2))
    return 0 if ok == len(results) else 1


def subprocess_out(dest: str, cmd: str) -> str:
    import subprocess
    return subprocess.run(["ssh", "-o", "BatchMode=yes", dest, cmd], capture_output=True, text=True,
                          timeout=60).stdout.strip()


def save_fb(b64: str, path: Path):
    import base64
    from PIL import Image
    raw = base64.b64decode(b64)
    rgb = bytearray()
    for i in range(0, len(raw) - 1, 2):
        c = raw[i] | raw[i + 1] << 8
        rgb += bytes(((c >> 8) & 0xF8, (c >> 3) & 0xFC, (c << 3) & 0xF8))
    Image.frombytes("RGB", (320, 170), bytes(rgb)).save(path)


if __name__ == "__main__":
    sys.exit(asyncio.run(main()))
