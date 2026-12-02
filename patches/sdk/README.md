# Patches to the Hermes Gadget SDK

The SDK (`third_party/hermes-gadget-sdk`) is a git submodule at a pinned commit and is
never changed in place. What this app needs from the core and the SDK does not have yet
is kept here as patches against that commit
(`1178e2ec4cb0d9a12732bdf79dfcf77f37851564`).

## core/: applied when the app is built

`cmake/StageSdk.cmake` copies the submodule's `firmware/core` to `<build>/sdk/` and
applies these in name order (`patch -p1`); a patch that does not apply stops the
configure step. The copy is made again when the submodule's core or a patch changes.

| Patch | What it does |
|---|---|
| `0001-cjk-font-japanese-glyphs.patch` | A second glyph table for the 12x12 font: the kana and the JIS X 0208 kanji the SDK's table (Big5, GB2312 level 1) lacks, 1,775 glyphs. Generated, not written |
| `0002-cjk-text-centred-on-its-rows.patch` | `font::kTextRows`: with the 12x12 font the core's layouts centre text on its 12 rows, not on the 5x7 glyph |
| `0003-i18n-german-chinese-japanese.patch` | German, Chinese (Simplified) and Japanese text; `i18n::offered`; `App::language()`, `App::open_settings_at_language()` |

## dev/: for working on the patches

`0001-tests-and-font-generator.patch` holds what belongs to them outside the core: the
SDK's tests brought along (`test_i18n.cpp` also run against the build with the font, a
test that reads the translations as written, the language list in `test_app.cpp`) and the
font generator extended for the Japanese table. The app's build does not use it.

To change a patch, work in a checkout of the SDK at the pinned commit:

```sh
git -C third_party/hermes-gadget-sdk worktree add --detach "$PWD/build/sdk-work" 1178e2ec
cd build/sdk-work
for p in ../../patches/sdk/core/*.patch ../../patches/sdk/dev/*.patch; do patch -p1 < "$p"; done
cmake -S firmware -B ../sdk-work-build -G Ninja && ninja -C ../sdk-work-build hg_core_tests hg_cjk_tests
../sdk-work-build/hg_core_tests; ../sdk-work-build/hg_cjk_tests
```

The Japanese glyph table is made by `firmware/tools/gen_cjk_font.py <font dir>` from
Fusion Pixel Font 12px monospaced, release 2026.10.25
(`fusion-pixel-font-12px-monospaced-ttf-v2026.10.25.zip`, the variants `zh_tw`,
`zh_hans` and `ja`); the script writes both tables, and the SDK's own comes out byte for
byte as it is in the submodule.

Whether these go to the SDK is noted in [upstream/README.md](../../upstream/README.md).
