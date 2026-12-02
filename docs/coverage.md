# Coverage: the Hermes Gadget SDK on the CardputerZero

Reference: the SDK at the pinned commit `1178e2ec` (`docs/features.md`,
`docs/protocol.md`, `firmware/core/include/hg/hal.hpp`). Every row says where this
app implements the item and how it was checked, on 2026-11-30.

**Levels**

| Level | Meaning |
|---|---|
| **D** | Executed on a real CardputerZero (Raspberry Pi CM0, Debian 13, launcher 0.6.111), started from the launcher, checked by machine (hub records, panel read-back, sysfs, recordings) |
| **D·U** | Executed on the device; part of it needs a person's eyes or ears ([acceptance checklist](acceptance-checklist.md) step) |
| **Q** | Executed with the arm64 build under qemu-aarch64 (Debian trixie arm64 libraries), headless, audio through files |
| **H** | Executed on the x86-64 host: end-to-end against the SDK hub, or unit tests |
| **R** | Read only (code or documentation), not executed |
| **—** | Not implemented here; the reason is given |

**Runs behind the levels**

| Run | Result | Evidence |
|---|---|---|
| Unit tests (host) | port 52, net 39 (35 without TLS), audio 63, periph 48 cases; 0 failed (audio with `tests/audio/pulse_server.sh`: the same 63 against a PipeWire null sink) | `ctest` in a host build; net also under ASan/UBSan/TSan |
| SDK core tests (host, unchanged core) | 738 cases, 0 failed | `hg_core_tests` at the pinned commit |
| SDK core tests with this port's patches (0.1.4) | 739 cases, 1 failed; with the 12x12 font 21 cases, 2 failed. All failures are one-line texts of the new languages (and two Spanish ones) that are wider than a round or font-scale-2 panel, none on 320x170, and a caption test that was never run with that font before | `hg_core_tests`, `hg_cjk_tests` in an SDK checkout with `patches/sdk/core` and `patches/sdk/dev` |
| Unit tests of 0.1.4 (host) | port 67 and, in the wide build, 16 cases; net, audio, periph as above; 0 failed | `ctest` in a host build |
| E2E host in English, German, Chinese, Japanese (0.1.4) | 30 of 30 steps in each language, the step that changes the language through both builds included | `tests/e2e/e2e.py --language de|zh|ja` |
| E2E host (`tests/e2e/e2e.py`) | 28 of 28 steps | [screenshots/host](screenshots/host) |
| E2E arm64 under qemu | 28 of 28 steps | [screenshots/qemu](screenshots/qemu) |
| E2E on the CardputerZero (final run) | 28 of 28 steps; plus 3 of 3 (colour face, resting clock) | [screenshots/device](screenshots/device) |
| Store screenshots on the device (Fn+J) | 10 taken, static screens identical to the panel read-back | `store-submission/screenshots/` |
| Store policy (store's own scripts) | paths and metadata accepted; only `REPLACE-ME` placeholders left | `packaging/check-store-policy.sh` |

## HAL interfaces (`hg/hal.hpp`)

| Interface | Implementation | Level | How it was checked |
|---|---|---|---|
| `Display` (framebuffer, `flush`) | `PanelDisplay` on `/dev/fb_lcd` (panel-mipi-dbi fbdev, RGB565 320x170) + `Overlay` | D | Every device screenshot is the panel memory read back; Fn+J PNGs equal the read-back on static screens (0 pixels differ); rotation and 32 bpp in unit tests (H) |
| `Display::set_backlight` | sysfs `backlight` (0-100) | D | `screen.brightness` 40 and 100 read back from sysfs as 40 and 100; screen timeout: backlight 0, any key 100 |
| `AudioIn` | `PulseMic` (PipeWire) | D | A 1 kHz tone from the speaker reached the hub in the upload, 58 dB over neighbouring frequencies; level only -71 dBFS (see "Findings") |
| `AudioOut` | `PulseSpeaker` | D·U (3) | A 1.5 kHz tone streamed by the hub was played and heard by the microphone, 48.6 dB over neighbours; loudness and quality need a listener |
| `AudioDecoder` | `OpusDecoder` (libopus) | D | The hello lists `opus`; the hub sends Opus when the device lists it and the host has libopus (`plugin/hub.py:211`, `opus.available()` true); the 1.5 kHz loop above went through it; Opus round trips in unit tests (H) |
| `Transport` | `WsTransport` (RFC 6455, OpenSSL) | D (ws) · H (wss) | All device runs over `ws://`; `wss://` with certificate and host-name checks in unit tests only |
| `Storage` | `FileStorage` (`device.json`, 0600, atomic) | D | The device key survives restarts: the same device id across runs and after the update restart |
| `System` | `LinuxSystem` (monotonic clock, getrandom, log ring, local time) | D | Resting clock face shows the device's time; `diag` returns the log |
| `Power` | `SysfsPower` (bq27220) | D | Hub sensors (battery 99 %, 4148 mV, charging 0) match sysfs `capacity` 99; `power_off` not executed (it would switch the device off) |
| `Camera` | `RpicamCamera` (rpicam-vid subprocess) | D·U (8) | `camera.capture` returned 640x480 RGB565; the live view's process ran and delivered frames at about 10 fps (6.2 MB in 9 s); the pictures were black because the lens lay on the table (luma mean 0.9 of 255), so the image itself needs a person; the live view draws frames (host, fake camera) |
| `Updater` | `SlotUpdater` (opt-in) | D | `hermes gadget update` path: 0.1.0 to 0.1.1 installed through the unchanged plugin, restarted on probation, reconnected, confirmed |
| Motion (`App::on_motion`) | `ImuReader` (IIO bmi270) | D·U (7) | Samples reach the core (`face_down: false` lying screen up); turning it face down needs a person |

## Inputs

| Item | Level | How |
|---|---|---|
| Keyboard (evdev, no grab) | D | Key events written to the device's own keyboard node (`/dev/input/event3`): typing with Shift and Sym symbols, Enter, ESC, F-keys, Ctrl+N, Fn+J, a held TAB; the launcher kept its long-ESC exit |
| TALK = held TAB / Space | D | Listening screen while held, upload on release |
| Short ESC = back, long ESC left to the launcher | D | ESC injected in the core's settings (opened from the F2 menu, one row down): back in the menu on "Gadget settings", a second ESC home; the app ends with the launcher's 3 s ESC and the launcher is back afterwards |
| Fn+S / Fn+D / Fn+A = the device's volume | D | Injected key codes 114/115/113 with the app started from the launcher: the default sink went 75 → 70 → 60 → 70 %, muted and unmuted at 70 %, the notice showed the system's value; set to 50 % from outside, the next Fn+D gave 60 %. Over the control socket: the core's `volume` setting followed every change, `set volume` 60/0/70 set 60 %, mute, 70 %, and a reload of the core's settings left an outside change alone |
| Key feel, Fn/Sym latching | — | Needs fingers (checklist 4) |

## Protocol messages (`docs/protocol.md`)

| Message | Direction | Level | Step |
|---|---|---|---|
| `hello` (caps: display 320x170, mic 16 kHz, speaker 24 kHz pcm16+opus with `buffer_ms`, inputs talk/cancel/up/down, card, choice, dashboard v2, faces v2 with frames, profiles, interpret, ota; actions) | → | D | hello capabilities |
| `challenge` / `auth` (key, then HMAC) / `welcome` | ↔ | D | pairing, reconnect |
| `pairing` / `paired` | ← | D | pairing |
| `unpaired` (incl. `reason: routed`) | ← | R | handled by the core unchanged; not sent by the test hub |
| `profile.select` / `profile` / `profiles` | ↔ | D | Hermes profiles (F12) |
| `face` (one-colour) | ← | R | the core takes it; the test hub sent colour faces |
| `face.start` / `face.end` (colour, blink and talk frames) | ← | D | profile "ops": 3976 avatar-blue pixels on the panel |
| `face.thumb.*` | ← | — | the core offers thumbnails only on touchscreens (SDK, `app.cpp:419`); upstream proposal 0002 |
| `text` | → | D | typed message |
| `audio.start` / binary audio / `audio.end` | → | D | voice, acoustic loop |
| `audio.cancel` | → | H | core unit tests; a short ESC during recording in the core's own tests |
| `cancel` | → | H | short ESC on Thinking (unit test) |
| `session.new` | → | D | Ctrl+N |
| `turn.start` / `turn.end` / `transcript` / `status` / `reply.delta` / `reply` | ← | D | typed message, voice, store screenshots |
| `notice` | ← | D | notice |
| `prompt` / `prompt.reply` | ↔ | D | yes/no question (key `y`) |
| `prompt.close` | ← | R | core |
| `choice` / `choice.reply` | ↔ | D | choice (key `2`) |
| `choice.close` | ← | R | core |
| `interpret` / `interpret.flip` / `interpret.stop` | ↔ | D | interpreter mode (short ESC flips) |
| `audio.start` / binary / `audio.end` / `audio.abort` (to the device) | ← | D | voice loopback, acoustic loop; `audio.abort` on barge-in in core tests (H) |
| `display` (card, `items`, `progress`, `qr`, `id` in place) | ← | D | cards |
| `image.start` / binary image / `image.end` | ← | D | image |
| `state` (sensors) / `state` (`display_sleeping`) | → | D | sensors; screen timeout |
| `event` (`notify`) | → | D | `door.opened` with notify; `timer.done`; `headphones`; `ir.learned` |
| `action` / `action.result` | ↔ | D | `face.set`, `screen.brightness`, `speaker.volume`, `timer.start`, `camera.capture`, `ir.send`, `ir.learn` |
| `dashboard` v1/v2 (sessions, tiles, widgets) | ← | D | dashboard and widgets |
| `ota.offer` / `ota.ready` / `ota.begin` / `ota.ack` / `ota.end` / `ota.done` | ↔ | D | update over Hermes |
| `ota.error` / `ota.abort` | ↔ | H | updater unit tests (wrong board, foreign payload, too large) |
| `diag` | ↔ | D | diagnostics, app log |
| `ping` / `pong` | ↔ | D | every run (heartbeats during long steps) |
| Phone app over Bluetooth (BLE service) | — | — | off on every SDK board; the OS's BlueZ would be the way here |

## Features (`docs/features.md`)

| Feature | Level | Note |
|---|---|---|
| Hold to talk; tap to talk (`talk_mode`) | D (hold) · R (tap) | hold on the device; tap mode is the core's VAD, unchanged |
| Spoken replies; a face that talks | D·U (3) | speaking screen and audio path checked; sound quality needs a listener |
| A face with moods (`face.set`) | D | face-happy screenshot |
| Interrupt and cancel; new conversation | D | short ESC, Ctrl+N (the core's 2 s CANCEL hold is left out: a long ESC ends the app, DESIGN.md) |
| Read a reply before the speech ends; missed reply comes back; long tasks | R | core behaviour, unchanged; Up/Down scroll (H) |
| Interpreter | D | |
| Confirmation questions; pick an answer | D | `y`/`n`, digits, Enter |
| Cards and pictures; lists, progress, QR | D | |
| Music, radio and sounds (`gadget_play`) | D | the speaker path is the same stream (hub `play_pcm`); a real file was not played |
| Timers | D | timer-running, alarm, `timer.done` |
| Device actions | D | core actions plus `camera.capture`, `ir.send`, `ir.learn` |
| Scheduled messages | R | needs a Hermes cron job; the app must be open (no background service, DESIGN.md) |
| Photos (`camera.capture`) | D·U (8) | |
| Status screens; resting clock | D | |
| Round-screen ring | — | rectangular panel |
| A face for each Hermes profile; colour faces that blink and talk | D | |
| Your own face (`gadget-face.bin`) | R | same `face` path as above |
| Settings menu; hardware checks | D (menu) · D·U (12) | microphone/speaker/display checks in the menu need a person |
| Screen timeout | D | dim, dark, any key wakes |
| Device language; Chinese text | H | English, Spanish, German, Chinese, Japanese; German, Chinese and Japanese are this port's patches to the core. The 12x12 font is a second build inside the program, used for Chinese and Japanese (DESIGN.md, "Languages and two line pitches") |
| Battery indicator, estimate, low battery alert, charging screen, full notice | D (readings) · R (screens) | readings at the hub; the alert screens need a discharging battery |
| Power off | R | `systemctl poweroff` as the user; polkit decides; not executed |
| Screen off with PWR | R | F10 calls the core's power key; not run on the device |
| Light sleep while dozing | — | ESP32 only; the loop waits 100 ms while dozing |
| Face-down sleep | D·U (7) | motion reaches the core; turning it over needs a person |
| Touch to talk, touch wakes, swipe gestures | — | no touchscreen |
| Talk from a dark screen, double press home | R | core settings, keys reach `on_button` |
| Knob and scroll buttons | D | arrow keys, F/Z/X/C |
| Browser installer; Wi-Fi setup from a phone; several Wi-Fi networks; tailnet | — | the OS owns Wi-Fi (NetworkManager, launcher settings) and VPNs; the app reports the Wi-Fi it is on |
| Updates over the air | D | opt-in, see `Updater` |
| A recording survives a lost connection | R · H | recording buffer on (2 MB); the core's own tests |
| Short network stalls; slow links; why a connection dropped; diagnostics report | D | reconnect step; `diag` |
| Profile grid, profiles per page, pictures for each profile | — | touch-only in the SDK; F12 switches profiles one by one; upstream proposal 0002 |
| Approval in each profile; one profile per gadget; Bot Chat; clear refusals | R | host side and core, unchanged |
| Sessions on the device; status tiles; home-screen widgets | D | dashboard and widgets |
| Gadgets tab, Hermes Desktop page, device commands, speech language, faster replies | R | host side |
| Desktop simulator, scripted runs, demo server | H | the SDK's own; the e2e harness uses its hub |
| Raspberry Pi client | — | this app replaces it on the CardputerZero |
| Home Assistant and MQTT | — | examples for the SDK's Python Linux client |
| Your own board or action | D | this port; IR and camera actions |

## CardputerZero hardware

| Part | Level | How |
|---|---|---|
| Panel 320x170 | D·U (1) | read-back; sharpness and colours need eyes |
| Keyboard | D | see Inputs |
| Microphone, speaker | D·U (3) | acoustic loops |
| Headphone jack | D·U (10) | the switch state reaches the hub (`headphones: 0`); plugging needs a person |
| Camera IMX219 | D·U (8) | frames flow; image content needs light and eyes |
| IMU BMI270 / compass BMM150 | D·U (7) | readings at the hub (`heading_deg` 352-354, `imu_temp_c`); axis orientation and heading accuracy need a person |
| Fuel gauge BQ27220 | D | readings match sysfs |
| IR transmitter | D·U (9) | the driver accepted an NEC frame (120 ms); whether light left the LED needs a receiver |
| IR receiver | D·U (9) | opened and listened; its own transmitter's reflection did not reach it (`no IR signal within 6 s`); needs a remote control |
| RTC | R | the clock face shows the system time (D); that the RX8130 keeps it while powered off was not tested |
| Wi-Fi | D | `wifi_rssi_dbm` at the hub; the default-route watch |
| Bluetooth | — | not used |

## Memory (352 MB device, about 140 MB available with the desktop running)

| State | App RSS | Other |
|---|---|---|
| Idle, connected | 9.5 MB | |
| During the test run (voice, faces, images) | 11.6-12.5 MB | |
| Camera open | 11.6 MB | rpicam-vid 63 MB, only while the camera screen is open |
| Under qemu (for comparison) | 31 MB | includes the emulator |

## Findings

1. **Microphone level.** The tone from the device's own speaker arrived at about
   -71 dBFS (parecord, outside the app, measured the same order: -78 to -80 dBFS for a
   -14 dBFS tone). The system's capture path is set low (ADC PGA 24 dB, ALC off). The
   app does not change system mixers; `"audio": {"mic_gain": N}` adds software gain.
   Whether speech recognition needs it is for the acceptance check (step 3).
2. **A click at the start of a recording** (about -18 dBFS in the first 0.4 s) when the
   capture stream opens. Push-to-talk is not affected; tap mode's VAD might hear it.
3. **The launcher's own screenshot key does nothing while an app runs**; the app
   handles Fn+J itself and saves to `~/Pictures/Screenshots`.
