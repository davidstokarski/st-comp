# ST Comp

A general-purpose compressor with fourteen styles, from a transparent digital Clean to FET, Opto, Vari-Mu, Diode and
**LA-76**, an optical leveller running into a FET peak stage. Every style shares the same controls, so you can switch
between them with the settings in place and hear the difference. It has a full-window level display, a knee display
you can drag, lookahead, hold, a side-chain filter with listen, mid/side and single-channel modes, and saturation
after the compressor. Up to four of them run in one instance, one after the other or side by side. It is part of the ST family, built on [st-shell](https://github.com/davidstokarski/st-shell):
the same header, presets, A/B, undo, multiview and design language as [ST EQ](https://github.com/davidstokarski/st-eq),
[ST Sat](https://github.com/davidstokarski/st-sat), [ST DC](https://github.com/davidstokarski/st-dc) and
[ST Split](https://github.com/davidstokarski/st-split).

![ST Comp](docs/screenshot.png)

**Download (macOS, Apple Silicon + Intel):**
[ST-Comp-macOS.zip](https://github.com/davidstokarski/st-comp/releases/latest/download/ST-Comp-macOS.zip).
Copy `ST Comp.vst3` to `~/Library/Audio/Plug-Ins/VST3/` and `ST Comp.component` to `~/Library/Audio/Plug-Ins/Components/`.
The same folders in `/Library`, for every user of the Mac, work too.
The builds are ad-hoc signed. If macOS blocks them, run
`sudo find /Library/Audio/Plug-Ins ~/Library/Audio/Plug-Ins -name "ST Comp.*" -exec xattr -dr com.apple.quarantine {} +`.
It asks for your Mac password, which stays invisible while you type.

**Download (Windows, 64-bit):**
[ST-Comp-Windows.zip](https://github.com/davidstokarski/st-comp/releases/latest/download/ST-Comp-Windows.zip).
On Windows (64-bit, VST3), extract the zip and run `Install.cmd`, or copy `ST Comp.vst3` to
`C:\Program Files\Common Files\VST3\`. The builds aren't code-signed yet: if Windows warns you, choose More info, then Run anyway.

**Download (Linux, 64-bit):**
[ST-Comp-Linux.tar.gz](https://github.com/davidstokarski/st-comp/releases/latest/download/ST-Comp-Linux.tar.gz).
On Linux (64-bit Intel / AMD, VST3; Ubuntu 22.04, Debian 12, Fedora 36 or newer), extract the archive and run `./install.sh`,
or copy `ST Comp.vst3` to `~/.vst3/`.

## The styles

Each style is one entry in a table (`Source/Styles.cpp`) that sets the detector, the curve, the timing and the colour.
None of them is a separate code path. The circuit types named below only explain where an idea comes from.

| Style | Family | How it works | Use it for |
|---|---|---|---|
| **Clean** | Modern | Feed-forward, peak detector, the exact curve you set, no colour. | Reference, precise peak control |
| **Glue** | Modern | Feed-forward VCA, blended peak/RMS detector, Auto Release adds a slow second stage (the classic bus design). | Mix bus, drum bus |
| **Mastering** | Modern | RMS-weighted detector, softer knee, programme-dependent release that's always on, smoothed gain trace for low modulation distortion, no colour. | Stereo bus, mastering |
| **Vocal** | Modern | Mostly-peak detector, wide knee, a ratio that firms up as the voice gets louder, programme-dependent release. | Vocals, voice-over |
| **Punch** | Modern | True-RMS VCA with programme-dependent attack (bigger jumps are caught faster) and a constant-rate release in dB per second. | Kick, bass, anything that thumps |
| **Pump** | Modern | Accelerating release: holds while compression is deep, snaps back near 0 dB, so the swell is audible. | Side-chain pumping, EDM, effect |
| **Upward** | Modern | Raises what's below the threshold instead of lowering what's above. Ratio sets how much, Range how far. No gain below -80 dBFS, so silence stays silent. | Detail, tails, room |
| **Channel VCA** | Vintage | Feed-forward VCA of a mixing desk's channel: soft knee, an attack that gets faster the further the level jumps, plain release, a trace of odd harmonics. | Vocals, drums, guitars |
| **FET** | Vintage | Feedback FET: attack down to 20 µs, harmonics that grow with gain reduction. | Snare, vocals with bite, bass |
| **FET All** | Vintage | The FET with every ratio engaged: over-compresses past the threshold, faster release, much more distortion. | Room mics, parallel smash |
| **Opto** | Vintage | Optical feedback cell: wide soft knee, ratio rising with level, ~10 ms average attack, two-stage release whose tail lengthens the longer it has been compressing. | Vocals, bass, smooth levelling |
| **LA-76** | Vintage | Two stages in series, like the classic opto-into-FET chain: an optical leveller (square root of the ratio, its own slow timing) evens out the body, then a FET at the threshold + 6 dB catches the peaks with your Attack and Release. | Vocals, bass, anything that needs both levelling and peak control |
| **Vari-Mu** | Vintage | Variable-mu tube feedback: the ratio rises gradually with gain reduction (very soft knee), even harmonics. | Mix bus, strings, piano |
| **Diode** | Vintage | Diode-bridge feedback: medium-fast, programme-dependent release, odd and slightly asymmetric grit. | Drums, bass, guitars |

Feedback styles (the vintage ones) detect their own output, like the hardware. Their curve is built so that their
steady state lands exactly on the transfer curve the knee display draws, so the ratio knob means the same thing in
every style. The tests check this for every style.

## Controls

- **Threshold** (also the line in the display, which answers like a knob along its whole length), **Ratio**, **Knee**, **Range**
- **Attack**, **Release** with **Auto** (programme-dependent), **Hold**, **Lookahead** (0 to 20 ms, adds latency). Release goes
  down to 0.1 ms: below 5 ms the same knob moves a second parameter, so automation from older versions means what it did.
- **Character**: Clean, Tube, Diode, Tape, Transformer or Bright, with **Drive**. It runs after the compressor,
  oversampled, on top of the harmonics each style adds by itself. Tube, Diode, Tape and Transformer are analog models:
  Tube grows even harmonics into the note, Tape gives way at loud highs first, Transformer works hardest on the lows.
- **Mix** (parallel compression, latency aligned), **Output** with **Auto Gain**: it measures how loud the music is before and
  after, and keeps it there, typically within half a LU after three seconds. It goes by the last ten seconds or so, so it
  doesn't pump. When you turn a control it works out at once what that will do, and measures the rest: after a large change, and in
  a new instance, give it a few seconds before you compare. It begins on the quiet side: at an extreme setting (-40 dB, 10:1) the first
  three seconds can be 3 to 4 LU too quiet. Sessions from older versions keep their estimate from the curve until you switch
  it off and on. Right-click it to choose between the two.
- **Side Chain** (button on the panel): side-chain level, a 24 dB/oct low cut, a bell, a 12 dB/oct high cut (drag
  them on the side-chain spectrum, double-click to type a frequency, Cmd-click to turn one off), **External** side-chain input, **Listen** to what the detector hears, and **Link**. The button
  says what is on (EQ, Ext, Listen). Drag a handle with Alt to listen while you move it, or use the headphones beside its value:
  hold them to listen, click them to keep listening. When External is on and nothing comes in, the display says so.
- Footer: **Oversampling** (off, 2x, 4x or 8x for the colour stage), **Channels** (Stereo, Mid/Side, Mid, Side, Left or
  Right), level display **Range** and **Time**, **In** gain, **Out** gain, **Delta**, **Bypass**. Click Delta to switch it, or hold
  it to listen for a moment. Presets and A/B leave Delta and Bypass as they are.
- The knee display is a control too: drag sideways for threshold, up and down for ratio.
- Gestures: double-click a knob, the threshold line or a side-chain handle to type a value, Cmd-click (Ctrl-click on Windows and
  Linux) or Alt-click (Option on a Mac) to reset, right-click for the menu, Shift to drag finely. The wheel moves decibels in
  steps of 0.2 dB; Oversampling ignores it, because that changes the latency.

![Side chain](docs/sidechain.png)

## The rack

An instance holds up to four compressors, each with its own style, controls and side chain. The **+** beside the knee display adds
one. Each is a tile: the large one is selected, and the whole window shows its levels and controls. Click a small one to select it.

- **Series**: one into the next, as the line above the tiles shows. Click the word in it to change to parallel. Lookahead and oversampling latencies add up.
- **Parallel**: all hear the input, the output is their average. They stay aligned whatever their lookahead is.
- Each can be bypassed with the power button on its tile. Right-click a tile to copy it to another, move it, reset or remove it.
  Moving swaps two of them, the others stay where they are. The first one can be bypassed, but not removed. Which ones are
  bypassed is part of a preset.
- The bar in a small tile is its gain change; the meters at the right belong to all of them together.
- Undo selects the compressor that it changes.
- Input gain, Auto Gain, output gain (Out in the footer), channel mode, oversampling and bypass belong to all of them together.
- **Delta** plays what the compressors take away, without Drive and make-up gain.

![Four in parallel](docs/rack.png)

## Display

- **Level history**: input as a soft grey fill, output as a clear line with fainter threads below it, gain reduction
  as purple threads hanging from the top (upward gain in blue), newest on the right. Click the style chip at the top left to change the style.
  With several compressors it shows the selected one's.
- **Knee**: the running style's transfer curve, with the live detector level riding it. It is the selected compressor's tile.
- **Meters**: In, GR (or Gain for Upward) and Out, with peak hold.

![Upward](docs/upward.png)

## Multiview

The header's multiview button opens the shell's multiview: every ST plug-in in the session, track by track, with ST
Comp's module first in each row. The module shows the style (click it to change), live gain change, a level/GR
history with the threshold, a bypass switch, and Threshold, Ratio, Attack, Release, Mix and Out. Of several compressors it has the
selected one's controls; the style menu picks another.

![Multiview](docs/multiview.png)

## Build & test

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DSTCOMP_BUILD_TESTS=ON && cmake --build build
./build/tests/StCompPluginTests_artefacts/Release/StCompPluginTests                  # curves, timing, nulls, latency, side chain, stress, state
./build/tests/StCompPluginTests_artefacts/Release/StCompPluginTests --snapshot /tmp/stcomp   # PNGs of the editor states
./build/tests/StCompPluginTests_artefacts/Release/StCompPluginTests --auto-gain    # how exact the measured Auto Gain is, on music-like signals
auval -v aufx Stcm StAu
```

Uses `../st-shell` when it is checked out next to this repo, otherwise fetches it. Release: `scripts/release.sh`.

## License

Copyright © 2026 David Stokarski. ST Comp is free software under the
[GNU Affero General Public License, version 3](LICENSE) (`AGPL-3.0-only`), and so is every version published before the
license was added. Use it, change it and share it: whoever gets a copy from you, changed or not, gets the same
license and the source code. There is no warranty.

The license does not cover the names "ST Comp" and "Stokarski Studios" or the ST logo (its section 7e). Pass on unchanged
copies under them, but give a changed version a name and a logo of its own.

Built on [ST Shell](https://github.com/davidstokarski/st-shell) and [JUCE](https://juce.com) (both AGPL-3.0). All licenses of
parts by others:
[THIRD-PARTY-LICENSES.txt](https://github.com/davidstokarski/st-shell/blob/main/resources/licenses/THIRD-PARTY-LICENSES.txt).
