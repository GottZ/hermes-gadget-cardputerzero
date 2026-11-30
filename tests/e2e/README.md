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
cmake -S . -B build/lead -G Ninja && ninja -C build/lead hermes-gadget-cz
.venv/bin/python tests/e2e/e2e.py --binary build/lead/hermes-gadget-cz --out docs/screenshots/host
```

## On a CardputerZero

The app is installed from its package and started by the launcher, as a user
would start it. The hub listens on an address the device can reach; the app is
driven through its control socket over SSH (`hermes-gadget-cz ctl ...`), and
screenshots are read back from the panel's framebuffer. `tools/device-e2e.sh`
does the whole sequence; see its header.
