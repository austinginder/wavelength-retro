// The audio half of the browser demo: an AudioWorklet that runs the engine (wr.wasm) and a small
// loop player, so a preset can be heard without a keyboard. The page (web/host.js) sends parameter
// values, notes and loop settings; this sends meters back.
'use strict';

// WASI imports the module may ask for: none of them is used while rendering, so each one is a stub
// that reports "not supported" unless it has a meaning here.
function wasiImports(module, memory) {
  var imports = {};
  WebAssembly.Module.imports(module).forEach(function (imp) {
    if (imp.kind !== 'function') return;
    var ns = imports[imp.module] || (imports[imp.module] = {});
    ns[imp.name] = function () {
      if (imp.name === 'proc_exit') throw new Error('wr.wasm exited');
      if (imp.name === 'random_get') {
        var bytes = new Uint8Array(memory().buffer, arguments[0], arguments[1]);
        for (var i = 0; i < bytes.length; i++) bytes[i] = (Math.random() * 256) | 0;
        return 0;
      }
      if (imp.name === 'environ_sizes_get' || imp.name === 'args_sizes_get') {
        var v = new Uint32Array(memory().buffer);
        v[arguments[0] >> 2] = 0;
        v[arguments[1] >> 2] = 0;
        return 0;
      }
      if (imp.name === 'fd_write') {  // printf / stderr: count the bytes as written
        var mem = new Uint32Array(memory().buffer), iovs = arguments[1], n = arguments[2], total = 0;
        for (var j = 0; j < n; j++) total += mem[(iovs >> 2) + j * 2 + 1];
        mem[arguments[3] >> 2] = total;
        return 0;
      }
      return 52;  // ENOSYS
    };
  });
  return imports;
}

// The loop player's patterns: the same ones tools/render.cpp plays for each preset category.
// Four bars of A minor - F - C - G, the trance progression (risers get eight bars).
var ROOTS = [45, 41, 48, 43];
var CHORDS = [[57, 60, 64, 69], [57, 60, 65, 69], [55, 60, 64, 67], [55, 59, 62, 67]];

function pattern(kind) {
  var notes = [], bars = kind === 'fx' ? 8 : 4;
  function add(start, length, key, vel) { notes.push({ start: start, length: length, key: key, vel: vel }); }
  for (var bar = 0; bar < bars; bar++) {
    var b = bar % 4, t0 = bar * 4, s, beat;
    if (kind === 'pad' || kind === 'gate') {
      CHORDS[b].forEach(function (k) { add(t0, 3.9, k, 0.8); });
    } else if (kind === 'stab') {
      for (beat = 0; beat < 4; beat++) CHORDS[b].forEach(function (k) { add(t0 + beat + 0.5, 0.25, k + 12, 0.9); });
    } else if (kind === 'keys') {
      for (beat = 0; beat < 4; beat += 2) CHORDS[b].forEach(function (k) { add(t0 + beat, 1.8, k, 0.75); });
    } else if (kind === 'bass') {
      for (beat = 0; beat < 4; beat++) add(t0 + beat + 0.5, 0.4, ROOTS[b], 0.9);
    } else if (kind === 'rolling') {
      for (s = 0; s < 16; s++) if (s % 4 !== 0) add(t0 + s * 0.25, 0.2, ROOTS[b], s % 4 === 2 ? 0.95 : 0.8);
    } else if (kind === 'acid') {
      var line = [0, 0, 12, 0, 3, 0, 15, 12, 0, 7, 0, 10, 12, 0, 3, 5];
      var slide = [0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 1];
      var accent = [1, 0, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0];
      for (s = 0; s < 16; s++) add(t0 + s * 0.25, slide[s] ? 0.3 : 0.15, ROOTS[b] + 12 + line[s], accent[s] ? 1 : 0.7);
    } else if (kind === 'pluck') {
      var order = [0, 1, 2, 3, 2, 1, 3, 1];
      for (s = 0; s < 16; s++) add(t0 + s * 0.25, 0.2, CHORDS[b][order[s % 8]] + 12, 0.85);
    } else if (kind === 'arp') {  // held chords: the preset's own arpeggiator plays them
      CHORDS[b].forEach(function (k) { add(t0, 3.95, k, 0.85); });
    } else if (kind === 'fx') {
      if (bar === 0) add(0, bars * 4 - 0.5, 60, 0.9);
    } else {  // lead: an anthem hook in A minor scale degrees from each chord's root
      var scale = [57, 59, 60, 62, 64, 65, 67], rootDegree = [0, 5, 2, 6], hook = [7, 4, 2, 4, 7, 9, 8, 6];
      var len = [0.75, 0.75, 0.5, 0.5, 0.75, 0.75, 0.5, 0.5], t = t0;
      for (var i = 0; i < 8; i++) {
        var d = rootDegree[b] + hook[i] - (rootDegree[b] >= 5 ? 7 : 0);
        var key = scale[((d % 7) + 7) % 7] + 12 * (d >= 0 ? Math.floor(d / 7) : -Math.floor((6 - d) / 7));
        add(t, len[i] * 0.95, key, 0.9);
        t += len[i];
      }
    }
  }
  return { notes: notes, beats: bars * 4 };
}

