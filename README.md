# Alfred

*A simple Denoiser at your Service* — by [dmajorsound](https://dmajorsound.com)

Alfred splits a recording into **Signal**, **Noise** and **Reverb** and lets you rebalance them.
Built as VST3, AU (macOS) and CLAP.

## How the code is organized

| Path | What it is |
|---|---|
| `src/dsp/` | The sound engine (`AlfredDsp`): Signal / Noise / Reverb split and noise print (`AlfredDspFrame.cpp` is what happens in one frame, `AlfredDspTuning.h` its constants), room filter (`RoomFilter`), Enhance tone (`EnhanceCurve`). |
| `src/common/` | `AlfredParams.h`: the one list of all parameters (numbers, ranges, defaults, names) and what they mean for the sound engine. |
| `src/ui/` | The interface (`AlfredView`), drawn each frame on a small painter (`Canvas`): one file per area (header, spectrum, parts, input, footer, panels, controls), and the factory presets (`Presets.h`). |
| `src/plugin/` | JUCE plug-in: parameters, latency, project state, the window, update from GitHub. |
| `src/neural/` | Neural voice engine (DeepFilterNet3 in C++) in front of the sound engine; Voice mode always uses it. The network works at 48 kHz; `RateBridge.h` converts for it at any other session rate. |
| `src/core/` | FFT from WDL. |
| `tests/` | `dsp_regress` (checksums of the sound engine, run by every GitHub build), `dsptest` (renders files), `gfxtest` (draws the interface headless), `ratetest` (the 48 kHz conversion for the network, run by every GitHub build), neural and update tests. |

The sound engine's arithmetic is kept exactly as it is: a change that alters a render shows up as a changed
checksum in `tests/dsp_regress.txt`. Commit, and GitHub builds the plug-ins and installers for macOS and Windows
(Actions tab). "Run workflow" with a tag such as `v0.51-beta` also publishes the installers as a release.

Every source file starts with a comment that says what it does, and each function has a short explanation above
it. C++ is formatted with `clang-format` and the `.clang-format` file in the repository root (run
`clang-format -i` on a file before committing); the Python tools with `black -l 120`. `src/core/fft.*` is
third-party code and stays as it came.

Decisions are written down where they apply (since 2026-12-16): a short comment starting with `Why (date, occasion):`
directly above the code says why something was built, why it is done this way, and which alternative was dropped and
why. When code changes, its `Why` comments are updated, not deleted.

## Build locally

```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

## Third-party code

- [JUCE](https://juce.com) (fetched at build time)
- [clap-juce-extensions](https://github.com/free-audio/clap-juce-extensions) (fetched at build time)
- Fonts built into the plug-in so text looks the same on every system: Mulish (The Mulish Project Authors) and Red Hat Mono (Red Hat, Inc.), both SIL Open Font License 1.1, see `resources/fonts/Mulish-OFL.txt` and `resources/fonts/RedHatMono-OFL.txt`.
- DeepFilterNet3 weights (MIT/Apache-2.0): see `resources/models/THIRD-PARTY-NOTICES.txt`.
- `src/core/fft.c`, `src/core/fft.h`: WDL FFT, Copyright (C) 2006 and later Cockos Incorporated, based on DJBFFT — see the license in the file headers.
