# End-to-end runs

`e2e.py` starts the SDK's device hub (the code the Hermes gateway runs) with the
development server's scripted brain, starts or reaches the app, and walks through
pairing, a typed message with a streamed reply, cards, an image, a question, a
choice, device actions, sensors and events, voice, the dashboard and widgets,
settings and the key page, profiles with a colour face, interpreter mode,
diagnostics, the camera, a new session and a reconnect. Each visible state is saved
as a PNG.

## On this computer (headless, audio through WAV files)

```bash
python3 -m venv .venv && .venv/bin/pip install -e "third_party/hermes-gadget-sdk[dev,images]"
cmake -S . -B build/lead -G Ninja && ninja -C build/lead hermes-gadget
.venv/bin/python tests/e2e/e2e.py --binary build/lead/hermes-gadget --out docs/screenshots/host
```

`--language de` (or `es`, `zh`, `ja`) runs the same steps with the screen in that
language; Chinese and Japanese then run in the program's build with the 12x12 font. One
step changes the language while the app runs, through both builds and back.

## On a CardputerZero

The app is installed from its package and started by the launcher, as a user
would start it. The hub listens on an address the device can reach; the app is
driven through its control socket over SSH (`hermes-gadget ctl ...`), and
screenshots are read back from the panel's framebuffer. With `--direct` the
installed binary is started over SSH with its own configuration and state (the
user's stay untouched), keys go through the control socket:

```sh
.venv/bin/python tests/e2e/e2e.py --target ssh:USER@DEVICE --direct /usr/bin/hermes-gadget \
    --remote-dir /home/USER/hg-e2e/work --listen ADDR --port 18766 --out build/e2e-device-shots
```

The hub must be reachable from the device at ADDR:PORT. The acoustic steps play
through the device's sound server, at the volume the `speaker.volume` step set
(the device's own volume since 0.1.1).
