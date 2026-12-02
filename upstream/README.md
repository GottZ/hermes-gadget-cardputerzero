# Proposals for the Hermes Gadget SDK

Prepared here, not submitted. Each item says what the CardputerZero port needs
from the SDK, how the port copes today, and what is ready to send.

All patches are against SDK commit `1178e2ec4cb0d9a12732bdf79dfcf77f37851564`
(the pinned submodule).

## CANCEL on a keyboard: 0001 and 0005

On a keyboard, CANCEL is ESC, and ESC already means something: the launcher ends an
app while ESC is held, and users read a short press as "back". The core's CANCEL was
made for boards with two or three buttons. Both patches let a board say so in
`DeviceProfile`, and change nothing for the boards there are. They apply to the pinned
commit independently of each other.

### 0001: make the CANCEL hold optional (patch, tested)

[0001-core-cancel-hold-optional.patch](0001-core-cancel-hold-optional.patch)

- **Problem.** The core starts a new session when CANCEL is held for 2 s
  (`App::tick`, `kNewSessionHoldMs`). On the CardputerZero, CANCEL is ESC, and the
  launcher ends the running app when ESC is held for 3 s. A user leaving the app
  would first reset their Hermes conversation.
- **Today.** The port never passes a held ESC to the core: ESC becomes a short CANCEL
  on release, and only if it was down for less than 0.5 s (when the launcher's exit
  hint appears). A new session is Ctrl+N, which runs the console's `new-session`.
- **Patch.** `DeviceProfile::cancel_hold` (default `true`, so no board changes). With
  it off, holding CANCEL neither counts down nor starts a session nor leaves
  interpreter mode; `new-session` still works. Adds one test and a paragraph to
  docs/porting.md.
- **Checked.** SDK host tests: 739 cases, 0 failed with the patch; the new test fails
  without the `app.cpp` hunk (`[FAIL] app: a board without the CANCEL hold starts no
  session from a held CANCEL`, 739 cases, 1 failed).

### 0005: CANCEL as a back key in the settings (patch, tested)

[0005-core-cancel-back-in-settings.patch](0005-core-cancel-back-in-settings.patch)

- **Problem.** In the settings, a released CANCEL steps to the next item
  (`App::settings_input`, `app_settings.cpp:99`), and the hint bar says so
  ("TAB: change | ESC: next"). On a board without scroll buttons that is how the list
  is walked. On a keyboard the arrow keys walk it, and ESC is "back": a user pressing
  ESC to leave the settings moved down the list instead (reported on the device). The
  SDK's own Cardputer-ADV maps its ESC key to CANCEL the same way
  (`drivers/cardputer_keys.hpp`).
- **Today.** The port does not pass ESC to the core there. It calls
  `App::close_settings()`, what the core's power key does in the settings; while a
  hardware check runs (`settings_list_live()` is false) it sends CANCEL and then UP,
  which ends the check and comes back to its row. The core's hint still reads
  "ESC: next".
- **Patch.** `DeviceProfile::cancel_back` (default `false`). With it, a released CANCEL
  in the settings ends a running check ("Check stopped", the row stays) or else closes
  the menu; the input check still names CANCEL on its press. The hint becomes
  "{TALK}: change | {CANCEL}: back" (`Msg::SettingsHintBack`, English and Spanish). Adds
  one test, the new hint to the i18n line-fit test, and a "keyboard" item to the inputs
  in docs/porting.md.
- **Checked.** SDK host tests: 739 cases, 0 failed with the patch; the new test fails
  without the `app_settings.cpp` hunk (`[FAIL] settings: a board whose CANCEL is a back
  key ends a check with it, then leaves the menu`, 739 cases, 1 failed). The patch
  applies on its own and after 0001.
- **Not in the patch (design).** Two more places where CANCEL is not "back" on such a
  board. On the idle screen a short CANCEL opens the dashboard, or in interpreter mode
  sends `interpret.flip`; the port keeps that, because the idle screen's hint names it
  ("ESC shows sessions") and the port cannot change the hint; F3 does the same (a CANCEL
  on the idle screen). And with TALK held, CANCEL ends the recording on its
  press, but its release then runs the idle-screen action and opens the dashboard; the
  port closes it again. With `cancel_back` the core could leave the idle screen alone
  and name the dashboard's own key in the hint (it needs its own way in then, e.g. a
  public `App::open_dashboard()`) and
  let the release after a press that discarded a held recording do nothing.

## 0002: the profile grid and thumbnails on keyboard boards (design)

- **Problem.** The profile grid (`App::open_profile_picker`, `profile_page_step`,
  `profile_tap`) and with it the profile thumbnails (`caps.faces.thumbs`) exist only
  with `DeviceProfile::touch_screen` (app.cpp: `open_profile_picker`,
  `thumb_px_` set up only for touch). A board with a keyboard or Up/Down keys can only
  step to the next profile from the settings menu, without seeing the list.
