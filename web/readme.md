# Wavelength Retro in the browser

The plugin's engine, parameters and presets compiled to WebAssembly, with the plugin's own editor page (`ui/index.html`, unchanged) on top. It is what a page on https://wavelength.run would embed (not published yet).

## Build

Needs [Emscripten](https://emscripten.org) (`emsdk install latest && emsdk activate latest`) and CMake with Ninja:

```sh
source ~/emsdk/emsdk_env.sh
emcmake cmake -S . -B build-web -G Ninja -DCMAKE_BUILD_TYPE=Release
ninja -C build-web
```

`build-web/demo/` is the whole thing, static files only: serve that folder from any web server (`python3 -m http.server -d build-web/demo`) and open `index.html`. Every file the pages load carries a `?v=<content hash>`, so a CDN that keeps static files for a long time still gets each new build.

## How it fits together

- `wr_web.cpp` is a small C API over `wr_core` (the same sources the plugin builds from): the editor's calls (parameters and their value text, presets, macro names), the values as an array, notes and MIDI, and the audio block (`wr_begin_block`, `wr_render` between events, `wr_end_block`). It links as standalone WebAssembly: no Emscripten JavaScript, only a few WASI imports that the pages stub.
- `shell.html` + `host.js` is the page: it loads `wr.wasm` once on the main thread to answer the editor (in an iframe, `editor.html`) and starts the audio on the visitor's first click or key press, as browsers require.
- `editor-shim.js` is added to the editor page. It defines the `wr*` functions the plugin binds natively and forwards keys, clicks and dropped files to the page.
- `worklet.js` runs a second instance of `wr.wasm` in an AudioWorklet. The page sends it parameter values, notes and loop settings; it renders, plays the loop (the test patterns `tools/render.cpp` uses for each preset category, with a plain kick) and sends meters back.
- User presets live in the browser's storage (`wr-demo-presets`); Download preset saves the current sound as a `.wrpreset` the plugin loads, and dropping one on the page loads it.

## Check it

`node web/smoke.mjs` renders every factory preset through `build-web/wr.wasm` and the real `worklet.js` (its AudioWorklet globals stubbed) and compares level, stereo correlation and NaNs with `build/wr-render`, with the CPU it took. Every preset should land within 0.1 dB or so of the plugin.

In a browser: Chrome, Edge, Firefox and Safari 15.2 or later (AudioWorklet and WebAssembly exceptions). Web MIDI works in Chrome, Edge and Firefox.

## Embedding

Put `demo/` on the site and frame it:

```html
<iframe src="/retro/demo/index.html" title="Wavelength Retro" allow="autoplay; midi" style="width:100%;border:0"></iframe>
```

The page posts `{wrDemoHeight: <px>}` to its parent whenever its height changes, so the frame can be sized to fit it.
