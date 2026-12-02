# Design: Hermes Gadget for the M5Stack CardputerZero

## Goal

A CardputerZero store app that turns the device into a complete Hermes Gadget:
everything the Hermes Gadget SDK's device side does (docs/features.md and
docs/protocol.md at the pinned SDK commit), on the CardputerZero's own
hardware, installable the way the CardputerZero store installs apps. The
coverage of that goal is tracked row by row in [docs/coverage.md](docs/coverage.md).

## The store's app model (what the app has to fit)

Sources: `CardputerZero/Template`, `CardputerZero/launcher`, `CardputerZero/packages`
(its PR checks), `CardputerZero/AppBuilder`, the developer docs in
`CardputerZero/cardputerzero.github.io`, and a read-only survey of a real device
([docs/cardputerzero-hardware.md](docs/cardputerzero-hardware.md)).

- A store app is a Debian package (`arm64`) for Debian 13 (trixie). It must ship a
  launcher entry `usr/share/APPLaunch/applications/<name>.desktop`; every file in a
  shared directory starts with the package name; no setuid files, no root system
  services. Metadata (`meta.json`, a 128-512 px square icon, 1-6 screenshots of exactly
  320x170) goes to `CardputerZero/packages` by pull request; a first release needs a
  video from a real device.
- The launcher (APPLaunch, a user service) starts an app's `Exec` as the user, stops
  drawing while it runs ("external apps own the framebuffer exclusively"), and comes
  back when the app's process group ends. Holding ESC for 3 s ends the app (SIGTERM,
  then SIGKILL); the launcher reads ESC on the same keyboard, so apps must not grab it.
- No toolkit is mandated. The template uses LVGL on fbdev; store apps exist that draw
  on `/dev/fb0` themselves. Apps reach the hardware directly: fbdev, evdev, PulseAudio
  (PipeWire), libcamera/rpicam, IIO, LIRC, sysfs.

## Architecture

```
 CardputerZero (Debian trixie, arm64)                         Hermes host
 ┌───────────────────────────────────────────────────────┐   ┌───────────────────────────┐
 │ hermes-gadget (one native process, launched by        │   │ Hermes gateway            │
 │ APPLaunch from its .desktop entry)                     │   │  + gadget plugin (SDK)    │
 │                                                       │WS │  or the SDK devserver     │
 │  hg::App  ← the SDK's portable core (unchanged)       │◄─►│                           │
 │   (protocol, auth, pairing, UI renderer, VAD, ...)    │   └───────────────────────────┘
 │        ▲ HAL                ▲ events on one thread    │
 │  port: PanelDisplay+Overlay  KeyRouter (evdev)        │
 │        WsTransport (RFC 6455, OpenSSL)                │
 │        Pulse/ALSA mic+speaker, Opus decoder           │
 │        SysfsPower, Backlight, IMU (IIO), jack, IR     │
 │        RpicamCamera, SlotUpdater, FileStorage         │
 │        control socket (scripts, tests, SSH)           │
 └───────────────────────────────────────────────────────┘
```

1. **The SDK is a dependency, not a fork.** `third_party/hermes-gadget-sdk` is a git
   submodule pinned to one commit and never written to. Its `firmware/core` CMake library
   is compiled from the submodule as it is, twice ("Languages and two line pitches"
   below). In 0.1.4 the core carried three patches of this port; since the SDK merged them
   and the port's other proposals on 2026-12-02 (#345 to #350, [upstream/README.md](upstream/README.md)),
   there are none. The SDK's docs/porting.md names this route:
   "Anything that can run C++17 can host the core ... implement the HAL interfaces and an
   event loop that calls App::tick()". Bumping the SDK is a submodule update plus the
   test suites here.
2. **Native port instead of the SDK's Python Linux client.** The SDK's Linux client runs
   the core through the simulator's C ABI from Python (websockets, pygame, sounddevice).
   That ABI has no camera, Opus decoder, power key or update slot, and the Python stack
   costs tens of MB on a device with 352 MB of RAM and a desktop already running. A
   native port reaches every HAL interface (`Display`, `AudioIn`, `AudioOut`,
   `AudioDecoder`, `Transport`, `Storage`, `System`, `Power`, `Camera`, `Updater`) and is
   one binary with system libraries only (libpulse, libopus, libssl, zlib).
