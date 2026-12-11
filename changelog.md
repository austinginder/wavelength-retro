# Changelog

All notable changes to Wavelength Retro. Versions follow semantic versioning.

## [0.1.2] - 2026-12-11

### Fixed
- Windows: the editor was empty when opened a second time (FL Studio). Closing it told WebView2 to hide, and reopening made the window visible without the message that tells WebView2 to show again; the editor now sends it every time it is shown.

## [0.1.1] - 2026-12-11

The Windows editor: it shows up, opens again without taking the host down, and fits scaled displays.

### Fixed
- Windows: the editor was an empty grey window. WebView2 on Windows starts up a moment after it is asked for, and the page was loaded before it was ready, so nothing loaded; the page now loads when WebView2 says it is ready.
- Windows: closing the editor and opening it again could crash the host (reported in FL Studio). The editor now stays alive between opens, hidden and taken out of the host's window, so it comes back at once instead of starting WebView2 again; a host that destroys its window first gets a new one.
- Windows: the editor sizes itself for display scaling (125%, 150% and so on), from the host's scale or else the system's, instead of a fixed pixel size that cramped the page.

## [0.1.0] - 2026-12-11

The first version: a retro synthesizer as a CLAP, VST3, Audio Unit (AUv2) and standalone app for macOS, a CLAP and VST3 for Windows, and the same engine and editor in a web browser. Built on Wavelength Trance's framework.

### Added
- Windows: the CLAP and VST3 for 64-bit Windows 10 or later (`wavelength-retro-windows.zip`), cross-compiled with llvm-mingw and checked under Wine, where every factory preset measures the same as on a Mac. The editor runs in Microsoft Edge WebView2; it hasn't been tried on real Windows hardware yet. No standalone app on Windows so far.
- Oscillators of 17 types: analog saw, pulse, triangle and sine; the NES pulse, triangle and noise; the Game Boy pulse and wave channel (eight wave tables); the C64 SID's saw, pulse, triangle, noise and combined waveforms; the AY square and its envelope as a buzzer waveform; and a 4-operator FM engine (the YM2612's eight algorithms, operator 1 feedback, the OPL2's waves, per-operator envelopes). Band-limited at every step; hard sync, ring modulation and FM between the oscillators.
- Era: from the hardware's own sound (the chips' frequency registers, volume steps, DAC curves and console output stages) to a polished modern one, with a Modern section of layers it brings in (Double, Width, Sub, Space, Glue, Air). Level-matched, and a mod-matrix source.
- Filters after the synths they come from: ladder, Juno, Oberheim SEM (low-pass, band-pass, high-pass, notch), MS-20 low-pass and high-pass, SID low-pass, band-pass and high-pass, Vowel, or Off.
- Tracker: per-note pitch, shape and level sequences stepped at a frame rate or a tempo division, with loop points.
- An icon: the app, the CLAP, the VST3 and the Audio Unit show the editor's striped sunset over a square wave and a horizon grid in Finder, Spotlight and the Dock. `assets/icon.svg` is the source; `scripts/make-icon.sh` builds `assets/icon.icns`.
- The chip arpeggio (Arp Retrig off): one note stepping through the held chord without restarting its envelopes; arp rates in Hz.
- Effects: Lo-Fi (bit depth and sample-and-hold rate), Tape (wow, flutter, age, hiss), gated reverb, the Juno chorus and a string machine's ensemble, alongside distortion, phaser, delay, hall reverb, EQ, pump and the output limiter.
- 76 factory presets in Lead, Bass, Pad, Keys, Brass, Pluck, Arp, Drums and FX, levelled per category and across Era, checked to sound at the written note.
- An editor with Era in the top bar, oscillator displays that draw each chip's waveform, and FM (with the algorithm drawn), Tracker, Era, Arp and Matrix tabs.
- Tests: `wr-test-chips` (frequency tables, volume steps, every type in tune at Era 0 and 100%, the tracker, the chip arpeggio, the NES level match), `wr-test-editor` (everything the editor reads parses as JSON, under a decimal-comma locale too), `wr-test-arp` (the arp's first steps on a chord, on and off whole samples) and `scripts/check.sh`.

### Fixed (from Wavelength Trance's code)
- The editor shows the loaded preset's name, the output meter, the voice count, the tracker's step and changes the host makes. The plugin's status report put dots where its JSON needed commas, so the page dropped every one.
- The arp no longer plays a chord's first note twice when the chord's notes arrive together.
- Unison with an even number of voices no longer plays one of the middle pair at full level and the other at the side level, which leaned the image to one side.
- A chord placed on a beat no longer fires two arp steps at once at tempos where a beat isn't a whole number of samples (140 BPM at 48 kHz): it arrives a fraction of a sample before the grid line, and the arp scheduled its second step on that line.
