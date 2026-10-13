// Screenshots and smoke-tests the editor in headless Chromium against dev/mock.js.
//   node ui/dev/preview.mjs [outDir]
// outDir defaults to $WR_SHOT_DIR or <tmp>/wr-gui. Exits non-zero on any failure.
// Needs Playwright (PLAYWRIGHT env var = path to playwright/index.mjs) and an installed
// chrome-headless-shell (newest one under ~/Library/Caches/ms-playwright is used).
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';
import { execFileSync } from 'node:child_process';

const here = path.dirname(fileURLToPath(import.meta.url));
const pwPath = process.env.PLAYWRIGHT || path.join(os.homedir(), 'node_modules', 'playwright', 'index.mjs');
const { chromium } = await import(pathToFileURL(pwPath).href);
const outDir = process.argv[2] || process.env.WR_SHOT_DIR || path.join(os.tmpdir(), 'wr-gui');
fs.mkdirSync(outDir, { recursive: true });
const pageUrl = pathToFileURL(path.join(here, '..', 'index.html')).href;

function findShell() {
  const root = path.join(os.homedir(), 'Library', 'Caches', 'ms-playwright');
  const dirs = fs.existsSync(root) ? fs.readdirSync(root).filter((d) => d.startsWith('chromium_headless_shell-')) : [];
  dirs.sort((a, b) => parseInt(b.split('-')[1]) - parseInt(a.split('-')[1]));
  for (const d of dirs) {
    for (const sub of ['chrome-headless-shell-mac-arm64', 'chrome-headless-shell-mac-x64', 'chrome-headless-shell-linux64']) {
      const exe = path.join(root, d, sub, 'chrome-headless-shell');
      if (fs.existsSync(exe)) return exe;
    }
  }
  return undefined;
}

