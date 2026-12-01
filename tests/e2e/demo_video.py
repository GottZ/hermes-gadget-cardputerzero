"""The store's demo video, recorded on a real CardputerZero.

The panel's framebuffer is read back continuously over SSH (about 10 frames a
second) while a scripted run goes through: the launcher with the app's icon,
the first-start setup typed on the device's keyboard (key events written to
its keyboard node), pairing, a typed question with a streamed answer,
push-to-talk (a spoken question played through the speaker, listening,
thinking, the spoken answer), a card, a question answered with "no", the app
menu, and leaving with a long ESC back to the launcher. The sound track is the
device's microphone, kept only while the app speaks. The Hermes address is
pixelated on the setup frames.

The configuration in use on the device is set aside and put back byte for
byte afterwards; the app is started again with it.

    python tests/e2e/demo_video.py --target ssh:USER@DEVICE --listen ADDR --port 18766 \\
        --remote-dir /home/USER/hgcz-test --out out/demo-video.mp4
"""

from __future__ import annotations

import argparse
import asyncio
import shlex
import subprocess
import sys
import threading
import time
import wave
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import e2e  # noqa: E402
import store_shots  # noqa: E402
from hermes_gadget_plugin.hub import DeviceHub  # noqa: E402
from hermes_gadget_plugin.store import DeviceStore  # noqa: E402

FRAME = 320 * 170 * 2
CONFIG = "~/.config/hermes-gadget/config.json"
STATE = "~/.local/state/hermes-gadget"
# 0.1.0 kept its directories under the package's old name; the app takes them
# over when the new ones are missing, so they go aside with the others.
LEGACY = ("~/.config/hermes-gadget-cz", "~/.local/state/hermes-gadget-cz")
LEGACY_ASIDE = "".join(f"test -d {d} && mv {d} {d}.aside; " for d in LEGACY)
LEGACY_BACK = "".join(f"test -d {d}.aside && mv {d}.aside {d}; " for d in LEGACY)


class Grabber:
    """Frames of the panel with the device's time of each read. The device reads
    the panel at most every 0.12 s (what the link carries without a backlog) and
    stops when the stop file appears; the stream is read to its end."""

    def __init__(self, dest: str, path: Path, stop_file: str):
        self.path, self.dest, self.stop_file = path, dest, stop_file
        self.times: list[float] = []
        subprocess.run(["ssh", "-o", "BatchMode=yes", dest, f"rm -f {stop_file}"], check=False)
        self.proc = subprocess.Popen(
            ["ssh", "-o", "BatchMode=yes", dest,
             f"while [ ! -e {stop_file} ]; do printf '%020.6f' $(date +%s.%N); head -c 108800 /dev/fb_lcd || break; "
             f"sleep 0.12; done"],
            stdout=subprocess.PIPE)
        self.thread = threading.Thread(target=self.run, daemon=True)
        self.t0 = time.monotonic()
        self.dev0 = None
        self.thread.start()

    def run(self):
        with open(self.path, "wb") as f:
            while True:
                head = self.proc.stdout.read(20)
                buf = self.proc.stdout.read(FRAME)
                if len(head) < 20 or len(buf) < FRAME:
                    break
                stamp = float(head)
                if self.dev0 is None:  # the first read: device time to host time
                    self.dev0 = stamp - (time.monotonic() - self.t0)
                f.write(buf)
                self.times.append(stamp - self.dev0)

    def end(self):
        subprocess.run(["ssh", "-o", "BatchMode=yes", self.dest, f"touch {self.stop_file}"], check=False)
        self.thread.join(30)
        self.proc.terminate()
        subprocess.run(["ssh", "-o", "BatchMode=yes", self.dest, f"rm -f {self.stop_file}"], check=False)