// The kick is added after the synth's own limiter: round off anything it pushes past 0.8.
function softClip(x, n) {
  for (var i = 0; i < n; i++) {
    var a = Math.abs(x[i]);
    if (a > 0.8) x[i] = (x[i] < 0 ? -1 : 1) * (0.8 + 0.2 * Math.tanh((a - 0.8) / 0.2));
  }
}

class TranceProcessor extends AudioWorkletProcessor {
  constructor(options) {
    super();
    var o = options.processorOptions, self = this;
    var module = new WebAssembly.Module(o.bytes);
    var instance = new WebAssembly.Instance(module, wasiImports(module, function () { return self.memory; }));
    this.w = instance.exports;
    this.memory = this.w.memory;
    if (this.w._initialize) this.w._initialize();
    this.maxFrames = 2048;
    this.w.wr_prepare(sampleRate, this.maxFrames);
    this.setValues(o.values);

    this.bpm = 138;
    this.loop = null;         // {notes, beats} while the loop plays
    this.beat = 0;            // loop transport position, in beats since it started
    this.loopKeys = new Map(); // keys the loop holds -> beat they end
    this.kickOn = true;
    this.kick = { phase: 0, t: -1 };
    this.peak = [0, 0, 0];
    this.blocks = 0;
    this.port.onmessage = function (e) { self.message(e.data); };
  }

  setValues(values) {
    var n = Math.min(values.length, this.w.wr_param_count());
    new Float64Array(this.memory.buffer, this.w.wr_values_buffer(), n).set(values.subarray(0, n));
    this.w.wr_set_values();
  }

  message(m) {
    var w = this.w;
    switch (m.t) {
      case 'values': this.setValues(m.v); break;
      case 'p': w.wr_set_value(m.id, m.v); break;
      case 'on': w.wr_note_on(m.key, m.vel); break;
      case 'off': w.wr_note_off(m.key); break;
      case 'midi': w.wr_midi(m.s, m.a, m.b); break;
      case 'allOff': this.stopLoop(); w.wr_all_notes_off(); break;
      case 'bpm': this.bpm = Math.min(200, Math.max(60, +m.bpm || 138)); break;
      case 'kick': this.kickOn = !!m.on; break;
      case 'loop':
        if (!m.kind) { this.stopLoop(); break; }
        var wasPlaying = !!this.loop;
        this.releaseLoopKeys();
        this.loop = pattern(m.kind);
        if (!wasPlaying) { this.beat = 0; this.kick.t = -1; }
        break;
    }
  }

  releaseLoopKeys() {
    var w = this.w;
    this.loopKeys.forEach(function (_, key) { w.wr_note_off(key); });
    this.loopKeys.clear();
  }

  stopLoop() {
    this.releaseLoopKeys();
    this.loop = null;
  }

