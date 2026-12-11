# Wavelength Retro

A retro synthesizer plugin. The sound chips of the 8-bit and 16-bit consoles and computers (the NES, Game Boy, Commodore 64, the AY of the Spectrum and Atari ST, the Mega Drive's FM) and the analog and FM synths of the 80s (Juno, Jupiter, Oberheim, Prophet, Minimoog, CS-80, MS-20, DX7), in one instrument, with an **Era** knob that takes any sound from the hardware's own to a polished modern version. It is a CLAP first, wrapped as VST3, Audio Unit (AUv2) and a standalone app, and it is MIT-licensed.

It is a sibling of [Wavelength Trance](https://github.com/austinginder/wavelength-trance) and shares its framework: the same plugin glue, editor technology, preset system and browser build.

## Download

- **macOS:** [wavelength-retro-macos.zip](https://github.com/austinginder/wavelength-retro/releases/latest/download/wavelength-retro-macos.zip) has the CLAP, VST3, Audio Unit and standalone app for macOS 11 or later, universal (Apple silicon and Intel).
- **Windows:** [wavelength-retro-windows.zip](https://github.com/austinginder/wavelength-retro/releases/latest/download/wavelength-retro-windows.zip) has the CLAP and VST3 for 64-bit Windows 10 or later.

On macOS:

1. Copy `Wavelength Retro.clap` to `~/Library/Audio/Plug-Ins/CLAP`, `.vst3` to `~/Library/Audio/Plug-Ins/VST3` and `.component` to `~/Library/Audio/Plug-Ins/Components`, and the app wherever you like.
2. The builds aren't notarized by Apple yet, so macOS quarantines them after a download. Clear that once in Terminal:
   ```sh
   xattr -dr com.apple.quarantine ~/Library/Audio/Plug-Ins/*/Wavelength\ Retro.*
   xattr -dr com.apple.quarantine /Applications/Wavelength\ Retro.app
   ```
3. Rescan plugins in your DAW. Logic and GarageBand see the Audio Unit after a restart.

On Windows:

1. Copy `Wavelength Retro.clap` to `C:\Program Files\Common Files\CLAP` and the `Wavelength Retro.vst3` folder to `C:\Program Files\Common Files\VST3`.
2. Rescan plugins in your DAW.

The editor runs in Microsoft Edge WebView2, which Windows 11 and current Windows 10 already have (if it stays blank, install the [WebView2 Runtime](https://developer.microsoft.com/microsoft-edge/webview2/)). The Windows builds are new: their sound is tested (every factory preset measures the same as on a Mac) but the editor hasn't been tried on real hardware yet, so please [open an issue](https://github.com/austinginder/wavelength-retro/issues) if anything misbehaves. There's no standalone app on Windows yet.

Linux builds aren't released yet: the plugins build there, but the editor has no Linux window yet.

## Era

Every preset has two sides, and the **Era** knob in the top bar moves between them:

- **0%, Classic:** the chips play like the hardware. Pitch comes from the chip's own frequency registers (an NES A4 is 440.4 Hz, an AY's is 28 cents flat), volume moves in the chip's steps (the NES's 16 through its DAC curve, the Game Boy wave channel's four, the AY's 3 dB ones; the NES triangle and the AY's envelope have none, so they are on or off), and each console's output stage colours the sound: the NES's two high-passes and 14 kHz low-pass, the Mega Drive's soft low-pass and 9-bit DAC with its crossover step, the coarser converters of a DX7 and an AdLib card.
- **100%, Modern:** those limits are gone (exact pitch, smooth volume, full range) and the layers a modern production adds come in, as much as the preset's **Modern** section says: **Double** (two pitch-shifted copies, a few cents up on the left and down on the right), **Width**, **Sub** (a sine at the note under low notes), **Space** (sends into the delay and reverb, even when those are off), **Glue** (saturation and bus compression, level-matched) and **Air** (a high shelf).

Era is level-matched: the NES's high-passes take up to 13 dB from a low triangle note, and Retro gives that back while keeping the thin tone, so every factory preset stays within about 3 dB from 0% to 100%. Era is also a mod-matrix source, so a preset can move anything else with it. Classic presets load at 0%; the modern ones (Neon, Outrun, Sunset, Vapor...) load with Era up.

## What's inside

- **Two unison oscillators**, each with up to 9 voices, of 17 types:
  - analog **Saw**, **Pulse** (pulse width), **Triangle** and **Sine**, band-limited, with the JP-8000's uneven spread for a supersaw;
  - **NES** pulse (12.5, 25, 50 and 75% duty), the 32-step **triangle** through its DAC, and **noise** from the 15-bit LFSR, long or the metallic short mode;
  - **Game Boy** pulse and the **wave channel** with eight 4-bit wave tables;
  - **C64 SID** saw, pulse, triangle, noise (the 23-bit LFSR clocked by the oscillator, as on the chip) and its **combined waveforms** (saw+triangle, pulse+triangle, pulse+saw, all three; approximated: the real chip's analog bleed is modelled as a blur);
  - the **AY / YM** square, and its envelope generator played as a waveform: the **buzzer** bass of the Atari ST and the Spectrum (falling saw, rising saw, triangle, in its logarithmic steps);
  - **FM**: the 4-operator engine (below).
  Every stepped waveform is band-limited at every step (polyBLEP), and noise is box-filtered over each sample, so the chips sound like the chips, not like an emulator aliasing at 48 kHz (the Lo-Fi effect adds that on purpose). Osc B can **hard-sync** to Osc A, be **ring-modulated** by it (the SID's way, by A's top bit, when B is a chip) or phase-modulated (FM A>B). **Shape** picks what a chip offers: duty, wave table, noise mode, combination or envelope shape. Analog oscillators drift; the chips and FM keep their crystal-clock pitch and key on from phase 0.
- **FM:** four operators in the YM2612's eight algorithms (the shapes of 4-op DX patches too), feedback on operator 1, the OPL2's four waves (sine, half sine, absolute sine, quarter sine), and per operator a ratio (0.5, 1..16), fine ratio (DX style), detune, level (a 48 dB attenuator curve), velocity and its own ADSR. **Style** sets what Era 0 sounds like: Genesis, DX, OPL or clean. The FM tab draws the algorithm and marks the carriers.
- **Sub oscillator** (sine, square, triangle, or the NES's stepped triangle; one or two octaves down) and stereo **noise** with a colour control, before or after the filter.
- **Filters after the synths they come from:** the Moog-style **ladder** (24 dB, also Prophet and Jupiter), the **Juno**'s softer OTA ladder, the Oberheim **SEM** 12 dB state-variable filter (low-pass, band-pass, high-pass, notch), the Korg **MS-20** low-pass that screams near the top of its resonance, and its high-pass, the C64 **SID** filter (12 dB, mild resonance, its asymmetric distortion), a **Vowel** formant filter, or **Off** (the chips had none). Drive, key tracking, velocity and a bipolar envelope amount.
- **Tracker:** per-note sequences stepped at a frame rate (60 Hz NTSC, 50 Hz PAL, any rate, or a tempo division), the way a tracker's instrument macros build chip sounds. Three lanes of 16 steps: **pitch** (semitones: chord arpeggios on one key, kick drum drops, the coin sound), **shape** (duty or wave per frame: a 50% first frame for bite) and **level** (0-15: claps, echo steps). Each lane plays once, then loops from its loop step or holds the last.
- **Arpeggiator:** up, down, up/down, down/up, as played, random and chord modes, 1 to 4 octaves, gate, swing, latch, a 16-step pattern of rests and accents, tempo-synced or at a rate in **Hz**, and with **Retrig** off the **chip arpeggio**: one note stepping through the held chord without restarting its envelopes, as a tracker plays chords on one channel.
- **Three envelopes** (amp, filter, mod), **two LFOs** (seven shapes, free or synced, per-note retrigger or free-running, fade-in delay).
- **Mod matrix:** 8 slots from 16 sources (LFOs, envelopes, velocity, key, mod wheel, aftertouch, random, 4 macros, Release, Era) to 47 destinations, among them the oscillators' pitch, level, pulse width and detune, FM and ring amounts, each FM operator's level and the feedback, the filter, the amp envelope's times, the LFO and mod-envelope depths, and the effects. A depth that a macro is routed to starts from zero, so a Vibrato macro at 0% is no vibrato; depths scale double, so a macro at 50% gives the routing's own amount.
- **Four macros** per preset with their own names (Crunch, Echo, Vibrato, Glide on a chip lead; Brightness, Space... on the synths). Brightness loads centred at 50%, so it darkens as well as brightens.
- **Voice modes:** poly (up to 16 voices), mono and legato with glide, pitch bend range, transpose, velocity sensitivity and drift.
- **Effects:** distortion (soft, hard, tube, wavefolder, bit crusher), **Lo-Fi** (bit depth and a sample-and-hold rate, aliasing and all), chorus (classic, the **Juno**-60's, or a string machine's three-phase **String** ensemble), phaser, delay (ping-pong, stereo or mono; tempo-synced or in milliseconds; ducking; tape wobble), reverb (an 8-line FDN hall with a **gate** for the 80s gated reverb), **Tape** (wow, flutter, a worn high end and hiss that fades out with the music), EQ, sidechain-style pump, master width and an output limiter. The low end below ~110 Hz stays mono.
- **76 factory presets** in Lead, Bass, Pad, Keys, Brass, Pluck, Arp, Drums and FX, named for their machine (NES Square Lead, C64 Hubbard Lead, Genesis Slap Bass, DX Tine EP, Juno Strings, OB Jump Brass, CS Blade Brass...) and modern takes (Neon Pulse Lead, Outrun Lead, Night Drive Bass, Sunset Pad, Vapor EP...). Levelled per category so browsing doesn't jump in loudness, checked to sound at the written note (the drums and effects are pitched: play them at C4; the arps play the octaves they are set to), and level-matched across Era.
- **User presets** save as JSON (`.wrpreset`) to `~/Library/Application Support/Wavelength Retro/Presets` on macOS (`%APPDATA%\Wavelength Retro\Presets` on Windows, `~/.local/share/wavelength-retro/presets` on Linux).
- **Host integration:** every parameter is automatable with readable names and values, state saves by parameter key, CLAP preset discovery lists the factory and user presets (Bitwig Studio, Wavelength) and loads factory presets by name, and the plugin reports its tail.
- **Editor:** an HTML interface in an embedded WebView. The oscillator displays draw each chip's own waveform and name its machine (and whether it is playing like the hardware); the Tracker tab edits the lanes by dragging and shows the playhead.
- **Computer-keyboard piano (standalone app):** with Caps Lock on, A to ' are the white keys from C3, W E T Y U O P the black keys, Z and X shift the octave, C and V change velocity.

## Use it from an agent

[Wavelength](https://wavelength.run), the music engine for AI agents, plays Wavelength Retro like any other CLAP: a track names the plugin and a preset and renders, with no screen and no DAW. Parameters go by their host names and value text, Era included:

```json
{"name": "Lead", "plugin": "Wavelength Retro", "preset": "NES Square Lead", "params": {"Era": "100%"}, "notes": [...]}
```

`wavelength card "Wavelength Retro" "NES Square Lead"` draws how a preset sounds. For Claude Desktop, Cursor and other MCP clients, Wavelength's MCP server (`wavelength mcp`) does the same; setup at https://wavelength.run/#mcp.

## Build

Needs CMake 3.21+, Ninja and a C++20 compiler (Xcode's clang on macOS). Dependencies are fetched at configure time.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
ninja -C build
```

The plugins land in `build/plugins/`: `Wavelength Retro.clap`, `.vst3`, `.component` and `Wavelength Retro.app`. For a universal macOS build add `-DCMAKE_OSX_ARCHITECTURES="arm64;x86_64"`. To try them in a DAW, copy them to `~/Library/Audio/Plug-Ins/CLAP`, `VST3` and `Components`.

## Tools and tests

- `scripts/check.sh` builds and runs everything below except the browser checks.
- `build/wr-render --all --out DIR` renders every factory preset through the plugin's CLAP interface with a test pattern that suits its category and prints LUFS, peak, stereo correlation and balance, CPU, tail and NaNs. `--preset NAME`, `--init`, `--pattern lead|bass|pad|keys|brass|pluck|arp|drum|sfx|fx|note`, `--key 69`, `--set key=text` (e.g. `--set era.amount=100%`), `--bpm`, `--bars`, `--no-wav`. `--calibrate` prints the master volume that puts each preset on its category's level (the table in `src/factory_presets.cpp`).
- `build/wr-test-chips` checks the chips: the NES, Game Boy and AY frequency tables, the volume steps, every oscillator type in tune at Era 0 (the hardware's pitch) and 100% (exact), the tracker's pitch lane, the chip arpeggio and the NES level match.
- `build/wr-test-state` saves a randomized state, reloads it into a new instance and compares every parameter; `build/wr-test-text` checks every parameter's value text parses back to the same value; `build/wr-test-chorus` checks the Juno chorus. `build/wr-test-editor` checks that everything the editor reads from the plugin (parameters, presets, the poll after loading each preset and playing a note) parses as JSON, under a decimal-comma locale too. `build/wr-test-arp` plays chords through the arp with the transport running at 140 BPM and checks its first steps: each note once, in order, with no second step stacked on the first.
- `build/wr-params` prints the parameter table as JSON; `build/wr-params --dev > ui/dev/table.js` refreshes the table and presets the editor's browser preview uses.
- `tools/fxtest_time.cpp` and `tools/fxtest_dyn.cpp` test the effects on their own (each file's header has its compile line; `check.sh` builds and runs them).
- `node ui/dev/preview.mjs` screenshots the editor in headless Chromium against `ui/dev/mock.js` and checks its controls (set `PLAYWRIGHT` to Playwright's `index.mjs` if it isn't in `~/node_modules`).
- `node web/smoke.mjs` renders every factory preset through the browser build and compares it with `wr-render`.
- Validation: the CLAP passes [clap-validator](https://github.com/free-audio/clap-validator) with `-x 'preset-discovery-(crawl|load)'` (those two tests deadlock inside the validator on any plugin listing more than one preset), the AU passes `auval -v aumu WvRt Wvln`, and the VST3 passes [pluginval](https://github.com/Tracktion/pluginval) at strictness 7 with its editor tests.

## In the browser

`web/` builds the same engine to WebAssembly with Emscripten and wraps the editor page in a small demo: audio in an AudioWorklet, a loop player, the computer keyboard and an on-screen piano, Web MIDI, presets saved in the browser and downloadable as `.wrpreset` files. [web/readme.md](web/readme.md) has the build.

## Releases

`scripts/build-release.sh v0.1.0 [--web] [--no-windows] [--upload]` builds a tag on a Mac: the universal plugins (signed ad hoc), a smoke render through `wr-render`, `wavelength-retro-macos.zip` with the licences of everything linked in, the Windows CLAP and VST3 cross-compiled with llvm-mingw in Docker and smoke-tested under Wine (factory presets through `wr-render.exe`, then Wavelength for Windows loading both plugins) as `wavelength-retro-windows.zip`, the browser demo as `wavelength-retro-web.zip` with `--web`, and SHA256SUMS.txt, uploaded to the GitHub release with `--upload`.

## Layout

- `src/params.*`: the parameter table. Every module reads it: the DSP, the host, presets, state and the editor. IDs are stable once released.
- `src/dsp/chips.hpp`: the chips' waveforms, noise generators, frequency registers, volume steps and output stages. `src/dsp/fm.hpp`: the FM operators and algorithms. `src/dsp/osc.hpp`: the unison oscillator over all types. `src/dsp/filter.hpp`: the filter models.
- `src/voice.*`, `src/engine.*`: voices, the tracker lanes, voice allocation, mono/legato, the arpeggiator, global LFOs and the effect chain with Era's Modern stages.
- `src/fx/`: the effects, header-only (`retro.hpp` has Lo-Fi, Tape and the Modern stages).
- `src/presets.*`, `src/factory_presets.cpp`: the preset format, user presets and the factory bank (written in real units).
- `src/plugin.cpp`: the CLAP plugin. `src/entry.cpp` exports it; clap-wrapper builds the other formats from the same code.
- `src/gui/editor.*`, `ui/index.html`: the editor; `ui/dev/` runs it in a browser.
- `web/`: the browser build.

## Preset format

A preset is JSON: a name, a category, the four macro names and every parameter by key. Unknown keys are ignored and missing keys take their defaults.

```json
{"format": "wavelength-retro", "version": 1, "name": "My Lead", "category": "Lead",
 "macros": ["Crunch", "Echo", "Vibrato", "Glide"],
 "params": {"oscA.type": 4, "oscA.shape": 1, "filter.type": 0, "era.amount": 0}}
```

Continuous values are the parameter's published value: real units for linear parameters, 0 to 1 positions for curved ones; `wr-params` lists each parameter's range and mapping.

## About the chips

The chips are modelled from their public documentation (register behaviour, frequency formulas, the NES mixer's DAC formulas and output filters, the SID's noise register and waveform logic, the AY's envelope shapes), not from any emulator's code or any ROM. Where the hardware does something analog that isn't documented to the bit (the SID's combined waveforms, the 6581 filter, the Mega Drive's output stage), Retro approximates it and says so.

## License

MIT, see [license](license). Third-party code is listed in [third_party.md](third_party.md).