class VideoBrain(store_shots.DemoBrain):
    def __init__(self, answer_wav: Path):
        super().__init__()
        with wave.open(str(answer_wav)) as w:
            self.answer_rate = w.getframerate()
            self.answer_pcm = w.readframes(w.getnframes())
        self.speaking: list[tuple[float, float]] = []
        self.t0 = time.monotonic()

    async def _answer(self, session, heard):
        turn = f"t{len(self.texts) + len(self.utterances)}"
        await session.turn_start(turn)
        if heard:
            await session.send_transcript(heard)
        await session.send_status("Checking the forecast")
        await asyncio.sleep(2.0)
        words = store_shots.ANSWER.split(" ")
        for i in range(1, len(words) + 1):
            await session.send_delta(" ".join(words[:i]), turn=turn)
            await asyncio.sleep(0.05)
        if heard:  # the voice turn is answered aloud
            start = time.monotonic() - self.t0
            out = await session.play_pcm(self.answer_pcm, self.answer_rate, turn=turn)
            await session.send_reply(store_shots.ANSWER, turn=turn)
            await out.wait_played()
            self.speaking.append((start, time.monotonic() - self.t0 + 0.6))
        else:
            await session.send_reply(store_shots.ANSWER, turn=turn)
        await session.turn_end(turn)


def keys_for(text: str) -> list[str]:
    return [e2e.KEY_OF.get(c) or ("SPACE" if c == " " else ("LEFTSHIFT+" + c if c.isupper() else c.upper()))
            for c in text]


