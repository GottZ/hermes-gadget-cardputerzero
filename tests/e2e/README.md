# End-to-end runs

`e2e.py` starts the SDK's device hub (the code the Hermes gateway runs) with the
development server's scripted brain, starts or reaches the app, and walks through
pairing, a typed message with a streamed reply, cards, an image, a question, a
choice, device actions, sensors and events, voice, the dashboard and widgets,
settings and the key page, the profile grid with a thumbnail (F12, the arrow keys,
Enter, TAB, ESC) and a profile's colour face, interpreter mode, diagnostics, the camera,
a new session and a reconnect. Each visible state is saved as a PNG.

## On this computer (headless, audio through WAV files)

```bash
python3 -m venv .venv && .venv/bin/pip install -e "third_party/hermes-gadget-sdk[dev,images]"
cmake -S . -B build/lead -G Ninja && ninja -C build/lead hermes-gadget
.venv/bin/python tests/e2e/e2e.py --binary build/lead/hermes-gadget --out docs/screenshots/host
```

`--language de` (or `es`, `zh`, `ja`) runs the same steps with the screen in that
language; Chinese and Japanese then run in the program's build with the 12x12 font. One
step changes the language while the app runs, through both builds and back.

## An update over Hermes

`--update-image` adds the step that sends an update the way `hermes gadget update` does:
the app installs it, restarts into it on probation and confirms it once it is back at
the hub. The image must carry a build that reports a newer version:

```bash
cmake -S . -B build/upd -G Ninja -DCZ_VERSION_OVERRIDE=0.1.6 -DCZ_BUILD_TESTS=OFF && ninja -C build/upd hermes-gadget
tools/make-update.py build/upd/hermes-gadget 0.1.6 -o build/upd/esp32.bin                   # the envelope
tools/make-update.py build/upd/hermes-gadget 0.1.6 --format hgimg1 -o build/upd/hgimg1.bin  # HGIMG1
.venv/bin/python tests/e2e/e2e.py --binary build/lead/hermes-gadget \
    --update-image build/upd/hgimg1.bin --update-version 0.1.6 --only pairing "update over"
```

The hub is the submodule's: it takes HGIMG1 from SDK `32ce707` on. The released plugin
(SDK 0.6.0) takes only the envelope.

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
