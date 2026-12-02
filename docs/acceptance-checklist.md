# Acceptance checklist on a CardputerZero

What was checked by machine on a real CardputerZero is listed in
[coverage.md](coverage.md) with the level "on the device (machine-checked)". This
list is what a person has to judge at the device: what is seen, heard and felt.
It takes about ten minutes.

## Install

1. Copy the package to the device and install it the way the store does:
   `sudo apt install ./hermes-gadget_0.1.4_arm64.deb` (or `sudo dpkg -i`).
2. Within a few seconds the launcher shows **Hermes Gadget** with a speech-bubble icon.
3. Create `~/.config/hermes-gadget/config.json` from
   `/usr/share/hermes-gadget/config.example.json` and set `server` to your Hermes
   gadget plugin (`hermes gadget info` on the Hermes computer prints it).

## At the device

| # | Do | Expect |
|---|---|---|
| 1 | Start Hermes Gadget from the launcher | The app fills the screen within about a second; text is sharp and readable at arm's length |
| 2 | On first start | A pairing code; after `hermes gadget pair` on the host the face and "hold TAB to talk" |
| 3 | Hold TAB, say a sentence at a normal distance, release | The listening screen while held; Hermes understood you (the transcript is right); the spoken reply is clear at the default volume. If Hermes mishears quiet speech, try `"audio": {"mic_gain": 3}` in the configuration |
| 4 | Type a message (just start typing), Enter | Keys feel right, Shift and Sym (one tap, double tap, hold) give the characters printed on the keys; the reply streams in |
| 5 | Fn+S / Fn+D, Fn+A | The device volume steps down/up by 10 % with a notice line, the launcher shows the same value afterwards; mute is silent |
| 6 | Fn+U / Fn+I | Brightness steps visibly |
| 7 | Settings (F2): turn on face-down sleep; lay the CardputerZero on its screen, then turn it back | It goes dark and quiet face down and comes back when turned over; ask Hermes for the compass heading (sensor `heading_deg`) while it points north: about 0 |
| 8 | Point the back at something lit, F5 | The live view is upright, not mirrored and shows the whole field; TAB takes a picture after the countdown; Enter on the picture asks for a question about it: type one and press Enter (or just Enter), or hold TAB and speak; Hermes answers about the picture, in the language of the question. TAB on the picture instead takes another |
| 9 | Ask Hermes to send an infrared code to a TV it knows (`ir.send`), and to learn a button of a remote (`ir.learn`, then press it towards the CardputerZero) | The TV reacts; Hermes reports the learned code |
| 10 | Plug in headphones during a reply | Sound moves to the headphones |
| 11 | Hold ESC for three seconds | The app closes and the launcher is back |
| 12 | Settings: microphone, speaker and display checks | The level moves when you speak; a tone plays; the colour bars look right |
| 13 | Start the app and look at the bottom bar | For about six seconds its right end says "Fn+H for hotkeys" (in the screen's language), beside the bar's usual hint; Fn+H opens the key page |
| 14 | F2, Gadget settings, down to Language; TAB until it says Deutsch | Menus, hints and the app's own screens (typing, key page, F2 menu, setup) are German with ä, ö, ü and ß, as sharp and as dense as the English ones |
| 15 | TAB again to 中文, then to 日本語 | The app restarts for about a second each time the kind of font changes and comes back to the Language row; the characters are larger, on taller lines, and readable at arm's length; nothing is cut off or overlaps. TAB on to English: the dense screens are back |

Report anything that looks or sounds wrong with the step number.
