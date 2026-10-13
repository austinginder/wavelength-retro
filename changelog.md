# Changelog

All notable changes to Wavelength Retro. Versions follow semantic versioning.

## [0.1.0] - 2026-10-11

The first release. A trance synthesizer as a CLAP, VST3, Audio Unit (AUv2) and standalone app for macOS (universal: Apple silicon and Intel, macOS 11 or later), plus the same engine and editor running in a web browser.

Highlights:
- Two unison oscillators (up to 9 voices each, a JP-8000-style supersaw, FM from A to B), a sub oscillator and stereo noise.
- Filters: a 4-pole ladder, a 303-style Acid mode, a state-variable filter (LP 12, BP 12, HP 12, notch) and a Vowel filter.
- Three envelopes, two LFOs, an 8-slot mod matrix (15 sources, 40 destinations) and four named macros per preset.
- An arpeggiator with a 16-step pattern of rests and accents, a 16-step trance gate, and sidechain-style pump.
- Effects: distortion (soft, hard, tube, wavefolder, bit crusher), chorus (classic or Juno-60 style ensemble), phaser, delay (ping-pong, stereo or mono), an FDN hall reverb, EQ, master width and an output limiter. The low end stays mono below about 110 Hz.
- 54 factory presets in ten categories, levelled so browsing doesn't jump in loudness; user presets as JSON `.wrpreset` files.
- An HTML editor in a WebView, and a computer-keyboard piano in the standalone app (Caps Lock).
- CLAP preset discovery, so hosts that read it (Bitwig Studio, Wavelength) list the factory and user presets and load them by name.

### Added
- The browser version (`web/`, built with Emscripten): the plugin's engine compiled to WebAssembly and run in an AudioWorklet, its own editor page unchanged, a loop player that plays each preset category's test pattern, the computer keyboard and an on-screen piano, Web MIDI, user presets kept in the browser, and Download preset for a `.wrpreset` the plugin loads. `web/smoke.mjs` renders every preset through it and compares it with the plugin.
- `scripts/build-release.sh`: the macOS universal build, signed ad hoc, zipped with the licences of everything linked in, and the browser demo as a second archive.
- A CLAP tail length (the amp release, the reverb's decay or the delay's repeats, whichever is longest), so offline renders and hosts that suspend idle plugins keep the tails.

### Fixed
- Stopping the transport no longer strands the arpeggiator: its clock carries on from the song position instead of jumping back to an old free-running position, which left a note hanging and the arp silent for up to minutes (or fired a burst of steps).
- The plugin no longer goes to sleep between delay echoes: it waits until the output has been silent for longer than an echo takes to come round, and a closed post-effects gate no longer hides a tail that is still ringing.
- A macro name with an emoji or accented letters is no longer cut in the middle of a character, which stopped the editor updating and could save garbage into the project.
- A deeply nested or oversized `.wrpreset` (or project state) is refused instead of crashing the host when the preset folder is read.
- Saving a user preset never overwrites a different one: a name that differs only in case (on a case-insensitive disk) or in a character file names can't hold gets a number, non-ASCII names keep their letters, and Windows device names (CON, NUL...) are avoided.
- A new chord no longer resets the free-running clock under a latched arp in a rest (it went silent for seconds).
- The sub oscillator stays in range at extreme pitches (a high key with transpose and bend made it run away and drown later notes in limiting).
- The reverb sends each side's input into the lines that side's output reads, as designed (a left-panned sound's early reverb came out on the right).
- The mono low end no longer smears the stereo image above 110 Hz: hard-panned sounds leaked into the other channel.
- The arp's rests and accents follow the song position while the host plays, as the readme says; turning Latch off keeps the arp playing only the keys still held.
- Wildcard note events: a note-off on channel -1 releases the note, and a choke for key -1 stops everything, the arp too. A note-off with a note id releases only that note when two overlap on one key.
- The bit crusher and the sustain glide sound the same at every sample rate.
- Factory presets load by name through preset discovery, so later versions can add presets anywhere in the bank; the editor fetches the preset list again when it changes (another instance saved one), and a host change that lands right after a knob edit is no longer lost.
- Value text and typed values work under a host's locale that writes a decimal comma, and unit suffixes are case-insensitive ("6K").
- The standalone app has a valid bundle identifier (`run.wavelength.retro.standalone`).
