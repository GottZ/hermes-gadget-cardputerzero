# Store submission: Hermes Gadget (`hermes-gadget-cz`)

Everything the CardputerZero App Store needs besides the `.deb` itself. The
store's rules come from `CardputerZero/packages` (`validate-pr.yml`,
`install_path_policy.py`, `store_meta_policy.py`) and the AppBuilder `czdev`
tool; `packaging/check-store-policy.sh` applies them locally.

| File | Purpose |
|---|---|
| `meta.json` | The store listing as the store keeps it (`pool/main/hermes-gadget-cz/meta.json`). Use it for the web form. |
| `app-builder.json` | The same listing in the form `czdev publish` reads (title = `app_name`). Must agree with `meta.json`; the local check compares them. |
| `hermes-gadget-cz_icon.png` | Store icon, 256×256 RGBA (the `<pkg>_icon.png` name most store apps use), made by `assets/icon/make_icon.py` from the Hermes Agent mascot (see "The icon" below). |
| `screenshots/screenshot-0..5.png` | The six store screenshots (the store's maximum), named like most store apps' (`pool/main/<pkg>/screenshots/screenshot-N.png`), listed in `meta.json`: ready, listening, speaking, a card, an approval question, typing a message |
| `screenshots-extra/` | Four more of the same run to swap in: pairing (with the protocol's example code), thinking, a reply as text, settings |
| `release-notes.md` | Notes for the release PR / listing. |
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
3. **Maintainer of the `.deb`** is `Jan-Stefan Janetzky <git@gottz.de>`
   (`packaging/debian/control.in`). The store rejects template identities and,
   for manifests without `uploaded_by`, derives the owner's login only from a
   GitHub noreply address; `czdev publish` writes `uploaded_by` itself.
4. **Package name `hermes-gadget-cz`, share code `HGCZ`, title "Hermes Gadget"**
   were all free in the live store index
   (`https://cardputerzero.github.io/generated/registry.json`, generated
   2026-12-01 05:01 +08:00, 249 apps). The store checks again when the PR is
   opened; the share code must not change after the first release.
6. **Screenshots** are real captures from a CardputerZero, taken with the
   device's screenshot key (Fn+J) during a neutral demo conversation with the
   SDK's development server (`tests/e2e/store_shots.py`): 320×170 PNG, each
   identical to the panel's memory read back right after, apart from the
   animation frames of the face (at most 53 pixels). No pairing code, host,
   network name or real conversation is on them.
7. **Device video.** A first release is never merged automatically: post a
   short video (a phone recording is fine) in the PR comments showing the app
   starting from the launcher, its main features, and exiting (hold ESC for
   three seconds).
8. **Translations.** The `zh-CN` and `ja` summaries were not written by a
   native speaker; check them or remove `locales`
   (it is optional).
9. **Names and brand assets.** The description carries the independence
   notice ("Hermes Gadget is an independent, community-made project … not
   affiliated with Nous Research"). The store title contains
   "Hermes", which the SDK's NOTICE lists as a Nous Research trademark (the SDK
   itself is published under the same name with the same notice); the icon and
   the screenshots show the Hermes Agent mascot, whose use is cleared (see "The
   icon" below).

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
code, license, source repository, author) with `hermes-gadget-cz_icon.png` as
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
(`assets/mascot/nous-girl-white-1024.png`), cropped to the face and laid on a dark
tile so the white line art reads on the launcher's black home screen and on a
light store page. The artwork comes from the Hermes Agent repository (MIT License,
Copyright (c) 2025 Nous Research) and is a brand asset of Nous Research; its use as
this app's icon has been cleared with the rights holder by the publisher. The
package names the artwork's origin in its copyright file and in NOTICE, and the
store text says the app is independent and not affiliated with or endorsed by Nous
Research, as the SDK asks. To change the icon, edit `assets/icon/icon.json` (or the
picture it names; `assets/icon/alt-speech-bubble-1024.png` is a ready alternative)
and run `.venv/bin/python -I assets/icon/make_icon.py`.