  // Loop events inside [from, to) beats, as {beat, on, key, vel}, in time order.
  loopEvents(from, to) {
    var out = [], loop = this.loop, len = loop.beats;
    this.loopKeys.forEach(function (end, key) { if (end < to) out.push({ beat: Math.max(end, from), end: end, on: false, key: key }); });
    for (var cycle = Math.floor(from / len) * len; cycle < to; cycle += len) {
      for (var i = 0; i < loop.notes.length; i++) {
        var n = loop.notes[i], b = cycle + n.start;
        if (b >= from && b < to) {
          out.push({ beat: b, on: true, key: n.key, vel: n.vel, end: b + n.length });
          if (b + n.length < to) out.push({ beat: b + n.length, end: b + n.length, on: false, key: n.key });
        }
      }
    }
    out.sort(function (a, b) { return a.beat - b.beat || (a.on ? 1 : 0) - (b.on ? 1 : 0); });
    return out;
  }

  process(inputs, outputs) {
    var out = outputs[0], L = out[0], R = out[1] || out[0], frames = L.length, w = this.w;
    if (frames > this.maxFrames) return true;
    var playing = !!this.loop, bps = this.bpm / 60 / sampleRate;
    w.wr_begin_block(frames, this.bpm, playing ? 1 : 0, this.beat);
    var pos = 0;
    if (playing) {
      var from = this.beat, to = from + frames * bps, events = this.loopEvents(from, to), keys = this.loopKeys;
      for (var i = 0; i < events.length; i++) {
        var ev = events[i], at = Math.min(frames, Math.max(0, Math.round((ev.beat - from) / bps)));
        if (at > pos) { w.wr_render(pos, at - pos); pos = at; }
        if (ev.on) {
          if (keys.has(ev.key)) w.wr_note_off(ev.key);
          w.wr_note_on(ev.key, ev.vel);
          keys.set(ev.key, ev.end);
        } else if (keys.get(ev.key) === ev.end) {  // not a later note on the same key
          w.wr_note_off(ev.key);
          keys.delete(ev.key);
        }
      }
    }
    if (pos < frames) w.wr_render(pos, frames - pos);
    var lp = w.wr_end_block(frames);
    L.set(new Float32Array(this.memory.buffer, lp, frames));
    if (R !== L) R.set(new Float32Array(this.memory.buffer, w.wr_out_right(), frames));
    if (playing && this.kickOn) this.addKick(L, R, frames, bps);
    softClip(L, frames);
    if (R !== L) softClip(R, frames);
    if (playing) this.beat += frames * bps;

    var m = new Float32Array(this.memory.buffer, w.wr_meters(), 5), p = this.peak;
    p[0] = Math.max(p[0], m[0]); p[1] = Math.max(p[1], m[1]); p[2] = Math.max(p[2], m[2]);
    if (++this.blocks % 6 === 0) {
      this.port.postMessage({ l: p[0], r: p[1], limit: p[2], gate: m[3], voices: m[4] });
      p[0] = p[1] = p[2] = 0;
    }
    return true;
  }

  // A plain four-on-the-floor kick under the loop (not part of the synth): a sine swept from 150 to
  // 48 Hz with a short click.
  addKick(L, R, frames, bps) {
    var k = this.kick, sr = sampleRate;
    for (var i = 0; i < frames; i++) {
      var beat = this.beat + i * bps;
      if (Math.floor(beat) !== Math.floor(beat - bps)) { k.t = 0; k.phase = 0; }
      if (k.t < 0) continue;
      var t = k.t / sr;
      if (t > 0.45) { k.t = -1; continue; }
      var f = 48 + 102 * Math.exp(-t * 38);
      k.phase += 2 * Math.PI * f / sr;
      var s = Math.sin(k.phase) * Math.exp(-t * 7.5) * 0.42 + (t < 0.004 ? (1 - t / 0.004) * 0.12 : 0);
      L[i] += s;
      if (R !== L) R[i] += s;
      k.t++;
    }
  }
}

registerProcessor('wavelength-retro', TranceProcessor);