async def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--target", required=True)
    ap.add_argument("--listen", required=True)
    ap.add_argument("--port", type=int, default=18766)
    ap.add_argument("--remote-dir", required=True)
    ap.add_argument("--question", default="build/tts/question.wav")
    ap.add_argument("--answer", default="build/tts/answer.wav")
    ap.add_argument("--work", default="build/video")
    ap.add_argument("--out", required=True)
    a = ap.parse_args()
    work = Path(a.work).resolve()
    work.mkdir(parents=True, exist_ok=True)
    dest = a.target.split(":", 1)[1]
    brain = VideoBrain(Path(a.answer))
    hub = DeviceHub(DeviceStore(work / "hub"), brain, host=a.listen, port=a.port, path="/gadget")
    brain.hub = hub
    home = subprocess.run(["ssh", "-o", "BatchMode=yes", dest, "echo $HOME"], capture_output=True, text=True).stdout.strip()
    t = e2e.SshTarget(dest, f"{home}/.local/state/hermes-gadget/control.sock", a.remote_dir + "/shots",
                      start_cmd="launcher", stop_cmd="")
    run = e2e.Run(t, hub, brain, work)
    subprocess.run(["scp", "-q", "-o", "BatchMode=yes", a.question, f"{dest}:{a.remote_dir}/question.wav"], check=True)
    t.ssh(f"pidof hermes-gadget >/dev/null && python3 {a.remote_dir}/inject-keys.py ESC:3600; sleep 1.5; "
          f"test -f {CONFIG} && mv {CONFIG} {CONFIG}.aside; test -d {STATE} && mv {STATE} {STATE}.aside; {LEGACY_ASIDE}true")
    marks: dict[str, float] = {}
    await hub.start()
    rec = subprocess.Popen(["ssh", "-o", "BatchMode=yes", dest,
                            f"timeout -s INT 90 parecord --channels=1 --rate=16000 --format=s16le --file-format=wav "
                            f"{a.remote_dir}/video-audio.wav"])
    grab = Grabber(dest, work / "frames.raw", f"{a.remote_dir}/video.stop")
    brain.t0 = grab.t0
    try:
        await asyncio.sleep(1.5)  # the launcher, the app's tile in the middle
        await asyncio.to_thread(t.launch_from_launcher)
        for _ in range(40):
            if t.ssh(f"test -S {shlex.quote(t.sock)} && echo y") == "y":
                break
            await asyncio.sleep(0.3)
        await asyncio.sleep(0.8)
        marks["setup_from"] = time.monotonic() - grab.t0
        await asyncio.to_thread(t.inject, *keys_for(f"{a.listen}:{a.port}"), gap=0.04)
        await asyncio.to_thread(t.inject, "ENTER", "ENTER", "ENTER", "ENTER", gap=0.25)  # name, token, Test
        for _ in range(30):
            if "OK" in t.ctl("overlay"):
                break
            await asyncio.sleep(0.3)
        await asyncio.sleep(0.8)
        await asyncio.to_thread(t.inject, "ENTER")  # Save
        marks["setup_to"] = time.monotonic() - grab.t0
        await run.wait_screen("pairing", timeout=15)
        await asyncio.sleep(1.5)
        await brain.approve(store_shots.DEMO_CODE)
        await run.wait_screen("ready", timeout=15)
        await asyncio.sleep(1.2)
        await asyncio.to_thread(t.inject, *keys_for("What's the weather tomorrow?"), gap=0.04)
        await asyncio.sleep(0.6)
        await asyncio.to_thread(t.inject, "ENTER")
        await run.wait_screen("ready", timeout=25)
        await asyncio.sleep(1.5)
        marks["question_from"] = time.monotonic() - grab.t0
        await asyncio.to_thread(t.ssh, f"(python3 {a.remote_dir}/inject-keys.py TAB:4600 &) ; sleep 0.7; "
                                       f"paplay {a.remote_dir}/question.wav; sleep 1.0", 40)
        marks["question_to"] = time.monotonic() - grab.t0
        await run.wait_screen("responding", timeout=15)
        await run.wait_screen("ready", timeout=30)
        await asyncio.sleep(0.8)
        s = run.session()
        await s.show_card("Packing list", "For the trip on Saturday", ttl_s=0,
                          items=["Passport", "Charger", "Rain jacket", "Snacks"], progress=60, card_id="pack")
        await asyncio.sleep(2.5)
        await asyncio.to_thread(t.inject, "ESC")
        await s.ask("q-video", "Allow this command?", "git push origin main")
        await asyncio.sleep(2.2)
        await asyncio.to_thread(t.inject, "N")
        await asyncio.sleep(0.8)
        marks["menu_from"] = time.monotonic() - grab.t0
        await asyncio.to_thread(t.inject, "F2")
        await asyncio.sleep(2.0)
        await asyncio.to_thread(t.inject, "ESC")
        marks["menu_to"] = time.monotonic() - grab.t0
        await asyncio.sleep(0.6)
        await asyncio.to_thread(t.inject, "ESC:3600")  # leave: the launcher is back
        await asyncio.sleep(2.0)
    finally:
        grab.end()
        t.ssh("pkill -INT -x parecord; sleep 0.5")  # parecord closes the file properly on SIGINT
        await hub.stop()
        t.ssh(f"pidof hermes-gadget >/dev/null && python3 {a.remote_dir}/inject-keys.py ESC:3600; sleep 1.5; "
              f"rm -rf {CONFIG} {STATE}; test -f {CONFIG}.aside && mv {CONFIG}.aside {CONFIG}; "
              f"test -d {STATE}.aside && mv {STATE}.aside {STATE}; {LEGACY_BACK}true")
    rec.wait()
    subprocess.run(["scp", "-q", "-o", "BatchMode=yes", f"{dest}:{a.remote_dir}/video-audio.wav",
                    str(work / "audio.wav")], check=True)
    t.ssh(f"rm -f {a.remote_dir}/video-audio.wav")
    import json
    (work / "timeline.json").write_text(json.dumps({"times": grab.times, "marks": marks, "speaking": brain.speaking}))
    make_video(work, grab.times, marks, brain.speaking, Path(a.out))
    return 0