const failures = [];
const check = (ok, msg) => { if (!ok) failures.push(msg); console.log((ok ? 'ok   ' : 'FAIL ') + msg); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

const browser = await chromium.launch({ executablePath: findShell() });

async function openPage(dsf, initScript) {
  const ctx = await browser.newContext({ viewport: { width: 1200, height: 760 }, deviceScaleFactor: dsf });
  const page = await ctx.newPage();
  if (initScript) await page.addInitScript(initScript);
  const errors = [];
  page.on('pageerror', (e) => errors.push('pageerror: ' + e.message));
  page.on('console', (m) => { if (m.type() === 'error' || m.type() === 'warning') errors.push(m.type() + ': ' + m.text()); });
  await page.goto(pageUrl);
  await page.waitForFunction(() => window.__wrReady === true, null, { timeout: 8000 });
  await sleep(350);
  return { ctx, page, errors };
}

// ------------------------------------------------------------------ 2x: layout, screenshots, interactions
const { ctx, page, errors } = await openPage(2);
await page.evaluate(() => { window.__wrMock.automation = false; });

// mock table vs the real one
// the real table, from the plugin's own wr-params (ui/dev/table.js is generated from the same binary)
const real = JSON.parse(execFileSync(process.env.WR_PARAMS || path.join(here, '..', '..', 'build', 'wr-params'), { encoding: 'utf8' }));
const idOf = (k) => real.find((p) => p.key === k).id;
const mock = await page.evaluate(() => window.wrGetParams());
check(mock.length === real.length, `mock has ${mock.length} params, wr-params ${real.length}`);
const diffs = [];
for (const r of real) {
  const m = mock.find((x) => x.id === r.id);
  if (!m) { diffs.push(`missing ${r.key}`); continue; }
  for (const k of ['key', 'name', 'group', 'kind', 'unit', 'text']) if (m[k] !== r[k]) diffs.push(`${r.key}.${k}: ${m[k]} != ${r[k]}`);
  for (const k of ['min', 'max', 'def']) if (Math.abs(m[k] - r[k]) > 1e-9) diffs.push(`${r.key}.${k}: ${m[k]} != ${r[k]}`);
  if (JSON.stringify(m.labels || null) !== JSON.stringify(r.labels || null)) diffs.push(`${r.key}.labels`);
}
check(diffs.length === 0, 'mock table matches wr-params (regenerate ui/dev/table.js?)' + (diffs.length ? ': ' + diffs.slice(0, 8).join('; ') : ''));

// every parameter has a control
const unplaced = await page.evaluate(() => {
  const keys = new Set([...document.querySelectorAll('[data-key]')].map((e) => e.dataset.key));
  return window.wrGetParams().then((l) => l.filter((p) => !keys.has(p.key)).map((p) => p.key));
});
check(unplaced.length === 0, 'every parameter has a control' + (unplaced.length ? ': missing ' + unplaced.join(', ') : ''));

// layout: nothing outside its module / the canvas, no clipped text, no page scroll
async function layoutProblems() {
  return page.evaluate(() => {
    const out = [];
    const app = document.getElementById('app').getBoundingClientRect();
    if (document.documentElement.scrollWidth > 1200 || document.documentElement.scrollHeight > 760) out.push('document scrolls');
    const vis = (e) => e.offsetParent !== null || e.getClientRects().length > 0;
    const inside = (r, b, tol = 0.5) => r.left >= b.left - tol && r.top >= b.top - tol && r.right <= b.right + tol && r.bottom <= b.bottom + tol;
    const mods = [...document.querySelectorAll('.mod')].filter(vis);
    for (const m of mods) {
      const b = m.getBoundingClientRect();
      if (!inside(b, app)) out.push(`module ${m.dataset.mod} outside canvas`);
      for (const e of m.querySelectorAll('.cell, .dd, .seg, .seg > div, .ledb, .lcd, .stp, .sl, .st, .mr, .pwr, .mt, .lsel, .mh > *, .mr > *, .linfo')) {
        if (!vis(e)) continue;
        const r = e.getBoundingClientRect();
        if (r.width === 0) continue;
        if (!inside(r, b)) out.push(`${m.dataset.mod}: ${e.className} [${e.dataset.key || e.textContent.slice(0, 20)}] overflows module`);
      }
    }
    for (let i = 0; i < mods.length; i++) for (let j = i + 1; j < mods.length; j++) {
      const a = mods[i].getBoundingClientRect(), c = mods[j].getBoundingClientRect();
      if (a.left < c.right - 0.5 && c.left < a.right - 0.5 && a.top < c.bottom - 0.5 && c.top < a.bottom - 0.5) out.push(`modules overlap: ${mods[i].dataset.mod} / ${mods[j].dataset.mod}`);
    }
    // flex items squeezed below their content (overflow hidden by the parent)
    for (const e of document.querySelectorAll('.seg, .mh > *, .kr > *, .orow > *, .mr > *')) {
      if (!vis(e) || e.classList.contains('sp')) continue;
      if (e.scrollWidth > e.clientWidth + 1 && getComputedStyle(e).overflow !== 'visible') out.push(`squeezed: ${e.className} [${e.dataset.key || ''}] ${e.scrollWidth} > ${e.clientWidth}`);
    }
    for (const e of document.querySelectorAll('.lbl, .dd, .mt, .nm, .stp .v, .seg > div, .lsel .v, .tab, .btn')) {
      if (!vis(e)) continue;
      if (e.scrollWidth > e.clientWidth + 1) out.push(`text clipped: "${e.textContent}" (${e.scrollWidth} > ${e.clientWidth})`);
    }
    const top = document.getElementById('top');
    for (const e of top.children) { const r = e.getBoundingClientRect(); if (r.right > 1200 - 6 || r.left < 0) out.push('top bar item off canvas: ' + e.className); }
    const fonts = new Set();
    for (const e of document.querySelectorAll('#app *')) {
      if (!vis(e) || !e.childNodes.length || ![...e.childNodes].some((n) => n.nodeType === 3 && n.textContent.trim())) continue;
      const fs = parseFloat(getComputedStyle(e).fontSize);
      if (fs < 10) fonts.add(`${e.className}:${fs}px`);
    }
    if (fonts.size) out.push('text below 10px: ' + [...fonts].join(', '));
    return out;
  });
}

const tabs = ['fx', 'era', 'fm', 'tracker', 'arp', 'matrix'];
for (const t of tabs) {
  await page.click(`.tab[data-tab="${t}"]`);
  await sleep(150);
  const probs = await layoutProblems();
  check(probs.length === 0, `layout clean on tab ${t}` + (probs.length ? ':\n      ' + probs.join('\n      ') : ''));
  await page.screenshot({ path: path.join(outDir, `tab-${t}@2x.png`) });
}

// ---- knob drag: begin -> set... -> end around it
await page.click('.tab[data-tab="fx"]');
await page.evaluate(() => { window.__wrLog.length = 0; });
const cutoff = page.locator('.cell[data-key="filter.cutoff"] .ctl');
const cb = await cutoff.boundingBox();
const before = await page.evaluate(() => window.__wrMock.values[601]);
await page.mouse.move(cb.x + cb.width / 2, cb.y + cb.height / 2);
await page.mouse.down();
for (let i = 1; i <= 10; i++) { await page.mouse.move(cb.x + cb.width / 2, cb.y + cb.height / 2 - i * 6); await sleep(20); }
const tipText = await page.evaluate(() => document.querySelector('.tip.show')?.textContent || '');
await page.mouse.move(cb.x + cb.width / 2 + 300, cb.y - 200);  // keep dragging outside the knob (pointer capture)
await sleep(40);
await page.mouse.up();
await sleep(80);
let lg = await page.evaluate(() => window.__wrLog.filter((e) => e[1] === 601));
const after = await page.evaluate(() => window.__wrMock.values[601]);
check(lg.length >= 3 && lg[0][0] === 'begin' && lg[lg.length - 1][0] === 'end' && lg.slice(1, -1).every((e) => e[0] === 'set'),
  `knob drag sends begin, ${Math.max(0, lg.length - 2)} sets, end (${lg.map((e) => e[0]).join(',')})`);
check(after > before, `drag raised cutoff ${before.toFixed(3)} -> ${after.toFixed(3)}`);
check(after >= 0.999, 'dragging outside the knob kept going (pointer capture) to the max');
check(/Hz/.test(tipText), `value tooltip while dragging shows "${tipText}"`);

// ---- chorus mode menu
await page.evaluate(() => { window.__wrLog.length = 0; });
await page.click('.dd[data-key="chorus.mode"]');
await page.click('.menu .mi:has-text("Juno")');
await sleep(60);
lg = await page.evaluate(() => window.__wrLog.filter((e) => e[1] === 1504));
const cmText = await page.textContent('.dd[data-key="chorus.mode"]');
check(lg.length === 3 && lg[1][2] === 1 && cmText === 'Juno', `chorus Mode menu sets Juno (${JSON.stringify(lg)})`);
const cmProbs = await layoutProblems();
check(cmProbs.length === 0, '"Juno" fits the Chorus module' + (cmProbs.length ? ':\n      ' + cmProbs.join('\n      ') : ''));

// ---- double-click resets to default
await page.evaluate(() => { window.__wrLog.length = 0; });
await page.dblclick('.cell[data-key="filter.cutoff"] .ctl');
await sleep(60);
lg = await page.evaluate(() => window.__wrLog.filter((e) => e[1] === 601));
const def = real.find((p) => p.id === 601).def;
check(lg.some((e) => e[0] === 'set' && Math.abs(e[2] - def) < 1e-9) && lg[lg.length - 1][0] === 'end', 'double-click resets to default inside a gesture');

// ---- wheel on an int knob snaps and closes its gesture
await page.evaluate(() => { window.__wrLog.length = 0; });
const uni = await page.locator('.cell[data-key="oscA.unison"] .ctl').boundingBox();
await page.mouse.move(uni.x + uni.width / 2, uni.y + uni.height / 2);
await page.mouse.wheel(0, -100);
await sleep(500);
lg = await page.evaluate((id) => window.__wrLog.filter((e) => e[1] === id), idOf('oscA.unison'));
check(lg.length === 3 && lg[1][2] === 2 && lg[2][0] === 'end', `wheel steps unison to 2 in one gesture (${JSON.stringify(lg)})`);

// ---- enum dropdown
await page.evaluate(() => { window.__wrLog.length = 0; });
await page.click('.dd[data-key="filter.type"]');
await sleep(60);
const menuShown = await page.locator('.menu').count();
check(menuShown === 1, 'filter type menu opens');
await page.screenshot({ path: path.join(outDir, 'menu-filter-type@2x.png') });
await page.click('.menu .mi:has-text("SEM BP")');
await sleep(60);
const ddText = await page.textContent('.dd[data-key="filter.type"]');
lg = await page.evaluate(() => window.__wrLog.filter((e) => e[1] === 600));
check(ddText === 'SEM BP' && lg.length === 3 && lg[1][2] === 4, `picking "SEM BP" sets filter.type=4 (${JSON.stringify(lg)})`);

// ---- LFO sync swaps rate knob for division stepper
const syncVis = async () => page.evaluate(() => [
  getComputedStyle(document.querySelector('.cell[data-key="lfo1.rate"]')).display !== 'none',
  getComputedStyle(document.querySelector('.cell[data-key="lfo1.div"]')).display !== 'none']);
const s0 = await syncVis();
await page.click('.ledb[data-key="lfo1.sync"]');
await sleep(80);
const s1 = await syncVis();
check(s0[0] && !s0[1] && !s1[0] && s1[1], 'LFO 1 sync shows Rate when off, Division when on');
await page.click('.ledb[data-key="lfo1.sync"]');

// ---- automation from the poll updates the UI, but not while the user drags that control
await page.evaluate(() => window.__wrMock.emit('filter.res', 0.9));
await sleep(150);
const resN = await page.evaluate(() => document.querySelector('.cell[data-key="filter.res"] .val').getAttribute('d'));
check(resN && resN.length > 5, 'poll change (automation) redraws the resonance knob');
const m1 = page.locator('.cell[data-key="macro1"] .ctl');
const mb = await m1.boundingBox();
await page.mouse.move(mb.x + mb.width / 2, mb.y + mb.height / 2);
await page.mouse.down();
await page.mouse.move(mb.x + mb.width / 2, mb.y + mb.height / 2 - 40);
await sleep(60);
const mid = await page.evaluate(() => window.__wrMock.values[900]);
await page.evaluate(() => window.__wrMock.emit('macro1', 0.0));
await sleep(150);
const shown = await page.evaluate(() => document.querySelector('.cell[data-key="macro1"] .ptr').getAttribute('transform'));
await page.mouse.up();
check(mid > 0.1 && !/rotate\(-135/.test(shown), `automation does not fight a drag (macro1 ${mid.toFixed(2)}, ${shown})`);

// ---- oscillator type and Shape: the selector names what Shape picks for each chip
await page.evaluate((k) => window.__wrMock.emit('oscA.type', k), 4);   // NES Pulse
await sleep(150);
let shp = await page.textContent('.shp[data-key="oscA.shape"] .stp .v');
await page.evaluate(() => { window.__wrLog.length = 0; });
await page.click('.shp[data-key="oscA.shape"] .stp .a:last-child');
await sleep(80);
const shp2 = await page.textContent('.shp[data-key="oscA.shape"] .stp .v');
lg = await page.evaluate(() => window.__wrLog.filter((e) => e[0] === 'set'));
const chipTag = await page.textContent('.mod[data-mod="oscA"] .chip');
const pwNa = await page.evaluate(() => document.querySelector('.cell[data-key="oscA.pw"]').classList.contains('na'));
check(shp === '25%' && shp2 === '50%' && lg.length === 1 && chipTag === 'NES · HW' && pwNa,
  `NES Pulse: Shape steps 25% -> 50%, tag "${chipTag}", PW unused (${shp} ${shp2} ${JSON.stringify(lg)})`);
await page.screenshot({ path: path.join(outDir, 'osc-nes-pulse@2x.png'), clip: { x: 0, y: 70, width: 540, height: 230 } });
for (const [t, want] of [[8, 'Square'], [6, 'Long'], [15, 'Saw Down'], [13, 'Pulse+Saw']]) {
  await page.evaluate(([k, s]) => { window.__wrMock.emit('oscA.type', k); window.__wrMock.emit('oscA.shape', s); }, [t, t === 6 ? 0 : t === 15 ? 0 : 2]);
  await sleep(100);
  const txt = await page.textContent('.shp[data-key="oscA.shape"] .stp .v');
  check(txt === want, `type ${t}: Shape shows "${txt}" (want ${want})`);
}
await page.evaluate(() => window.__wrMock.emit('oscA.type', 0));
await sleep(100);
const sawNa = await page.evaluate(() => document.querySelector('.shp[data-key="oscA.shape"]').classList.contains('na'));
check(sawNa, 'Saw: the Shape selector is dimmed');
// Era in the top bar
await page.evaluate(() => { window.__wrMock.emit('oscA.type', 5); window.__wrMock.emit('era.amount', 1); });
await sleep(150);
const eraTag = await page.textContent('.mod[data-mod="oscA"] .chip');
const eraOn = await page.evaluate(() => [...document.querySelectorAll('.ecap b.on')].map((b) => b.textContent).join(','));
check(eraTag === 'NES · CLEAN' && eraOn === 'MODERN', `Era 100%: "${eraTag}", caption ${eraOn}`);
await page.evaluate(() => { window.__wrMock.emit('oscA.type', 0); window.__wrMock.emit('era.amount', 0); });

// ---- FM: the algorithm diagram follows the algorithm
await page.click('.tab[data-tab="fm"]');
await sleep(100);
const carriers = () => page.evaluate(() => [document.querySelectorAll('.lcd .fmb.c').length, document.querySelectorAll('.mod.car').length]);
const fc5 = await carriers();
await page.click('.stp[data-key="fm.algorithm"] .a:last-child');
await sleep(100);
const fc6 = await carriers();
await page.click('.stp[data-key="fm.algorithm"] .a:last-child');
await page.click('.stp[data-key="fm.algorithm"] .a:last-child');
await sleep(100);
const fc8 = await carriers();
check(fc5.join() === "2,2" && fc6.join() === "3,3" && fc8.join() === "4,4", `FM carriers per algorithm 5/6/8 (${fc5} ${fc6} ${fc8})`);
await page.screenshot({ path: path.join(outDir, 'tab-fm-alg8@2x.png') });
await page.evaluate(() => window.__wrMock.emit('fm.algorithm', 5));

// ---- tracker: drag a step, length and loop, playhead
await page.click('.tab[data-tab="tracker"]');
await page.click('.mod[data-mod="tracker"] .pwr');
await sleep(80);
await page.evaluate(() => { window.__wrLog.length = 0; });
const cellBox = await page.locator('.sqc[data-key="seq.pitch2"]').boundingBox();
await page.mouse.move(cellBox.x + cellBox.width / 2, cellBox.y + cellBox.height / 2);
await page.mouse.down();
for (let i = 1; i <= 8; i++) { await page.mouse.move(cellBox.x + cellBox.width / 2, cellBox.y + cellBox.height / 2 - i * 4); await sleep(15); }
await page.mouse.up();
await sleep(80);
lg = await page.evaluate((id) => window.__wrLog.filter((e) => e[1] === id), idOf('seq.pitch2'));
const p2 = await page.textContent('.sqc[data-key="seq.pitch2"] b');
check(lg.length >= 3 && lg[0][0] === 'begin' && lg[lg.length - 1][0] === 'end' && /^\+\d+$/.test(p2), `dragging a pitch step up sets it (${p2}, ${lg.length} events)`);
await page.evaluate(() => { window.__wrMock.emit('seq.pitch.length', 4); window.__wrMock.emit('seq.pitch.loop', 2); window.__wrMock.seqStep = 5; });
await sleep(150);
const trk = await page.evaluate(() => ({
  dim: document.querySelectorAll('.l-pitch .sqc.beyond').length,
  loop: [...document.querySelectorAll('.l-pitch .sqc')].findIndex((e) => e.classList.contains('loop')),
  play: [...document.querySelectorAll('.l-pitch .sqc')].findIndex((e) => e.classList.contains('play')),
  playLevel: [...document.querySelectorAll('.l-level .sqc')].findIndex((e) => e.classList.contains('play'))
}));
check(trk.dim === 12 && trk.loop === 1 && trk.play === 2 && trk.playLevel === 0,
  `length 4 / loop 2 dims 12, marks step 2, step 5 plays cell 3; level lane (length 1) holds cell 1 (${JSON.stringify(trk)})`);
await page.screenshot({ path: path.join(outDir, 'tab-tracker-running@2x.png') });
await page.evaluate(() => { window.__wrMock.seqStep = null; });

// ---- arp step pattern
await page.click('.tab[data-tab="arp"]');
const arpState = (n) => page.evaluate((n) => ['rest', 'on', 'acc'].find((c) => document.querySelector(`.ast[data-key="arp.step${n}"]`).classList.contains(c)), n);
await page.evaluate(() => { window.__wrLog.length = 0; });
const a0 = await arpState(3);
await page.click('.ast[data-key="arp.step3"] .asc'); await sleep(40);
const a1 = await arpState(3);
await page.click('.ast[data-key="arp.step3"] .asc'); await sleep(40);
const a2 = await page.evaluate(() => ['rest', 'on', 'acc'].find((c) => document.querySelector('.ast[data-key="arp.step3"]').classList.contains(c)));
await page.click('.ast[data-key="arp.step3"] .asc'); await sleep(40);
const a3 = await arpState(3);
await page.click('.ast[data-key="arp.step4"] .asc', { modifiers: ['Shift'] }); await sleep(40);
const s4a = await arpState(4);
await page.click('.ast[data-key="arp.step4"] .asc', { button: 'right' }); await sleep(40);
const s4b = await arpState(4);
lg = await page.evaluate(() => window.__wrLog.filter((e) => e[1] === 1122 || e[1] === 1123).map((e) => e[0] + (e[2] !== undefined ? e[2] : '')).join(' '));
check(a0 === 'on' && a1 === 'acc' && a2 === 'rest' && a3 === 'on' && s4a === 'rest' && s4b === 'on',
  `arp step click cycles On>Accent>Rest>On, Shift/right-click toggles Rest (${a0} ${a1} ${a2} ${a3} / ${s4a} ${s4b}; ${lg})`);
check(lg === 'begin set2 end begin set0 end begin set1 end begin set0 end begin set1 end', 'each arp step change is one begin/set/end gesture');
// drag paints the first cell's new state across steps
await page.evaluate(() => { window.__wrLog.length = 0; });
const c5 = await page.locator('.ast[data-key="arp.step5"] .asc').boundingBox();
const c8 = await page.locator('.ast[data-key="arp.step8"] .asc').boundingBox();
await page.mouse.move(c5.x + c5.width / 2, c5.y + c5.height / 2);
await page.mouse.down({ button: 'right' });
await page.mouse.move(c8.x + c8.width / 2, c8.y + c8.height / 2, { steps: 8 });
await page.mouse.up({ button: 'right' });
await sleep(60);
const painted = await page.evaluate(() => [5, 6, 7, 8].map((n) => document.querySelector(`.ast[data-key="arp.step${n}"]`).classList.contains('rest')));
check(painted.every(Boolean), `right-drag paints rests across steps 5-8 (${painted})`);
await page.evaluate(() => window.__wrMock.emit('arp.patternLength', 12));
await sleep(150);
const arpDim = await page.evaluate(() => document.querySelectorAll('.ast.beyond').length);
check(arpDim === 4, `arp.patternLength=12 dims 4 cells (${arpDim})`);
// accent amount scales the accent bars
const accH = () => page.evaluate(() => getComputedStyle(document.querySelector('.ast.acc .asc i') || document.body).height);
await page.click('.ast[data-key="arp.step1"] .asc');   // On -> Accent
await page.evaluate(() => window.__wrMock.emit('arp.accent', 0)); await sleep(120);
const h0 = await accH();
await page.evaluate(() => window.__wrMock.emit('arp.accent', 1)); await sleep(120);
const h1 = await accH();
check(parseFloat(h0) === 14 && parseFloat(h1) === 24, `accent bars scale with arp.accent (${h0} at 0%, ${h1} at 100%)`);
await page.click('[data-ui="presetMenu"]');
await page.click('.menu .mi:has-text("Midnight Arp")');
await sleep(400);
const arpProbs = await layoutProblems();
check(arpProbs.length === 0, 'arp tab layout clean with a pattern loaded' + (arpProbs.length ? ':\n      ' + arpProbs.join('\n      ') : ''));
await page.screenshot({ path: path.join(outDir, 'tab-arp-pattern@2x.png') });

// ---- matrix: route a slot
await page.click('.tab[data-tab="matrix"]');
await page.click('.dd[data-key="mod3.src"]');
await page.click('.menu .mi:has-text("Velocity")');
await page.click('.dd[data-key="mod3.dst"]');
await sleep(60);
await page.screenshot({ path: path.join(outDir, 'menu-matrix-dst@2x.png') });
await page.click('.menu .mi:has-text("Reverb Mix")');
const sl = await page.locator('.sl[data-key="mod3.amt"]').boundingBox();
await page.mouse.click(sl.x + sl.width * 0.8, sl.y + sl.height / 2);
await sleep(100);
const row3 = await page.evaluate(() => {
  const r = document.querySelector('.mr[data-slot="3"]');
  return { act: r.classList.contains('act'), warn: getComputedStyle(r.querySelector('.warn')).visibility, mv: r.querySelector('.mv').textContent };
});
check(row3.act && row3.warn === 'visible' && /^\+/.test(row3.mv), `matrix slot 3 routes Velocity -> Reverb Mix with a warning (${JSON.stringify(row3)})`);
await page.screenshot({ path: path.join(outDir, 'tab-matrix-routed@2x.png') });

// ---- macro rename
await page.evaluate(() => { window.__wrLog.length = 0; });
await page.dblclick('[data-ui="macroLabel0"]');
await page.keyboard.press('Meta+A');
await page.keyboard.type('Shimmer');
await page.keyboard.press('Enter');
await sleep(120);
lg = await page.evaluate(() => window.__wrLog.filter((e) => e[0] === 'macroName'));
const ml = await page.textContent('[data-ui="macroLabel0"]');
check(lg.length === 1 && lg[0][1] === 0 && lg[0][2] === 'Shimmer' && ml === 'Shimmer', `macro rename calls wrSetMacroName (${JSON.stringify(lg)}, label "${ml}")`);

// ---- presets: menu, load, prev/next, save
await page.click('[data-ui="presetMenu"]');
await sleep(80);
await page.screenshot({ path: path.join(outDir, 'menu-presets@2x.png') });
await page.click('.menu .mi:has-text("C64 Filter Bass")');
await sleep(300);
let pname = await page.textContent('.pbox .nm');
const ftype = await page.textContent('.dd[data-key="filter.type"]');
check(pname === 'C64 Filter Bass' && ftype === 'SID LP', `loading "C64 Filter Bass" updates name and params (${pname}, filter ${ftype})`);
await page.click('.pbox .arr:last-child');
await sleep(300);
pname = await page.textContent('.pbox .nm');
check(pname === 'AY Buzz Bass', `next preset -> ${pname}`);
await page.click('[data-ui="catFilter"]');
await page.click('.menu .mi:has-text("Pad")');
await page.click('.pbox .arr:first-child');
await sleep(300);
pname = await page.textContent('.pbox .nm');
check(pname === 'Vapor Pad', `category filter Pad + prev (from outside the list) -> last Pad: ${pname}`);
// tweak, then the EDITED flag shows
const lv = await page.locator('.cell[data-key="oscA.level"] .ctl').boundingBox();
await page.mouse.move(lv.x + lv.width / 2, lv.y + lv.height / 2);
await page.mouse.down(); await page.mouse.move(lv.x + lv.width / 2, lv.y - 20); await page.mouse.up();
await sleep(200);
const dirty = await page.evaluate(() => document.querySelector('.pbox').classList.contains('dirty'));
check(dirty, 'editing a parameter marks the preset EDITED');
// save with an empty name -> inline error, no bridge call
await page.evaluate(() => { window.__wrLog.length = 0; });
await page.click('[data-ui="save"]');
await page.fill('.sname', '');
await page.click('[data-ui="saveOk"]');
await sleep(80);
const toastErr = await page.evaluate(() => document.querySelector('.toast').classList.contains('show'));
check(toastErr && (await page.evaluate(() => window.__wrLog.filter((e) => e[0] === 'save').length)) === 0, 'empty name shows an inline error');
await page.fill('.sname', 'My Test Pad');
await page.click('[data-ui="saveCat"]');
await page.click('.menu .mi:has-text("Pad")');
await sleep(60);
await page.screenshot({ path: path.join(outDir, 'save-form@2x.png') });
await page.press('.sname', 'Enter');
await sleep(300);
lg = await page.evaluate(() => window.__wrLog.filter((e) => e[0] === 'save'));
pname = await page.textContent('.pbox .nm');
const saving = await page.evaluate(() => document.querySelector('.pre').classList.contains('saving'));
check(lg.length === 1 && lg[0][1] === 'My Test Pad' && lg[0][2] === 'Pad' && pname === 'My Test Pad' && !saving, `save through the inline form (${JSON.stringify(lg)})`);
const listed = await page.evaluate(() => window.wrGetPresets().then((l) => l.some((p) => p.name === 'My Test Pad' && !p.factory)));
check(listed, 'saved preset appears in the preset list');
// Init
await page.click('[data-ui="init"]');
await sleep(300);
pname = await page.textContent('.pbox .nm');
check(pname === 'Init', `Init -> ${pname}`);

// ---- musical typing (standalone): synthetic key events, since Playwright can't toggle Caps Lock state
const key = (type, code, init = {}, target = 'body') => page.evaluate(([type, code, init, target]) => {
  const ev = new KeyboardEvent(type, Object.assign({ code, key: code, bubbles: true, cancelable: true, modifierCapsLock: true }, init));
  document.querySelector(target).dispatchEvent(ev);
  return ev.defaultPrevented;
}, [type, code, init, target]);
const kbdText = () => page.evaluate(() => { const k = document.querySelector('[data-ui="kbd"]'); return getComputedStyle(k).display === 'none' ? null : k.textContent; });
const notes = () => page.evaluate(() => window.__wrLog.filter((e) => /note|Notes/.test(e[0])));
check(/Caps Lock/.test(await kbdText() || ''), `standalone shows the Caps Lock hint ("${await kbdText()}")`);
await key('keydown', 'CapsLock');
let kt = await kbdText();
check(/KEYBOARD ON/.test(kt) && /C3/.test(kt) && /VEL 100/.test(kt), `Caps Lock on shows the keyboard status ("${kt}")`);
await page.evaluate(() => { window.__wrLog.length = 0; });
const pA = await key('keydown', 'KeyA');
const pRep = await key('keydown', 'KeyA', { repeat: true });
const lit = await page.evaluate(() => document.querySelector('[data-ui="kbd"]').classList.contains('hit'));
await key('keydown', 'KeyX');
kt = await kbdText();
await key('keyup', 'KeyA');
await key('keydown', 'KeyK'); await key('keyup', 'KeyK');
await key('keydown', 'KeyC'); await key('keydown', 'KeyS'); await key('keyup', 'KeyS');
const pMeta = await key('keydown', 'KeyA', { metaKey: true });
let nl = await notes();
check(pA && pRep && lit && JSON.stringify(nl) === JSON.stringify([['noteOn', 60, 100 / 127], ['noteOff', 60], ['noteOn', 84, 100 / 127], ['noteOff', 84], ['noteOn', 74, 80 / 127], ['noteOff', 74]]) && !pMeta,
  `A plays C3, repeat ignored, X octave up still releases 60, K = C+12, C lowers velocity, Cmd ignored (${JSON.stringify(nl)}; status "${kt}")`);
// text field focused: keys type, no notes
await page.evaluate(() => { window.__wrLog.length = 0; });
await page.dblclick('[data-ui="macroLabel1"]');
const pInput = await key('keydown', 'KeyA', {}, '.mlin');
await page.keyboard.press('Escape');
nl = await notes();
const ml1 = await page.textContent('[data-ui="macroLabel1"]');
// (the real Escape press reports Caps Lock off, so an allNotesOff is expected here)
check(!pInput && !nl.some((e) => e[0] === 'noteOn') && ml1 !== '', `no notes while a text field has focus (prevented ${pInput}, notes ${JSON.stringify(nl)}, label "${ml1}")`);
// Caps Lock off and window blur release everything; keys do nothing with Caps Lock off
await page.evaluate(() => { window.__wrLog.length = 0; });
await key('keydown', 'KeyD');
await key('keyup', 'CapsLock', { modifierCapsLock: false });
kt = await kbdText();
const pOff = await key('keydown', 'KeyA', { modifierCapsLock: false });
await key('keydown', 'KeyF');
await page.evaluate(() => window.dispatchEvent(new Event('blur')));
nl = await notes();
check(nl.length === 4 && nl[0][0] === 'noteOn' && nl[1][0] === 'allNotesOff' && nl[2][0] === 'noteOn' && nl[3][0] === 'allNotesOff' && !pOff && /Caps Lock/.test(kt),
  `Caps Lock off / blur send all-notes-off, keys idle with Caps Lock off (${JSON.stringify(nl.map((e) => e[0]))})`);
await key('keyup', 'KeyF');
// octave and velocity clamps
for (let i = 0; i < 10; i++) await key('keydown', 'KeyZ');
const lowName = (await kbdText()).match(/·\s+(C-?\d+)\s+·/)?.[1];
for (let i = 0; i < 14; i++) await key('keydown', 'KeyX');
const hiName = (await kbdText()).match(/·\s+(C-?\d+)\s+·/)?.[1];
await page.evaluate(() => { window.__wrLog.length = 0; });
await key('keydown', 'Quote'); await key('keyup', 'Quote');
const hiNote = (await notes())[0]?.[1];
for (let i = 0; i < 8; i++) await key('keydown', 'KeyV');
const vHi = (await kbdText()).match(/VEL (\d+)/)?.[1];
for (let i = 0; i < 9; i++) await key('keydown', 'KeyC');
const vLo = (await kbdText()).match(/VEL (\d+)/)?.[1];
check(lowName === 'C-2' && hiName === 'C7' && hiNote === 125 && vHi === '127' && vLo === '1', `octave clamps C-2..C7 (top note ${hiNote}), velocity 1..127 (${lowName} ${hiName} ${vHi} ${vLo})`);
for (let i = 0; i < 5; i++) await key('keydown', 'KeyZ');
for (let i = 0; i < 5; i++) await key('keydown', 'KeyV');
await key('keydown', 'KeyA'); await key('keydown', 'KeyD'); await key('keydown', 'KeyG');
await sleep(120);
await page.screenshot({ path: path.join(outDir, 'keyboard-on@2x.png'), clip: { x: 0, y: 500, width: 1200, height: 260 } });
await key('keyup', 'KeyA'); await key('keyup', 'KeyD'); await key('keyup', 'KeyG');
await key('keyup', 'CapsLock', { modifierCapsLock: false });

// ---- output limiter light
const limState = () => page.evaluate(() => document.querySelector('[data-ui="limit"]').className);
await page.evaluate(() => { window.__wrMock.limit = 0; });
await sleep(500);
const l0 = await limState();
await page.evaluate(() => { window.__wrMock.limit = 1.2; });
await sleep(120);
const l1 = await limState();
await page.evaluate(() => { window.__wrMock.limit = 4.5; });
await sleep(120);
const l2 = await limState();
await page.hover('[data-ui="limit"]');
await sleep(80);
const limTip = await page.evaluate(() => { const t = document.querySelector('.tip.show'); if (!t) return null; const r = t.getBoundingClientRect(); return { text: t.textContent, inside: r.left >= 0 && r.right <= 1200 && r.top >= 0 }; });
await page.screenshot({ path: path.join(outDir, 'limit-on@2x.png'), clip: { x: 860, y: 0, width: 340, height: 100 } });
await page.evaluate(() => { window.__wrMock.limit = 0; });
await sleep(250);
const lHeld = await limState();
await sleep(400);
const lOff = await limState();
await page.mouse.move(600, 400);
check(l0 === 'lim' && l1 === 'lim on' && l2 === 'lim on hot' && /reducing by 4\.5 dB: lower Volume/.test(limTip?.text || '') && limTip.inside && lHeld !== 'lim' && lOff === 'lim',
  `LIMIT light: idle / >0.5 dB / >3 dB red, held ~400 ms, tooltip on canvas (${l0} | ${l1} | ${l2} | held: ${lHeld} | ${lOff}; "${limTip?.text}")`);
await page.evaluate(() => { window.__wrMock.limit = null; });

// ---- noise post-filter toggle
await page.evaluate(() => { window.__wrLog.length = 0; });
await page.click('.ledb[data-key="noise.postFilter"]');
await sleep(60);
lg = await page.evaluate(() => window.__wrLog.filter((e) => e[1] === 505));
check(lg.length === 3 && lg[1][2] === 1, `POST FILTER toggles noise.postFilter (${JSON.stringify(lg)})`);

// ---- vowel filter: formant picture + current vowel letter from the cutoff text
await page.click('.dd[data-key="filter.type"]');
await page.click('.menu .mi:has-text("Vowel")');
const vowelAt = async (hz) => {
  await page.evaluate((v) => window.__wrMock.emit('filter.cutoff', v), Math.log(hz / 20) / Math.log(1000));
  await sleep(150);
  return page.evaluate(() => document.querySelector('[data-ui="vowel"] b.cur')?.textContent);
};
const vowels = [await vowelAt(200), await vowelAt(420), await vowelAt(730), await vowelAt(1900), await vowelAt(4000)];
const vowelShown = await page.evaluate(() => getComputedStyle(document.querySelector('[data-ui="vowel"]')).display !== 'none');
await vowelAt(730);
await page.screenshot({ path: path.join(outDir, 'filter-vowel@2x.png'), clip: { x: 670, y: 70, width: 260, height: 230 } });
check(vowelShown && vowels.join('') === 'uoaei', `Vowel type shows u/o/a/e/i across 200 Hz..4 kHz (${vowels.join(' ')})`);
await page.click('.dd[data-key="filter.type"]');
await page.click('.menu .mi:has-text("Ladder")');
await sleep(80);
const vowelHidden = await page.evaluate(() => getComputedStyle(document.querySelector('[data-ui="vowel"]')).display === 'none');
check(vowelHidden, 'vowel letters hide for other filter types');

// ---- the longest division labels fit every stepper/dropdown
const divKeys = ['lfo1.div', 'lfo2.div', 'arp.div', 'seq.div', 'pump.div', 'delay.divL', 'delay.divR'];
await page.evaluate(() => { window.__wrMock.emit('lfo1.sync', 1); window.__wrMock.emit('delay.sync', 1); window.__wrMock.emit('seq.sync', 1); });
for (const label of ['32 bars', '16 bars', '1/16 D', '1/32 T']) {
  await page.evaluate(([keys, label]) => keys.forEach((k) => window.wrGetParams().then((l) => { const p = l.find((x) => x.key === k); window.__wrMock.emit(k, p.labels.indexOf(label)); })), [divKeys, label]);
  await sleep(150);
  const probs = [];
  for (const t of ['fx', 'era', 'tracker', 'arp']) { await page.click(`.tab[data-tab="${t}"]`); await sleep(60); probs.push(...await layoutProblems()); }
  check(probs.length === 0, `division "${label}" fits everywhere` + (probs.length ? ':\n      ' + probs.join('\n      ') : ''));
}
await page.click('.tab[data-tab="tracker"]');
await page.screenshot({ path: path.join(outDir, 'divisions-32bars@2x.png') });

// ---- tab persistence
await page.click('.tab[data-tab="arp"]');
await page.reload();
await page.waitForFunction(() => window.__wrReady === true);
await sleep(200);
const selTab = await page.evaluate(() => document.querySelector('.tab.sel').dataset.tab);
check(selTab === 'arp', `selected tab survives reload (${selTab})`);

// final screenshots in a "busy" state
await page.evaluate(() => { window.__wrMock.automation = false; });
for (const [name, tab] of [['Juno Strings', 'fx'], ['NES Square Lead', 'tracker'], ['DX Tine EP', 'fm'], ['Outrun Lead', 'era']]) {
  await page.click('[data-ui="presetMenu"]');
  await page.click(`.menu .mi:has-text("${name}")`);
  await sleep(400);
  await page.click(`.tab[data-tab="${tab}"]`);
  await sleep(200);
  const probs = await layoutProblems();
  check(probs.length === 0, `layout clean with "${name}" on ${tab}` + (probs.length ? ':\n      ' + probs.join('\n      ') : ''));
  await page.screenshot({ path: path.join(outDir, `preset-${name.toLowerCase().replace(/\W+/g, '-')}@2x.png`) });
}

check(errors.length === 0, 'no page errors or console errors/warnings' + (errors.length ? ':\n      ' + errors.join('\n      ') : ''));
await ctx.close();

// ------------------------------------------------------------------ 1x
const one = await openPage(1);
await one.page.screenshot({ path: path.join(outDir, 'main@1x.png') });
check(one.errors.length === 0, 'no errors at 1x');
await one.ctx.close();

// ------------------------------------------------------------------ inside a DAW: no musical typing
const daw = await openPage(1, () => { window.__wrMockStandalone = false; });
const dawKbd = await daw.page.evaluate(() => getComputedStyle(document.querySelector('[data-ui="kbd"]')).display);
const dawPrevented = await daw.page.evaluate(() => {
  window.__wrLog.length = 0;
  const evs = ['CapsLock', 'KeyA'].map((code) => { const ev = new KeyboardEvent('keydown', { code, key: code, bubbles: true, cancelable: true, modifierCapsLock: true }); document.body.dispatchEvent(ev); return ev.defaultPrevented; });
  return evs[1] || window.__wrLog.some((e) => /note/i.test(e[0]));
});
check(dawKbd === 'none' && !dawPrevented, 'not standalone: no keyboard hint, Caps Lock keys pass through to the host');
check(daw.errors.length === 0, 'no errors in DAW mode');
await daw.ctx.close();

await browser.close();
console.log(`\nscreenshots in ${outDir}`);
if (failures.length) { console.log(`${failures.length} failure(s)`); process.exit(1); }
console.log('all checks passed');
