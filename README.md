# Hermes Gadget for the M5Stack CardputerZero

Hold TAB, ask your own [Hermes Agent](https://github.com/NousResearch/hermes-agent),
hear and read the answer, or just start typing. A store app for the
[M5Stack CardputerZero](https://docs.m5stack.com/en/CardputerZero) that runs the
[Hermes Gadget SDK](https://github.com/Adolanium/hermes-gadget-sdk)'s device core
natively on the device's Linux and gives it the CardputerZero's screen, keyboard,
microphone, speaker, camera, IMU, battery gauge and infrared as a complete Hermes Gadget.

![The app on a CardputerZero: ready, composing a message, a card with a list and progress](docs/screenshots/device/02-ready.png)
![](docs/screenshots/device/08-compose.png)
![](docs/screenshots/device/10-card-list.png)

*Screenshots read back from a real CardputerZero's panel.*

Built on the [Hermes Gadget SDK](https://github.com/Adolanium/hermes-gadget-sdk) by
Adolanium (MIT): this app runs the SDK's device core unchanged and adds the
CardputerZero port around it.

- **Design and decisions:** [DESIGN.md](DESIGN.md)
- **What is covered, and how it was checked:** [docs/coverage.md](docs/coverage.md)
- **Checking it at a device:** [docs/acceptance-checklist.md](docs/acceptance-checklist.md)
- **Store submission (prepared, not submitted):** [store-submission/](store-submission/README.md)
- **Proposals for the SDK:** [upstream/](upstream/README.md)

## Use it

1. Install the package: from the store, or `sudo apt install ./hermes-gadget-cz_0.1.0_arm64.deb`.
2. Copy `/usr/share/hermes-gadget-cz/config.example.json` to
   `~/.config/hermes-gadget-cz/config.json` and set `server` to your Hermes gadget plugin
   (`hermes gadget info` on the Hermes computer prints the address).
3. Start **Hermes Gadget** in the launcher and approve the pairing code on the Hermes
   computer (`hermes gadget pair`).

Keys: hold **TAB** (or Space) to talk; type to write a message, **Enter** sends;
**ESC** cancels, closes or answers no; **y**/**n** answer a question, **1**-**6** pick an
answer; **Ctrl+N** new conversation; **F2** settings, **F3** sessions, **F4** widgets,
**F5** camera, **F12** next Hermes profile; **Fn+H** shows all keys. Hold **ESC** for
three seconds to leave (the launcher's gesture).

## Build

```bash
git clone --recurse-submodules <this repository> && cd hermes-gadget-cardputerzero
cmake -S . -B build -G Ninja && ninja -C build && (cd build && ctest)   # host build and unit tests
tools/build-arm64.sh                                                     # arm64 package in out/ (Docker)
tools/run-arm64.sh -- --version                                          # the arm64 binary under qemu
packaging/check-store-policy.sh                                          # the store's own checks
```

End-to-end runs against the SDK's device hub: [tests/e2e/README.md](tests/e2e/README.md).
Needs CMake 3.16+, a C++17 compiler, and the development files of libpulse, ALSA,
libopus, OpenSSL and zlib (the package build brings its own in the container).

## Affiliation and trademarks

This app is an **independent, community-made project**. It is not affiliated with,
endorsed by, sponsored by or supported by Nous Research or M5Stack. "Hermes",
"Hermes Agent", "Nous Research" and the Hermes Agent mascot are trademarks or brand
assets of Nous Research; they appear here to describe compatibility with Hermes
Agent. The app icon is the Hermes Agent mascot from the SDK; see [NOTICE](NOTICE).

## License

MIT ([LICENSE](LICENSE)). The Hermes Gadget SDK (a git submodule) and its third-party
parts keep their licenses; see [NOTICE](NOTICE). The MIT license grants no rights to
Nous Research's names or marks.
