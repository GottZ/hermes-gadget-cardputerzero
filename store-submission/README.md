# Store submission: Hermes Gadget (`hermes-gadget-cz`)

Everything the CardputerZero App Store needs besides the `.deb` itself. The
store's rules come from `CardputerZero/packages` (`validate-pr.yml`,
`install_path_policy.py`, `store_meta_policy.py`) and the AppBuilder `czdev`
tool; `packaging/check-store-policy.sh` applies them locally.

| File | Purpose |
|---|---|
| `meta.json` | The store listing as the store keeps it (`pool/main/hermes-gadget-cz/meta.json`). Use it for the web form. |
| `app-builder.json` | The same listing in the form `czdev publish` reads (title = `app_name`). Must agree with `meta.json`; the local check compares them. |
| `hermes-gadget-cz_256.png` | Store icon, 256×256 RGBA, made by `assets/icon/make_icon.py` from the Hermes Agent mascot (see "The icon" below). |
| `screenshots/` | Empty until real captures from the device are added (see below). |
| `release-notes.md` | Notes for the release PR / listing. |

## What you have to do or decide before publishing

1. **GitHub login.** `czdev login` (GitHub device flow) or log in at
   <https://dev.cardputer.cc/>. Package names are first come, first served:
   the GitHub account that publishes `hermes-gadget-cz` first owns it, and only
   that account can publish updates or unpublish it.
2. **Replace every `REPLACE-ME`** in `meta.json` and `app-builder.json`:
   `source_repo` (the public repository of this port), `author.display_name`
   (shown in the store), `author.github` (czdev overwrites it with the
   logged-in login; keep it correct for the web form).
3. **Maintainer of the `.deb`.** `packaging/debian/control.in` currently says
   `Hermes Gadget CardputerZero contributors <noreply@users.noreply.github.com>`,
   a neutral stand-in. Put in the name and address you want published, for
   example your GitHub noreply address `<id>+<login>@users.noreply.github.com`
   (GitHub, Settings, Emails), then rebuild. The store rejects template
   identities (`TODO`, `Your Name`, `@example.*`, `*.invalid`, `@m5stack.com`),
   and for manifests without `uploaded_by` it derives the owner's login from a
   noreply Maintainer address.
4. **Share code `HGCZ`** is provisional. It was unique among the 249 apps in
   the local mirror of `CardputerZero/packages` on 2026-11-30; the store checks
   it again against its current state when the PR is opened. It must not change
   after the first release.
5. **Title "Hermes Gadget"** was likewise unique on 2026-11-30 (the store
   compares case- and whitespace-insensitively).
6. **Screenshots.** Capture on the real device, PNG, exactly 320×170, 1 to 6
   files. `meta.json` and `app-builder.json` already list the planned ones;
   add them under these names or change both lists:
   - `screenshots/ready.png`: idle, ready for a question
   - `screenshots/listening.png`: while the talk key is held
   - `screenshots/thinking.png`: waiting for the agent
   - `screenshots/speaking.png`: a reply on screen
7. **Device video.** A first release is never merged automatically: post a
   short video (a phone recording is fine) in the PR comments showing the app
   starting from the launcher, its main features, and exiting (hold ESC for
   three seconds).
8. **Translations.** The `zh-CN` and `ja` summaries were written by the
   packaging agent, not by a native speaker; check them or remove `locales`
   (it is optional).
9. **Names and brand assets.** The description carries the independence
   notice ("Hermes Gadget is an independent, community-made project … not
   affiliated with Nous Research"). Two points remain your call: the store
   title contains "Hermes", which the SDK's NOTICE lists as a Nous Research
   trademark (the SDK itself is published under the same name with the same
   notice); and the SDK core draws the Hermes Agent mascot on the device
   screen, so screenshots of those screens put Nous Research's character on
   the store page. The SDK's mascot README asks to check with Nous Research
   before using the mascot outside Hermes-related projects.

## Check locally

```bash
tools/build-arm64.sh                 # out/hermes-gadget-cz_<version>_arm64.deb
tools/run-arm64.sh --from-deb -- --version
packaging/check-store-policy.sh      # log: .logs/store-policy-check.log
```

The check ends in `RESULT: READY` only when the store's CI checks that can run
locally pass, the local extras pass, and nothing from the list above is left.

## Publish with czdev

```bash
git clone https://github.com/CardputerZero/AppBuilder.git
cd /path/to/hermes-gadget-cardputerzero/store-submission
/path/to/AppBuilder/czdev login
/path/to/AppBuilder/czdev publish --deb ../out/hermes-gadget-cz_0.1.0_arm64.deb
```

Run it from this directory: czdev looks for `app-builder.json` in the current
directory, and the icon and screenshot paths in it are relative to here. czdev
pre-checks the metadata with the store's own script, uploads the `.deb` to a
`czdev-buffer` release in your fork of `CardputerZero/packages`, and opens a
pull request that adds `pool/main/hermes-gadget-cz/` (meta.json, icon,
screenshots and a `.deb.release.json` manifest). The store's CI then validates
the package; post the device video in that PR.

## Publish through the web portal

Log in at <https://dev.cardputer.cc/>, upload the `.deb`, and fill in the form
from `meta.json` (title, summary, description, categories, permissions, share
code, license, source repository, author) with `hermes-gadget-cz_256.png` as
the icon and the screenshots. The portal runs the same checks and opens the
pull request for you; the device video goes into that PR as well.

## Later versions

Raise the version in the top-level `CMakeLists.txt` (`project(... VERSION ...)`)
and in `app-builder.json`, rebuild, check, and publish again; the store only
accepts a higher Debian version and replaces the old one. A listing-only change
(text, screenshots, icon) goes through `czdev publish --meta-only`.

## The icon

The app icon (store and launcher) is the Hermes Agent mascot, "Nous Girl", taken
from the Hermes Gadget SDK at the pinned revision
(`assets/mascot/nous-girl-white-1024.png`), cropped to the face and laid on a
dark tile so the white line art reads on the launcher's black home screen and on
a light store page. It is a brand asset of Nous Research. The SDK includes it
from the Hermes Agent repository under the MIT License (Copyright (c) 2025 Nous
Research) and states that the MIT license grants no rights to Nous Research's
names or marks; its mascot README asks to check with Nous Research before using
the mascot outside Hermes-related projects. The package names the artwork's
origin in its copyright file, and the store text says the app is independent and
not affiliated with or endorsed by Nous Research. Whether the app goes to a public
store with this icon is your decision; it does not affect building, installing or
testing. To change the icon, edit `assets/icon/icon.json` (or the picture it names;
`assets/icon/alt-speech-bubble-1024.png` is a ready alternative) and run
`.venv/bin/python -I assets/icon/make_icon.py`.