def read_pcm(path: Path):
    """16-bit mono PCM from a WAV, also one whose header sizes were never filled in."""
    import numpy as np
    data = path.read_bytes()
    rate = int.from_bytes(data[24:28], "little") if data[:4] == b"RIFF" else 16000
    at = data.find(b"data")
    pcm = data[at + 8:] if at >= 0 else data[44:]
    return rate, np.frombuffer(pcm[: len(pcm) // 2 * 2], dtype="<i2").astype(np.float32)


def make_video(work: Path, times: list[float], marks: dict, speaking: list, out: Path, fps: int = 10,
               max_seconds: float = 58.0):
    import numpy as np
    raw = np.fromfile(work / "frames.raw", dtype="<u2").reshape(-1, 170, 320)
    n = min(len(raw), len(times))
    duration = times[n - 1]
    # Constant rate: the newest frame at each tick.
    idx = np.searchsorted(np.array(times[:n]), np.arange(0, duration, 1 / fps), side="right") - 1
    frames = raw[np.clip(idx, 0, n - 1)].copy()
    # The Hermes address (field and status line) pixelated while the setup is on screen.
    a, b = int(marks.get("setup_from", 0) * fps) - 5, int(marks.get("setup_to", 0) * fps) + 3
    for f in frames[max(0, a):b]:
        for y0, y1 in ((29, 49), (132, 146)):
            block = f[y0:y1].astype(np.uint32)
            f[y0:y1] = np.repeat(np.repeat(block[::8, ::8], 8, axis=0)[: y1 - y0], 8, axis=1)[:, :320].astype(np.uint16)
    # The app menu names the server under its first row: pixelated wherever the menu is up
    # (its selected first row's bar colour at both ends of that row).
    bar = ((24 & 0xF8) << 8) | ((31 & 0xFC) << 3) | (42 >> 3)
    for f in frames:
        if f[22, 310] == bar and f[38, 310] == bar:
            block = f[29:41]
            f[29:41] = np.repeat(np.repeat(block[::8, ::8], 8, axis=0)[:12], 8, axis=1)[:, :320]
    frames.astype("<u2").tofile(work / "video.raw")
    # Sound: the microphone only while the app spoke, lifted to a listenable level.
    rate, pcm = read_pcm(work / "audio.wav")
    keep = np.zeros_like(pcm)
    lag = 0.0  # parecord starts with the frame grabber, give or take a moment
    windows = list(speaking)
    if "question_from" in marks:  # the spoken question, played through the speaker
        windows.append((marks["question_from"], marks["question_to"]))
    for s, e in windows:
        i, j = int((s + lag) * rate), int((e + lag) * rate)
        keep[i:j] = pcm[i:j]
    peak = np.abs(keep).max() or 1
    keep = np.clip(keep * (0.5 * 32767 / peak), -32767, 32767).astype("<i2")
    with wave.open(str(work / "audio-gated.wav"), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(keep.tobytes())
    out.parent.mkdir(parents=True, exist_ok=True)
    # The store wants a short video: a run longer than max_seconds plays a little faster.
    speed = max(1.0, (len(frames) / fps) / max_seconds)
    subprocess.run(["ffmpeg", "-y", "-loglevel", "error", "-f", "rawvideo", "-pix_fmt", "rgb565le", "-s", "320x170",
                    "-r", str(fps), "-i", str(work / "video.raw"), "-i", str(work / "audio-gated.wav"),
                    "-filter_complex", f"[0:v]setpts=PTS/{speed:.4f},scale=960:510:flags=neighbor[v];"
                                       f"[1:a]afftdn=nf=-40,loudnorm=I=-20:TP=-2,atempo={speed:.4f},apad[a]",
                    "-map", "[v]", "-map", "[a]", "-r", str(fps), "-c:v", "libx264", "-pix_fmt", "yuv420p",
                    "-crf", "26", "-preset", "slow", "-c:a", "aac", "-b:a", "48k", "-shortest",
                    "-movflags", "+faststart", str(out)], check=True)
    print(f"{out}: {len(frames) / fps / speed:.1f} s (x{speed:.2f}), {out.stat().st_size} bytes, {n} frames grabbed")


if __name__ == "__main__":
    sys.exit(asyncio.run(main()))
