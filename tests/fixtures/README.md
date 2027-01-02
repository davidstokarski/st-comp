# State fixtures

Saved by the **released** ST Comp binaries (`dist/ST Comp 0.1.0`, `0.1.1`), hosted as VST3 and AU. Never regenerate them
with new code: they stand for the sessions people already have. `../StateCompat.cpp` loads them
(`StCompPluginTests --state-compat`, also part of the normal run).

| File | What |
|---|---|
| `sessions-<version>.zip` | per state `<state>.vst3` (the component chunk a VST3 host stores) and `<state>.au` (the `jucePluginState` data of the AU's ClassInfo); `user.stpreset`, `user_full.stpreset`: presets saved with the header's Save button |
| `released-params.csv` | every parameter: host ID, param ID, name, default, steps, unit, texts, the texts typed back in, choices, and its value after the old plug-in loaded each state |
| `released-presets.csv` | factory presets after the first entry (Init): index, name and every value that isn't the default |
| `released-host.csv` | latency per state at 48 kHz, the AU's parameter list, the reference renders (latency, then a hash per block) |
| `released-renders.f32` | 4 x 128 samples of each render and channel as floats, in the order of `renderSpecs()` (`../StateCompatShared.h`) |

The `released-*` files (gzip) are from 0.1.1. 0.1.0 gave the same ones, bit for bit.

States (40): `default`; `dense` (every parameter away from its default, bypassed); `dense_audible` (the same idea worth hearing);
`external`, `listen` (side chain); `style00..12` (all 13 styles) and `mix0..5`, which between them have every character,
channel mode and quality; `ui_default`, `ui_sidechain`, `ui_closed` (editor opened, side chain opened and closed by its
buttons); `ui_24_2`, `ui_60_16`, `ui_36_8` (display range and time, side chain, window size, a user preset's name; `ui_60_16` has
the values of `style07` and became `user_full`); `preset_a`, `preset_b` (factory preset, A / B; `preset_b` became `user`);
`preset_saved` (after Save, larger window); `sweep000..100` (every parameter at that percentage of its range).

The display range and time are native menus in the old editor, which the capture can't click: those settings were put into the
session the way the editor writes them, then the old editor was opened and the plug-in saved them itself.

## The sound of 0.3.9

`sound-0.3.9.csv` (gzip): one row per render of `../SoundTests.cpp` (`StCompPluginTests --sound`), printed by the code of 0.3.9 before
its engine became a rack (`--record-sound`, optimised arm64 build): name, latency, level, and a hash of everything played so far after
every eighth block. 260 settings with random values, in a third of them with parameters that move, and the 26 factory presets, each as a
session of that version. On the same kind of build the samples must be the same ones; elsewhere the level counts (0.2 dB). Range and Drive
don't move there: since then both are smoothed while they do.

## Exact or with a tolerance

Two instances, VST3 and AU, 0.1.0 and 0.1.1 all give the same bits.

- Optimised arm64 Mac builds (the references' own arithmetic): loaded values and every block of sound must be identical.
  Values that went through a second save or preset may be off by 2e-7, because the released versions are too. There the test
  compares the numbers both write to the session file, exactly.
- Other builds (Intel, Windows, Debug): values 1e-6, sound -90 dB RMS over the kept samples. The same code built for arm64 without
  fused multiply-add, which is how those round, is -130 dB off at most.

- Sound where the colour stage runs: it was rebuilt on analog models after 0.1.1, so there the renders are a reference for loudness
  only (2 dB; 5 dB for driven tape, which gives up a lot of the loud white noise the test plays), and 0.1.0 and 0.1.1 sessions
  must give the same sound. The renders without colour (`default`, `dense`, `listen`, `style00`, `style06`, `mix3`) are compared as before.

If a new compiler breaks "identical" in *every* render, `default` included, by less than about -80 dB, build the tag
`v0.1.1` with that compiler: if it differs in the same way, the sound engine hasn't changed.

The side-by-side part (random settings in the released AU and in this build, new sessions opened by the old versions) needs
`dist/ST Comp <version>` in the checkout or above it and is skipped otherwise.

`Range` shows "∞" at its maximum, and the released versions read that text back as 0 dB. The table has it as it is.

## A new release

Build `capture/`, run it on the released bundles (they are loaded where they are, nothing gets installed or registered), add
`<version>.zip` as `sessions-<version>.zip` and the version to `versions` in `StateCompat.cpp`.

    cmake -S tests/fixtures/capture -B <dir> -G Ninja -DCMAKE_BUILD_TYPE=Release -DJUCE_DIR=<JUCE>
    CFFIXED_USER_HOME=<empty folder> <dir>/capture_artefacts/Release/capture "<ST Comp.vst3>" "<ST Comp.component>" <version> <outdir>

Its clicks fit the 0.1.x editor: for a later one, check the coordinates with the `<version>-editor-*.png` it writes.
