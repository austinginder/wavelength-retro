// The browser demo's page: loads wr.wasm twice (here, to answer the editor in the frame; in the
// AudioWorklet, to render), and adds what a plugin host would: audio output, a loop player, the
// computer keyboard and an on-screen piano, Web MIDI and preset files.
(function () {
  'use strict';

  var script = document.currentScript;
  var WASM_URL = script.getAttribute('data-wasm'), WORKLET_URL = script.getAttribute('data-worklet');
  var STORE_KEY = 'wr-demo-presets';
  var $ = function (id) { return document.getElementById(id); };

  var resolveReady, rejectReady;
  window.wrHostReady = new Promise(function (res, rej) { resolveReady = res; rejectReady = rej; });

  // WASI imports, the same stubs the worklet uses (web/worklet.js explains them)
  function wasiImports(module, memory) {
    var imports = {};
    WebAssembly.Module.imports(module).forEach(function (imp) {
      if (imp.kind !== 'function') return;
      var ns = imports[imp.module] || (imports[imp.module] = {});
      ns[imp.name] = function () {
        if (imp.name === 'proc_exit') throw new Error('wr.wasm exited');
        if (imp.name === 'random_get') {
          crypto.getRandomValues(new Uint8Array(memory().buffer, arguments[0], arguments[1]));
          return 0;
        }
        if (imp.name === 'environ_sizes_get' || imp.name === 'args_sizes_get') {
          var v = new Uint32Array(memory().buffer);
          v[arguments[0] >> 2] = 0;
          v[arguments[1] >> 2] = 0;
          return 0;
        }
        if (imp.name === 'fd_write') {
          var mem = new Uint32Array(memory().buffer), iovs = arguments[1], n = arguments[2], total = 0, out = '';
          for (var j = 0; j < n; j++) {
            var ptr = mem[(iovs >> 2) + j * 2], len = mem[(iovs >> 2) + j * 2 + 1];
            out += new TextDecoder().decode(new Uint8Array(memory().buffer, ptr, len));
            total += len;
          }
          if (out.trim()) console.warn('[wr.wasm]', out.trim());
          mem[arguments[3] >> 2] = total;
          return 0;
        }
        return 52;  // ENOSYS
      };
    });
    return imports;
  }

  /* ================================================================ the engine (main thread) */
  var w = null, wasmBytes = null, paramCount = 0, factory = [];
  function text(ptr) {
    var mem = new Uint8Array(w.memory.buffer), end = ptr;
    while (mem[end]) end++;
    return new TextDecoder().decode(mem.subarray(ptr, end));
  }
  function withString(s, fn) {
    var bytes = new TextEncoder().encode(String(s == null ? '' : s)), ptr = w.wr_alloc(bytes.length + 1);
    var mem = new Uint8Array(w.memory.buffer, ptr, bytes.length + 1);
    mem.set(bytes);
    mem[bytes.length] = 0;
    try { return fn(ptr); } finally { w.wr_free(ptr); }
  }
  function values() { return new Float64Array(w.memory.buffer, w.wr_values(), paramCount).slice(); }

  fetch(WASM_URL).then(function (r) {
    if (!r.ok) throw new Error('wr.wasm: HTTP ' + r.status);
    return r.arrayBuffer();
  }).then(function (bytes) {
    wasmBytes = bytes;
    return WebAssembly.compile(bytes);
  }).then(function (module) {
    var instance = new WebAssembly.Instance(module, wasiImports(module, function () { return w.memory; }));
    w = instance.exports;
    if (w._initialize) w._initialize();
    paramCount = w.wr_param_count();
    factory = JSON.parse(text(w.wr_presets_json()));
    resolveReady(api);
  }).catch(function (e) {
    console.error(e);
    setStatus('Could not load the synth: ' + e.message, 'err');
    rejectReady(e);
  });

  /* ================================================================ user presets (browser storage) */
  function userPresets() {
    try { var list = JSON.parse(localStorage.getItem(STORE_KEY) || '[]'); return Array.isArray(list) ? list : []; } catch (e) { return []; }
  }
  function storeUserPresets(list) {
    try { localStorage.setItem(STORE_KEY, JSON.stringify(list)); return true; } catch (e) { return false; }
  }
  function presetList() {
    var list = factory.slice();
    userPresets().forEach(function (p, i) {
      list.push({ index: factory.length + i, name: p.name, category: p.category, factory: false });
    });
    return list;
  }
  var current = { name: 'Init', category: 'Init' };
  function presetLoaded(index) {
    var p = presetList()[index];
    if (p) current = { name: p.name, category: p.category };
    sendValues();
    if (loop.playing) startLoop();
  }

  /* ================================================================ what the editor asks */
  var meter = { l: 0, r: 0, limit: 0, gate: -1, voices: 0 };
  var presetsGen = 0;  // bumped when the user presets change, so the editor fetches the list again
  var api = {
    call: function (name, args) {
      switch (name) {
        case 'wrGetParams': return text(w.wr_params_json());
        case 'wrSetParam': {
          var t = text(w.wr_set_param(args[0], args[1]));
          send({ t: 'p', id: args[0], v: args[1] });
          return JSON.stringify({ text: t });
        }
        case 'wrBeginEdit': case 'wrEndEdit': return null;
        case 'wrPoll': {
          var poll = JSON.parse(text(w.wr_poll_json()));
          poll.meter = { l: meter.l, r: meter.r, limit: meter.limit };
          poll.gateStep = meter.gate;
          poll.voices = meter.voices;
          poll.presetsGen = presetsGen;
          meter.l = meter.r = meter.limit = 0;
          return JSON.stringify(poll);
        }
        case 'wrGetPresets': return JSON.stringify(presetList());
        case 'wrLoadPreset': return loadPreset(+args[0]);
        case 'wrInitPreset': return loadPreset(0);
        case 'wrSavePreset': return JSON.stringify(savePreset(String(args[0] || '').trim(), String(args[1] || 'User')));
        case 'wrSetMacroName': withString(args[1], function (p) { w.wr_set_macro_name(+args[0], p); }); return null;
        case 'wrGetInfo': return JSON.stringify({ standalone: false, web: true, name: 'Wavelength Retro', version: text(w.wr_version()) });
        case 'wrNoteOn': noteOn(+args[0], +args[1]); return null;
        case 'wrNoteOff': noteOff(+args[0]); return null;
        case 'wrAllNotesOff': allNotesOff(); return null;
      }
      return null;
    }
  };

  function loadPreset(index) {
    var ok;
    if (index < factory.length) ok = !!w.wr_load_preset(index);
    else {
      var p = userPresets()[index - factory.length];
      ok = !!(p && withString(p.json, function (ptr) { return w.wr_load_preset_json(ptr, index); }));
    }
    if (ok) presetLoaded(index);
    return ok;
  }

  function savePreset(name, category) {
    if (!name) return { ok: false, error: 'The preset needs a name' };
    for (var i = 0; i < factory.length; i++)
      if (factory[i].name.toLowerCase() === name.toLowerCase()) return { ok: false, error: 'A factory preset is already called “' + name + '”' };
    var list = userPresets(), at = -1;
    list.forEach(function (p, j) { if (p.name === name) at = j; });
    if (at < 0) at = list.length;
    var index = factory.length + at;
    var json = withString(name, function (n) { return withString(category, function (c) { return text(w.wr_capture_json(n, c, index, 1)); }); });
    list[at] = { name: name, category: category, json: json };
    if (!storeUserPresets(list)) return { ok: false, error: 'This browser would not store the preset' };
    presetsGen++;
    current = { name: name, category: category };
    return { ok: true, index: index };
  }

  function downloadPreset() {
    if (!w) return;
    var json = text(w.wr_capture_json(0, 0, -1, 0)), name = JSON.parse(json).name || 'Wavelength Retro';
    var a = document.createElement('a');
    a.href = URL.createObjectURL(new Blob([json + '\n'], { type: 'application/json' }));
    a.download = name.replace(/[\/\\:*?"<>|]/g, '_') + '.wrpreset';
    document.body.appendChild(a);
    a.click();
    setTimeout(function () { URL.revokeObjectURL(a.href); a.remove(); }, 1000);
  }

  // A .wrpreset dropped on the demo joins the browser's user presets and loads.
  function importPresets(files) {
    if (!w || !files || !files.length) return;
    Array.prototype.forEach.call(files, function (file) {
      if (!/\.(wtpreset|json)$/i.test(file.name) || file.size > 1 << 20) return;
      file.text().then(function (json) {
        var preset;
        try { preset = JSON.parse(json); } catch (e) { setStatus('“' + file.name + '” is not a preset file', 'err'); return; }
        var list = userPresets(), name = String(preset.name || file.name.replace(/\.\w+$/, ''));
        var at = list.findIndex(function (p) { return p.name === name; });
        if (at < 0) at = list.length;
        list[at] = { name: name, category: String(preset.category || 'User'), json: json };
        storeUserPresets(list);
        presetsGen++;
        if (!loadPreset(factory.length + at)) { setStatus('“' + file.name + '” is not a Wavelength Retro preset', 'err'); return; }
        setStatus('Loaded “' + name + '”', 'on');
      });
    });
  }

  /* ================================================================ audio */
  var ctx = null, node = null, audioStarting = null, queue = [];
  function send(m) {
    if (node) node.port.postMessage(m);
    else if (m.t !== 'p' && m.t !== 'values') queue.push(m);  // values are read when the audio starts
  }
  function sendValues() { if (node) node.port.postMessage({ t: 'values', v: values() }); }

  // Browsers allow sound only after a click or key press, so this runs from those.
  function startAudio() {
    if (audioStarting) { if (ctx && ctx.state !== 'running') ctx.resume(); return audioStarting; }
    var AC = window.AudioContext || window.webkitAudioContext;
    if (!AC || !window.AudioWorkletNode) {
      setStatus('This browser cannot run the synth (no AudioWorklet)', 'err');
      return (audioStarting = Promise.reject(new Error('no AudioWorklet')));
    }
    if (navigator.audioSession) { try { navigator.audioSession.type = 'playback'; } catch (e) { /* iOS ring switch */ } }
    ctx = new AC({ latencyHint: 'interactive' });
    ctx.resume();
    setStatus('Starting the sound…', '');
    audioStarting = Promise.all([window.wrHostReady, ctx.audioWorklet.addModule(WORKLET_URL)]).then(function () {
      node = new AudioWorkletNode(ctx, 'wavelength-retro', {
        numberOfInputs: 0, numberOfOutputs: 1, outputChannelCount: [2],
        processorOptions: { bytes: wasmBytes, values: values() }
      });
      node.port.onmessage = function (e) {
        var m = e.data;
        meter.l = Math.max(meter.l, m.l); meter.r = Math.max(meter.r, m.r); meter.limit = Math.max(meter.limit, m.limit);
        meter.gate = m.gate; meter.voices = m.voices;
      };
      node.onprocessorerror = function () { setStatus('The synth stopped with an error. Reload the page to start it again.', 'err'); };
      node.connect(ctx.destination);
      node.port.postMessage({ t: 'bpm', bpm: loop.bpm });
      node.port.postMessage({ t: 'kick', on: loop.kick });
      queue.splice(0).forEach(function (m) { node.port.postMessage(m); });
      setStatus('Sound on · ' + Math.round(ctx.sampleRate / 100) / 10 + ' kHz', 'on');
    }).catch(function (e) {
      console.error(e);
      setStatus('Could not start the sound: ' + e.message, 'err');
    });
    return audioStarting;
  }
  window.wrHostGesture = function () { startAudio(); };

  /* ================================================================ notes: keyboard, piano, MIDI */
  var held = new Map();  // key -> number of sources holding it
  function mark(key, on) {
    var n = (held.get(key) || 0) + (on ? 1 : -1);
    if (n > 0) held.set(key, n); else held.delete(key);
    var el = pianoKeys[key];
    if (el) el.classList.toggle('down', n > 0);
  }
  function noteOn(key, vel) {
    if (!(key >= 0 && key < 128)) return;
    startAudio();
    send({ t: 'on', key: key, vel: vel });
    mark(key, true);
  }
  function noteOff(key) {
    if (!(key >= 0 && key < 128)) return;
    send({ t: 'off', key: key });
    mark(key, false);
  }
  function allNotesOff() {
    typing.held = {};
    pointerKey = -1;
    held.forEach(function (_, key) { var el = pianoKeys[key]; if (el) el.classList.remove('down'); });
    held.clear();
    send({ t: 'allOff' });
    setLoopButton(false);
  }

  // Computer keyboard, the layout DAWs use (the editor's own Caps Lock piano, without Caps Lock).
  var KEYS = { KeyA: 0, KeyW: 1, KeyS: 2, KeyE: 3, KeyD: 4, KeyF: 5, KeyT: 6, KeyG: 7, KeyY: 8, KeyH: 9, KeyU: 10, KeyJ: 11,
    KeyK: 12, KeyO: 13, KeyL: 14, KeyP: 15, Semicolon: 16, Quote: 17 };
  var NAMES = ['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B'];
  var typing = { base: 60, vel: 100, held: {} };
  function noteName(n) { return NAMES[n % 12] + (Math.floor(n / 12) - 2); }  // 60 = C3, as in DAWs
  function typingIn(doc) {
    var a = doc && doc.activeElement;
    return !!(a && (a.tagName === 'INPUT' || a.tagName === 'TEXTAREA' || a.tagName === 'SELECT' || a.isContentEditable));
  }
  function key(e, down, doc) {
    var c = e.code;
    if (!down) {
      if (typing.held[c] != null) { noteOff(typing.held[c]); delete typing.held[c]; e.preventDefault(); }
      return;
    }
    if (e.metaKey || e.ctrlKey || e.altKey || typingIn(doc || document)) return;
    if (KEYS.hasOwnProperty(c)) {
      e.preventDefault();
      if (e.repeat || typing.held[c] != null) return;
      var n = typing.base + KEYS[c];
      typing.held[c] = n;
      noteOn(n, typing.vel / 127);
    } else if (c === 'KeyZ' || c === 'KeyX') {
      e.preventDefault();
      if (!e.repeat) typing.base = Math.min(108, Math.max(0, typing.base + (c === 'KeyZ' ? -12 : 12)));
      renderTyping();
    } else if (c === 'KeyC' || c === 'KeyV') {
      e.preventDefault();
      if (!e.repeat) typing.vel = c === 'KeyC' ? Math.max(1, Math.ceil(typing.vel / 20) * 20 - 20) : Math.min(127, Math.floor(typing.vel / 20) * 20 + 20);
      renderTyping();
    } else if (c === 'Space') {
      e.preventDefault();
      if (!e.repeat) toggleLoop();
    } else {
      startAudio();
    }
  }
  window.wrHostKey = key;
  window.wrHostBlur = function () {
    Object.keys(typing.held).forEach(function (c) { noteOff(typing.held[c]); });
    typing.held = {};
  };
  window.wrHostDrop = importPresets;
  function renderTyping() {
    $('octave').textContent = noteName(typing.base);
    $('velocity').textContent = typing.vel;
  }

  // On-screen piano, C2 to C5; drag across it to glide from key to key.
  var pianoKeys = {}, pointerKey = -1, pointerId = null;
  function buildPiano() {
    var piano = $('piano'), lo = 48, hi = 84, whites = 0, n;
    for (n = lo; n <= hi; n++) if ([1, 3, 6, 8, 10].indexOf(n % 12) < 0) whites++;
    var wi = 0;
    for (n = lo; n <= hi; n++) {
      var black = [1, 3, 6, 8, 10].indexOf(n % 12) >= 0, el = document.createElement('div');
      el.className = black ? 'k b' : 'k w';
      el.dataset.key = n;
      if (black) el.style.left = (wi / whites * 100 - 0.62 * 100 / whites / 2) + '%';
      else {
        el.style.left = (wi / whites * 100) + '%';
        el.style.width = (100 / whites) + '%';
        if (n % 12 === 0) el.innerHTML = '<span>' + noteName(n) + '</span>';
        wi++;
      }
      if (black) el.style.width = (0.62 * 100 / whites) + '%';
      pianoKeys[n] = el;
      piano.appendChild(el);
    }
    function keyAt(e) {
      var el = document.elementFromPoint(e.clientX, e.clientY);
      return el && el.closest && el.closest('.k') ? +el.closest('.k').dataset.key : -1;
    }
    function velocityAt(e, k) {  // lower on the key = louder, as on a real one
      var r = pianoKeys[k].getBoundingClientRect();
      return Math.min(1, Math.max(0.35, 0.35 + 0.65 * (e.clientY - r.top) / r.height));
    }
    piano.addEventListener('pointerdown', function (e) {
      var k = keyAt(e);
      if (k < 0) return;
      e.preventDefault();
      pointerId = e.pointerId;
      piano.setPointerCapture(e.pointerId);
      pointerKey = k;
      noteOn(k, velocityAt(e, k));
    });
    piano.addEventListener('pointermove', function (e) {
      if (e.pointerId !== pointerId) return;
      var k = keyAt(e);
      if (k === pointerKey) return;
      if (pointerKey >= 0) noteOff(pointerKey);
      pointerKey = k;
      if (k >= 0) noteOn(k, velocityAt(e, k));
    });
    function up(e) {
      if (e.pointerId !== pointerId) return;
      if (pointerKey >= 0) noteOff(pointerKey);
      pointerKey = -1;
      pointerId = null;
    }
    piano.addEventListener('pointerup', up);
    piano.addEventListener('pointercancel', up);
  }

  // Web MIDI (Chrome, Edge, Firefox): asked for only when the visitor clicks the button.
  function connectMidi() {
    var btn = $('midi');
    if (!navigator.requestMIDIAccess) return;
    startAudio();
    navigator.requestMIDIAccess().then(function (access) {
      function attach() {
        var names = [];
        access.inputs.forEach(function (input) {
          names.push(input.name);
          input.onmidimessage = function (e) {
            var d = e.data, type = d[0] & 0xF0;
            if (type === 0xF0 || d.length < 2) return;
            send({ t: 'midi', s: d[0], a: d[1], b: d.length > 2 ? d[2] : 0 });
            if (type === 0x90 && d[2] > 0) mark(d[1], true);
            else if (type === 0x80 || (type === 0x90 && d[2] === 0)) mark(d[1], false);
          };
        });
        btn.textContent = names.length ? 'MIDI: ' + (names.length === 1 ? names[0] : names.length + ' inputs') : 'MIDI: no inputs';
        btn.classList.toggle('on', names.length > 0);
        btn.title = names.join(', ');
      }
      attach();
      access.onstatechange = attach;
    }, function () {
      btn.textContent = 'MIDI blocked';
    });
  }

  /* ================================================================ loop player */
  var KIND = { Pad: 'pad', Gate: 'gate', Bass: 'bass', Acid: 'acid', Pluck: 'pluck', Arp: 'arp', Stab: 'stab', FX: 'fx', Keys: 'keys' };
  var loop = { playing: false, bpm: 138, kick: true };
  function loopKind() {
    var chosen = $('kind').value;
    if (chosen !== 'auto') return chosen;
    if (current.name === 'Rolling Bass') return 'rolling';
    if (current.name === 'Laser Zap') return 'stab';
    return KIND[current.category] || 'lead';
  }
  function setLoopButton(on) {
    loop.playing = on;
    var b = $('play');
    b.classList.toggle('on', on);
    b.querySelector('span').textContent = on ? 'Stop' : 'Play loop';
  }
  function startLoop() {
    startAudio();
    send({ t: 'loop', kind: loopKind() });
    setLoopButton(true);
  }
  function stopLoop() {
    send({ t: 'loop', kind: null });
    setLoopButton(false);
  }
  function toggleLoop() { if (loop.playing) stopLoop(); else startLoop(); }
  function setBpm(v) {
    loop.bpm = Math.min(200, Math.max(60, Math.round(v)));
    $('bpm').textContent = loop.bpm;
    send({ t: 'bpm', bpm: loop.bpm });
  }

  /* ================================================================ page */
  function setStatus(msg, kind) {
    var s = $('status');
    if (!s) return;
    s.textContent = msg;
    s.className = 'status' + (kind ? ' ' + kind : '');
  }

  // the page embedding this one sizes its frame to fit
  function reportHeight() {
    if (window.parent === window) return;
    window.parent.postMessage({ wrDemoHeight: Math.ceil(document.documentElement.getBoundingClientRect().height) }, '*');
  }

  function init() {
    buildPiano();
    renderTyping();
    $('play').addEventListener('click', toggleLoop);
    $('kind').addEventListener('change', function () { if (loop.playing) startLoop(); });
    $('bpmDown').addEventListener('click', function () { setBpm(loop.bpm - 2); });
    $('bpmUp').addEventListener('click', function () { setBpm(loop.bpm + 2); });
    $('kick').addEventListener('change', function (e) { loop.kick = e.target.checked; send({ t: 'kick', on: loop.kick }); });
    $('download').addEventListener('click', downloadPreset);
    var midi = $('midi');
    if (navigator.requestMIDIAccess) midi.addEventListener('click', connectMidi);
    else { midi.disabled = true; midi.title = 'This browser has no Web MIDI (Chrome, Edge and Firefox do)'; }
    document.addEventListener('pointerdown', function () { startAudio(); }, true);
    window.addEventListener('keydown', function (e) { key(e, true, document); });
    window.addEventListener('keyup', function (e) { key(e, false, document); });
    window.addEventListener('blur', window.wrHostBlur);
    document.addEventListener('dragover', function (e) { e.preventDefault(); });
    document.addEventListener('drop', function (e) { e.preventDefault(); importPresets(e.dataTransfer && e.dataTransfer.files); });
    document.addEventListener('visibilitychange', function () { if (document.hidden) window.wrHostBlur(); });
    if (window.ResizeObserver) new ResizeObserver(reportHeight).observe(document.documentElement);
    window.addEventListener('load', reportHeight);
    reportHeight();
  }
  if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', init); else init();
})();