3. **One app thread.** The core is single-threaded by design. Driver threads (WebSocket
   I/O, audio capture and playback, keyboard, motion, camera reader, control socket)
   post closures to `cz::MainLoop`; the loop runs them and `App::tick()` every 10 ms
   (100 ms while dozing). WebSocket events carry a connection generation, so a late event
   from a closed connection never reaches the app.
4. **Display.** The core renders 320x170 RGB565 into memory; `flush(y0, y1)` copies the
   changed rows into the mmap'd fbdev emulation of the panel-mipi-dbi driver
   (`/dev/fb_lcd`, found like the launcher finds it), which pushes them to the ST7789.
   `Overlay` decorates the display for the port's own screens: the composer, the key
   page, toasts. Without a panel (tests, emulation) the same code runs memory-only, and
   screenshots compare what the panel would show.
5. **Store fit.** No root, no service, no autostart: the launcher starts the app; state
   (device key, settings) lives in `~/.local/state/hermes-gadget/` (0700/0600),
   configuration in `~/.config/hermes-gadget/config.json`. Updates come from the
   store; updates pushed by Hermes (`hermes gadget update`) are opt-in (below).

## Keys (320x170 with a 46-key keyboard)

The TCA8418 driver applies the Fn and Sym layers itself; the app sees Linux key codes
(cardputerzero-v5 device tree: Fn+F/Z/X/C arrows, Fn+1..0 F1..F10, Fn+U/I brightness,
Fn+A/S/D mute/volume, Fn+H help, Fn+J SysRq). The core knows four buttons (TALK,
CANCEL, UP, DOWN); `KeyRouter` maps the keyboard onto them and adds typing.

