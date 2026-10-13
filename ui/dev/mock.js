// Dev-only stand-in for the C++ bridge, so ui/index.html runs in an ordinary browser.
// It mirrors src/params.cpp (ids, keys, ranges, value mapping and text formatting) closely enough
// for development; ui/dev/preview.mjs checks it against ui/dev/params.json.
// Never shipped: the plugin embeds only ui/index.html, and binds the real wt* functions.
(function () {
  'use strict';

  var DIV_NAMES = ['32 bars', '16 bars', '8 bars', '4 bars', '2 bars', '1 bar', '1/2 D', '1/2', '1/2 T', '1/4 D', '1/4', '1/4 T', '1/8 D', '1/8',
    '1/8 T', '1/16 D', '1/16', '1/16 T', '1/32', '1/32 T', '1/64'];
  var DIV_BEATS = [128, 64, 32, 16, 8, 4, 3, 2, 4 / 3, 1.5, 1, 2 / 3, 0.75, 0.5, 1 / 3, 0.375, 0.25, 1 / 6, 0.125, 1 / 12, 0.0625];
  var WAVES = ['Saw', 'Square', 'Triangle', 'Sine', 'Dual Saw'];
  var SRC = ['None', 'LFO 1', 'LFO 2', 'Mod Env', 'Filter Env', 'Amp Env', 'Velocity', 'Key', 'Mod Wheel', 'Aftertouch', 'Random',
    'Macro 1', 'Macro 2', 'Macro 3', 'Macro 4', 'Release'];
  var DST = ['None', 'Pitch', 'Osc A Pitch', 'Osc B Pitch', 'Osc A Level', 'Osc B Level', 'Osc A PW', 'Osc B PW', 'Osc A Detune',
    'Osc B Detune', 'FM Amount', 'Sub Level', 'Noise Level', 'Cutoff', 'Resonance', 'Filter Drive', 'Amp', 'Pan', 'LFO 1 Rate',
    'LFO 2 Rate', 'Env Amount', 'Glide', 'Amp Attack', 'Amp Decay', 'Amp Release', 'LFO 1 Depth', 'LFO 2 Depth', 'Mod Env Depth',
    'Unison Width', 'Delay Mix', 'Delay Feedback', 'Reverb Mix', 'Reverb Size', 'Dist Drive', 'Chorus Mix', 'Phaser Mix',
    'Gate Depth', 'Pump Depth', 'Arp Gate', 'Arp Octaves', 'Gate Length'];

  // ---------------------------------------------------------------- table (mirror of params.cpp)
  var defs = [];
  function add(d) { defs.push(d); }
  function lin(id, key, name, group, mn, mx, def, unit) {
    add({ id: id, key: key, name: name, group: group, kind: 'float', min: mn, max: mx, def: def, map: 'lin', lo: mn, hi: mx, curve: 1, unit: unit || '' });
  }
  function pct(id, key, name, group, def) { lin(id, key, name, group, 0, 1, def, 'pct'); }
  function bip(id, key, name, group, def) { lin(id, key, name, group, -1, 1, def || 0, 'bip'); }
  function exp(id, key, name, group, lo, hi, defReal, unit) {
    add({ id: id, key: key, name: name, group: group, kind: 'float', min: 0, max: 1, def: Math.log(defReal / lo) / Math.log(hi / lo), map: 'exp', lo: lo, hi: hi, curve: 1, unit: unit });
  }
  function pw(id, key, name, group, lo, hi, curve, defReal, unit) {
    add({ id: id, key: key, name: name, group: group, kind: 'float', min: 0, max: 1, def: Math.pow(Math.max(0, (defReal - lo) / (hi - lo)), 1 / curve), map: 'pow', lo: lo, hi: hi, curve: curve, unit: unit });
  }
  function int(id, key, name, group, mn, mx, def, unit) {
    add({ id: id, key: key, name: name, group: group, kind: 'int', min: mn, max: mx, def: def, map: 'lin', lo: mn, hi: mx, curve: 1, unit: unit || '' });
  }
  function en(id, key, name, group, labels, def) {
    add({ id: id, key: key, name: name, group: group, kind: 'enum', min: 0, max: labels.length - 1, def: def, map: 'lin', lo: 0, hi: labels.length - 1, curve: 1, unit: '', labels: labels.slice() });
  }
  function bo(id, key, name, group, def) {
    add({ id: id, key: key, name: name, group: group, kind: 'bool', min: 0, max: 1, def: def ? 1 : 0, map: 'lin', lo: 0, hi: 1, curve: 1, unit: '' });
  }
  function envTime(id, key, name, group, defSec) { pw(id, key, name, group, 0, 20, 4, defSec, 'sec'); }

  lin(100, 'master.volume', 'Volume', 'Master', -48, 12, -6, 'db');
  lin(101, 'master.width', 'Width', 'Master', 0, 2, 1, 'pct');
  en(200, 'voice.mode', 'Mode', 'Voice', ['Poly', 'Mono', 'Legato'], 0);
  int(201, 'voice.polyphony', 'Voices', 'Voice', 1, 16, 12);
  pw(202, 'voice.glide', 'Glide', 'Voice', 0, 2, 3, 0, 'sec');
  en(203, 'voice.glideMode', 'Glide Mode', 'Voice', ['Always', 'Legato'], 1);
  int(204, 'voice.bend', 'Bend', 'Voice', 0, 24, 2, 'st');
  pct(205, 'voice.velocity', 'Velocity', 'Voice', 0.5);
  int(206, 'voice.transpose', 'Transpose', 'Voice', -24, 24, 0, 'st');
  pct(207, 'voice.drift', 'Drift', 'Voice', 0.15);
  function osc(base, p, group, on) {
    bo(base, p + '.on', 'On', group, on);
    en(base + 1, p + '.wave', 'Wave', group, WAVES, 0);
    int(base + 2, p + '.octave', 'Octave', group, -3, 3, 0);
    int(base + 3, p + '.semi', 'Semi', group, -12, 12, 0, 'st');
    lin(base + 4, p + '.fine', 'Fine', group, -100, 100, 0, 'ct');
    pct(base + 5, p + '.level', 'Level', group, 0.8);
    pct(base + 6, p + '.pw', 'PW', group, 0);
    int(base + 7, p + '.unison', 'Unison', group, 1, 9, 1);
    pct(base + 8, p + '.detune', 'Detune', group, 0.25);
    pct(base + 9, p + '.blend', 'Blend', group, 0.6);
    pct(base + 10, p + '.width', 'Width', group, 0.7);
    bo(base + 11, p + '.retrig', 'Retrig', group, false);
  }
  osc(300, 'oscA', 'Osc A', true);
  osc(400, 'oscB', 'Osc B', false);
  pct(412, 'oscB.fm', 'FM', 'Osc B', 0);
  pct(500, 'sub.level', 'Level', 'Sub', 0);
  en(501, 'sub.wave', 'Wave', 'Sub', ['Sine', 'Square', 'Triangle'], 0);
  en(502, 'sub.octave', 'Octave', 'Sub', ['-1', '-2'], 0);
  pct(503, 'noise.level', 'Level', 'Noise', 0);
  pct(504, 'noise.color', 'Color', 'Noise', 0.7);
  bo(505, 'noise.postFilter', 'Post Filter', 'Noise', false);
  en(600, 'filter.type', 'Type', 'Filter', ['LP 24', 'LP 12', 'BP 12', 'HP 12', 'Notch', 'Acid', 'Vowel'], 0);
  exp(601, 'filter.cutoff', 'Cutoff', 'Filter', 20, 20000, 6000, 'hz');
  pct(602, 'filter.res', 'Resonance', 'Filter', 0.1);
  pct(603, 'filter.drive', 'Drive', 'Filter', 0);
  bip(604, 'filter.envAmt', 'Env Amt', 'Filter', 0);
  pct(605, 'filter.key', 'Key Track', 'Filter', 0.3);
  pct(606, 'filter.vel', 'Velocity', 'Filter', 0);
  envTime(700, 'ampEnv.attack', 'Attack', 'Amp Env', 0.002);
  envTime(701, 'ampEnv.decay', 'Decay', 'Amp Env', 0.6);
  pct(702, 'ampEnv.sustain', 'Sustain', 'Amp Env', 1);
  envTime(703, 'ampEnv.release', 'Release', 'Amp Env', 0.25);
  envTime(704, 'filtEnv.attack', 'Attack', 'Filter Env', 0);
  envTime(705, 'filtEnv.decay', 'Decay', 'Filter Env', 0.5);
  pct(706, 'filtEnv.sustain', 'Sustain', 'Filter Env', 0.3);
  envTime(707, 'filtEnv.release', 'Release', 'Filter Env', 0.3);
  envTime(708, 'modEnv.attack', 'Attack', 'Mod Env', 0);
  envTime(709, 'modEnv.decay', 'Decay', 'Mod Env', 0.5);
  pct(710, 'modEnv.sustain', 'Sustain', 'Mod Env', 0);
  envTime(711, 'modEnv.release', 'Release', 'Mod Env', 0.3);
  var SHAPES = ['Sine', 'Triangle', 'Saw Up', 'Saw Down', 'Square', 'S&H', 'Smooth'];
  function lfo(base, p, group, sync, hz, div, retrig) {
    en(base, p + '.shape', 'Shape', group, SHAPES, 0);
    bo(base + 1, p + '.sync', 'Sync', group, sync);
    exp(base + 2, p + '.rate', 'Rate', group, 0.02, 40, hz, 'hz');
    en(base + 3, p + '.div', 'Division', group, DIV_NAMES, div);
    bo(base + 4, p + '.retrig', 'Retrig', group, retrig);
    pw(base + 5, p + '.delay', 'Delay', group, 0, 5, 2, 0, 'sec');
  }
  lfo(800, 'lfo1', 'LFO 1', false, 5, DIV_NAMES.indexOf('1/4'), true);
  lfo(820, 'lfo2', 'LFO 2', true, 1, DIV_NAMES.indexOf('1/2'), false);
  for (var mi = 0; mi < 4; mi++) pct(900 + mi, 'macro' + (mi + 1), 'Macro ' + (mi + 1), 'Macros', 0);
  for (var si = 0; si < 8; si++) {
    var mp = 'mod' + (si + 1), mb = 1000 + 3 * si;
    en(mb, mp + '.src', 'Source', 'Matrix', SRC, 0);
    en(mb + 1, mp + '.dst', 'Destination', 'Matrix', DST, 0);
    bip(mb + 2, mp + '.amt', 'Amount', 'Matrix', 0);
  }
  bo(1100, 'arp.on', 'Arp', 'Arp', false);
  en(1101, 'arp.mode', 'Mode', 'Arp', ['Up', 'Down', 'Up/Down', 'Down/Up', 'Played', 'Random', 'Chord'], 0);
  en(1102, 'arp.div', 'Rate', 'Arp', DIV_NAMES, DIV_NAMES.indexOf('1/16'));
  int(1103, 'arp.octaves', 'Octaves', 'Arp', 1, 4, 1);
  lin(1104, 'arp.gate', 'Gate', 'Arp', 0.05, 1, 0.5, 'pct');
  pct(1105, 'arp.swing', 'Swing', 'Arp', 0);
  bo(1106, 'arp.latch', 'Latch', 'Arp', false);
  int(1107, 'arp.patternLength', 'Pattern', 'Arp', 1, 16, 16);
  pct(1108, 'arp.accent', 'Accent', 'Arp', 0.65);
  for (var ai = 0; ai < 16; ai++) en(1120 + ai, 'arp.step' + (ai + 1), 'Step ' + (ai + 1), 'Arp', ['Rest', 'On', 'Accent'], 1);
  bo(1200, 'gate.on', 'Gate', 'Trance Gate', false);
  en(1201, 'gate.div', 'Rate', 'Trance Gate', DIV_NAMES, DIV_NAMES.indexOf('1/16'));
  int(1202, 'gate.steps', 'Steps', 'Trance Gate', 1, 16, 16);
  lin(1203, 'gate.length', 'Length', 'Trance Gate', 0.05, 1, 0.75, 'pct');
  pw(1204, 'gate.attack', 'Attack', 'Trance Gate', 0, 0.05, 2, 0.002, 'sec');
  pw(1205, 'gate.release', 'Release', 'Trance Gate', 0, 0.25, 2, 0.005, 'sec');
  pct(1206, 'gate.depth', 'Depth', 'Trance Gate', 1);
  bo(1207, 'gate.postFx', 'Post FX', 'Trance Gate', true);
  var PATTERN = [1, 0, 1, 1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1];
  for (var gi = 0; gi < 16; gi++) bo(1220 + gi, 'gate.step' + (gi + 1), 'Step ' + (gi + 1), 'Trance Gate', PATTERN[gi]);
  bo(1300, 'pump.on', 'Pump', 'Pump', false);
  en(1301, 'pump.div', 'Rate', 'Pump', DIV_NAMES, DIV_NAMES.indexOf('1/4'));
  pct(1302, 'pump.depth', 'Depth', 'Pump', 0.6);
  lin(1303, 'pump.release', 'Release', 'Pump', 0.05, 1, 0.55, 'pct');
  bo(1400, 'dist.on', 'Distortion', 'Distortion', false);
  en(1401, 'dist.type', 'Type', 'Distortion', ['Soft', 'Hard', 'Tube', 'Fold', 'Crush'], 0);
  pct(1402, 'dist.drive', 'Drive', 'Distortion', 0.3);
  pct(1403, 'dist.tone', 'Tone', 'Distortion', 0.5);
  pct(1404, 'dist.mix', 'Mix', 'Distortion', 1);
  bo(1500, 'chorus.on', 'Chorus', 'Chorus', false);
  exp(1501, 'chorus.rate', 'Rate', 'Chorus', 0.05, 5, 0.4, 'hz');
  pct(1502, 'chorus.depth', 'Depth', 'Chorus', 0.5);
  pct(1503, 'chorus.mix', 'Mix', 'Chorus', 0.5);
  en(1504, 'chorus.mode', 'Mode', 'Chorus', ['Classic', 'Ensemble'], 0);
  bo(1600, 'phaser.on', 'Phaser', 'Phaser', false);
  exp(1601, 'phaser.rate', 'Rate', 'Phaser', 0.02, 5, 0.2, 'hz');
  pct(1602, 'phaser.depth', 'Depth', 'Phaser', 0.6);
  pct(1603, 'phaser.feedback', 'Feedback', 'Phaser', 0.5);
  pct(1604, 'phaser.mix', 'Mix', 'Phaser', 0.5);
  bo(1700, 'delay.on', 'Delay', 'Delay', false);
  en(1701, 'delay.mode', 'Mode', 'Delay', ['Ping-Pong', 'Stereo', 'Mono'], 0);
  bo(1702, 'delay.sync', 'Sync', 'Delay', true);
  en(1703, 'delay.divL', 'Division L', 'Delay', DIV_NAMES, DIV_NAMES.indexOf('1/8 D'));
  en(1704, 'delay.divR', 'Division R', 'Delay', DIV_NAMES, DIV_NAMES.indexOf('1/8 D'));
  exp(1705, 'delay.timeL', 'Time L', 'Delay', 1, 2000, 375, 'ms');
  exp(1706, 'delay.timeR', 'Time R', 'Delay', 1, 2000, 375, 'ms');
  pct(1707, 'delay.feedback', 'Feedback', 'Delay', 0.4);
  exp(1708, 'delay.lowCut', 'Low Cut', 'Delay', 20, 2000, 200, 'hz');
  exp(1709, 'delay.highCut', 'High Cut', 'Delay', 1000, 20000, 6000, 'hz');
  pct(1710, 'delay.mix', 'Mix', 'Delay', 0.25);
  pct(1711, 'delay.width', 'Width', 'Delay', 1);
  pct(1712, 'delay.mod', 'Mod', 'Delay', 0.1);
  pct(1713, 'delay.duck', 'Duck', 'Delay', 0);
  bo(1800, 'reverb.on', 'Reverb', 'Reverb', false);
  pct(1801, 'reverb.size', 'Size', 'Reverb', 0.6);
  exp(1802, 'reverb.decay', 'Decay', 'Reverb', 0.3, 30, 3, 'sec');
  lin(1803, 'reverb.predelay', 'Pre-delay', 'Reverb', 0, 250, 20, 'ms');
  pct(1804, 'reverb.damp', 'Damping', 'Reverb', 0.4);
  exp(1805, 'reverb.lowCut', 'Low Cut', 'Reverb', 20, 1000, 150, 'hz');
  pct(1806, 'reverb.mix', 'Mix', 'Reverb', 0.25);
  pct(1807, 'reverb.width', 'Width', 'Reverb', 1);
  exp(1900, 'eq.lowCut', 'Low Cut', 'EQ', 10, 1000, 10, 'hz');
  lin(1901, 'eq.lowGain', 'Low', 'EQ', -12, 12, 0, 'db');
  lin(1902, 'eq.highGain', 'High', 'EQ', -12, 12, 0, 'db');
  exp(1903, 'eq.highCut', 'High Cut', 'EQ', 1000, 22000, 22000, 'hz');

  var byId = {}, byKey = {};
  defs.forEach(function (d) { byId[d.id] = d; byKey[d.key] = d; });

  // ---------------------------------------------------------------- formatting (mirror of valueText)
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
    if (d.id === 202 && toReal(d, v) < 0.0005) return 'Off';
    if (d.id === 306 || d.id === 406) return (50 - 46 * v).toFixed(0) + '%';   // pulse duty
    var r = toReal(d, v);
    if (r !== 0 && (d.unit === 'hz' || d.unit === 'sec' || d.unit === 'ms')) r = sig3(r);
    if (d.id === 1900 && r <= 10) return 'Off';
    if (d.id === 1903 && r >= 21950) return 'Off';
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

  // ---------------------------------------------------------------- state
  var values = {};
  defs.forEach(function (d) { values[d.id] = d.def; });
  var changes = new Map();
  function queue(id) { changes.set(id, true); }
  function setKey(key, v) { var d = byKey[key]; if (!d) return; var c = clampValue(d, v); if (c !== values[d.id]) { values[d.id] = c; queue(d.id); } }
  function norm(key, real) { var d = byKey[key]; return d.map === 'exp' ? Math.log(real / d.lo) / Math.log(d.hi / d.lo) : Math.pow((real - d.lo) / (d.hi - d.lo), 1 / d.curve); }

  var presets = [
    { name: 'Init', category: 'Init', macros: ['', '', '', ''], set: {} },
    { name: 'Supersaw Anthem', category: 'Lead', macros: ['Brightness', 'Space', 'Detune', 'Drive'],
      set: { 'macro1': 0.5, 'oscA.unison': 7, 'oscA.detune': 0.42, 'oscB.on': 1, 'oscB.unison': 7, 'oscB.octave': 1, 'oscB.detune': 0.35, 'oscB.level': 0.55,
        'filter.cutoff': 0.88, 'reverb.on': 1, 'reverb.mix': 0.3, 'delay.on': 1, 'delay.mix': 0.22, 'ampEnv.release': 0.42,
        'mod1.src': 11, 'mod1.dst': 13, 'mod1.amt': 0.5, 'mod2.src': 12, 'mod2.dst': 'Reverb Mix', 'mod2.amt': 0.4 } },
    { name: 'Euphoria Lead', category: 'Lead', macros: ['Cutoff', 'Vibrato', 'Glide', 'FX'],
      set: { 'oscA.wave': 4, 'oscA.unison': 5, 'voice.mode': 2, 'voice.glide': 0.35, 'lfo1.rate': 0.66, 'mod1.src': 1, 'mod1.dst': 1, 'mod1.amt': 0.08,
        'chorus.on': 1, 'reverb.on': 1, 'delay.on': 1 } },
    { name: 'Crystal Pluck', category: 'Pluck', macros: ['Brightness', 'Tone', '', ''],
      set: { 'macro1': 0.5, 'ampEnv.sustain': 0, 'ampEnv.decay': 0.36, 'filter.cutoff': 0.45, 'filter.envAmt': 0.62, 'filtEnv.sustain': 0, 'filtEnv.decay': 0.33,
        'oscA.unison': 3, 'delay.on': 1, 'reverb.on': 1 } },
    { name: 'Uplifter Pluck', category: 'Pluck', macros: ['', '', '', ''],
      set: { 'ampEnv.sustain': 0.1, 'ampEnv.decay': 0.4, 'filter.envAmt': 0.5, 'filter.res': 0.35, 'oscB.on': 1, 'oscB.wave': 1, 'oscB.pw': 0.4 } },
    { name: 'Horizon Pad', category: 'Pad', macros: ['Motion', 'Air', '', ''],
      set: { 'ampEnv.attack': 0.62, 'ampEnv.release': 0.68, 'oscA.unison': 9, 'oscA.detune': 0.3, 'filter.cutoff': 0.62, 'lfo2.sync': 0,
        'mod1.src': 2, 'mod1.dst': 13, 'mod1.amt': 0.25, 'chorus.on': 1, 'reverb.on': 1, 'reverb.mix': 0.45, 'phaser.on': 1 } },
    { name: 'Rolling Bass', category: 'Bass', macros: ['Cutoff', '', '', ''],
      set: { 'voice.mode': 1, 'sub.level': 0.75, 'filter.cutoff': 0.48, 'filter.envAmt': 0.35, 'ampEnv.sustain': 0.6, 'pump.on': 1 } },
    { name: 'Offbeat Bass', category: 'Bass', macros: ['', '', '', ''],
      set: { 'voice.mode': 1, 'sub.level': 0.6, 'sub.octave': 1, 'filter.cutoff': 0.52, 'pump.on': 1, 'pump.depth': 0.8 } },
    { name: '303 Sunrise', category: 'Acid', macros: ['Brightness', 'Reso', 'Accent', ''],
      set: { 'macro1': 0.5, 'filter.type': 5, 'filter.res': 0.82, 'filter.cutoff': 0.4, 'filter.envAmt': 0.7, 'oscA.wave': 1, 'voice.mode': 2, 'voice.glide': 0.25,
        'dist.on': 1, 'dist.type': 2, 'delay.on': 1 } },
    { name: 'Psy Arp', category: 'Arp', macros: ['', '', '', ''],
      set: { 'arp.on': 1, 'arp.mode': 2, 'arp.octaves': 2, 'arp.gate': 0.4, 'ampEnv.sustain': 0.2, 'delay.on': 1, 'arp.patternLength': 12,
        'arp.step1': 'Accent', 'arp.step4': 'Rest', 'arp.step5': 'Accent', 'arp.step8': 'Rest', 'arp.step9': 'Accent', 'arp.step11': 'Rest' } },
    { name: 'Hands Up Stab', category: 'Stab', macros: ['', '', '', ''],
      set: { 'oscA.unison': 7, 'oscB.on': 1, 'oscB.semi': 7, 'ampEnv.sustain': 0, 'ampEnv.decay': 0.42, 'reverb.on': 1 } },
    { name: 'Gated Choir', category: 'Gate', macros: ['Gate', '', '', ''],
      set: { 'gate.on': 1, 'gate.div': '1/16', 'ampEnv.attack': 0.3, 'oscA.wave': 2, 'oscA.unison': 5, 'reverb.on': 1, 'mod1.src': 11, 'mod1.dst': 'Gate Depth', 'mod1.amt': 0.8 } },
    { name: 'Riser Sweep', category: 'FX', macros: ['Rise', '', '', ''],
      set: { 'noise.level': 0.6, 'filter.type': 2, 'filter.res': 0.6, 'lfo1.shape': 2, 'lfo1.sync': 1, 'lfo1.div': '4 bars', 'mod1.src': 1, 'mod1.dst': 13, 'mod1.amt': 0.9,
        'mod2.src': 6, 'mod2.dst': 'Reverb Mix', 'mod2.amt': 0.5, 'reverb.on': 1 } },
    { name: 'Trance Piano', category: 'Keys', macros: ['', '', '', ''],
      set: { 'oscA.wave': 2, 'ampEnv.sustain': 0.25, 'ampEnv.decay': 0.55, 'filter.cutoff': 0.7, 'filter.vel': 0.5, 'reverb.on': 1 } },
    { name: 'Night Drive Pad', category: 'Pad', macros: ['Brightness', 'Space', '', ''],
      set: { 'macro1': 0.5, 'ampEnv.attack': 0.55, 'ampEnv.release': 0.62, 'oscA.unison': 5, 'oscA.detune': 0.2, 'filter.cutoff': 0.58,
        'chorus.on': 1, 'chorus.mode': 'Ensemble', 'chorus.mix': 0.6, 'reverb.on': 1, 'reverb.mix': 0.4 } }
  ].map(function (p, i) { p.index = i; p.factory = true; return p; });

  var preset = { index: 0, name: 'Init', category: 'Init', dirty: false };
  var macroNames = ['', '', '', ''];
  var log = window.__wtLog = [];

  function applyPreset(p) {
    defs.forEach(function (d) {
      var v = Object.prototype.hasOwnProperty.call(p.set, d.key) ? clampValue(d, p.set[d.key]) : d.def;
      if (v !== values[d.id]) { values[d.id] = v; queue(d.id); }
    });
    macroNames = p.macros.slice();
    preset = { index: p.index, name: p.name, category: p.category, dirty: false };
  }

  // ---------------------------------------------------------------- bridge functions
  function later(v) { return new Promise(function (res) { setTimeout(function () { res(v); }, 1); }); }
  function json(d) {
    var o = { id: d.id, key: d.key, name: d.name, group: d.group, kind: d.kind, min: d.min, max: d.max, def: d.def, unit: d.unit,
      value: values[d.id], text: text(d, values[d.id]) };
    if (d.labels) o.labels = d.labels.slice();
    return o;
  }
  window.wrGetParams = function () { return later(defs.map(json)); };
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
    for (var i = 0; i < presets.length; i++) {
      if (presets[i].factory && presets[i].name.toLowerCase() === name.toLowerCase()) return later({ ok: false, error: 'A factory preset is already called “' + name + '”' });
    }
    var set = {};
    defs.forEach(function (d) { if (values[d.id] !== d.def) set[d.key] = values[d.id]; });
    var existing = presets.filter(function (p) { return !p.factory && p.name === name; })[0];
    var p = existing || { index: presets.length, factory: false };
    p.name = name; p.category = category || 'User'; p.set = set; p.macros = macroNames.slice();
    if (!existing) presets.push(p);
    preset = { index: p.index, name: p.name, category: p.category, dirty: false };
    return later({ ok: true, index: p.index });
  };
  // standalone app unless a test sets window.__wtMockStandalone = false before load (inside a DAW)
  window.wrGetInfo = function () {
    return later({ standalone: window.__wtMockStandalone !== false, name: 'Wavelength Retro', version: '0.1.0' });
  };
  var notes = {};
  window.wrNoteOn = function (key, vel) { log.push(['noteOn', key, vel]); notes[key] = vel; return later(null); };
  window.wrNoteOff = function (key) { log.push(['noteOff', key]); delete notes[key]; return later(null); };
  window.wrAllNotesOff = function () { log.push(['allNotesOff']); notes = {}; return later(null); };
  window.wrSetMacroName = function (i, name) { log.push(['macroName', i, name]); if (i >= 0 && i < 4) macroNames[i] = String(name); return later(null); };

  // ---------------------------------------------------------------- fake engine activity
  var t0 = performance.now(), lastAuto = t0;
  var mock = window.__wtMock = {
    automation: true,
    limit: null,
    emit: function (key, v) { setKey(key, v); },
    values: values
  };
  window.wrPoll = function () {
    var t = (performance.now() - t0) / 1000, bpm = 138;
    // a chord every bar, released for the last beat
    var beat = t * bpm / 60, inBar = beat % 4, held = inBar < 3;
    var voices = held ? (values[1100] >= 0.5 ? 1 : 3 + Math.floor(beat / 4) % 2) : (inBar < 3.4 ? 2 : 0);
    var playing = Object.keys(notes).length;
    if (playing) { voices = playing; held = true; inBar = 0; }
    var gate = 1, gateStep = -1;
    if (values[1200] >= 0.5) {
      var stepBeats = DIV_BEATS[values[1201]] || 0.25, steps = values[1202];
      gateStep = Math.floor(beat / stepBeats) % steps;
      var frac = (beat / stepBeats) % 1;
      gate = values[1220 + gateStep] >= 0.5 && frac < values[1203] ? 1 : 1 - values[1206];
    }
    var env = held ? 0.55 + 0.25 * Math.sin(t * 9) * Math.sin(t * 2.3) : Math.max(0, 0.5 - (inBar - 3) * 1.5);
    var spike = (t % 11) < 0.12 ? 1.08 : 1;
    var m = { l: Math.max(0, env * gate * (0.95 + 0.05 * Math.sin(t * 31)) * spike), r: Math.max(0, env * gate * (0.92 + 0.06 * Math.sin(t * 27)) * spike) };
    // the output limiter: a hard hit on the spike, a lighter one now and then, more when Volume is above 0 dB
    var vol = toReal(byId[100], values[100]);
    m.limit = spike > 1 ? 4.2 : (t % 7) < 0.25 ? 1.3 : (vol > 0 && held ? vol * 0.6 : 0);
    if (mock.limit != null) m.limit = mock.limit;
    if (mock.automation && performance.now() - lastAuto > 4000) {
      lastAuto = performance.now();
      setKey('macro2', Math.round(Math.random() * 100) / 100);
      setKey('filter.res', Math.round(Math.random() * 60) / 100);
    }
    var out = [];
    changes.forEach(function (_, id) { var d = byId[id]; out.push({ id: id, value: values[id], text: text(d, values[id]) }); });
    changes.clear();
    return later({ changes: out, preset: { index: preset.index, name: preset.name, category: preset.category, dirty: preset.dirty },
      macroNames: macroNames.slice(), meter: m, gateStep: gateStep, voices: voices });
  };
})();
