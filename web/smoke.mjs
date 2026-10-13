// Renders every factory preset through the browser build (build-web/wr.wasm driven by the real
// web/worklet.js, with the AudioWorklet globals stubbed) and compares it with the native plugin
// (build/wr-render): level, stereo correlation, NaNs and CPU per preset.
//
//   node web/smoke.mjs [--preset NAME] [--no-native]
import { execFileSync } from 'node:child_process';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';

const root = path.resolve(path.dirname(new URL(import.meta.url).pathname), '..');
const args = process.argv.slice(2);
const only = args.includes('--preset') ? args[args.indexOf('--preset') + 1] : null;
const native = !args.includes('--no-native') && fs.existsSync(path.join(root, 'build/wr-render'));
const SR = 48000, BPM = 120, BARS = 4, BLOCK = 128;

const bytes = fs.readFileSync(path.join(root, 'build-web/wr.wasm'));
const module = new WebAssembly.Module(bytes);

// the worklet, loaded as the browser would: its globals stubbed
let Processor = null;
const context = vm.createContext({
  WebAssembly, Math, Float32Array, Float64Array, Uint8Array, Uint32Array, Map, Error, console,
  sampleRate: SR,
  AudioWorkletProcessor: class { constructor() { this.port = { postMessage() {} }; } },
  registerProcessor: (name, cls) => { Processor = cls; },
});
vm.runInContext(fs.readFileSync(path.join(root, 'web/worklet.js'), 'utf8'), context);
const wasi = vm.runInContext('wasiImports', context);

// the main-thread side: presets and values
let controllerMemory;
const controller = new WebAssembly.Instance(module, wasi(module, () => controllerMemory)).exports;
controllerMemory = controller.memory;
controller._initialize();
const text = (ptr) => {
  const mem = new Uint8Array(controller.memory.buffer);
  let end = ptr;
  while (mem[end]) end++;
  return new TextDecoder().decode(mem.subarray(ptr, end));
};
const presets = JSON.parse(text(controller.wr_presets_json()));
const count = controller.wr_param_count();

const kindFor = { Pad: 'pad', Bass: 'bass', Keys: 'keys', Brass: 'brass', Pluck: 'pluck', Arp: 'arp', Drums: 'drum', FX: 'sfx' };

let nativeRows = {};
if (native) {
  const out = execFileSync(path.join(root, 'build/wr-render'), ['--all', '--no-wav', '--bpm', String(BPM), '--bars', String(BARS)], { encoding: 'utf8', stdio: ['ignore', 'pipe', 'ignore'] });
  for (const line of out.split('\n').slice(1)) {
    // preset, cat, pattern, LUFS, peak, corr, balance, cpu, tail, nan, rms
    const m = line.match(/^(.{26}) \S+\s+\S+\s+(-?[\d.]+)\s+(-?[\d.]+)\s+(-?[\d.]+)\s+[-+][\d.]+\s+([\d.]+)\s+-?[\d.]+\s+\d+\s+(-?[\d.]+)/);
    if (m) nativeRows[m[1].trim()] = { lufs: +m[2], peak: +m[3], corr: +m[4], cpu: +m[5], rms: +m[6] };
  }
}

const db = (v) => (v > 0 ? 20 * Math.log10(v) : -Infinity);
let worstCpu = 0, failures = 0;
console.log('preset                       pattern  peak dB  rms dB   corr  cpu%  nan' + (native ? '   native rms  diff' : ''));
for (const p of presets) {
  if (p.index === 0 || (only && p.name !== only)) continue;
  controller.wr_load_preset(p.index);
  const values = new Float64Array(controller.memory.buffer, controller.wr_values(), count).slice();
  const proc = new Processor({ processorOptions: { bytes, values } });
  const kind = p.name === 'Neon Riser' ? 'fx' : kindFor[p.category] || 'lead';
  proc.message({ t: 'kick', on: false });
  proc.message({ t: 'bpm', bpm: BPM });
  proc.message({ t: 'loop', kind });

  const musicFrames = Math.round(BARS * 4 * 60 / BPM * SR), total = musicFrames + 3 * SR;
  const L = new Float32Array(BLOCK), R = new Float32Array(BLOCK);
  let peak = 0, sum = 0, sl = 0, sr = 0, slr = 0, sl2 = 0, sr2 = 0, nans = 0, n = 0;
  const t0 = performance.now();
  for (let pos = 0; pos < total; pos += BLOCK) {
    if (pos >= musicFrames && proc.loop) proc.message({ t: 'loop', kind: null });
    proc.process([], [[L, R]]);
    for (let i = 0; i < BLOCK; i++) {
      const l = L[i], r = R[i];
      if (!Number.isFinite(l) || !Number.isFinite(r)) { nans++; continue; }
      peak = Math.max(peak, Math.abs(l), Math.abs(r));
      if (pos + i < musicFrames) { sum += 0.5 * (l * l + r * r); sl += l; sr += r; slr += l * r; sl2 += l * l; sr2 += r * r; n++; }
    }
  }
  const cpu = (performance.now() - t0) / 1000 / (total / SR) * 100;
  worstCpu = Math.max(worstCpu, cpu);
  const rms = db(Math.sqrt(sum / n));
  const cov = slr / n - (sl / n) * (sr / n), vl = sl2 / n - (sl / n) ** 2, vr = sr2 / n - (sr / n) ** 2;
  const corr = vl > 0 && vr > 0 ? cov / Math.sqrt(vl * vr) : 1;
  const nat = nativeRows[p.name];
  const diff = nat ? rms - nat.rms : NaN;
  const bad = nans > 0 || !(rms > -60) || peak > 1.0 || (nat && Math.abs(diff) > 1.0);
  if (bad) failures++;
  console.log(`${p.name.padEnd(28)} ${kind.padEnd(8)} ${db(peak).toFixed(1).padStart(7)} ${rms.toFixed(1).padStart(7)} ${corr.toFixed(2).padStart(6)} ` +
    `${cpu.toFixed(1).padStart(5)} ${String(nans).padStart(4)}` + (nat ? `   ${nat.rms.toFixed(1).padStart(10)} ${diff.toFixed(2).padStart(5)}` : '') + (bad ? '  <-' : ''));
}
console.log(`\nworst CPU ${worstCpu.toFixed(1)}% of real time (one core, Node ${process.versions.node}); ${failures} preset(s) flagged`);
process.exit(failures ? 1 : 0);
