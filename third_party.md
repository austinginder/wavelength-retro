# Third-party code

Fetched at configure time, not stored in this repository.

| Project | Use | License |
|---|---|---|
| [CLAP](https://github.com/free-audio/clap) 1.2.10 | The plugin ABI | MIT |
| [clap-wrapper](https://github.com/free-audio/clap-wrapper) 0.16.0 | Builds the VST3, AUv2 and standalone versions from the CLAP | MIT |
| [VST3 SDK](https://github.com/steinbergmedia/vst3sdk) 3.8.0 | Used by clap-wrapper for the VST3 | MIT |
| [AudioUnitSDK](https://github.com/apple/AudioUnitSDK) 1.1.0 | Used by clap-wrapper for the AUv2 | Apache 2.0 |
| [choc](https://github.com/Tracktion/choc) | The editor's WebView, JSON | ISC |
| [RtAudio](https://github.com/thestk/rtaudio) 6.0.1 | Audio output in the standalone app (through clap-wrapper) | MIT-style |
| [RtMidi](https://github.com/thestk/rtmidi) 6.0.0 | MIDI input in the standalone app (through clap-wrapper) | MIT-style |
| WebView2Loader (Microsoft, embedded in choc) | Starts the editor's WebView2 on Windows | BSD-3-Clause |
| [mingw-w64](https://www.mingw-w64.org) runtime and [LLVM](https://llvm.org) libc++, libunwind (through [llvm-mingw](https://github.com/mstorsjo/llvm-mingw)) | Linked into the Windows build | ZPL 2.1 and MIT-style (mingw-w64), Apache 2.0 with LLVM exception (LLVM) |

The macOS and Windows release archives have the licences of what each links in `licenses/`.

The browser build (`web/`) contains only this repository's code, choc's JSON, and the C and C++ runtime [Emscripten](https://emscripten.org) compiles in (musl, MIT; LLVM libc++ and libc++abi, Apache 2.0 with LLVM exception).
