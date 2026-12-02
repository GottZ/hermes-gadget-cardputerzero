# Hermes Gadget 0.1.5

- F12 (Fn+P) opens your Hermes profiles as a grid, at the one in use: the arrow keys
  move, Enter or TAB switches to the highlighted profile, ESC closes the grid. The
  settings' Hermes profile row opens the same grid, and the settings gain Profiles per
  page. With colour faces each profile shows its picture there, as Hermes sends it.
  Until now F12 switched to the next profile without showing the list.
- ESC in the settings is the device core's own "back" now: it ends a running check
  ("Check stopped") or leaves the settings, and the bottom bar says "ESC: back" instead
  of "ESC: next". Holding ESC still only leaves the app and never starts a new
  conversation; Ctrl+N does.
- The German, Chinese and Japanese of the device's own screens now come from the Hermes
  Gadget SDK, which took this app's translations in. Some wording is shorter there
  (German "Optionen" for the settings, Japanese "OK" and "NO" under questions); the
  app's own German screens say "Optionen" with it.
- Updates pushed by Hermes (opt-in) also take the SDK's new update image format, besides
  the one the released Hermes plugin accepts.

# Hermes Gadget 0.1.4

- The screen speaks German (Deutsch), Chinese (中文, Simplified) and Japanese (日本語)
  besides English and Spanish: F2, Gadget settings, Language; TAB steps to the next
  language. The app's own screens (typing a message, the key page, the menu, the
  connection setup, the notices) are translated too.
- Chinese and Japanese are drawn with larger characters on taller lines; English,
  Spanish and German keep the screens as they were. Choosing a language of the other
  kind restarts the app for a second and comes back to the settings where you were.
  Replies in Chinese or Japanese are readable in that mode; `"display": {"font": "wide"}`
  in the configuration keeps it on in every language.
- For a moment after the start, the right end of the bottom bar says where the keys
  are explained: "Fn+H for hotkeys".

# Hermes Gadget 0.1.3

- A photo goes to Hermes with your question: Enter on the camera screen's photo
  opens "Ask about the photo". Type the question and press Enter, or hold TAB and
  speak it; Enter alone asks what the photo shows. Hermes answers in the language
  of the question. ESC drops the photo.
- In the configuration, `camera.send_prefix` holds the words that make Hermes
  fetch the photo, and `camera.send_prompt` is now only the question used when
  you give none (in 0.1.2 it was the whole message).

# Hermes Gadget 0.1.2

- The camera screen (F5) can send its photo: after TAB has taken one, Enter sends
  it to Hermes and the reply says what it shows; TAB takes another instead. Until
  now the photo could only be looked at. `camera.send_prompt` in the configuration
  sets the words that go with the photo.

# Hermes Gadget 0.1.1

- The package is now called `hermes-gadget` (up to 0.1.0 `hermes-gadget-cz`), the
  binary `/usr/bin/hermes-gadget`. Installing it replaces `hermes-gadget-cz` in the
  same step; the launcher entry is still **Hermes**.
- The settings and the pairing carry over: on its first start the app moves
  `~/.config/hermes-gadget-cz` to `~/.config/hermes-gadget` and
  `~/.local/state/hermes-gadget-cz` to `~/.local/state/hermes-gadget`.
- Fn+S / Fn+D and Fn+A set the device's volume and mute, the same volume the
  launcher sets, in the launcher's 10 % steps; the notice shows the device's
  value. The volume in the app's settings list and the agent's volume tool set
  the same volume, so there is one volume to think about.
- ESC is "back" everywhere: it leaves the settings instead of moving down their
  list, goes back to the F2 menu from what the menu opened, and asks before it
  drops unsaved changes in the connection setup.

# Hermes Gadget 0.1.0

First release for the M5Stack CardputerZero.

- Hold a key, ask your own Hermes Agent, and hear and read the reply.
- Confirmation questions and cards from the agent on the 320×170 screen.
- Camera snapshots on request, and the IMU and infrared transmitter offered to
  the agent as tools.
- Set-up at the device with the keyboard on first start: type your agent's
  address, test the connection, pair. The settings live in
  `~/.config/hermes-gadget-cz/config.json`.
- Needs a Hermes Agent with the Hermes Gadget plugin, reachable over the
  network; voice needs speech recognition and text-to-speech on the agent.

Built on the Hermes Gadget SDK by Adolanium (https://github.com/Adolanium/hermes-gadget-sdk, MIT license): this app runs the SDK's device core unchanged on the CardputerZero.

Hermes Gadget is an independent, community-made project. It is not affiliated
with, endorsed by, sponsored by or supported by Nous Research.
