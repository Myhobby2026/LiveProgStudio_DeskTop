# LiveProg Studio

A native Windows desktop IDE for **Liveprog / JSFX-style EEL2 DSP scripts** - the `.eel` scripts
shipped in this repository under `assets/Liveprog`.

It embeds Cockos' real EEL2 compiler/VM (from WDL), so scripts run with the same language
semantics as the phone app: `@init` / `@slider` / `@block` / `@sample`, user functions,
`local(...)`, `instance(...)`, RAM arrays, `fft()` and friends.

## Features

- **Script library** - scans a folder of `.eel` files, shows descriptions and tags, searchable.
- **Signal-chain tabs** - add as many tabs as you like (`+ Tab`), each with its own editable
  script and parameters. Audio runs through them in tab order: `T0 -> T1 -> T2 -> ...`.
  Tabs can be reordered (`<` / `>`, or right-click), toggled out of the chain, and closed.
- **Code editor** - line numbers, EEL2 syntax highlighting, error markers on the reported line.
- **Auto-generated parameter panel** - reads `desc:`, `//tags:` and both parameter forms:
  - `//freq:250<10,10000,1>Cut-off frequency`
  - `freq:250<10,10000,1>Cut-off frequency`
  - `//fftsize:{64,128,256}FFT Size` (dropdown)
  Sliders, checkboxes (`0<0,1,1>`) and combos are generated automatically and update the live VM.
- **Live audio preview** - test tone, pink noise, frequency sweep, a decoded audio file
  (wav/flac/mp3/ogg), or **any recording device**, with output gain, bypass, and L/R peak meters.
- **System-wide processing** - capture a loopback device (VB-CABLE, Stereo Mix) and pick a
  separate output device, so every application's audio runs through the DSP.
- **Device pickers** - independent output and input device selection, refreshed from the
  Audio menu; the app resamples if the two devices run at different rates.
- **Auto-apply** - EEL recompiles ~0.8 s after you stop typing; native C++ rebuilds after a
  longer pause (1.5 s) to give the compiler time to finish the edit, preserving parameter values.
- **Native C++ DSP mode** - write C++ DSP code directly in a tab, build it with MSVC, run it
  in the same audio chain, and expose automatic sliders from parameter metadata.
- **Headless probe** - `eelprobe` compiles and renders every script to catch regressions.

## Build

Requirements: Windows, Visual Studio 2022/2026 (MSVC x64), CMake 3.20+.

```bash
cmake -S . -B build -G "Visual Studio 18 2026" -A x64
cmake --build build --config Release
```

Output: `build/Release/LiveProgStudio.exe` (self-contained - the static CRT is used, no
Visual C++ redistributable needed). The Liveprog scripts are copied next to the executable
into `scripts/Liveprog`, so the folder is found automatically on startup.

Headless verification:

```bash
cmake --build build --config Release --target eelprobe native_dsp_sdk_test
ctest --test-dir build -C Release --output-on-failure
build/Release/eelprobe.exe build/Release/scripts/Liveprog
```

## Install (Windows, per-user, no admin)

```bat
installer\install.cmd
```

This copies the app and its scripts to `%LOCALAPPDATA%\Programs\LiveProg Studio`, adds a
Start Menu shortcut and an entry in **Settings > Apps**, and drops an `uninstall.cmd` in the
install folder. Uninstall from Settings > Apps, or run that `uninstall.cmd` directly.

Re-run `install.cmd` after a rebuild to update the installed copy.

## Usage

| Action | Shortcut |
| --- | --- |
| Compile / apply the active tab | `Ctrl+Enter` or the **Apply** button |
| New tab | `Ctrl+T` |
| Rename tab | `F2` or double-click the tab |
| Close tab | `Ctrl+W` |
| Save script | `Ctrl+S` |
| Open script | `Ctrl+O` |
| Reload from disk | `F5` |
| Show / hide the Liveprog library panel | `Ctrl+L` (or the **Library** checkbox above the editor) |
| Show / hide the Audio controls section (source, devices, play/stop) | `Ctrl+B`, or click the **Audio** header in the right panel |

Type in the editor and the script is recompiled automatically (toggle **Auto**).
Parameters are live: dragging a slider updates the running DSP immediately.

### Building a chain

1. Click a library script - it opens in its own tab, so opening scripts one after another
   appends them to the chain. (Only a still-empty tab is reused; if the active tab already
   holds a script, a new tab is added at the end.)
2. Press **+ Tab** to append an empty tab when you want to write code from scratch.
3. The tab bar shows the routing, `T0 -> T1 -> T2`, and every enabled tab processes the
   audio produced by the previous one. Use **In chain** to bypass a tab, `<` / `>` to
   reorder, and right-click a tab for the same actions plus **Rename** and **Close tab**.
   Tab names default to the loaded file; rename them to describe each stage.

### Library import / export

The library header has **Import...** and **Export...** buttons.

- **Import** copies one or more selected `.eel` files into the current library folder
  (asking before replacing a file with the same name), rescans the folder and opens the
  first imported script.
- **Export** copies the selected library script - or the active tab's file - to a location
  you choose, leaving the library copy untouched.

### Native C++ DSP scripts

- **New C++ DSP** in the File menu opens a native C++ source tab with a working stereo-gain
  example. Save it as `.cpp`; **Build & Run** compiles a DLL using the installed MSVC toolchain
  and places it in the existing signal chain. C++ parameters use `LP_DSP_PARAMETER(...)`
  metadata in `lp_dsp_api.h`; the Studio creates matching sliders and applies slider changes
  safely at audio-block boundaries. Use `Ctrl+Enter` to build, or enable **Auto** for rebuilds
  after edits. C++ source files can be opened directly with **Open DSP Source...**.

