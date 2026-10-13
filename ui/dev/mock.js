// Dev-only stand-in for the C++ bridge, so ui/index.html runs in an ordinary browser.
// The parameter table and the factory presets come from ui/dev/table.js (build/wr-params --dev >
// ui/dev/table.js), so the preview always matches the plugin; only the value text formatting is
// mirrored here (src/params.cpp valueText). Never shipped: the plugin embeds only ui/index.html, and
// binds the real wr* functions.
(function () {
  'use strict';

  var DIV_BEATS = [128, 64, 32, 16, 8, 4, 3, 2, 4 / 3, 1.5, 1, 2 / 3, 0.75, 0.5, 1 / 3, 0.375, 0.25, 1 / 6, 0.125, 1 / 12, 0.0625];

  function init() {
    var defs = (window.__WR_TABLE || []).map(function (d) { return Object.assign({}, d); });
    var byId = {}, byKey = {};
    defs.forEach(function (d) { byId[d.id] = d; byKey[d.key] = d; });

    // -------------------------------------------------------------- formatting (mirror of valueText)
    function clamp(v, a, b) { return v < a ? a : v > b ? b : v; }
    function toReal(d, v) {
      if (d.map === 'exp') return d.lo * Math.pow(d.hi / d.lo, clamp(v, 0, 1));
      if (d.map === 'pow') return d.lo + (d.hi - d.lo) * Math.pow(clamp(v, 0, 1), d.curve);
      return v;
    }
    function sig3(v) {
      if (v === 0) return 0;
      var mag = Math.pow(10, Math.floor(Math.log10(Math.abs(v))) - 2);
      return Math.round(v / mag) * mag;
    }
    function trim(v, maxDec) {
      v = sig3(v);
      var a = Math.abs(v), dec = a >= 100 ? 0 : a >= 10 ? 1 : 2;
      return v.toFixed(Math.min(dec, maxDec));
    }
    function signed(s) { return s.charAt(0) === '-' ? s : '+' + s; }
    function text(d, v) {
      if (d.kind === 'bool') return v >= 0.5 ? 'On' : 'Off';
      if (d.kind === 'enum') return d.labels[clamp(Math.round(v), 0, d.labels.length - 1)];
      if ((d.key === 'voice.glide' || d.key === 'reverb.gate') && toReal(d, v) < 0.0005) return 'Off';
      if (d.key === 'oscA.pw' || d.key === 'oscB.pw') return (50 - 46 * v).toFixed(0) + '%';   // pulse duty
      if (d.kind === 'int') {
        var i = Math.round(v);
        if (/^fm\.op\d\.ratio$/.test(d.key)) return i <= 0 ? '0.5' : String(i);
        if (/^seq\.\w+\.loop$/.test(d.key) && i <= 0) return 'Off';
        if (/^seq\.shape\d+$/.test(d.key) && i < 0) return '-';
      }
      var r = toReal(d, v);
      if (r !== 0 && (d.unit === 'hz' || d.unit === 'sec' || d.unit === 'ms')) r = sig3(r);
      if (d.key === 'eq.lowCut' && r <= 10) return 'Off';
      if (d.key === 'eq.highCut' && r >= 21950) return 'Off';
      switch (d.unit) {
        case 'pct': return (r * 100).toFixed(0) + '%';
        case 'bip': return signed((r * 100).toFixed(0)) + '%';
        case 'db': return signed(r.toFixed(1)) + ' dB';
        case 'hz': return r >= 1000 ? trim(r / 1000, 2) + ' kHz' : trim(r, 2) + ' Hz';
        case 'sec': return r < 1 ? trim(r * 1000, 2) + ' ms' : trim(r, 2) + ' s';
        case 'ms': return r >= 1000 ? trim(r / 1000, 2) + ' s' : trim(r, 1) + ' ms';
        case 'st': return signed(r.toFixed(0)) + ' st';
        case 'ct': return signed(r.toFixed(0)) + ' ct';
        case 'oct': return signed(r.toFixed(2)) + ' oct';
      }
      if (d.kind === 'int') return String(Math.round(r));
      return trim(r, 2);
    }
    function clampValue(d, v) {
      if (typeof v === 'string' && d.labels) v = d.labels.indexOf(v);
      v = +v;
      if (!isFinite(v)) return d.def;
      v = clamp(v, d.min, d.max);
      if (d.kind !== 'float') v = Math.round(v);
      return v;
    }

    // -------------------------------------------------------------- state
    var values = {};
    defs.forEach(function (d) { values[d.id] = d.def; });
    var changes = new Map();
    function queue(id) { changes.set(id, true); }
    function setKey(key, v) { var d = byKey[key]; if (!d) return; var c = clampValue(d, v); if (c !== values[d.id]) { values[d.id] = c; queue(d.id); } }

    var presets = [{ name: 'Init', category: 'Init', macros: ['Macro 1', 'Macro 2', 'Macro 3', 'Macro 4'], values: {} }]
      .concat(window.__WR_PRESETS || [])
      .map(function (p, i) { return { index: i, name: p.name, category: p.category, macros: p.macros.slice(), values: p.values, factory: true }; });

    var preset = { index: 0, name: 'Init', category: 'Init', dirty: false };
    var macroNames = ['Macro 1', 'Macro 2', 'Macro 3', 'Macro 4'];
    var log = window.__wrLog = [];

    function applyPreset(p) {
      defs.forEach(function (d) {
        var v = Object.prototype.hasOwnProperty.call(p.values, d.key) ? clampValue(d, p.values[d.key]) : d.def;
        if (v !== values[d.id]) { values[d.id] = v; queue(d.id); }
      });
      macroNames = p.macros.slice();
      preset = { index: p.index, name: p.name, category: p.category, dirty: false };
    }

    // -------------------------------------------------------------- bridge functions
    function later(v) { return new Promise(function (res) { setTimeout(function () { res(v); }, 1); }); }
    function json(d) {
      var o = { id: d.id, key: d.key, name: d.name, group: d.group, kind: d.kind, min: d.min, max: d.max, def: d.def, unit: d.unit,
        value: values[d.id], text: text(d, values[d.id]) };
      if (d.labels) o.labels = d.labels.slice();
      return o;
    }
    window.__wrMock = { emit: function (key, v) { setKey(key, v); }, values: values, automation: false, limit: null, seqStep: null };
    window.wrBeginEdit = function (id) { log.push(['begin', id]); return later(null); };
    window.wrSetParam = function (id, v) {
      log.push(['set', id, v]);
      var d = byId[id];
      if (!d) return later({ text: '' });
      values[id] = clampValue(d, v);
      preset.dirty = true;
      return later({ text: text(d, values[id]) });
    };
    window.wrEndEdit = function (id) { log.push(['end', id]); return later(null); };
    window.wrGetPresets = function () {
      return later(presets.map(function (p) { return { index: p.index, name: p.name, category: p.category, factory: p.factory }; }));
    };
    window.wrLoadPreset = function (i) {
      log.push(['load', i]);
      var p = presets[i];
      if (!p) return later(false);
      applyPreset(p);
      return later(true);
    };
    window.wrInitPreset = function () { log.push(['init']); applyPreset(presets[0]); return later(true); };
    window.wrSavePreset = function (name, category) {
      log.push(['save', name, category]);
      name = String(name || '').trim();
      if (!name) return later({ ok: false, error: 'The preset needs a name' });
      var vals = {};
      defs.forEach(function (d) { if (values[d.id] !== d.def) vals[d.key] = values[d.id]; });
      var p = { index: presets.length, factory: false, name: name, category: category || 'User', values: vals, macros: macroNames.slice() };
      presets.push(p);
      preset = { index: p.index, name: p.name, category: p.category, dirty: false };
      return later({ ok: true, index: p.index });
    };
    // standalone app unless a test sets window.__wrMockStandalone = false before load (inside a DAW)
    window.wrGetInfo = function () {
      return later({ standalone: window.__wrMockStandalone !== false, name: 'Wavelength Retro', version: 'dev' });
    };
    var notes = {};
    window.wrNoteOn = function (key, vel) { log.push(['noteOn', key, vel]); notes[key] = vel; return later(null); };
    window.wrNoteOff = function (key) { log.push(['noteOff', key]); delete notes[key]; return later(null); };
    window.wrAllNotesOff = function () { log.push(['allNotesOff']); notes = {}; return later(null); };
    window.wrSetMacroName = function (i, name) { log.push(['macroName', i, name]); if (i >= 0 && i < 4) macroNames[i] = String(name); return later(null); };

    // -------------------------------------------------------------- fake engine activity
    var t0 = performance.now();
    window.wrPoll = function () {
      var t = (performance.now() - t0) / 1000, bpm = 120;
      var beat = t * bpm / 60, inBar = beat % 4, held = inBar < 3;
      var voices = held ? 3 : 0;
      var playing = Object.keys(notes).length;
      if (playing) { voices = playing; held = true; inBar = 0; }
      var env = held ? 0.55 + 0.25 * Math.sin(t * 9) * Math.sin(t * 2.3) : Math.max(0, 0.5 - (inBar - 3) * 1.5);
      var m = { l: Math.max(0, env * 0.95), r: Math.max(0, env * 0.92), limit: window.__wrMock.limit != null ? window.__wrMock.limit : 0 };
      var seqStep = -1;
      if (values[byKey['seq.on'].id] >= 0.5 && held) seqStep = Math.floor((inBar * 60 / bpm) * 60);
      if (window.__wrMock.seqStep != null) seqStep = window.__wrMock.seqStep;
      var out = [];
      changes.forEach(function (_, id) { var d = byId[id]; out.push({ id: id, value: values[id], text: text(d, values[id]) }); });
      changes.clear();
      return later({ changes: out, presetsGen: 0, preset: { index: preset.index, name: preset.name, category: preset.category, dirty: preset.dirty },
        macroNames: macroNames.slice(), meter: m, seqStep: seqStep, voices: voices });
    };
    window.wrGetParams = function () { return later(defs.map(json)); };
  }

  if (window.__WR_TABLE) init();
  else {
    var sc = document.createElement('script');
    sc.src = 'dev/table.js';
    sc.onload = init;
    document.head.appendChild(sc);
  }
})();