- **Today.** F12 (Fn+P) steps to the next profile (`App::next_agent_profile`), and the
  settings menu's "Hermes profile" row does the same. The hello does not announce
  thumbnails, so the host sends none; faces of the profile in use still work.
- **Proposal.** Let boards with scroll keys open the grid too: a highlighted cell that
  UP/DOWN (and, where the port maps them, left/right) move, TALK picks, CANCEL closes;
  announce `caps.faces.thumbs` for them when colour faces are on. The UI already draws
  a highlighted row for choices (`Ui::choice_*`); the grid needs the same selection
  state (`profile_sel_`) and a drawn focus ring, plus tests mirroring the touch tests in
  `test_app.cpp`. Not written as a patch: it touches the UI layout code that the
  maintainers are still changing (choice-on-touch work merged on 2026-11-29).

## 0003: Linux update images in the plugin (design)

- **Problem.** `plugin/ota.py` accepts only ESP32 app images (`0xE9` header,
  `esp_app_desc_t`, project `hermes_gadget`, `HGBOARD=` tag).
- **Today.** The port wraps its binary in exactly that header
  (`tools/make-update.py`, `src/port/updater.cpp`), so the unchanged plugin accepts it
  and the core authorizes it as for any board. Updates over Hermes are opt-in in the
  app; the store is the normal update channel.
- **Proposal.** A small format the plugin recognises next to ESP32 images, for example
  a header `HGIMG1\0` + version + board + payload length, with `inspect_image`
  returning the same `FirmwareImage`. The device side is unchanged (the core never
  looks inside the image). This would let other Linux hosts (the SDK's own Raspberry Pi
  client) use `hermes gadget update` too.

## 0004: list the CardputerZero (docs, after a hardware report)

Once a physical verification report exists, a row for "M5Stack CardputerZero (native
Linux port, separate repository)" in docs/supported-hardware.md and docs/features.md,
and a sentence in docs/porting.md ("A non-ESP32 device") pointing at a native port as
the example of "Anything that can run C++17 can host the core". The CONTRIBUTING.md
board checklist asks for the physical report first; this repository's
docs/coverage.md and acceptance checklist are the material for it.

## 0006 to 0008: German, Chinese and Japanese (patches, applied in this app since 0.1.4)

Unlike the proposals above, these three are not waiting: the app is built with them
([patches/sdk](../patches/sdk/README.md), applied to a copy of the core in the build
tree). They are written so that they could go to the SDK, and have not been sent.

- **`patches/sdk/core/0001-cjk-font-japanese-glyphs.patch`.** The 12x12 font covers Big5
  and GB2312 level 1; Japanese text needs kana the table lacks (the long vowel mark
  among them) and about 1,700 kanji written differently in Japan or outside both sets
  (変, 読, 戻, 録, 択, 対, 応, 続, 気, 発 ...). A second table, looked up after the first, holds
  what JIS X 0208 and the kana blocks add: 1,775 glyphs from the same font release's
  Japanese variant, by the SDK's generator (extended in `patches/sdk/dev`). Chinese text
  is unchanged; the first table regenerates byte for byte.
- **`patches/sdk/core/0002-cjk-text-centred-on-its-rows.patch`.** With `HG_CJK_FONT` the
  layouts in `ui.cpp` still centre text on the 5x7 glyph's 7 rows, while `Canvas::text()`
  draws a 12-row cell with Latin letters at rows 3 to 9: a Chinese headline runs out of
  its band, list bullets and icons sit above their text. `font::kTextRows` (7, or 12
  with the font) replaces `kGlyphHeight` where a layout centres or makes room. Nothing
  changes without the font.
- **`patches/sdk/core/0003-i18n-german-chinese-japanese.patch`.** `Lang::De`, `Lang::Zh`
  (Simplified), `Lang::Ja` with complete tables. Chinese and Japanese are offered only
  in a build that can draw them (`i18n::offered`); `HG_I18N_OFFER_ALL` is for a port
  that, like this one, restarts into such a build. Also `App::language()` and
  `App::open_settings_at_language()`. The tables are made for 320x170: on round panels
  and at font scale 2 some one-line texts are wider than the English ones (the SDK's
  fit test lists them, a line per text and panel: 12 German, 16 Japanese, 1 Chinese), which a submission would
  have to shorten first.
- **Checked.** In an SDK checkout with these and `patches/sdk/dev`: `hg_core_tests`
  739 cases, 1 failed (the fit test, panels other than 320x170); `hg_cjk_tests`, which
  now also runs `test_i18n.cpp`, 21 cases, 2 failed (the same fit test, and "the talking
  face's two-line caption", a test that was never built with the font before; whether it
  fails there without these patches was not checked).