| Key | Action | Why |
|---|---|---|
| TAB held | TALK: hold to talk, release to send; tap = select/yes | M5Stack's key guide reserves a long TAB press for "AI voice input". Where TALK selects (the settings, the profile grid, a question, the camera) TAB selects with or without a microphone |
| Space held | TALK too, when no message is open | the largest key |
| any letter/digit/symbol on Ready or a reply | opens the composer with it | typing is the CardputerZero's strength |
| Enter | send the message; elsewhere select/yes | |
| ESC short | back: close what is open, leave the settings (a check running in them ends first), discard a recording, stop a turn, answer no; on the home screen what its hint says (the sessions) | ESC is "back" in other apps. On this board the core's CANCEL is a back key in the settings (`DeviceProfile::cancel_back`, SDK #347): it ends a running check ("Check stopped", the row stays) or leaves them, and their hint says "ESC: back". The home screen keeps the sessions on ESC because the core's hint there ("ESC shows sessions") cannot be changed from the port. ESC reaches the core only as a short press (released within 0.5 s, before the launcher's exit hint): a 3 s hold belongs to the launcher. The board also has no CANCEL hold (`DeviceProfile::cancel_hold`, SDK #346), so a CANCEL held another way (the control socket) starts no session either |
| Ctrl+N | new session (the console's `new-session`) | the board has no CANCEL hold |
| Backspace | erases in a text; on the core's screens and the key page ESC, without autorepeat | one step back per press; the menu and the setup take ESC only |
| Fn+F/X, F/X | UP/DOWN; F/Z/X/C plain only where nothing can be typed | the store's key guide |
| Fn+Z/C | previous/next widget, else UP/DOWN | |
| y / n, 1..6 | answer a question, pick a choice | |
| F2, F3, F4, F5 | settings, sessions dashboard, widgets, camera | on the camera screen's photo Enter asks for a question (typed, or spoken with TAB held) and sends both: the message is a prefix that makes Hermes call `camera.capture`, then the question, and the port answers that call with the photo (the protocol has no message for a photo from the device). A spoken question cannot carry words along, so its turn is stopped when the transcript comes back and the question goes out again as text behind the prefix |
| F10, F12 | screen off/on (the core's power key), the Hermes profiles: the core's grid at the profile in use, where every arrow key moves the highlight one cell, Enter, TAB or Space picks and ESC (or F12 again) closes it | on a board with scroll keys and no touchscreen the core draws the grid for keys (SDK #350), and the settings' "Hermes profile" row opens it too. F12 opens it rather than stepping to the next profile: the list is seen, a profile further on is two keys away, and the current one is one Enter that asks Hermes for nothing. The core's UP and DOWN move one cell, also on a grid with rows (five or more profiles here); it has no left and right |
| Fn+U/I, Fn+A/S/D | brightness (the core's setting); mute/volume of the device, the same one the launcher sets (with a toast) | one volume for the whole device |
| Fn+J | screenshot to ~/Pictures/Screenshots | the store's key guide |
| Fn+H / F1 | key page | the store's key guide |

The composer: full screen, 2x text, cursor (Fn+Z/C, Fn+K/N home/end), Backspace and
Fn+Backspace (delete) with autorepeat (the driver has none), history of sent messages
(Fn+F/X), 1000 characters. The hint bar of the core reads "Hold TAB to talk".

ESC goes back one step. A screen the F2 menu opened (the Hermes connection, the core's
settings, the key page) goes back to the menu, on the row it was opened from. The connection
setup does not drop typed changes silently: the first ESC over them says "Not saved" and moves
to Save (Enter saves), the second discards them. The sessions are also on F3 (in interpreter mode F3
changes who speaks next, as the core's CANCEL on the idle screen does); on the home screen ESC
keeps opening them, as the core's hint there says. The core's settings hint reads
"TAB: change | ESC: back", the profile grid's "TAB: choose | ESC: back".

## Languages and two line pitches

The SDK's core has its own text in English and Spanish and a 12x12 font for Chinese that
is a build option: with it every line is 13 px instead of 9 and Latin letters sit three
rows lower, so every screen holds about a third fewer lines. German, Chinese and Japanese
came with 0.1.4, and the rule is that no language pays for another's font.

- **From the SDK** (#345; in 0.1.4 patches of this port to a copy of the core, since 0.1.5
  the pinned core itself): the three translation tables with `Lang::De`, `Lang::Zh`,
  `Lang::Ja`, `i18n::offered`, `App::language()` and `App::open_settings_at_language()`; a
  second glyph table with the kana and the JIS X 0208 kanji the first (Big5 and GB2312
  level 1) does not have; and `font::kTextRows`, on which the core's layouts centre text
  (with the 12x12 font they centred on the 5x7 glyph: headlines in Chinese ran past their
  band and Latin text sat low). The narrow core is built with `HG_I18N_OFFER_ALL`, so it
  offers Chinese and Japanese although it cannot draw them.
- **One program, two builds.** The line pitch is a compile-time constant of the core, so
  the core and the port are each built twice (`hg_core`/`cz_*` and `hg_core_wide`/
  `cz_*_wide`). Each build is linked into one relocatable object whose only global symbol
  is its entry (`ld -r --force-group-allocation`, `objcopy --keep-global-symbol`, compiled
  with `-fno-gnu-unique`), and `src/launcher.cpp` links both. One file keeps the package
  layout, the launcher entry and the update slot as they were.
- **Which build runs** (`src/port/font_choice.hpp`): the narrow one unless the `language`
  setting is `zh` or `ja`, or `display.font` is `wide`. The narrow entry decides before it
  opens a device and returns to the launcher, which starts the wide entry. A language
  chosen while the app runs restarts the program (`execv`, as after an update) and the
  settings open again at their Language row. With `language` on `auto` the screen follows
  Hermes, which names its language only in `welcome`: the language last shown is kept in
  `<state>/shown-language` so the next start begins in the right build, and nothing is
  followed before the first `welcome` of a run.
- **The port's own text** (`src/text/strings.hpp`): the composer, key page, menu, setup
  and notices have their own catalogue with German, Chinese and Japanese tables; the
  language is the core's. `tests/port/test_strings.cpp` checks each table is complete, is
  written in characters the build's font has, and fits where it is drawn.
- **The port's own layouts** were made for 9 px lines pixel by pixel. Where the wide
  build needs other numbers, `ui::pick(narrow, wide)` (`src/port/metrics.hpp`) chooses;
  typed text is 5x7 letters in both and keeps its size.
- **The start hint**: for six seconds after the start the overlay draws the core's hint
  bar itself, with "Fn+H for hotkeys" at the right end and the core's hint centred in the
  rest (`Overlay::corner_hint`).

## Memory (352 MB, about 138 MB available with the desktop)

Measured numbers are in docs/coverage.md. By construction: framebuffer 106 KB, recording
buffer 2 MB (60 s at 16 kHz, so a lost connection keeps the recording), colour face up to
~110 KB, speaker ring 4 s at 24 kHz (192 KB), WebSocket queue capped at 2 MB, incoming
messages capped at 4 MB, main-loop queue capped at 4096 tasks. The camera subprocess
(rpicam-vid) runs only while the camera screen is open or a capture runs.

## Updates pushed by Hermes (opt-in)

The SDK updates ESP32 firmware over the Hermes connection. For a Linux app the port
keeps a downloaded version as a slot under its own data directory and never touches the
package's files: at start the packaged binary runs a newer confirmed slot, or a new slot
on probation; a slot that does not reach Hermes within five minutes, or crashes first,
is dropped at the next start; a store update at least as new wins. Off by default
(`"updates": "hermes"` turns it on): the store is the update channel for store users.

The updater (`src/port/updater.cpp`) takes two image formats, and checks the board, the
header and that the payload is an executable for this CPU in both:

- **The envelope**: an ESP32 image header with the app description and an `HGBOARD=` tag
  around the binary, which every released Hermes plugin accepts as firmware. The only
  format an app up to 0.1.4 installs. `tools/make-update.py` writes it by default.
- **HGIMG1** (SDK #349, the SDK's docs/protocol.md "Update images"): a 108-byte header
  with the version and the board, then the binary. `tools/make-update.py --format hgimg1`
  writes the same bytes as the SDK's `hermes-gadget pack-update`.

The default can move to HGIMG1 once both ends take it: the Hermes host that sends the
update runs a plugin from an SDK release with #349 (the first after 0.6.0; its `hermes
gadget update` then accepts the file), and the gadgets to be updated run 0.1.5 or later.
Until then, and for any gadget still on 0.1.4 or older, the envelope is the image to send.

## What the SDK lacks for this port

See [upstream/README.md](upstream/README.md). What the port had proposed or patched was
merged on 2026-12-02 (#345 to #350): the languages and glyphs, `cancel_hold`,
`cancel_back`, HGIMG1 update images, and the profile grid with thumbnails for keyboard
boards. Still open: with `cancel_back`, a short CANCEL on the idle screen still opens the
sessions (the port keeps ESC doing what the hint there says), the release of a CANCEL that
discarded a held recording still opens them (the port closes them again), the grid's UP
and DOWN move one cell and not one row, and no SDK release carries HGIMG1 yet.

## Lead decisions (reversible)

- Package `hermes-gadget`, store title "Hermes Gadget", binary `/usr/bin/hermes-gadget`
  (from 0.1.1; the user's decision, agreed with the SDK's author). Up to 0.1.0 the
  package was `hermes-gadget-cz`: the new one conflicts with and replaces it, so
  installing it removes the old package in the same step, and the first start moves the
  default directories `~/.config/hermes-gadget-cz` and `~/.local/state/hermes-gadget-cz`
  (or under the XDG bases) to the new name when the new one does not exist yet
  (`src/port/config.hpp`). `--config`/`--state-dir` never move anything; an update slot
  that a 0.1.0 package started keeps using the old directories in place. The SDK's
  Python command is also called `hermes-gadget`; on the device `/usr/bin/hermes-gadget`
  is the app.
- Icon: the Hermes Agent mascot ("Nous Girl", user's requirement), made from the SDK's
  `assets/mascot/nous-girl-white-1024.png` by `assets/icon/make_icon.py` from one
  configuration (`assets/icon/icon.json`): cropped to the face, on a dark tile, line art
  thickened below 160 px. Attribution in NOTICE and the package's copyright file; the
  SDK's "Affiliation and trademarks" text is repeated in the store description. Its use
  as the store icon has been cleared with the rights holder (store-submission/README.md).
- Audio goes through PulseAudio (PipeWire), as every store app does; ALSA is a
  configuration option.
- One volume: the device's. Fn+S/D/A step and mute the sound server's default sink as
  the launcher does (10 % steps from the level rounded to 10, a step unmutes), the
  core's volume setting and the agent's `speaker.volume` read and write the same sink
  (`src/audio/system_volume.hpp`: 0 % there is mute; a reload of the core's settings
  never overrides the system's value), and the app's own stream stays at 100 %. With
  ALSA or without a sound server the keys fall back to the core's own volume, or say
  "No audio device".
- Wi-Fi setup, tailnet and Bluetooth stay with the OS (NetworkManager, tailscale,
  BlueZ); the app reports the Wi-Fi it is on.
- No autostart and no background service: the launcher starts the app; when it is
  closed the gadget is offline (Hermes holds cards for it; cron deliveries fail).