For native C++ mode, install Visual Studio or Build Tools with the **Desktop development with
C++** workload. The Studio copies `lp_dsp_api.h` beside the executable; include it in your
source and end a plugin file with `LP_DSP_EXPORT(YourDspClass)`. Implement the class methods
shown by the **New C++ DSP** template: `parameterCount()`, `parameterInfo(index)`,
`prepare(sampleRate)`, `setParameter(index, value)`, and `process(io, frames, sampleRate)`.
Declare each slider in `parameterInfo()` with `LP_DSP_PARAMETER(id, label, default, min, max,
step)`. Audio callbacks receive interleaved stereo `float` data. Native code runs inside the
Studio process: a bug or crash in user DSP code can also crash the Studio, so build and test
carefully.

### Saved tab names

Renaming a tab stores that name in the script itself as a `//title:` line when you save
(`Ctrl+S`). The Liveprog library then lists the script under that name, and reopening it
from the library restores the tab name. Clearing the name and saving removes the line, so
the file name is used again.

### Master volume

The **Master volume** slider at the top of the right sidebar sets the final output level,
applied once after the last tab in the chain. **0 dB** resets it to unity gain; the range
is -60 dB (silent) to +12 dB.

### Processing all system audio (VB-CABLE)

Use a virtual loopback cable so everything Windows plays goes through the script:

1. Install [VB-CABLE](https://vb-audio.com/Cable/) if it is not present.
2. **Windows > Sound settings**: set *Output* to **CABLE Input (VB-Audio Virtual Cable)**.
3. In LiveProg Studio, set source to **System audio (input)**.
4. Set **Input** to **CABLE Output (VB-Audio Virtual Cable)** - this is the cable's other end.
5. Set **Output** to your real speakers/headphones and press **Play**.

Everything now plays: apps -> CABLE Input -> CABLE Output -> this DSP -> speakers.

If the speakers are the default device and the app's *Output* is left on "Default output",
leave step 5 alone. Use the **Audio > Refresh devices** menu item after plugging in devices.

> Feedback warning: if the app's output device is itself CABLE Input (or the default device is
> CABLE Input and you point the app at "Default output"), the processed audio is fed back into
> the loop and will hum or howl. Pick real speakers as the app's output and keep CABLE Input
> only as the Windows default output. Likewise, if you hear mains hum, it comes from the
> source/mic, not from the DSP; the DSP path itself adds no hum.

## Script compatibility

The interpreter is stock EEL2 plus a small compatibility shim. Of the 43 bundled scripts,
**26 compile and run**. The remaining 17 use Liveprog-native intrinsics that are implemented
inside the phone's `libjamesdsp.so` and have no equivalent in open EEL2:

- `stft*` (STFT framework), `IIRBandSplitter*`, `InitPolyphaseFilterbank`,
  `fractionalDelayLine*`, `importFLTFromStr` (string-based coefficient import)

Those scripts fail with a clear compile error naming the missing function, rather than
silently producing wrong audio. Adding those intrinsic implementations is the main extension
point (`eel_engine.cpp` registers host functions with `NSEEL_addfunc_*`).

Compatibility shims currently applied:

- `2.f` / `1.f` C-style float literals are normalized to `2.` / `1.`
- `$PI` is accepted as `$pi`
- `tanh` is registered (not part of stock EEL2)

## Architecture

```
src/main.cpp        Win32 window + D3D11 swapchain + ImGui bootstrap
src/app.cpp         UI: library, editor, parameter panel, transport, log
src/audio.cpp       miniaudio playback device, sources, meters
src/eel_engine.cpp  EEL2 VM wrapper: section splitting, params, process()
src/native_dsp.*     MSVC build/load host and realtime C++ DSP plugin interface
src/dsp_program.h    Shared EEL/native processor and slider interface
src/lp_dsp_api.h     Native C++ DSP SDK and parameter metadata macros
tools/probe.cpp     headless compile/render test for every EEL script
third_party/wdl     Cockos WDL - EEL2 compiler/VM + x64 code generator
third_party/imgui   Dear ImGui 1.90.9 (MIT)
third_party/TextEditor.*  ImGuiColorTextEdit (MIT, patched for ImGui 1.90)
third_party/miniaudio.h   miniaudio (public domain / MIT-0)
```

`EelProgram` owns one NSEEL VM: it splits the script into sections, compiles each with
`NSEEL_CODE_COMPILE_FLAG_COMMONFUNCS` (so `@init` functions are visible to `@sample`),
registers host variables (`spl0`, `spl1`, `srate`, `samplesblock`, `num_ch`, ...), executes
`@init`/`@slider`, and runs `@block` once per buffer plus `@sample` per frame. The audio engine
holds an ordered chain of EEL and native C++ processors and runs them in sequence. The chain is
swapped under a mutex so DLLs are not unloaded while audio is using them; native slider values
are transferred at block boundaries.

## Limitations

- Windows-only host (Win32 + D3D11). The engine and audio layers are portable; a macOS/Linux
  shell would need its own backend files.
- Liveprog-native DSP intrinsics listed above are not implemented.
- String literals in scripts are not supported (no EEL string callback is installed).
- Sample rate is whatever the output device reports (48 kHz typically); `@init` runs on apply.

## Third-party licenses

- Cockos WDL / EEL2 - zlib-style license (see `third_party/wdl/WDL/eel2/ns-eel.h`).
- Dear ImGui - MIT.
- ImGuiColorTextEdit - MIT.
- miniaudio - public domain or MIT-0.
