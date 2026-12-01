# Store submission: Hermes Gadget (`hermes-gadget`)

Everything the CardputerZero App Store needs besides the `.deb` itself. The
store's rules come from `CardputerZero/packages` (`validate-pr.yml`,
`install_path_policy.py`, `store_meta_policy.py`) and the AppBuilder `czdev`
tool; `packaging/check-store-policy.sh` applies them locally.

| File | Purpose |
|---|---|
| `meta.json` | The store listing as the store keeps it (`pool/main/hermes-gadget/meta.json`). Use it for the web form. |
| `app-builder.json` | The same listing in the form `czdev publish` reads (title = `app_name`). Must agree with `meta.json`; the local check compares them. |
| `hermes-gadget_icon.png` | Store icon, 256×256 RGBA (the `<pkg>_icon.png` name most store apps use), made by `assets/icon/make_icon.py` from the Hermes Agent mascot (see "The icon" below). |
| `screenshots/screenshot-0..5.png` | The six store screenshots (the store's maximum), named like most store apps' (`pool/main/<pkg>/screenshots/screenshot-N.png`), listed in `meta.json`: ready, listening, speaking, a card, an approval question, typing a message |
| `screenshots-extra/` | Four more of the same run to swap in: pairing (with the protocol's example code), thinking, a reply as text, settings |
| `release-notes.md` | Notes for the release PR / listing. |

## What is set for publishing

1. **Account.** Published from the GitHub account `GottZ` (`author` in `meta.json`),
   source at `https://github.com/GottZ/hermes-gadget-cardputerzero` (`source_repo`).
   Package names are first come, first served: the account that publishes
   `hermes-gadget` first owns it.
2. **Screenshots** start with the first-start setup screen, then ready, listening,
   speaking, a card and an approval question; four more are in `screenshots-extra/`.
3. **Maintainer of the `.deb`** is `Jan-Stefan Janetzky <git@gottz.de>`
   (`packaging/debian/control.in`). The store rejects template identities and,
   for manifests without `uploaded_by`, derives the owner's login only from a
   GitHub noreply address; `czdev publish` writes `uploaded_by` itself.
4. **Package name `hermes-gadget`, share code `HGCZ`, title "Hermes Gadget"**
   were all free in the live store index
   (`https://cardputerzero.github.io/generated/registry.json`, generated
   2026-12-01 05:01 +08:00, 249 apps). The store checks again when the PR is
   opened; the share code must not change after the first release. Up to 0.1.0 the
   package was called `hermes-gadget-cz` (not in the store index above). The store
   checks share code and title for uniqueness against every other package, so only
   one of the two names can carry `HGCZ` and "Hermes Gadget": the submission is
   `hermes-gadget`. Its `.deb` conflicts with and replaces `hermes-gadget-cz`, so
   installing it on a device with 0.1.0 removes the old package in the same step.
5. **How the screenshots were made.** Real captures from a CardputerZero: the setup
   screen read back from the panel during `tests/e2e/setup_e2e.py`, the others taken
   with the device's screenshot key (Fn+J) during a neutral demo conversation with the
   SDK's development server (`tests/e2e/store_shots.py`), each identical to the
   panel's memory read back right after, apart from the face's animation frames. No
   pairing code of a real Hermes, host, network name or real conversation is on them.
6. **Device video.** A first release is never merged automatically: the PR needs a
   short video of the app on a real device. `out/demo-video.mp4` is an on-device
   screen capture of the framebuffer, recorded on a CardputerZero
   (`tests/e2e/demo_video.py`): start from the launcher, the setup, pairing, a typed
   and a spoken question with answers, a card, a question answered no, the app menu,
   and leaving with a long ESC.
7. **Translations.** The `zh-CN` and `ja` summaries were not written by a
   native speaker; check them or remove `locales`
   (it is optional).
8. **Names and brand assets.** The description carries the independence
   notice ("Hermes Gadget is an independent, community-made project … not
   affiliated with Nous Research"). The store title contains
   "Hermes", which the SDK's NOTICE lists as a Nous Research trademark (the SDK
   itself is published under the same name with the same notice); the icon and
   the screenshots show the Hermes Agent mascot, whose use is cleared (see "The
   icon" below).

## Check locally

```bash
tools/build-arm64.sh                 # out/hermes-gadget_<version>_arm64.deb
tools/run-arm64.sh --from-deb -- --version
packaging/check-store-policy.sh      # log: .logs/store-policy-check.log
```

The check ends in `RESULT: READY` only when the store's CI checks that can run
locally pass, the local extras pass, and nothing from the list above is left.

## Publish with czdev

`czdev` is CardputerZero's publishing tool (`https://github.com/CardputerZero/AppBuilder`,
read at commit `fe26c88`). It needs Python 3, git and `dpkg-deb`, and a GitHub token
with the `public_repo` scope in `~/.czdev/credentials`.

1. **The tool.** `git clone https://github.com/CardputerZero/AppBuilder.git ~/czdev-appbuilder`
2. **Log in** (once), either way:
   - `~/czdev-appbuilder/czdev login`: GitHub's device flow. It prints a code to enter at
     <https://github.com/login/device> in any browser, a phone's will do.
   - Without a browser, from an existing `gh` login whose token has `repo` or
     `public_repo` (the token goes through a pipe, never onto a command line):

     ```bash
     gh auth token | python3 -c 'import json,os,sys,time; t=sys.stdin.read().strip(); p=os.path.expanduser("~/.czdev"); os.makedirs(p, exist_ok=True); f=os.path.join(p,"credentials"); open(f,"w").write(json.dumps({"github_token": t, "github_username": "GottZ", "created_at": str(int(time.time()))})); os.chmod(f, 0o600)'
     ```
3. **Build and check** (in this repository): `tools/build-arm64.sh`, then
   `packaging/check-store-policy.sh` must end in `RESULT: READY`.
4. **Publish.** This host has no `dpkg-deb`, so run czdev in the build image:

   ```bash
   tools/czdev-publish.sh ~/czdev-appbuilder
   ```

   (On a Debian machine with `dpkg-deb`, the same is
   `cd store-submission && ~/czdev-appbuilder/czdev publish --deb ../out/hermes-gadget_0.1.3_arm64.deb`.)
   czdev reads `app-builder.json` here (icon and screenshot paths are relative to this
   directory), checks the metadata with the store's own script, forks
   `CardputerZero/packages` into the logged-in account, uploads the `.deb` to a
   `czdev-buffer` release there and opens a pull request that adds
   `pool/main/hermes-gadget/` (`meta.json`, `hermes-gadget_icon.png`,
   `screenshots/`, `hermes-gadget_0.1.3_arm64.deb.release.json`).
5. **After the PR.** The store's CI checks the package. A first release is never merged
   automatically (`validate-pr.yml`: "a short video of the app running on a real device
   in this PR"): drag `out/demo-video.mp4` into a PR comment, with the line
   "On-device screen capture of the framebuffer, recorded on a CardputerZero", and wait
   for an admin to review and merge. From then on, `hermes-gadget` belongs to the
   account that published it.

## Publish through the web portal

Log in at <https://dev.cardputer.cc/>, upload the `.deb`, and fill in the form
from `meta.json` (title, summary, description, categories, permissions, share
code, license, source repository, author) with `hermes-gadget_icon.png` as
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
