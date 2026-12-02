# What this port asked of the Hermes Gadget SDK

Everything this port needed from the SDK and had proposed, or carried as patches, was merged
into [Adolanium/hermes-gadget-sdk](https://github.com/Adolanium/hermes-gadget-sdk) on
2026-12-02. Since 0.1.5 the app pins that state (`32ce707`, `main` after the six pull
requests below; in no SDK release yet) and builds the device core from the submodule
unchanged: no patches, no copy of the core in the build tree.

## Landed

| PR | What | How the app used to cope (up to 0.1.4) | Since 0.1.5 |
|---|---|---|---|
| [#345](https://github.com/Adolanium/hermes-gadget-sdk/pull/345) | German, Chinese (Simplified) and Japanese (`Lang::De/Zh/Ja`, `i18n::offered`, `HG_I18N_OFFER_ALL`, `App::language()`, `App::open_settings_at_language()`); a second 12x12 glyph table with the kana and JIS X 0208 kanji Japanese needs; `font::kTextRows`, on which layouts centre text with that font | three patches applied to a copy of the core at configure time (`patches/sdk/core`, `cmake/StageSdk.cmake`) | the core as merged. Upstream shortened or reworded some texts against the patches (German "Optionen" for the settings, "{0} drücken: reden", "Kopplung gescheitert"; Japanese "タップ:OK", "下へ:NO", "取消"; Chinese "代码 {0}"): the port's own German text now says "Optionen" where it names the core's settings |
| [#346](https://github.com/Adolanium/hermes-gadget-sdk/pull/346) | `DeviceProfile::cancel_hold`: off, holding CANCEL starts no new session (and leaves no interpreter mode) | the port never passed a held ESC to the core | `cancel_hold = false` (`src/port/profile.hpp`). The port still passes ESC only as a short press (under 0.5 s, before the launcher's exit hint), so a long ESC stays the launcher's; now a CANCEL held in the core by other means (the control socket's `press cancel`) starts no session either |
| [#347](https://github.com/Adolanium/hermes-gadget-sdk/pull/347) | `DeviceProfile::cancel_back`: CANCEL in the settings ends a running check ("Check stopped", the row stays) or leaves them; the hint reads "TAB: change \| ESC: back" | the router closed the settings itself (`App::close_settings()`), or sent CANCEL and UP to end a check; the hint still said "ESC: next" | `cancel_back = true`; ESC in the settings is the core's CANCEL, and the router only returns to the F2 menu when that opened them |
| [#349](https://github.com/Adolanium/hermes-gadget-sdk/pull/349) | `hermes gadget update` takes HGIMG1 images (a 108-byte header: magic, version, board, payload length); `hermes-gadget pack-update` writes one | the update was wrapped in an ESP32 image header so the plugin accepted it | the updater takes both; `tools/make-update.py` still writes the ESP32 envelope by default (DESIGN.md, "Updates pushed by Hermes", says when to switch) |
| [#350](https://github.com/Adolanium/hermes-gadget-sdk/pull/350) | the profile grid on boards with UP and DOWN and no touchscreen: the settings' "Hermes profile" opens it, UP/DOWN move a highlight, TALK picks, CANCEL closes; such boards ask for profile thumbnails (`caps.faces.thumbs`) | F12 and the settings row stepped to the next profile without showing the list; no thumbnails | F12 opens the grid; arrows, Enter/TAB/Space and ESC work it; the hello asks for 75 px thumbnails |
| [#348](https://github.com/Adolanium/hermes-gadget-sdk/pull/348) | the SDK's docs list this app as a port kept in its own repository (porting, supported hardware) | — | — |

## Still open

- **CANCEL on the home screen.** With `cancel_back` the core still gives a short CANCEL on
  the idle screen its old meanings: the sessions (dashboard), or in interpreter mode who
  speaks next, and its hint says so ("ESC shows sessions"). The port keeps ESC doing what
  the hint says there. A core with `cancel_back` could leave the idle screen alone, give the
  dashboard a public way in (`App::open_dashboard()`) and name its own key in the hint.
- **The release after a discarded recording.** With TALK held, CANCEL ends the recording on
  its press; its release then acts as on the idle screen and opens the sessions. The port
  closes them again (`KeyRouter::back`). With `cancel_back` the release after a press that
  discarded a held recording could do nothing.
- **UP and DOWN on the grid move one cell**, also where the grid has rows (five or more
  profiles on this panel: three by three). The core has no LEFT and RIGHT buttons, so a
  keyboard cannot move by rows; the port maps all four arrow keys to one cell.
- **A physical report.** The SDK lists this app as experimental and not tested there; its
  board checklist (CONTRIBUTING.md) asks for a report from a device. `docs/coverage.md` and
  `docs/acceptance-checklist.md` are the material; 0.1.5 has not been run on a device yet.
- **HGIMG1 in a release.** Hermes hosts run the released plugin (0.6.0), which knows only
  ESP32 images, until an SDK release with #349.
