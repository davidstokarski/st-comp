# ST Comp — guide for agents

ST Comp is the general-purpose compressor of the ST family: fourteen styles (modern and vintage, including the
two-stage LA-76) on one set of controls. Built on the shared module in `../st-shell`
(https://github.com/davidstokarski/st-shell). Read the shell docs first:

- `../st-shell/CLAUDE.md`: non-negotiables (design, real-time safety, native menus, verification)
- `../st-shell/docs/DESIGN.md`, `../st-shell/docs/ARCHITECTURE.md`, `../st-shell/docs/EXAMPLES.md`
- `../st-sat` is the reference plugin; `../st-dc` is the drum compressor this one grew out of.

Plugin-specific notes:

- North star: everything in one window. A full-window level display with the gain trace and a threshold line you
  drag, a large centre dial (Threshold, ringed by the live gain reduction), a knee display, a style + character
  split and a side-chain filter on its own spectrum. Look: the family's silk style on graphite, warm white for what
  you set, purple for gain reduction, blue for upward gain (tokens in `Source/ui/Style.cpp::applyTheme`). Never
  mention other companies' products, presets or artwork, in code, comments, docs or tests.
- Parameters: `Source/Params.*` (IDs are permanent, never rename them). Styles: `Source/Styles.*` (the `Style` order is
  permanent: it is the parameter value). **A style is data**: `StyleInfo` holds up to two `StageSpec`s (detector,
  feed-forward / feedback, knee, curve shape, ratio mapping, timing limits, release type, gain smoothing) plus the
  harmonics it adds. Add or tune a style there, not with `if (style == ...)` in the DSP.
- What came after 0.3.9 has parameters of its own, behind the released ones and with version hint 2, so that old sessions,
  presets and automation mean what they did: `extra_style` (styles after the first thirteen; `styleOf`), `release_fast` (counts
  while `release` is at its lowest), `auto_gain_mode`. Their defaults are the released behaviour. What a new instance and Init
  have instead (measured Auto Gain, Link 50%) is set in the constructor and in `prepareState`.
- The rack: four places, `slotId (slot, base)` gives a compressor's parameter IDs (the first one has the released IDs). Removing
  one never renumbers the others. `setStyle`, `addSlot`, `removeSlot`, `resetSlot`, `copySlot` and `swapSlots` of
  `StCompProcessor` are one undo step each; the selected place is in `uiState`. A compressor's own bypass (`slotBypassId`) belongs to
  presets; `bypass` and `delta` don't (`keepParameters`).
- DSP: `Source/dsp/Compressor.*` runs any style: per stage detector -> `StageCurve::target` -> ballistics (attack,
  hold, release type) -> sum of the stages -> range. Feedback stages solve their output-detecting curve so their
  steady state equals `Compressor::staticGainDb` (what the knee display draws); tests check it for every style. Keep
  that true. `Source/dsp/Character.*` is the colour stage (style harmonics + Character / Drive),
  `Source/dsp/SidechainEq.*` the detector filter, `Source/dsp/CompSlot.*` one compressor of the rack (M/S -> side chain ->
  lookahead -> gain -> oversampled colour -> make-up -> latency-aligned mix -> output), `Source/dsp/Engine.*` the whole path
  (input -> slots in series or parallel -> measured Auto Gain -> rack output -> Delta -> listen -> bypass) plus the
  `st::LevelHistory` the displays read, one for the rack and one per slot. One compressor with nothing new in use runs
  `Engine::processSingle`, which is 0.3.9 to the last bit (`--sound` compares 286 renders): don't reorder arithmetic there.
  The measured Auto Gain is `st::dsp::LoudnessMatch`; what it has learned goes with the session (`addToSession`), a render
  begins from it and doesn't change it, so renders repeat. `Engine::expectChange` foresees what a moved control does to the level,
  from the levels each detector has heard and how far its compressor gets along its curve with them (`LevelSpread::reachIn`); what
  comes after the measurement (Delta, the output gain at the end, Bypass, Listen) is none of that. From nothing it is too quiet for
  some seconds, because the first attack counts: leaving that out was tried, and drums came up to 11 LU too loud. Oversampling changes re-prepare on the message thread
  (`StCompProcessor::applyPendingChanges`); lookahead changes are allocation-free, the host latency is updated
  asynchronously.
- The level history classes (`st::LevelHistory`, `st::HistoryReader`, `st::SmoothScroll`, `st::HistoryPaths`,
  `st::LiveLevels`) live in the shell. Gain change is signed: negative = reduction, positive = upward.
- UI: `Source/ui/Display.*` (level display, a compressor's tile = the knee, meters, side-chain display), `Source/ui/SlotRow.*` (the
  tiles, "+", the line with Series / Parallel), `Source/ui/Panels.*` (control panel, footer, side-chain popover),
  `Source/ui/Strip.*` (the multiview module), `Source/PluginEditor.*`.
- The window shows one compressor, `getSelectedSlot()`. Shell controls are bound to a parameter for life, so another selection builds
  the panel and the popover anew (`setSlot`); `StCompEditor::followSelection` does it once nothing is held. Write parameter IDs as
  `slotId (slot, base)` in the UI, never a bare `ids::` name of a compressor's own parameter. One compressor must look as it did before
  there was a rack, plus the "+".
- Verify: `StCompPluginTests` (curves and timing per style, lookahead, hold, nulls and latency per oversampling,
  channel modes, side chain, upward, stress, state, presets, multiview with the installed ST EQ AU, the rack and its window),
  `--rack`, `--sound` and `--state-compat` alone, `--auto-gain` and `--rack-load` print tables,
  `StCompPluginTests --snapshot <dir> [number ...]` (look at the PNGs), `auval -v aufx Stcm StAu`.
  Website videos: `StCompPluginTests --usecases <dir> [scene ...]` (`tests/UseCases.cpp`, on the shell's
  `st_shell/testing/st_video.h`): scenes vocal-level, drum-glue, deess.
- Release: `scripts/release.sh`.
- Anything reusable belongs in st-shell, not here.
