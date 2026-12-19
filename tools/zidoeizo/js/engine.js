// VJ-style renderer. Uses only two colors (A/B) plus opacity between them.
(function (root) {
  'use strict';
  const S = 1080;

  function mulberry32(a) { return function () { a |= 0; a = (a + 0x6d2b79f5) | 0; let t = Math.imul(a ^ (a >>> 15), 1 | a); t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t; return ((t ^ (t >>> 14)) >>> 0) / 4294967296; }; }
  function hash(...n) { let h = 2166136261; for (const x of n) { h ^= x | 0; h = Math.imul(h, 16777619); h ^= h >>> 13; } return h >>> 0; }
  const pickArr = (rng, a) => a[Math.floor(rng() * a.length)];
  const rand = (rng, a, b) => a + (b - a) * rng();
  function weighted(rng, entries) { let t = 0; for (const e of entries) t += e[1]; let r = rng() * t; for (const e of entries) { r -= e[1]; if (r <= 0) return e[0]; } return entries[0][0]; }

  function hexRgb(h) { h = h.replace('#', ''); return [parseInt(h.slice(0, 2), 16), parseInt(h.slice(2, 4), 16), parseInt(h.slice(4, 6), 16)]; }
  function mix(a, b, t) { return 'rgb(' + a.map((v, i) => Math.round(v + (b[i] - v) * t)).join(',') + ')'; }
  function css(a) { return 'rgb(' + a.join(',') + ')'; }

  const measureCanvas = (typeof OffscreenCanvas !== 'undefined') ? new OffscreenCanvas(8, 8) : document.createElement('canvas');
  const MC = measureCanvas.getContext('2d');
  function fontStr(f, px) { return f.weight + ' ' + Math.max(1, px).toFixed(1) + 'px ' + f.family; }
  // metrics at given px
  function measure(f, text, px) {
    MC.font = fontStr(f, px);
    const m = MC.measureText(text);
    const asc = m.actualBoundingBoxAscent || px * 0.72, desc = m.actualBoundingBoxDescent || px * 0.02;
    return { w: m.width, asc, desc, h: asc + desc, l: m.actualBoundingBoxLeft || 0, r: m.actualBoundingBoxRight || m.width };
  }
  // font size that fits text in box w x h
  function fit(f, text, w, h) {
    const base = 200; const m = measure(f, text, base);
    if (!m.w || !m.h) return 10;
    return Math.max(4, Math.min(base * w / m.w, h ? base * h / m.h : Infinity));
  }
  // layout object for a centered text at (cx, cy) in box
  function textBlock(f, text, cx, cy, w, h) {
    const px = fit(f, text, w, h);
    const m = measure(f, text, px);
    return { f, text, px, x: cx - m.w / 2, y: cy + (m.asc - m.desc) / 2, w: m.w, h: m.h, asc: m.asc };
  }
  function drawText(ctx, b, mode, lw) {
    ctx.font = fontStr(b.f, b.px);
    ctx.textBaseline = 'alphabetic'; ctx.textAlign = 'left';
    if (mode === 'stroke') { ctx.lineWidth = lw || Math.max(2, b.px / 40); ctx.lineJoin = 'round'; ctx.strokeText(b.text, b.x, b.y); }
    else ctx.fillText(b.text, b.x, b.y);
  }

  // ---- ink / knock helpers (layer drawn in fg, knock = transparent hole showing bg) ----
  let INK_MUL = 1; // per-element density multiplier (used by the 'element' envelope mode)
  function ink(ctx, alpha) { ctx.globalCompositeOperation = 'source-over'; ctx.globalAlpha = (alpha == null ? 1 : alpha) * INK_MUL; ctx.fillStyle = ctx.strokeStyle = '#000'; }
  // 16th-note zoom pulse with blur: scale grows 1 -> 1+Z each 16th, blur is strongest at the burst
  // every 16th note the scale steps up and holds: 1 -> 1+Z -> 1+2Z -> ... (keeps growing, never loops back within a scene)
  // Random zoom walk, one move per 16th note: grow one step / grow x2 / shrink /2 / shrink /4 / back to base size.
  // Stop-motion bars jump at the 16th and hold; smooth bars tween to the new size over the 16th.
  function zoomLevels(fc, Z, salt, k) {
    const E = fc.energy || 1, base = (fc.n16 || 0) - k; const out = [];
    let z = 1;
    for (let j = 0; j <= k; j++) {
      const r = (hash(fc.seed || 0, base + j, 6007 + (salt | 0)) % 1000) / 1000;
      if (r < 0.34) z *= 1 + Z * E;          // keep growing (current motion)
      else if (r < 0.56) z *= 2;             // x2
      else if (r < 0.70) z /= 2;             // shrink
      else if (r < 0.82) z /= 4;             // shrink x4
      else z = 1;                            // back to the starting size
      z = Math.max(0.22, Math.min(4.5, z));
      out.push(z);
    }
    return out;
  }
  function zoomPulse(fc, Z, salt) {
    const p = fc.p16 == null ? fc.phase : fc.p16;
    const k = Math.max(0, fc.k16 || 0);     // 16ths already elapsed in this scene
    const lv = zoomLevels(fc, Z, salt, k);
    const cur = lv[k], prev = k ? lv[k - 1] : 1;
    if (!fc.smooth) return { z: cur, e: 1 };
    const e = p < 0.5 ? 4 * p * p * p : 1 - Math.pow(-2 * p + 2, 3) / 2;
    return { z: prev + (cur - prev) * e, e };
  }
  function knock(ctx, alpha) { ctx.globalCompositeOperation = 'destination-out'; ctx.globalAlpha = alpha == null ? 1 : alpha; ctx.fillStyle = ctx.strokeStyle = '#000'; }

  class Engine {
    constructor() {
      this.layer = (typeof OffscreenCanvas !== 'undefined') ? new OffscreenCanvas(S, S) : Object.assign(document.createElement('canvas'), { width: S, height: S });
      this.L = this.layer.getContext('2d');
      this.cache = new Map();
      this.coverMasks = null;
    }
    setup(o) {
      Object.assign(this, o);
      this.beatSec = 60 / this.bpm;
      const off = this.offset || 0;
      const ib = Math.max(1, Math.min(4, this.introBeats || 1)); // first info display: 1-4 beats ending on bar 1 beat 4
      this.videoStart = off + (4 - ib) * this.beatSec; // 1 beat -> starts on the 4th beat of bar 1, 4 beats -> on the 1st
      let last = Math.floor((this.duration - off) / this.beatSec - 1e-6);
      if ((this.duration - off) - last * this.beatSec < this.beatSec * 0.5) last -= 1;
      this.outroBeat = Math.max(4, last);
      // first info display = [video start (bar 1, beat 5 - introBeats), beat 4 + introExt]; length introBeats + introExt = 1..8 beats
      // introExt may be negative: the band can be moved left so the visuals start inside bar 1 (songs starting on beat 2-4)
      this.introExt = Math.max(1 - ib, Math.min(8 - ib, Math.round(this.introExt || 0)));
      this.introEnd = 4 + this.introExt; // beat index where the main visuals start
      const ob = Math.max(1, Math.min(8, this.outroBeats || 1)); // final info display: last 1-8 beats (max 2 bars)
      this.outroStart = off + Math.max(this.introEnd, this.outroBeat - (ob - 1)) * this.beatSec;
      if (this.noOutro) this.outroStart = Infinity; // Playlist mode: no final info display (normal visuals to the end)
      this.videoDur = Math.max(0.1, this.duration - this.videoStart);
      this.A = hexRgb(this.colorA); this.B = hexRgb(this.colorB);
      // per-section colors (展開のカラー): a change is used only when it comes 1 bar or more after the previous change
      this.colorPlan = Engine.colorPlan(this.sections, { A: this.colorA, B: this.colorB }, 4 - ib);
      this.colorSteps = this.colorPlan.changes.map((c) => ({ pos: c.pos, A: hexRgb(c.A), B: hexRgb(c.B), fade: c.fade || 0 }));
      this.cache.clear(); this._envSeq = null;
      this.tokens = this.buildTokens();
      // sections (展開): [{bar, div, env}] -> beat ranges with cumulative step offsets
      const pos = (r) => (r.bar - 1) * 4 + ((r.beat || 1) - 1) + ((r.sub || 1) - 1) / 4; // sections can start on any beat, or on a 16th inside a beat (拍内 = sub 1-4)
      const raw = (this.sections && this.sections.length ? this.sections : [{ bar: 1, div: 1, env: 'inherit' }]).slice().sort((a, b) => pos(a) - pos(b));
      const secs = [];
      for (const r of raw) {
        const sb = secs.length ? Math.max(0, pos(r)) : 0;
        const mul = r.spd === 0.5 || r.spd === 2 ? r.spd : 1; // BPM 1/2 / 標準 / 倍速 for this section (the shown BPM stays the same)
        if (secs.length && sb <= secs[secs.length - 1].sb) { Object.assign(secs[secs.length - 1], { div: r.div, env: r.env, dyn: r.dyn, mul }); continue; }
        secs.push({ sb, div: r.div || 1, env: r.env || 'inherit', dyn: r.dyn || 'normal', mul });
      }
      // off = step index at the section start, voff = "virtual" beats (tempo-scaled) at the section start
      for (let i = 0; i < secs.length; i++) {
        const p = secs[i - 1];
        secs[i].off = i ? p.off + Math.ceil((secs[i].sb - p.sb) * p.div * p.mul - 1e-9) : 0;
        secs[i].voff = i ? p.voff + (secs[i].sb - p.sb) * p.mul : 0;
      }
      this.secs = secs;
      this.buildEnergy();
      if (this.cover && !this.coverMasks) this.prepareCover(this.cover);
      if (!this.cover) this.coverMasks = null;
    }
    buildTokens() {
      const items = this.items.filter((x) => x.on && x.value);
      const tk = [];
      const add = (t, w) => { t = String(t).trim(); if (t && t.length <= 48) tk.push([t, w]); else if (t) tk.push([t.slice(0, 44) + '…', w * 0.5]); };
      for (const it of items) {
        if (it.value.indexOf('\n') >= 0) {
          const ls = it.value.split('\n').map((x) => x.trim()).filter(Boolean);
          if (ls.length > 1 && ls.length <= 5 && ls.every((x) => x.length <= 28)) tk.push([ls.join('\n'), 1.6]);
          for (const l of ls) add(l, 0.8);
          continue;
        }
        const w = it.key === 'file' ? 6 : it.key === 'TITLE' || it.key === 'ARTIST' ? 3 : 1;
        add(it.value, w);
        if (it.value.length <= 14 && it.key !== 'file') add(it.label + ' ' + it.value, 0.6);
        if (it.key === 'file' || it.key === 'TITLE') {
          const words = it.value.split(/[\s_\-]+/).filter((x) => x.length > 1);
          if (words.length > 1) for (const wd of words) add(wd, 1.2);
        }
      }
      if (!tk.length) { tk.push(['+', 1]); this.noText = true; } else this.noText = false; // no visible text: only shape-based mains are picked (see NOTEXT); '+' is a safe filler for small labels
      return tk;
    }
    // ---- bar dynamics (緩急): energy per bar, alternating calm / dynamic ----
    buildEnergy() {
      // per beat (sections may start mid-bar); per 16th when a section starts inside a beat (拍内 2-4)
      const res = this.secs.some((s2) => Math.abs(s2.sb - Math.round(s2.sb)) > 1e-9) ? 4 : 1;
      const barSec = this.beatSec / res, nb = (Math.ceil((this.duration - (this.offset || 0)) / this.beatSec) + 16) * res;
      // モーション is set per section (展開) and applies to every bar of that section:
      // 'none' = no movement (fixed), 'half' = x0.5, 'normal' = x1 (標準), 'strong' = x2
      const LVL = { none: 0, half: 0.5, normal: 1, strong: 2, off: 1 };
      const E = new Float32Array(nb), R = new Float32Array(nb), cum = new Float64Array(nb + 1);
      for (let b = 0; b < nb; b++) {
        let sec = this.secs[0]; for (const s2 of this.secs) if (b / res + 1e-9 >= s2.sb) sec = s2;
        const v = LVL[sec.dyn || 'normal']; E[b] = v == null ? 1 : v;
        R[b] = E[b] * (sec.mul || 1); // movement runs at the section's tempo (1/2 = half speed, 倍速 = double)
        cum[b + 1] = cum[b] + R[b] * barSec;
      }
      this._E = E; this._R = R; this._cum = cum; this._barSec = barSec; this._Eres = res;
    }
    // per bar: 'stop' (everything moves frame-by-frame on 16ths) or 'smooth' (everything tweens). Never mixed in one bar.
    motionAt() { return 'smooth'; } // motion is always smooth (stop-motion removed)
    fcExtra(at) {
      const rel = at - (this.offset || 0), bs = this._barSec;
      const b = Math.max(0, Math.min(this._E.length - 1, Math.floor(rel / bs)));
      const speed = this._E[b];
      const mt = this._cum[b] + this._R[b] * (rel - b * bs); // continuous (same rate as cum)
      const frozen = speed === 0, energy = frozen ? 1 : speed; // 'none': keep sizes, but stop all movement
      const q = this.vbeat(rel / this.beatSec) * 4; // 16ths at the section tempo
      return { energy, mt, n16: Math.floor(q + 1e-9), p16: ((q % 1) + 1) % 1, bar0: b, rep: Math.max(1, Math.round(energy)), frozen };
    }
    secAt(bf) { let sec = this.secs[0]; for (const s2 of this.secs) if (bf + 1e-9 >= s2.sb) sec = s2; return sec; }
    vbeat(bf) { const sec = this.secAt(bf); return sec.voff + (bf - sec.sb) * (sec.mul || 1); } // tempo-scaled beat position
    beatInfo(t) {
      const at = this.videoStart + t;
      const bf = (at - (this.offset || 0)) / this.beatSec;
      const beat = Math.floor(bf + 1e-9);
      const sec = this.secAt(bf), rate = sec.div * (sec.mul || 1); // steps per (real) beat
      const x = (bf - sec.sb) * rate; const ls = Math.floor(x + 1e-9);
      const stepDur = this.beatSec / rate;
      const vb = sec.voff + (bf - sec.sb) * (sec.mul || 1);
      return { at, beat, phase: bf - beat, intro: beat < this.introEnd, outro: at >= this.outroStart - 1e-6,
        step: sec.off + ls, sphase: Math.min(1, Math.max(0, x - ls)), div: sec.div, env: sec.env,
        stepAt: (this.offset || 0) + (sec.sb + ls / rate) * this.beatSec, stepDur, vb, vStep: sec.voff + ls / sec.div };
    }
    // ---- waveform window ----
    wave(at, P, L) {
      const d = this.mono, sr = this.sr; const out = new Float32Array(P);
      const c = Math.floor(at * sr); const st = c - (L >> 1); const blk = Math.max(1, Math.floor(L / P));
      const g = 1 / (this.peak || 1);
      for (let p = 0; p < P; p++) {
        let s = 0; const o = st + p * blk;
        for (let k = 0; k < blk; k++) { const v = d[o + k]; if (v) s += v; }
        out[p] = Math.max(-1, Math.min(1, (s / blk) * g * 1.6));
      }
      return out;
    }

    scene(beat, info) {
      const fk = this.primForce && !info.intro && !info.outro ? this.primForce(info.step) : null; // Playlist mode only (key held)
      const key = (info.intro ? 'i' : info.outro ? 'o' : 's' + info.step) + (fk ? '|' + fk : '');
      let sc = this.cache.get(key);
      if (!sc) {
        sc = (info.intro || info.outro) ? this.buildInfoScene(info.intro ? 'intro' : 'outro') : this.buildScene(info.step);
        if (!sc.info) sc.hudHide = this.hudCheck(sc.ops, info.stepAt, info.stepDur);
        this.cache.set(key, sc);
        if (this.cache.size > 64) this.cache.delete(this.cache.keys().next().value);
      }
      return sc;
    }

    // random envelope: each quarter note gets one of the 3 patterns, never the same as the previous beat
    randomEnv(beat) {
      const M = ['decay', 'hold', 'rise'];
      if (!this._envSeq || this._envSeed !== this.seed) { this._envSeq = []; this._envSeed = this.seed; }
      const q = this._envSeq;
      for (let b = q.length; b <= beat; b++) {
        if (b === 0) { q.push(M[hash(this.seed, 0, 313) % 3]); continue; }
        const opts = M.filter((m) => m !== q[b - 1]);
        q.push(opts[hash(this.seed, b, 313) % 2]);
      }
      return q[Math.max(0, beat)];
    }
    pickToken(rng, multi) { const t = weighted(rng, this.tokens); return multi ? t : t.replace(/\n/g, ' '); }

    // the main elements this SEED may pick, with their weights (also the pool for the Playlist keys)
    mainWeights(seed) {
      if (seed == null) seed = this.seed;
      const W = [['huge', 20], ['stack', 11], ['split', 11], ['grid', 7], ['wave', 16], ['cover', 0], ['scatter', 6], ['flat', 14],
        ['glitch', 9], ['marquee', 9], ['tunnel', 8], ['ring', 7], ['radial', 8], ['barcode', 7], ['checker', 7], ['counter', 6], ['halftone', 7], ['flip', 6], ['rain', 6], ['wipe', 7], ['tile', 6],
        ['swarm', 9], ['explode', 7], ['ticks', 6], ['cluster', 6], ['build', 8], ['label', 7], ['gauge', 7], ['corridor', 6], ['speed', 6], ['confetti', 6], ['vertical', 6], ['terminal', 6], ['letterbox', 6], ['typewriter', 7],
        ['roughFrame', 6], ['dotPath', 6], ['splash', 7], ['dashField', 6], ['streaks', 6], ['stamp', 6], ['annotate', 6], ['lineDraw', 6], ['slashes', 6],
        ['cropLabel', 7], ['fan', 6], ['neonLines', 6], ['noiseBars', 5], ['diagBands', 6], ['smear', 6], ['lowres', 6], ['datamosh', 6], ['scanTear', 6], ['brackets', 6], ['spec', 6],
        ['fanHorizon', 6], ['ringStack', 6], ['drip', 6], ['softBars', 5], ['pylon', 6], ['facets', 6], ['wordCards', 7], ['repeatBand', 7], ['skylineArc', 6], ['crownRing', 6], ['brickCorridor', 6], ['endCard', 6],
        ['octCorridor', 6], ['slitScan', 6], ['moonPair', 5], ['lightBank', 6], ['spokesUp', 5], ['porthole', 5], ['limbTitle', 6], ['quoteCard', 6], ['whisperWord', 5],
        ['chevronMesh', 6], ['chevronRush', 6], ['zebraTunnel', 6], ['triLadder', 6], ['moireCloth', 5], ['hexLines', 6], ['bendStripes', 6], ['chevronField', 6], ['kaleidoLines', 6], ['arcStack', 5], ['triMosaic', 6], ['lineCorner', 5], ['discWall', 6], ['laserCross', 6], ['laserFan', 6], ['laserCurtain', 6], ['laserBounce', 5], ['laserPlane', 5], ['wireCube', 6], ['boxRoom', 6], ['frameNest', 6], ['lineBevel', 5], ['ringMoire', 6], ['dataWall', 6], ['cubeNet', 5], ['outlineTunnel', 6], ['discPop', 6], ['crossMarks', 5], ['ridges', 6], ['sticks', 5], ['hubSpokes', 5], ['sunRays', 5], ['ringBowl', 5], ['lollipops', 5], ['rockPack', 5], ['circlePack', 5], ['stairBars', 5], ['hatchDisc', 5], ['brickLines', 5], ['blockTilt', 6], ['balance', 4], ['dotGridWave', 5], ['waveBall', 5], ['pickSticks', 5], ['dotSphere', 6],];
      // which looks this SEED may use is decided by its generation (Engine.SEED_GENERATIONS below), so older SEEDs never change
      const GEN = Engine.seedFeatures(seed);
      const NEW = !!GEN.newer; // SEED 100000 and up: newer sets, upgrades, overlays, post effects, bottom shapes, composition check
      if (GEN.newer && Engine.SET9) W.push(...Engine.SET9);
      if (GEN.set12 && Engine.SET12) W.push(...Engine.SET12); // SEED 200000 and up: the newest set
      const PRO = NEW && Engine.seedProfile ? Engine.seedProfile(seed | 0) : null;
      if (NEW && Engine.seedBias) for (let i = 0; i < W.length; i++) W[i] = [W[i][0], W[i][1] * Engine.seedBias(seed | 0, W[i][0])]; // each seed has its own favourites
      return { W, GEN, NEW, PRO };
    }
    // =============== random beat scene ===============
    buildScene(beat) {
      if (this.preview) return this.previewScene(beat);
      const OFF = this.off || new Set(); const on = (id) => !OFF.has(id);
      const rng = mulberry32(hash(this.seed, beat, 77));
      const ops = [];
      // decide the wave "wipe" (panel / strip) first; if one is used, the main layer behind it
      // must not be an expression with a motif in the middle of the screen
      const secR = rng();
      // artwork quota: when a jacket image exists, every ~11th step (9%, evenly spread with a per-seed offset)
      // is an artwork scene. Without an image those steps simply get other expressions (no blank).
      const COVER_SHARE = 0.09, off = (hash(this.seed, 4242) % 1000) / 1000;
      const coverSlot = Math.floor((beat + off) * COVER_SHARE) !== Math.floor((beat - 1 + off) * COVER_SHARE);
      const forceCover = !!this.coverMasks && coverSlot && on('m:cover');
      let wipe = forceCover ? null : secR < 0.3 ? 'panel' : secR < 0.55 ? 'strip' : null;
      if (wipe && !on('w:' + wipe)) wipe = null;
      const { W, GEN, NEW, PRO } = this.mainWeights();
      const CENTER = Engine.CENTER_MOTIF;
      let W2 = W.filter((e) => on('m:' + e[0]) && e[1] > 0);
      if (!W2.length) W2 = [['huge', 1]]; // everything switched off -> plain big text
      if (this.noText) { const W3 = W2.filter((e) => Engine.NOTEXT.has(e[0])); if (W3.length) W2 = W3; } // VJ use without any text
      let Wc = wipe ? W2.filter((e) => !CENTER.has(e[0]) && e[0] !== 'flat' && (wipe === 'strip' || e[0] !== 'wave')) : W2;
      if (!Wc.length) { wipe = null; Wc = W2; }
      let prim = forceCover ? (rng(), 'cover') : weighted(rng, Wc);
      // Playlist mode only (primFix is never set in ZIDOEIZO mode): a repeated phrase shows the same main element as its
      // first time at the same place. Only the main element; the random numbers drawn stay the same, so wipe / layers /
      // effects of this step are still its own (a wipe that cannot go with that element is left out).
      if (this.primFix) {
        const c = this.primFix(beat);
        if (c != null && c !== beat) {
          const keep = { pk: this._peekOnly, pf: this.primFix };
          this._peekOnly = true; this.primFix = null;
          let p2 = null; try { const r = this.buildScene(c); p2 = r && r.prim; } catch (e) { p2 = null; } finally { this._peekOnly = keep.pk; this.primFix = keep.pf; }
          if (p2 && (p2 !== 'cover' || this.coverMasks)) {
            prim = p2;
            if (wipe && (CENTER.has(prim) || prim === 'flat' || (wipe !== 'strip' && prim === 'wave'))) wipe = null;
          }
        }
      }
      // Playlist mode only (primForce is never set in ZIDOEIZO mode): a key held -> its element is the main one of this
      // step. No wipe over it (the element stays in view) and no flash (a key never brings a color inversion).
      const forced = this.primForce && !this._peekOnly ? this.primForce(beat) : null;
      if (forced && typeof this['op_' + ((NEW && Engine.UPGRADE && Engine.UPGRADE[forced]) || forced)] === 'function') { prim = forced; wipe = null; }
      if (this._peekOnly) return { prim }; // peekPrim(): only the choice of the main element is needed
      ops.push(this['op_' + ((NEW && Engine.UPGRADE && Engine.UPGRADE[prim]) || prim)](rng));
      const tag = (fn, k) => { fn.layer = k; return fn; };
      if (wipe === 'panel') ops.push(tag(this.op_wavePanel(rng), 'wipe'));
      else if (wipe === 'strip') ops.push(tag(this.op_flatStrip(rng), 'wipe'));
      if (['huge', 'wave', 'cover', 'grid'].includes(prim) && rng() < 0.55 && on('x:scatter') && !this.noText) ops.push(tag(this.op_scatter(rng, 1 + Math.floor(rng() * 2)), 'scatter'));
      // decoration overlays from the reference videos: only on sparse, airy mains (they turn into noise on dense op-art)
      const drng = mulberry32(hash(this.seed, beat, 909));
      if (Engine.SPARSE.has(prim) && drng() < 0.4) {
        const d = drng() < 0.5 ? 'marks' : 'beams';
        if (on('x:' + d)) ops.push(tag(d === 'marks' ? this.op_marksOverlay(drng) : this.op_beamsOverlay(drng), 'deco'));
      }
      if (NEW && Engine.OV2 && !Engine.NO_HUD.has(prim)) { // newer overlays (own random stream)
        const r4 = mulberry32(hash(this.seed, beat, 1313));
        if (r4() < 0.2 * PRO.ov) { const c = Engine.OV2.filter((k) => on('x:' + k)); if (c.length) ops.push(tag(this['op_ov_' + c[Math.floor(r4() * c.length)]](r4), 'deco')); }
      }
      const hud = this.op_hud(rng); if (on('x:hud') && !Engine.NO_HUD.has(prim)) ops.push(hud); // some mains hide the HUD (setting untouched)
      let post = rng() < 0.3 ? this.makePost(rng, null, OFF) : null;
      // keep combinations clean: no kaleidoscope on already-symmetric mains, no moiré screen on fine-line mains, no nesting on tunnels
      if (post && ((post.kind === 'kaleido' && Engine.SYMMETRIC.has(prim)) || (post.kind === 'moire' && Engine.FINE_LINES.has(prim)) || (post.kind === 'nest' && Engine.TUNNELS.has(prim)))) post = null;
      if (NEW && Engine.POSTS2) { // newer post effects (own random stream)
        const r3 = mulberry32(hash(this.seed, beat, 1515)), c = Engine.POSTS2.filter((k) => on('p:' + k));
        if (c.length) { const pick = c[Math.floor(r3() * c.length)]; if (post && r3() < 0.18 * PRO.post) post.kind = pick; else if (!post && r3() < 0.03 * PRO.post) post = this.makePost(r3, pick); }
      }
      if (post && Engine.NO_MIRROR && Engine.NO_MIRROR.has(prim) && /^(mirrorX|mirrorY|quad|kaleido)$/.test(post.kind)) post = null; // readable screens: never mirrored
      // bottom layer: big geometric shape (separate random stream so existing layouts stay the same)
      const brng = mulberry32(hash(this.seed, beat, 555));
      const still = Engine.STATIC_EXPR.has(prim) && ops.length === (on('x:hud') ? 2 : 1); // main expression doesn't move + only HUD on top
      // at most ~2 in 10 scenes (18%, evenly spread with a per-seed offset)
      const BG_SHARE = 0.18, boff = (hash(this.seed, 5151) % 1000) / 1000;
      const bgSlot = Math.floor((beat + boff) * BG_SHARE) !== Math.floor((beat - 1 + boff) * BG_SHARE);
      let bg = bgSlot ? this.makeBgShape(brng, prim, still, null, OFF) : null;
      if (bg && NEW && Engine.BG2) { const r2 = mulberry32(hash(this.seed, beat, 1414)); if (r2() < 0.3 * PRO.bg) { const c = Engine.BG2.filter((k) => on('b:' + k)); if (c.length) bg.kind = c[Math.floor(r2() * c.length)]; } }
      const flash = rng() < 0.16 && on('x:flash') && !(forced && prim === forced);
      // max layer count (main + wipe + scatter + bottom shape; HUD and post effects not counted).
      // Over the limit -> drop scatter first, then the bottom shape, then the wipe. The main expression always stays.
      const maxL = Math.max(1, this.maxLayers || 4);
      const count = () => 1 + ops.filter((o) => o.layer).length + (bg ? 1 : 0);
      for (const k of ['scatter', 'deco', 'bg', 'wipe']) {
        if (count() <= maxL) break;
        if (k === 'bg') bg = null; else { const i = ops.findIndex((o) => o.layer === k); if (i >= 0) ops.splice(i, 1); }
      }
      if (NEW && this.refineScene) { const r = this.refineScene(prim, ops, bg, beat); ops.splice(0, ops.length, ...r.ops); bg = r.bg; } // keep objects from piling up
      return { ops, flash, post, bg, prim };
    }

    // ---- element preview (詳細設定 → 要素の一覧): one element alone, a fresh variation every step ----
    previewScene(beat) {
      const id = this.preview, k = id.slice(2), rng = mulberry32(hash(this.seed, beat, 991));
      const empty = { ops: [], flash: false, post: null, bg: null };
      if (id[0] === 'm') {
        if (k === 'cover' && !this.coverMasks) return { ops: [this.op_huge(mulberry32(1))], flash: false, post: null, bg: null, previewMsg: 'NO IMAGE' };
        return Object.assign(empty, { ops: [this['op_' + ((Engine.seedFeatures(this.seed).newer && Engine.UPGRADE && Engine.UPGRADE[k]) || k)](rng)] });
      }
      if (id === 'w:panel') return Object.assign(empty, { ops: [this.op_wavePanel(rng)] });
      if (id === 'w:strip') return Object.assign(empty, { ops: [this.op_flatStrip(rng)] });
      if (id === 'x:scatter') return Object.assign(empty, { ops: [this.op_scatter(rng, 2)] });
      if (id === 'x:hud') return Object.assign(empty, { ops: [this.op_hud(rng)] });
      if (id[0] === 'x' && Engine.OV2 && Engine.OV2.includes(k)) return Object.assign(empty, { ops: [this.op_discPop(rng), this['op_ov_' + k](rng)] });
      if (id === 'x:marks') return Object.assign(empty, { ops: [this.op_discPop(rng), this.op_marksOverlay(rng)] });
      if (id === 'x:beams') return Object.assign(empty, { ops: [this.op_ridges(rng), this.op_beamsOverlay(rng)] });
      if (id === 'x:flash') return Object.assign(empty, { ops: [this.op_huge(rng)], flash: true });
      if (id[0] === 'b') return Object.assign(empty, { ops: [], bg: this.makeBgShape(rng, 'huge', false, k) });
      if (id[0] === 'p') return Object.assign(empty, { ops: [this.op_huge(rng)], post: this.makePost(rng, k) });
      return empty;
    }

    // ---- density check: render a small probe and fill empty quadrants ----
    coverage(ops, beat) {
      const N = 96;
      if (!this.probe) { this.probe = (typeof OffscreenCanvas !== 'undefined') ? new OffscreenCanvas(N, N) : Object.assign(document.createElement('canvas'), { width: N, height: N }); this.PC = this.probe.getContext('2d', { willReadFrequently: true }); }
      const P = this.PC; P.setTransform(1, 0, 0, 1, 0, 0); P.globalCompositeOperation = 'source-over'; P.globalAlpha = 1; P.clearRect(0, 0, N, N);
      const res = [];
      for (const ph of [0.15, 0.65]) {
        P.setTransform(1, 0, 0, 1, 0, 0); P.globalCompositeOperation = 'source-over'; P.globalAlpha = 1; P.clearRect(0, 0, N, N);
        const at = (this.offset || 0) + (beat + ph) * this.beatSec;
        const fc = Object.assign({ at, phase: ph, beat, beatInBar: 0, beatLabel: 'BAR 000.0', tc: '00:00.00', progress: Math.min(1, Math.max(0, (at - this.videoStart) / this.videoDur)) }, this.fcExtra(at), { k16: 0, dphase: ph, seed: this.seed, smooth: true });
        for (const op of ops) { P.save(); P.scale(N / S, N / S); op(P, fc); P.restore(); }
        const d = P.getImageData(0, 0, N, N).data; const h = N / 2;
        const q = [0, 0, 0, 0];
        for (let y = 0; y < N; y++) for (let x = 0; x < N; x++) if (d[(y * N + x) * 4 + 3] > 90) q[(y < h ? 0 : 2) + (x < h ? 0 : 1)]++;
        res.push(q.map((v) => v / (h * h)));
      }
      return [0, 1, 2, 3].map((i) => Math.min(res[0][i], res[1][i]));
    }
    fillGaps(rng, ops, beat) {
      const H = S / 2;
      for (let pass = 0; pass < 2; pass++) {
        const cov = this.coverage(ops, beat);
        const empty = cov.map((c, i) => [c, i]).filter((x) => x[0] < 0.07).map((x) => x[1]);
        if (!empty.length) return;
        // two empty quadrants side by side -> one wide filler; otherwise per quadrant
        const used = new Set();
        for (const [a, b, box] of [[0, 1, [0, 0, S, H]], [2, 3, [0, H, S, H]], [0, 2, [0, 0, H, S]], [1, 3, [H, 0, H, S]]]) {
          if (empty.includes(a) && empty.includes(b) && !used.has(a) && !used.has(b) && rng() < 0.7) { ops.push(this.op_filler(rng, box)); used.add(a); used.add(b); }
        }
        for (const i of empty) if (!used.has(i)) ops.push(this.op_filler(rng, [(i % 2) * H, Math.floor(i / 2) * H, H, H]));
      }
    }
    pickShort(rng, max) { let best = null; for (let i = 0; i < 8; i++) { const t = this.pickToken(rng); if (t.length <= max) return t; if (!best || t.length < best.length) best = t; } return best; }
    op_filler(rng, box) {
      const [x, y, w, h] = box; const H = S / 2; const pad = S * 0.035;
      const ix = x + pad, iy = y + pad, iw = w - 2 * pad, ih = h - 2 * pad;
      const kind = weighted(rng, [['text', 5], ['boxtext', 3], ['flat', 3], ['wt', 2], ['chars', 2], ['stack', 2]]);
      if (kind === 'flat') { const p = this.flatParams(rng, [ix, iy + ih * 0.1, iw, ih * 0.8]); p.frame = true; return (L, fc) => { knock(L); L.fillRect(ix, iy + ih * 0.1, iw, ih * 0.8); this.drawFlat(L, p, fc); }; }
      if (kind === 'wt') { const p = this.wtParams(rng, [ix, iy, iw, ih]); p.frame = true; return (L, fc) => { knock(L); L.fillRect(ix, iy, iw, ih); this.drawWT(L, p, fc); }; }
      if (kind === 'chars') {
        const txt = this.pickToken(rng); const f = Fonts.pick(rng, txt, { weights: { gothic: 0.4, symbol: 0.5, display: 0.1 } });
        const ch = Array.from(f.text.replace(/\s+/g, '')); const n = 2, cw = iw / n, chh = ih / n; const cells = [];
        for (let k = 0; k < 4; k++) { const cx = ix + (k % 2) * cw, cy = iy + Math.floor(k / 2) * chh; cells.push({ cx, cy, fill: (k === 0 || k === 3) !== (rng() < 0.5), b: textBlock(f, ch[k % Math.max(1, ch.length)] || '*', cx + cw / 2, cy + chh / 2, cw * 0.8, chh * 0.78) }); }
        return (L) => { for (const c of cells) { if (c.fill) { ink(L); L.fillRect(c.cx + 3, c.cy + 3, cw - 6, chh - 6); knock(L); } else { ink(L); L.lineWidth = 2; L.strokeRect(c.cx + 3, c.cy + 3, cw - 6, chh - 6); } drawText(L, c.b, 'fill'); } };
      }
      if (kind === 'stack') {
        const txt = this.pickShort(rng, 12); const f = Fonts.pick(rng, txt); const n = 2 + Math.floor(rng() * 3); const rh = ih / n;
        const rows = Array.from({ length: n }, (_, i) => textBlock(f, f.text, ix + iw / 2, iy + rh * (i + 0.5), iw, rh * 0.84));
        return (L) => { ink(L); rows.forEach((b, i) => drawText(L, b, i % 2 ? 'stroke' : 'fill')); };
      }
      const txt = this.pickShort(rng, Math.max(w, h) > H * 1.5 ? 28 : 16); const f = Fonts.pick(rng, txt);
      const vert = h > w * 1.4 || (w <= h && rng() < 0.35);
      const b = vert ? textBlock(f, f.text, 0, 0, ih, iw * 0.9) : textBlock(f, f.text, 0, 0, iw, ih * 0.8);
      b.x = -b.w / 2; b.y = b.asc - b.h / 2;
      const cx = ix + iw / 2, cy = iy + ih / 2;
      if (kind === 'boxtext') {
        return (L) => { L.save(); L.translate(cx, cy); if (vert) L.rotate(-Math.PI / 2); const pd = b.h * 0.16; ink(L); L.fillRect(b.x - pd, -b.h / 2 - pd, b.w + 2 * pd, b.h + 2 * pd); knock(L); drawText(L, b, 'fill'); L.restore(); };
      }
      return (L) => { L.save(); L.translate(cx, cy); if (vert) L.rotate(-Math.PI / 2); knock(L); drawText(L, b, 'stroke', b.px / 12); ink(L); drawText(L, b, 'fill'); L.restore(); };
    }

    op_huge(rng) {
      let txt = this.pickToken(rng, true);
      const f = Fonts.pick(rng, txt);
      const rot = weighted(rng, [[0, 6], [Math.PI / 2, 2], [-Math.PI / 2, 2]]);
      let lines = [f.text];
      const multi = f.text.indexOf('\n') >= 0;
      if (multi) lines = f.text.split('\n');
      else if (f.text.length > 9 && rng() < 0.6) {
        const s = f.text; let cut = s.lastIndexOf(' ', s.length / 2 + 3); if (cut < 2) cut = Math.ceil(s.length / 2);
        lines = [s.slice(0, cut).trim(), s.slice(cut).trim()].filter(Boolean);
      }
      const bleed = rand(rng, 0.94, 1.3);
      const blocks = [];
      const maxH = S * (rot ? 0.92 : 0.96) / lines.length;
      let tot = 0;
      for (const ln of lines) { const b = textBlock(f, ln, 0, 0, S * (multi ? 0.9 : bleed), maxH); blocks.push(b); }
      if (multi) { // same size for every line of a multi-line text
        const px = Math.min(...blocks.map((b) => b.px));
        blocks.forEach((b, i) => { const m = measure(f, lines[i], px); Object.assign(b, { px, w: m.w, h: Math.max(m.h, px * 0.8), asc: Math.max(m.asc, px * 0.72) }); });
      }
      for (const b of blocks) tot += b.h;
      const gap = S * 0.015; tot += gap * (blocks.length - 1);
      let y = -tot / 2;
      for (const b of blocks) { b.x = -b.w / 2; b.y = y + b.asc; y += b.h + gap; }
      const cx = S / 2 + rand(rng, -0.08, 0.08) * S, cy = S / 2 + rand(rng, -0.12, 0.12) * S;
      const mode = rng() < 0.22 ? 'stroke' : 'fill';
      const drift = rand(rng, -60, 60), zoom = rand(rng, 0.18, 0.32), salt = Math.floor(rng() * 9999); // (zoom/salt unused: font zoom removed; kept so layouts stay the same)
      const box = rng() < 0.25;
      return (L, fc) => {
        L.save(); L.translate(cx + drift * fc.energy * (fc.smooth ? fc.phase : Math.floor(fc.phase * 4) / 4), cy); L.rotate(rot);
        if (box) { ink(L); L.fillRect(-S, -tot / 2 - S * 0.03, S * 2, tot + S * 0.06); knock(L); } else ink(L);
        for (const b of blocks) drawText(L, b, box ? 'fill' : mode);
        L.restore();
      };
    }

    op_stack(rng) {
      const txt = this.pickToken(rng);
      const n = 3 + Math.floor(rng() * 5);
      const rowH = S / n;
      const fonts = rng() < 0.5 ? [Fonts.pick(rng, txt)] : Array.from({ length: n }, () => Fonts.pick(rng, txt));
      const pattern = pickArr(rng, ['alt', 'band', 'outline', 'solid']);
      const rows = [];
      for (let i = 0; i < n; i++) {
        const f = fonts[i % fonts.length];
        const b = textBlock(f, f.text, S / 2, rowH * (i + 0.5), S * rand(rng, 0.92, 1.25), rowH * 0.86);
        let style = 'fill';
        if (pattern === 'alt') style = i % 2 ? 'stroke' : 'fill';
        else if (pattern === 'band') style = i % 2 ? 'band' : 'fill';
        else if (pattern === 'outline') style = i === Math.floor(n / 2) ? 'fill' : 'stroke';
        rows.push({ b, style, dir: i % 2 ? 1 : -1, y0: rowH * i });
      }
      const speed = rand(rng, 30, 120);
      return (L, fc) => {
        for (const r of rows) {
          const dx = r.dir * speed * fc.energy * fc.phase;
          L.save(); L.translate(dx, 0);
          if (r.style === 'band') { ink(L); L.fillRect(-200, r.y0 + 2, S + 400, rowH - 4); knock(L); drawText(L, r.b, 'fill'); }
          else { ink(L); drawText(L, r.b, r.style); }
          L.restore();
        }
      };
    }

    op_split(rng) {
      const txt = this.pickToken(rng);
      const f = Fonts.pick(rng, txt, { weights: { gothic: 0.75, symbol: 0.1, display: 0.15 } });
      const kind = pickArr(rng, ['v', 'h', 'd', 'd2']);
      const pos = rand(rng, 0.3, 0.7) * S;
      const rot = rng() < 0.3 ? -Math.PI / 2 : 0;
      const b = textBlock(f, f.text, 0, 0, S * rand(rng, 0.96, 1.2), S * 0.8);
      b.x = -b.w / 2; b.y = (b.asc - (b.h - b.asc)) / 2;
      const poly = kind === 'v' ? [[pos, 0], [S, 0], [S, S], [pos, S]]
        : kind === 'h' ? [[0, pos], [S, pos], [S, S], [0, S]]
          : kind === 'd' ? [[0, S], [S, 0], [S, S]] : [[0, 0], [S, S], [0, S]];
      const sweep = rand(rng, -80, 80);
      return (L, fc) => {
        const path = () => { L.beginPath(); poly.forEach((p, i) => (i ? L.lineTo(p[0] + (kind === 'v' ? sweep * fc.energy * fc.phase : 0), p[1] + (kind === 'h' ? sweep * fc.energy * fc.phase : 0)) : L.moveTo(p[0] + (kind === 'v' ? sweep * fc.energy * fc.phase : 0), p[1] + (kind === 'h' ? sweep * fc.energy * fc.phase : 0)))); L.closePath(); };
        ink(L); path(); L.fill();
        // text: ink outside region, knock inside region
        L.save(); L.beginPath(); L.rect(0, 0, S, S); path(); L.clip('evenodd');
        ink(L); L.translate(S / 2, S / 2); L.rotate(rot); drawText(L, b, 'fill'); L.restore();
        L.save(); path(); L.clip();
        knock(L); L.translate(S / 2, S / 2); L.rotate(rot); drawText(L, b, 'fill'); L.restore();
      };
    }

    op_grid(rng) {
      const n = 2 + Math.floor(rng() * 3);
      const c = S / n; const cells = [];
      const txt = this.pickToken(rng);
      const f = Fonts.pick(rng, txt, { weights: { gothic: 0.45, symbol: 0.4, display: 0.15 } });
      const chars = Array.from(f.text.replace(/\s+/g, ''));
      const mode = pickArr(rng, ['char', 'word', 'mix']);
      for (let y = 0; y < n; y++) for (let x = 0; x < n; x++) {
        const i = y * n + x;
        const fill = (x + y) % 2 === 0 ? rng() < 0.8 : rng() < 0.2;
        let t = mode === 'word' || (mode === 'mix' && rng() < 0.3) ? this.pickToken(rng) : chars[i % Math.max(1, chars.length)] || '*';
        const ff = mode === 'mix' ? Fonts.pick(rng, t) : f;
        if (mode !== 'char' && ff.text !== t && ff.name === f.name) t = t; // keep
        const b = textBlock(ff, mode === 'mix' ? ff.text : t, x * c + c / 2, y * c + c / 2, c * 0.84, c * 0.78);
        cells.push({ x: x * c, y: y * c, fill, b, d: rng() });
      }
      return (L, fc) => {
        for (const cl of cells) {
          const on = cl.d < 0.85 || fc.phase < 0.5;
          if (cl.fill) { ink(L); L.fillRect(cl.x + 3, cl.y + 3, c - 6, c - 6); if (on) { knock(L); drawText(L, cl.b, 'fill'); } }
          else { ink(L); L.lineWidth = 2; L.strokeRect(cl.x + 3, cl.y + 3, c - 6, c - 6); if (on) drawText(L, cl.b, 'fill'); }
        }
      };
    }

    // Wavetable synth style quarter view
    wtParams(rng, box) {
      return {
        box, slices: 16 + Math.floor(rng() * 30), P: 72 + Math.floor(rng() * 70),
        hist: this.beatSec * rand(rng, 0.5, 2.0), dir: rng() < 0.5 ? 1 : -1,
        ang: rand(rng, 0.42, 0.6), style: pickArr(rng, ['line', 'line', 'solid', 'wire']),
        ampK: rand(rng, 0.13, 0.22), lenK: rand(rng, 0.55, 0.7), depK: rand(rng, 0.35, 0.55), frame: rng() < 0.7,
        label: pickArr(rng, ['WT POS', 'OSC A', 'WAVETABLE', 'TABLE', 'MORPH'])
      };
    }
    drawWT(L, p, fc) {
      const [bx, by, bw, bh] = p.box;
      const ca = Math.cos(p.ang), sa = Math.sin(p.ang);
      const Lx = bw * p.lenK, Ly = bw * p.depK, Az = bh * p.ampK;
      const u = [ca * p.dir, sa], d = [ca * p.dir, -sa];
      // bounding of base diamond for centering
      const pts = [[0, 0], [u[0] * Lx, u[1] * Lx], [d[0] * Ly, d[1] * Ly], [u[0] * Lx + d[0] * Ly, u[1] * Lx + d[1] * Ly]];
      const xs = pts.map((q) => q[0]), ys = pts.map((q) => q[1]);
      const ox = bx + bw / 2 - (Math.min(...xs) + Math.max(...xs)) / 2;
      const oy = by + bh / 2 - (Math.min(...ys) + Math.max(...ys)) / 2 + Az * 0.35;
      const N = p.slices;
      L.lineJoin = 'round';
      // base plane
      ink(L, 0.35); L.lineWidth = 1.2; L.beginPath();
      const floor = Az * 1.15;
      const P0 = [ox, oy + floor], P1 = [ox + u[0] * Lx, oy + u[1] * Lx + floor], P2 = [ox + u[0] * Lx + d[0] * Ly, oy + u[1] * Lx + d[1] * Ly + floor], P3 = [ox + d[0] * Ly, oy + d[1] * Ly + floor];
      L.moveTo(...P0); L.lineTo(...P1); L.lineTo(...P2); L.lineTo(...P3); L.closePath(); L.stroke();
      for (let g = 1; g < 8; g++) { const t = g / 8; L.beginPath(); L.moveTo(P0[0] + (P1[0] - P0[0]) * t, P0[1] + (P1[1] - P0[1]) * t); L.lineTo(P3[0] + (P2[0] - P3[0]) * t, P3[1] + (P2[1] - P3[1]) * t); L.stroke(); }
      for (let k = N - 1; k >= 0; k--) {
        const kt = N > 1 ? k / (N - 1) : 0;
        const w = this.wave(fc.at - kt * p.hist, p.P, 2048);
        const sx = ox + d[0] * Ly * kt, sy = oy + d[1] * Ly * kt;
        L.beginPath();
        for (let i = 0; i < p.P; i++) { const xt = i / (p.P - 1); const x = sx + u[0] * Lx * xt, y = sy + u[1] * Lx * xt - w[i] * Az; i ? L.lineTo(x, y) : L.moveTo(x, y); }
        const ex = sx + u[0] * Lx, ey = sy + u[1] * Lx;
        const front = k === 0;
        const a = 0.22 + 0.78 * Math.pow(1 - kt, 1.4);
        // occlusion fill
        L.save();
        L.lineTo(ex, ey + floor); L.lineTo(sx, sy + floor); L.closePath();
        if (p.style === 'solid') { knock(L); L.fill(); ink(L, a * 0.85); L.fill(); knock(L, 1); L.lineWidth = front ? 3 : 1.4; L.stroke(); }
        else { knock(L); L.fill(); if (front) { ink(L, 0.12); L.fill(); } }
        L.restore();
        if (p.style !== 'solid') {
          L.beginPath();
          for (let i = 0; i < p.P; i++) { const xt = i / (p.P - 1); const x = sx + u[0] * Lx * xt, y = sy + u[1] * Lx * xt - w[i] * Az; i ? L.lineTo(x, y) : L.moveTo(x, y); }
          ink(L, a); L.lineWidth = front ? 4 : 1.6; L.stroke();
          if (p.style === 'wire' && (k % 3 === 0 || front)) {
            ink(L, a * 0.5); L.lineWidth = 1; L.beginPath();
            for (let i = 0; i < p.P; i += 6) { const xt = i / (p.P - 1); const x = sx + u[0] * Lx * xt, y = sy + u[1] * Lx * xt; L.moveTo(x, y - w[i] * Az); L.lineTo(x, y + floor); }
            L.stroke();
          }
        }
      }
      if (p.frame) {
        const mf = Fonts.mono();
        ink(L, 1); L.lineWidth = 2; L.strokeRect(bx + 1, by + 1, bw - 2, bh - 2);
        const fs = Math.max(14, bw * 0.024);
        L.font = mf.weight + ' ' + fs + 'px ' + mf.family; L.textBaseline = 'top';
        L.fillText(p.label + ' ' + String(Math.floor((fc.at / this.beatSec) % 256)).padStart(3, '0'), bx + fs, by + fs * 0.8);
        L.textAlign = 'right'; L.fillText(fc.beatLabel, bx + bw - fs, by + fs * 0.8); L.textAlign = 'left';
        // corner ticks
        for (let i = 0; i <= 16; i++) { const x = bx + fs + (bw - 2 * fs) * i / 16; L.fillRect(x, by + bh - fs * 1.2, 1.5, i % 4 ? fs * 0.35 : fs * 0.7); }
      }
    }
    op_wave(rng) {
      const full = rng() < 0.6;
      const box = full ? [0, 0, S, S] : (() => { const w = S * rand(rng, 0.7, 0.85); return [(S - w) / 2, (S - w) / 2, w, w]; })();
      const p = this.wtParams(rng, box);
      return (L, fc) => this.drawWT(L, p, fc);
    }
    op_wavePanel(rng) {
      let w = S * rand(rng, 0.42, 0.6), h = w * rand(rng, 0.7, 1);
      let x = pickArr(rng, [S * 0.04, S - w - S * 0.04, (S - w) / 2]), y = pickArr(rng, [S * 0.04, S - h - S * 0.04]);
      if (rng() < 0.45) { // frame that fits one quarter of the screen (split in 2 x 2): top-left / top-right / bottom-left / bottom-right
        const q = Math.floor(rng() * 4), m = S * 0.03; w = S / 2 - m * 2; h = w;
        x = (q % 2) * S / 2 + m; y = Math.floor(q / 2) * S / 2 + m;
      }
      const p = this.wtParams(rng, [x, y, w, h]); p.frame = true;
      return (L, fc) => { knock(L); L.fillRect(x, y, w, h); this.drawWT(L, p, fc); };
    }

    // ---------- flat (2D) waveform ----------
    overview() {
      if (this._ov && this._ovSrc === this.mono) return this._ov;
      const N = 1536, d = this.mono, sr = this.sr;
      const a = this.videoStart * sr, b = this.mono.length;
      const mx = new Float32Array(N), mn = new Float32Array(N);
      const g = 1 / (this.peak || 1);
      for (let i = 0; i < N; i++) {
        const s0 = Math.floor(a + (b - a) * i / N), s1 = Math.floor(a + (b - a) * (i + 1) / N);
        let hi = 0, lo = 0; for (let k = s0; k < s1; k += 2) { const v = d[k]; if (v > hi) hi = v; if (v < lo) lo = v; }
        mx[i] = hi * g; mn[i] = lo * g;
      }
      this._ovSrc = this.mono; this._ov = { mx, mn, N };
      return this._ov;
    }
    // min/max envelope of `bins` columns around time `at` spanning `span` seconds (centered, or ending at `at` when trail)
    env(at, span, bins, trail) {
      const d = this.mono, sr = this.sr, g = 1 / (this.peak || 1);
      const s0 = Math.floor((trail ? at - span : at - span / 2) * sr), len = Math.floor(span * sr);
      const mx = new Float32Array(bins), mn = new Float32Array(bins);
      const step = Math.max(1, Math.floor(len / bins / 48));
      for (let i = 0; i < bins; i++) {
        const a = s0 + Math.floor(len * i / bins), b = s0 + Math.floor(len * (i + 1) / bins);
        let hi = 0, lo = 0; for (let k = Math.max(0, a); k < b && k < d.length; k += step) { const v = d[k]; if (v > hi) hi = v; if (v < lo) lo = v; }
        mx[i] = hi * g; mn[i] = lo * g;
      }
      return { mx, mn };
    }
    drawFlat(L, p, fc) {
      const [x, y, w, h] = p.box; const cy = y + h / 2, A = h / 2 * p.amp;
      ink(L, 1);
      if (p.style === 'scope') {
        // oscilloscope: one or several stacked lines
        const P = 360;
        for (let r = 0; r < p.lines; r++) {
          const wv = this.wave(fc.at - r * this.beatSec / 8, P, p.win);
          const yy = p.lines > 1 ? y + h * (r + 0.5) / p.lines : cy, AA = p.lines > 1 ? h / p.lines * 0.45 * p.amp : A;
          ink(L, r === 0 ? 1 : 0.35 + 0.5 * (1 - r / p.lines));
          L.lineWidth = r === 0 ? p.lw : Math.max(1.5, p.lw * 0.45); L.lineJoin = 'round'; L.beginPath();
          for (let i = 0; i < P; i++) { const xx = x + w * i / (P - 1), v = wv[i] * AA; i ? L.lineTo(xx, yy - v) : L.moveTo(xx, yy - v); }
          L.stroke();
          if (p.fillUnder && r === 0) { L.lineTo(x + w, yy); L.lineTo(x, yy); L.closePath(); ink(L, 0.18); L.fill(); }
        }
        ink(L, 0.5); L.fillRect(x, cy - 0.75, w, 1.5);
      } else if (p.style === 'bars' || p.style === 'mirror') {
        // scrolling amplitude bars (recent history ends at playhead on the right)
        const e = this.env(fc.at, p.span, p.bins, true);
        const bw = w / p.bins;
        for (let i = 0; i < p.bins; i++) {
          const hi = Math.min(1, e.mx[i]), lo = Math.max(-1, e.mn[i]);
          const bx = x + i * bw + bw * p.gap / 2, ww = bw * (1 - p.gap);
          if (p.style === 'mirror') { const m = Math.max(hi, -lo) * A; L.fillRect(bx, cy - m, ww, Math.max(2, m * 2)); }
          else L.fillRect(bx, cy - hi * A, ww, Math.max(2, (hi - lo) * A));
        }
      } else if (p.style === 'overview') {
        // whole-song waveform, played part solid, unplayed part outline
        const o = this.overview(); const n = p.bins;
        const pos = fc.progress; const bw = w / n;
        for (let i = 0; i < n; i++) {
          const a = Math.floor(o.N * i / n), b = Math.floor(o.N * (i + 1) / n);
          let hi = 0, lo = 0; for (let k = a; k < b; k++) { if (o.mx[k] > hi) hi = o.mx[k]; if (o.mn[k] < lo) lo = o.mn[k]; }
          const bx = x + i * bw, played = (i + 0.5) / n <= pos;
          const top = cy - Math.min(1, hi) * A, hh = Math.max(2, (Math.min(1, hi) - Math.max(-1, lo)) * A);
          if (played) { ink(L, 1); L.fillRect(bx + bw * 0.1, top, bw * 0.8, hh); }
          else { ink(L, 0.4); L.fillRect(bx + bw * 0.1, top, bw * 0.8, hh); }
        }
        ink(L, 1); const px = x + w * pos; L.fillRect(px - 2, y, 4, h);
      }
      if (p.frame) {
        const mf = Fonts.mono(); const fs = Math.max(14, Math.min(22, w * 0.022));
        ink(L, 1); L.lineWidth = 2; L.strokeRect(x + 1, y + 1, w - 2, h - 2);
        L.font = mf.weight + ' ' + fs + 'px ' + mf.family; L.textBaseline = 'top'; L.textAlign = 'left';
        L.fillText(p.label, x + fs * 0.8, y + fs * 0.6);
        L.textAlign = 'right'; L.fillText(fc.tc, x + w - fs * 0.8, y + fs * 0.6); L.textAlign = 'left';
      }
    }
    flatParams(rng, box) {
      const style = weighted(rng, [['scope', 4], ['bars', 3], ['mirror', 3], ['overview', 2]]);
      return {
        box, style, amp: rand(rng, 0.75, 0.98), lw: rand(rng, 3, 9), lines: rng() < 0.35 ? 3 + Math.floor(rng() * 5) : 1,
        win: pickArr(rng, [1024, 2048, 4096, 8192]), fillUnder: rng() < 0.4,
        span: this.beatSec * pickArr(rng, [1, 2, 4]), bins: pickArr(rng, [32, 48, 64, 96, 128]), gap: pickArr(rng, [0.15, 0.35, 0.55]),
        frame: rng() < 0.5, label: pickArr(rng, ['SCOPE', 'OUT L+R', 'WAVEFORM', 'SIGNAL', 'AMP'])
      };
    }
    op_flat(rng) {
      const kind = rng();
      if (kind < 0.45) { const p = this.flatParams(rng, [0, S * 0.08, S, S * 0.84]); p.frame = false; return (L, fc) => this.drawFlat(L, p, fc); }
      if (kind < 0.7) { // vertical (rotated) full screen
        const p = this.flatParams(rng, [0, 0, S, S * 0.9]); p.frame = false; const dir = rng() < 0.5 ? 1 : -1;
        return (L, fc) => { L.save(); L.translate(S / 2, S / 2); L.rotate(dir * Math.PI / 2); L.translate(-S / 2, -S / 2 + S * 0.05); this.drawFlat(L, p, fc); L.restore(); };
      }
      // waveform + huge text knocked out of it
      const p = this.flatParams(rng, [0, S * 0.15, S, S * 0.7]); p.frame = false;
      const txt = this.pickToken(rng); const f = Fonts.pick(rng, txt, { weights: { gothic: 0.8, symbol: 0.05, display: 0.15 } });
      const b = textBlock(f, f.text, S / 2, S / 2, S * 0.94, S * 0.5);
      return (L, fc) => { this.drawFlat(L, p, fc); L.save(); L.beginPath(); L.rect(0, 0, S, S); L.clip(); knock(L); drawText(L, b, 'stroke', b.px / 10); ink(L); drawText(L, b, 'stroke', Math.max(3, b.px / 40)); L.restore(); };
    }
    op_flatStrip(rng) {
      if (rng() < 0.5) { // vertical strips: one or two, at left / centre / right / thirds
        const w = S * rand(rng, 0.14, 0.24), top = S * 0.04, len = S * 0.92;
        const pos = pickArr(rng, [[S * 0.06], [(S - w) / 2], [S - w - S * 0.06], [S * 0.25 - w / 2], [S * 0.75 - w / 2], [S * 0.06, S - w - S * 0.06], [S * 0.25 - w / 2, S * 0.75 - w / 2]]);
        const ps = pos.map(() => { const p = this.flatParams(rng, [0, 0, len, w]); p.frame = true; return p; });
        return (L, fc) => {
          pos.forEach((x, i) => {
            knock(L); L.fillRect(x, top, w, len);
            L.save(); L.translate(x + w, top); L.rotate(Math.PI / 2); this.drawFlat(L, ps[i], fc); L.restore();
          });
        };
      }
      const h = S * rand(rng, 0.16, 0.3);
      const y = pickArr(rng, [S * 0.08, S - h - S * 0.08, (S - h) / 2]);
      const p = this.flatParams(rng, [S * 0.04, y, S * 0.92, h]); p.frame = true;
      return (L, fc) => { knock(L); L.fillRect(p.box[0], p.box[1], p.box[2], p.box[3]); this.drawFlat(L, p, fc); };
    }

    op_cover(rng) {
      const full = rng() < 0.5;
      const inv = rng() < 0.5;
      const sz = full ? S : S * rand(rng, 0.5, 0.75);
      const x = full ? 0 : pickArr(rng, [S * 0.05, S - sz - S * 0.05, (S - sz) / 2]);
      const y = full ? 0 : pickArr(rng, [S * 0.05, S - sz - S * 0.05, (S - sz) / 2]);
      const zoom = rand(rng, 0, 0.08);
      return (L, fc) => {
        const m = inv ? this.coverMasks.inv : this.coverMasks.pos;
        L.save(); ink(L); L.imageSmoothingEnabled = false;
        L.beginPath(); L.rect(x, y, sz, sz); L.clip();
        const z = 1 + zoom * fc.phase; const s2 = sz * z;
        L.drawImage(m, x - (s2 - sz) / 2, y - (s2 - sz) / 2, s2, s2);
        L.restore();
        if (!full) { ink(L); L.lineWidth = 3; L.strokeRect(x, y, sz, sz); }
      };
    }

    op_scatter(rng, count) {
      count = count || 2 + Math.floor(rng() * 2);
      const items = [];
      for (let i = 0; i < count; i++) {
        const txt = this.pickToken(rng);
        const f = Fonts.pick(rng, txt);
        const rot = weighted(rng, [[0, 5], [Math.PI / 2, 2], [-Math.PI / 2, 2]]);
        const b = textBlock(f, f.text, 0, 0, S * rand(rng, 0.45, 1.0), S * rand(rng, 0.12, 0.34));
        b.x = -b.w / 2; b.y = b.asc - b.h / 2;
        items.push({ b, rot, vx: rand(rng, -70, 70), vy: rand(rng, -30, 30), x: rand(rng, 0.12, 0.88) * S, y: rand(rng, 0.1, 0.9) * S, box: rng() < 0.45, stroke: rng() < 0.15, delay: rng() < 0.4 ? pickArr(rng, [0.25, 0.5]) : 0 });
      }
      return (L, fc) => {
        for (const it of items) {
          if (fc.phase < it.delay) continue;
          L.save(); L.translate(it.x + it.vx * fc.energy * fc.phase, it.y + it.vy * fc.energy * fc.phase); L.rotate(it.rot);
          if (it.box) { const pd = it.b.h * 0.18; ink(L); L.fillRect(it.b.x - pd, -it.b.h / 2 - pd, it.b.w + pd * 2, it.b.h + pd * 2); knock(L); drawText(L, it.b, 'fill'); }
          else { knock(L); drawText(L, it.b, 'stroke', it.b.px / 12); ink(L); drawText(L, it.b, it.stroke ? 'stroke' : 'fill'); }
          L.restore();
        }
      };
    }

    op_hud(rng) {
      const mf = Fonts.mono(rng);
      const fs = Math.round(rand(rng, 17, 24));
      const title = (this.items.find((x) => x.key === 'file') || {}).value || '';
      const variant = Math.floor(rng() * 3);
      const cross = rng() < 0.5 && false; // corner + marks removed (v94, all SEEDs); rng() still drawn so the rest stays the same
      const fn = (L, fc) => {
        ink(L, 1);
        L.font = mf.weight + ' ' + fs + 'px ' + mf.family; L.textBaseline = 'top';
        const m = 30;
        const hide = fc.hudHide || {};
        if (this.hudStyle === 'playlist') { this.playlistHud(L, fc, mf, fs, m, hide); return; } // Playlist mode: own HUD (ZIDOEIZO mode never sets hudStyle)
        L.textAlign = 'left'; if (!hide.l) L.fillText('BPM ' + this.bpm.toFixed(2).replace(/\.00$/, '') + (fc.div > 1 ? '  1/' + (fc.div * 4) : ''), m, m);
        L.textAlign = 'right'; if (!hide.r) L.fillText(fc.tc, S - m, m);
        L.textBaseline = 'bottom';
        L.textAlign = 'left'; L.fillText(variant === 1 ? title.slice(0, 32).toUpperCase() : fc.beatLabel, m, S - m);
        L.textAlign = 'right'; L.fillText(variant === 1 ? fc.beatLabel : variant === 2 ? 'SR ' + (this.srcRate / 1000).toFixed(1) + 'K' : title.slice(0, 28).toUpperCase(), S - m, S - m);
        L.textAlign = 'left';
        // beat squares
        const q = fs * 0.7; const bx = S / 2 - (q * 4 + q * 0.6 * 3) / 2;
        for (let i = 0; i < 4; i++) { const x = bx + i * q * 1.6; if (i === fc.beatInBar) L.fillRect(x, m, q, q); else { L.lineWidth = 1.5; L.strokeRect(x + 0.75, m + 0.75, q - 1.5, q - 1.5); } }
        if (cross) { L.lineWidth = 1.5; for (const [x, y] of [[m, m + fs * 1.8], [S - m, m + fs * 1.8], [m, S - m - fs * 1.8], [S - m, S - m - fs * 1.8]]) { L.beginPath(); L.moveTo(x - 10, y); L.lineTo(x + 10, y); L.moveTo(x, y - 10); L.lineTo(x, y + 10); L.stroke(); } }
        // progress bar
        L.fillRect(m, S - m - fs - 14, (S - 2 * m) * fc.progress, 3);
      };
      fn.isHud = true; fn.fs = fs;
      return fn;
    }

    // Playlist mode HUD: BPM / time of the song at the top corners, "artist — title" on one line at the bottom left, no beat squares.
    // Fixed font and sizes (not picked by SEED or song). Draws only (no random numbers), so the scenes are the same as
    // with the normal HUD. Like the ZIDOEIZO HUD, a part is left out while the scene draws similar-sized text there (hudCheck).
    plHudLayout() {
      const P = Engine.PL_HUD, f = { weight: P.weight, family: P.family };
      const info = this.plHud || {}, w = S - 2 * P.m, mw = (t, px) => measure(f, t, px).w;
      const fit = (t, max, px) => { t = String(t || '').replace(/\s+/g, ' ').trim(); if (mw(t, px) <= max) return t; while (t.length > 1 && mw(t + '…', px) > max) t = t.slice(0, -1); return t + '…'; };
      const title = String(info.title || '').trim(), artist = String(info.artist || '').trim();
      let line = artist ? artist + ' — ' + title : title;
      if (mw(line, P.bs) > w) {
        if (!artist) line = fit(title, w, P.bs);
        else { // long: the artist gets at most 40% of the width, the title the rest
          const a = mw(artist, P.bs) > w * 0.4 ? fit(artist, w * 0.4, P.bs) : artist, head = a + ' — ';
          line = head + fit(title, w - mw(head, P.bs), P.bs);
        }
      }
      return { line, lineW: mw(line, P.bs), bpmW: mw('BPM 000.00', P.fs), timeW: mw('00:00', P.fs) };
    }
    playlistHud(L, fc, mf, fs, m, hide) {
      const P = Engine.PL_HUD; m = P.m;
      if (!this._plLay || this._plLayKey !== this.plHud) { this._plLay = this.plHudLayout(); this._plLayKey = this.plHud; }
      const lay = this._plLay, font = (px) => P.weight + ' ' + px + 'px ' + P.family;
      const at = Math.max(0, fc.at - (this.offset || 0)), mm = Math.floor(at / 60), ss = Math.floor(at % 60);
      L.font = font(P.fs); L.textBaseline = 'top';
      L.textAlign = 'left'; if (!hide.l) L.fillText('BPM ' + this.bpm.toFixed(2).replace(/\.?0+$/, ''), m, m);
      L.textAlign = 'right'; if (!hide.r) L.fillText(String(mm).padStart(2, '0') + ':' + String(ss).padStart(2, '0'), S - m, m);
      L.textAlign = 'left';
      if (hide.b) return;
      L.textBaseline = 'bottom'; L.font = font(P.bs); L.fillText(lay.line, m, S - m);
      L.fillRect(m, S - m - P.bs - 9, lay.lineW * Math.min(1, Math.max(0, at / (this.duration || 1))), 2); // song progress (under the line's width)
    }
    // hudCheck for the Playlist HUD: same rule as ZIDOEIZO (similar-sized text in the box -> leave that part out), own boxes
    playlistHudHide(log) {
      const P = Engine.PL_HUD, m = P.m, lay = this.plHudLayout();
      const box = (x0, y0, x1, y1, fs) => ({ b: [x0 - fs * 0.9, y0 - fs * 0.9, x1 + fs * 0.9, y1 + fs * 0.9], fs });
      const hit = (q) => log.some((t) => t.px >= q.fs * 0.4 && t.px <= q.fs * 3.2 && t.x1 > q.b[0] && t.x0 < q.b[2] && t.y1 > q.b[1] && t.y0 < q.b[3]);
      return {
        l: hit(box(m, m, m + lay.bpmW, m + P.fs, P.fs)),
        r: hit(box(S - m - lay.timeW, m, S - m, m + P.fs, P.fs)),
        b: hit(box(m, S - m - P.bs - 11, m + lay.lineW, S - m, P.bs)),
      };
    }

    // Hide top-left BPM / top-right time when other elements put similar-sized text there.
    // Dry-runs the scene's other elements (start, middle, end of the beat) and records every text they draw.
    hudCheck(ops, at0, dur) {
      const hud = ops.find((o) => o.isHud); if (!hud) return {};
      const others = ops.filter((o) => !o.isHud);
      const N = 64, k = S / N;
      if (!this.tprobe) {
        this.tprobe = (typeof OffscreenCanvas !== 'undefined') ? new OffscreenCanvas(N, N) : Object.assign(document.createElement('canvas'), { width: N, height: N });
        this.TP = this.tprobe.getContext('2d');
      }
      const P = this.TP, log = [];
      const rec = function (t, x, y) {
        t = String(t); if (!t.trim()) return;
        const px = parseFloat((this.font.match(/([\d.]+)px/) || [0, 0])[1]);
        const w = this.measureText(t).width;
        const al = this.textAlign, bl = this.textBaseline;
        const x0 = al === 'right' || al === 'end' ? x - w : al === 'center' ? x - w / 2 : x;
        const y0 = bl === 'top' || bl === 'hanging' ? y : bl === 'bottom' || bl === 'ideographic' ? y - px : bl === 'middle' ? y - px / 2 : y - px * 0.8;
        const m = this.getTransform();
        const sc = Math.sqrt(Math.abs(m.a * m.d - m.b * m.c)) * k;
        const pts = [[x0, y0], [x0 + w, y0], [x0, y0 + px], [x0 + w, y0 + px]].map(([a, b]) => [(m.a * a + m.c * b + m.e) * k, (m.b * a + m.d * b + m.f) * k]);
        const xs = pts.map((q) => q[0]), ys = pts.map((q) => q[1]);
        log.push({ px: px * sc, x0: Math.min(...xs), x1: Math.max(...xs), y0: Math.min(...ys), y1: Math.max(...ys) });
      };
      const fT = P.fillText, sT = P.strokeText;
      P.fillText = rec; P.strokeText = rec;
      try {
        for (const ph of [0.02, 0.5, 0.98]) {
          const at = at0 + ph * dur;
          const fc = Object.assign({ at, phase: ph, beat: 0, beatInBar: 0, beatLabel: 'BAR 000.0', tc: '00:00.00', progress: Math.min(1, Math.max(0, (at - this.videoStart) / this.videoDur)) }, this.fcExtra(at), { k16: 0, dphase: ph, seed: this.seed, smooth: true });
          for (const op of others) { P.save(); P.setTransform(1 / k, 0, 0, 1 / k, 0, 0); try { op(P, fc); } catch (e) { } P.restore(); }
        }
      } finally { P.fillText = fT; P.strokeText = sT; }
      if (this.hudStyle === 'playlist') return this.playlistHudHide(log); // Playlist mode only
      const fs = hud.fs, m = 30, pad = fs * 0.9;
      const L = [m - pad, m - pad, m + fs * 9 + pad, m + fs + pad];
      const R = [S - m - fs * 5.5 - pad, m - pad, S - m + pad, m + fs + pad];
      const hit = (b) => log.some((t) => t.px >= fs * 0.4 && t.px <= fs * 3.2 && t.x1 > b[0] && t.x0 < b[2] && t.y1 > b[1] && t.y0 < b[3]);
      return { l: hit(L), r: hit(R) };
    }

    // =============== info scene (intro / outro) ===============
    buildInfoScene(which) {
      const rng = mulberry32(hash(this.seed, 1, 991)); // identical for intro & outro
      const items = this.items.filter((x) => x.on && x.value);
      let titleIt = items.find((x) => x.key === 'file') || items[0] || { label: 'FILE', value: '' };
      titleIt = Object.assign({}, titleIt, { value: titleIt.value.replace(/\n/g, ' ') }); const titleSrc = items.find((x) => x.key === 'file') || items[0];
      const clip = (v) => (v.length > 64 ? v.slice(0, 62) + '…' : v);
      const rest = items.filter((x) => x !== titleSrc).map((x) => {
        let lines = x.value.split('\n').map((l) => clip(l.trim())).filter(Boolean);
        if (lines.length > 6) lines = lines.slice(0, 5).concat(['…']);
        return { label: x.label, value: lines.join(' '), lines: lines.length ? lines : [''] };
      });
      const allText = items.map((x) => x.value).join('');
      const vf = Fonts.pick(rng, allText, { tier: 'gothic' });
      const tf = Fonts.pick(rng, titleIt.value, { tier: 'gothic' });
      const mf = Fonts.mono(rng);
      // intro and outro use different templates
      const tmpl = this.infoLayout != null && this.infoLayout !== 'auto' ? +this.infoLayout : hash(this.seed, 5) % 6; // 6 layouts
      const m = 44, top = 70, bottom = S - 70;
      const ops = [];
      const label = (txt, x, y, px, align) => ({ txt, x, y, px, align });
      const labels = [], values = [];
      const cellLay = (list, x0, y0, w, h, cols) => {
        // pack items into rows; multi-line values take a full-width row
        const rows = []; let cur = null;
        for (const it of list) {
          if (it.lines.length > 1) { rows.push({ items: [it], cols: 1, wt: 0.55 + 0.45 * it.lines.length }); cur = null; continue; }
          if (!cur || cur.items.length >= cols) { cur = { items: [], cols, wt: 1 }; rows.push(cur); }
          cur.items.push(it);
        }
        const tw = rows.reduce((a, r) => a + r.wt, 0) || 1;
        const unit = h / tw;
        const lp = Math.max(12, Math.min(22, unit * 0.24));
        let y = y0;
        for (const r of rows) {
          const rh = unit * r.wt, cw = w / r.cols;
          r.items.forEach((it, c) => {
            const x = x0 + c * cw;
            labels.push(label(it.label, x, y + lp, lp));
            const n = it.lines.length, vh = Math.max(8, rh - lp - 12), lh = 1.12;
            let px = Infinity;
            for (const ln of it.lines) px = Math.min(px, fit(vf, ln, cw - 16, vh / (n > 1 ? n * lh + 0.25 : 1)));
            px = Math.min(px, unit * 0.62);
            let yy = y + lp + 6;
            for (const ln of it.lines) {
              const mm = measure(vf, ln, px);
              values.push({ f: vf, text: ln, px, x, y: yy + (n > 1 ? px * 0.86 : mm.asc), w: mm.w });
              yy += px * lh;
            }
          });
          y += rh;
        }
      };
      let title, titleRot = 0, band = null;
      if (tmpl === 0) {
        title = textBlock(tf, titleIt.value, S / 2, 0, S - 2 * m, S * 0.26);
        title.y = top + title.asc + 4; title.x = m;
        const y0 = title.y + (title.h - title.asc) + 30;
        ops.push(['rule', m, y0 - 14, S - 2 * m]);
        cellLay(rest, m, y0, S - 2 * m, bottom - y0, rest.length > 6 ? 2 : 1);
      } else if (tmpl === 1) {
        const colW = S * 0.25;
        title = textBlock(tf, titleIt.value, 0, 0, bottom - top, colW);
        titleRot = -Math.PI / 2;
        title.cx = m + colW / 2; title.cy = (top + bottom) / 2;
        ops.push(['vrule', m + colW + 18, top, bottom - top]);
        cellLay(rest, m + colW + 40, top, S - (m + colW + 40) - m, bottom - top, rest.length > 9 ? 2 : 1);
      } else if (tmpl === 3) { // title at the bottom, items above in columns, thick rule between
        title = textBlock(tf, titleIt.value, S / 2, 0, S - 2 * m, S * 0.24);
        title.x = m; title.y = bottom - (title.h - title.asc);
        const ry = title.y - title.asc - 26;
        ops.push(['bar', m, ry, S - 2 * m, 8]);
        cellLay(rest, m, top, S - 2 * m, ry - top - 20, rest.length > 8 ? 3 : 2);
      } else if (tmpl === 4) { // table: title knocked out of a header band, items as ruled rows (label | value)
        const hh = S * 0.2; band = [0, top - 20, S, hh];
        title = textBlock(tf, titleIt.value, S / 2, top - 20 + hh / 2, S - 2 * m, hh * 0.72);
        const y0 = top - 20 + hh + 18, n = Math.max(1, rest.length), rh = (bottom - y0) / n, lw = S * 0.27;
        const lp = Math.max(12, Math.min(20, rh * 0.32));
        rest.forEach((it, i) => {
          const y = y0 + i * rh; ops.push(['rule', m, y + rh - 2, S - 2 * m]);
          labels.push(label(it.label, m, y + rh / 2 + lp * 0.35, lp));
          const ln = it.lines.join(' '); const px = Math.min(fit(vf, ln, S - 2 * m - lw, rh * 0.62), rh * 0.62); const mm = measure(vf, ln, px);
          values.push({ f: vf, text: ln, px, x: m + lw, y: y + rh / 2 + (mm.asc - mm.desc) / 2, w: mm.w });
        });
        ops.push(['vrule', m + lw - 18, y0, bottom - y0]);
      } else if (tmpl === 5) { // centred title between two rules, items gathered in the four corners
        const th = S * 0.2;
        title = textBlock(tf, titleIt.value, S / 2, S / 2, S - 2 * m, th);
        ops.push(['rule', m, S / 2 - th / 2 - 22, S - 2 * m]); ops.push(['rule', m, S / 2 + th / 2 + 19, S - 2 * m]);
        const q = Math.ceil(rest.length / 4) || 1, bw = (S - 2 * m - 40) / 2, bh = S / 2 - th / 2 - 40 - top;
        [[m, top], [m + bw + 40, top], [m, S / 2 + th / 2 + 40], [m + bw + 40, S / 2 + th / 2 + 40]].forEach(([x, y], k) => {
          const part = rest.slice(k * q, (k + 1) * q); if (part.length) cellLay(part, x, y, bw, k < 2 ? bh : bottom - y, 1);
        });
      } else {
        const bh = S * 0.26; const by = S * rand(rng, 0.36, 0.5);
        title = textBlock(tf, titleIt.value, S / 2, by + bh / 2, S - 2 * m, bh * 0.8);
        band = [0, by, S, bh];
        const half = Math.ceil(rest.length / 2);
        cellLay(rest.slice(0, half), m, top, S - 2 * m, by - top - 16, half > 4 ? 3 : 2);
        cellLay(rest.slice(half), m, by + bh + 16, S - 2 * m, bottom - (by + bh + 16), (rest.length - half) > 4 ? 3 : 2);
      }
      const hud = this.op_hud(rng);
      const slide = 0; rand(rng, 0, 1); rng(); // static layout (keep rng sequence)
      const draw = (L, fc) => {
        const e = 1;
        if (band) { ink(L); L.fillRect(band[0], band[1], band[2], band[3]); knock(L); drawText(L, title, 'fill'); }
        else if (titleRot) { ink(L); L.save(); L.translate(title.cx, title.cy + slide * fc.phase); L.rotate(titleRot); const b = Object.assign({}, title, { x: -title.w / 2, y: title.asc - title.h / 2 }); drawText(L, b, 'fill'); L.restore(); }
        else { ink(L); L.save(); L.translate(slide * fc.phase, 0); drawText(L, title, 'fill'); L.restore(); }
        ink(L);
        for (const o of ops) { if (o[0] === 'rule') L.fillRect(o[1], o[2], o[3] * e, 3); if (o[0] === 'vrule') L.fillRect(o[1], o[2], 3, o[3] * e); if (o[0] === 'bar') L.fillRect(o[1], o[2], o[3], o[4]); }
        L.textBaseline = 'alphabetic';
        for (const l of labels) { L.font = mf.weight + ' ' + l.px + 'px ' + mf.family; L.globalAlpha = 0.8; L.fillText(l.txt, l.x, l.y); }
        L.globalAlpha = 1;
        values.forEach((b) => drawText(L, b, 'fill'));
        if (!(this.off && this.off.has('x:hud')) && this.hudStyle !== 'playlist') hud(L, fc); // Playlist mode: no HUD over the info display
      };
      return { ops: [draw], flash: false, info: true };
    }

    // =============== frame ===============
    render(ctx, t) {
      const tReal = t;
      // stop-motion bars: render the whole picture at the start of the current 16th (hold until the next one)
      const rel0 = this.videoStart + t - (this.offset || 0);
      const stopBar = this.motionAt(Math.max(0, Math.floor(rel0 / (this.beatSec * 4)))) === 'stop';
      if (stopBar) { const q = this.beatSec / 4; t = (this.offset || 0) + Math.floor(rel0 / q + 1e-9) * q + 1e-6 - this.videoStart; if (t < 0) t = tReal; }
      const bi = this.beatInfo(t);
      const sc = this.scene(bi.beat, bi);
      const info = bi.intro || bi.outro;
      const flip = !info && ((bi.step % 2) + 2) % 2 === 1; // intro/outro: fixed colors
      let CA = this.A, CB = this.B; // colors of the section in effect (2-bar rule applied in colorPlan)
      if (this.colorSteps.length > 1) {
        const bf = (bi.at - (this.offset || 0)) / this.beatSec + 1e-6;
        for (const c of this.colorSteps) {
          if (!c.fade) { if (bf >= c.pos) { CA = c.A; CB = c.B; } continue; } // default: switch at once
          // smooth change (展開のカラーのポインタ): colors blend between the two pointers (c.pos and c.pos + fade beats)
          const t0 = Math.min(c.pos, c.pos + c.fade), t1 = Math.max(c.pos, c.pos + c.fade);
          if (bf >= t1) { CA = c.A; CB = c.B; } else if (bf > t0) { const k = (bf - t0) / (t1 - t0), e = k * k * (3 - 2 * k); CA = CA.map((v, i) => Math.round(v + (c.A[i] - v) * e)); CB = CB.map((v, i) => Math.round(v + (c.B[i] - v) * e)); }
        }
      }
      this.basePair = [CA, CB]; // (read by Playlist mode: the colors before the per-step swap, with the smooth changes)
      const bg = flip ? CB : CA, fg = flip ? CA : CB;
      const ph = info ? bi.phase : bi.sphase;
      // density envelope: strong at onset, fades (lighter) toward end of beat
      // density envelope per quarter note: 'decay' (dense -> light), 'hold' (always dense), 'rise' (light -> dense)
      let mode = bi.env && bi.env !== 'inherit' ? bi.env : (this.envMode || 'decay');
      if (mode === 'random') mode = this.randomEnv(bi.step);
      const kOf = (m) => (m === 'hold' || m === 'cut' || m === 'flash' ? 0 : m === 'rise' ? 1 - ph : ph); // 0 = dense, 1 = lightest
      // 'cut' (固定暗転): fully dense, then everything disappears at once at the middle of the step (100 -> 0, no fade)
      // 'flash' (フラッシュ): fully dense for one 16th note (at the section tempo) from the step start, then gone at once.
      // At least one frame is always shown (low FPS: the 16th can be shorter than a frame).
      const flashEnd = info ? 1 : Math.min(1, Math.max((bi.div || 1) / 4, (1 / (this.fps || 60)) / bi.stepDur + 1e-6));
      const aOf = (m) => (m === 'cut' ? (ph < 0.5 ? 1 : 0) : m === 'flash' ? (ph < flashEnd ? 1 : 0) : 1 - 0.58 * Math.pow(kOf(m), 1.3));
      // 'element': every element on screen gets its own pattern (neighbours differ)
      const perEl = !info && mode === 'element';
      let elModes = null;
      if (perEl) {
        const M = ['decay', 'hold', 'rise'];
        elModes = [];
        for (let i = 0; i < sc.ops.length; i++) {
          const opts = i ? M.filter((m) => m !== elModes[i - 1]) : M;
          elModes.push(opts[hash(this.seed, bi.step, i, 517) % opts.length]);
        }
        mode = elModes[0]; // background follows the main element
      }
      const k = kOf(mode);
      // 固定暗転: in the second half of the step everything except the HUD is gone (HUD stays visible)
      const cutOff = !info && !perEl && ((mode === 'cut' && ph >= 0.5) || (mode === 'flash' && ph >= flashEnd));
      const alpha = info || perEl || mode === 'cut' || mode === 'flash' ? 1 : aOf(mode);
      const wash = info ? 0 : 0.16 * k;
      const L = this.L;
      L.setTransform(1, 0, 0, 1, 0, 0); L.globalAlpha = 1; L.globalCompositeOperation = 'source-over';
      L.clearRect(0, 0, S, S);
      const bar = Math.floor(bi.beat / 4) + 1, bib = ((bi.beat % 4) + 4) % 4;
      const fc = {
        at: bi.at, phase: ph, bphase: info ? bi.phase : ((bi.vb % 1) + 1) % 1, beat: info ? bi.beat : Math.floor(bi.vb + 1e-9), beatInBar: bib, // beat clock at the section tempo (BPM 1/2, 倍速)
        beatLabel: 'BAR ' + String(bar).padStart(3, '0') + '.' + (bib + 1), 
        tc: tc(t), progress: Math.min(1, t / this.videoDur), hudHide: sc.hudHide, div: info ? 1 : bi.div, step: bi.step, dur: info ? this.beatSec : bi.stepDur
      };
      Object.assign(fc, this.fcExtra(bi.at));
      if (info) { fc.energy = 1; fc.rep = 1; }
      fc.seed = this.seed; fc.smooth = !stopBar;
      fc.k16 = info ? 0 : fc.n16 - Math.floor(bi.vStep * 4 + 1e-6);
      fc.dphase = (ph * fc.rep) % 1; // cyclical moves run rep-times per step on dynamic bars
      if (!info && !perEl && mode === 'flash') { // フラッシュ: every element is frozen (the step-start moment, settled shapes)
        const fx = this.fcExtra(bi.stepAt + 1e-6);
        Object.assign(fc, { at: bi.stepAt, mt: fx.mt, n16: Math.floor(bi.vStep * 4 + 1e-6), p16: 0, k16: 0, phase: 1, dphase: 1, bphase: ((bi.vStep % 1) + 1) % 1, beat: Math.floor(bi.vStep + 1e-9), tc: tc(bi.stepAt - this.videoStart), progress: Math.min(1, Math.max(0, (bi.stepAt - this.videoStart) / this.videoDur)), frozen: true });
      } else if (fc.frozen && !info) { fc.phase = 1; fc.dphase = 1; fc.p16 = 0; fc.n16 -= fc.k16; fc.k16 = 0; } // モーション「なし（固定）」: show the settled end state, no movement
      let posted = false;
      sc.ops.forEach((op, i) => {
        if (cutOff && !op.isHud) return;
        if (op.isHud && sc.post && !posted && !cutOff) { this.applyPost(L, sc.post, fc); posted = true; }
        L.setTransform(1, 0, 0, 1, 0, 0);
        INK_MUL = perEl ? aOf(elModes[i]) : 1; L.save(); op(L, fc); L.restore();
      });
      L.setTransform(1, 0, 0, 1, 0, 0);
      if (sc.post && !posted && !cutOff) this.applyPost(L, sc.post, fc);
      if (sc.bg && !cutOff) { L.setTransform(1, 0, 0, 1, 0, 0); INK_MUL = 1; L.save(); this.drawBgShape(L, sc.bg, fc); L.restore(); }
      INK_MUL = 1;
      // composite
      ctx.save(); ctx.setTransform(1, 0, 0, 1, 0, 0); ctx.globalAlpha = 1; ctx.globalCompositeOperation = 'source-over';
      const flashOn = sc.flash && ph < 0.07 && mode !== 'rise' && mode !== 'flash' && !perEl && !cutOff; // (no color inversion inside フラッシュ: the shown frame stays fixed)
      ctx.fillStyle = flashOn ? css(fg) : mix(bg, fg, wash); ctx.fillRect(0, 0, S, S);
      // tint layer with fg color
      L.globalCompositeOperation = 'source-in'; L.globalAlpha = 1; L.fillStyle = flashOn ? css(bg) : css(fg); L.fillRect(0, 0, S, S);
      L.globalCompositeOperation = 'source-over';
      ctx.globalAlpha = alpha; ctx.drawImage(this.layer, 0, 0);
      ctx.restore();
    }
  }

  function tc(t) { const m = Math.floor(t / 60), s = Math.floor(t % 60), f = Math.floor((t % 1) * 100); return String(m).padStart(2, '0') + ':' + String(s).padStart(2, '0') + '.' + String(f).padStart(2, '0'); }

  function makeCoverMasks(img) {
    const N = 270; // dithered resolution
    const c = (typeof OffscreenCanvas !== 'undefined') ? new OffscreenCanvas(N, N) : Object.assign(document.createElement('canvas'), { width: N, height: N });
    const x = c.getContext('2d');
    const s = Math.min(img.width, img.height);
    x.drawImage(img, (img.width - s) / 2, (img.height - s) / 2, s, s, 0, 0, N, N);
    const d = x.getImageData(0, 0, N, N);
    const lum = new Float32Array(N * N); let lo = 1, hi = 0;
    for (let i = 0; i < N * N; i++) { const v = (0.299 * d.data[i * 4] + 0.587 * d.data[i * 4 + 1] + 0.114 * d.data[i * 4 + 2]) / 255; lum[i] = v; lo = Math.min(lo, v); hi = Math.max(hi, v); }
    const B8 = [0, 32, 8, 40, 2, 34, 10, 42, 48, 16, 56, 24, 50, 18, 58, 26, 12, 44, 4, 36, 14, 46, 6, 38, 60, 28, 52, 20, 62, 30, 54, 22, 3, 35, 11, 43, 1, 33, 9, 41, 51, 19, 59, 27, 49, 17, 57, 25, 15, 47, 7, 39, 13, 45, 5, 37, 63, 31, 55, 23, 61, 29, 53, 21];
    const mk = (inv) => {
      const o = x.createImageData(N, N);
      for (let yy = 0; yy < N; yy++) for (let xx = 0; xx < N; xx++) {
        const i = yy * N + xx; const v = (lum[i] - lo) / Math.max(0.01, hi - lo);
        const th = (B8[(yy % 8) * 8 + (xx % 8)] + 0.5) / 64;
        let on = v < th; if (inv) on = !on;
        o.data[i * 4 + 3] = on ? 255 : 0;
      }
      const cc = (typeof OffscreenCanvas !== 'undefined') ? new OffscreenCanvas(N, N) : Object.assign(document.createElement('canvas'), { width: N, height: N });
      cc.getContext('2d').putImageData(o, 0, 0); return cc;
    };
    return { pos: mk(false), inv: mk(true) };
  }

  function mkCanvas(w, h) { return (typeof OffscreenCanvas !== 'undefined') ? new OffscreenCanvas(w, h) : Object.assign(document.createElement('canvas'), { width: w, height: h }); }
  // expressions whose motif sits in the middle of the screen (never placed behind a waveform wipe)
  Engine.CENTER_MOTIF = new Set(['wave', 'ring', 'radial', 'gauge', 'speed', 'ticks', 'splash', 'tunnel', 'corridor', 'explode', 'cluster', 'brackets', 'dashField', 'counter', 'halftone', 'confetti', 'typewriter', 'letterbox', 'stamp', 'annotate', 'roughFrame', 'dotPath', 'slashes', 'lineDraw', 'flip', 'checker', 'wipe', 'diagBands', 'smear', 'lowres', 'datamosh', 'scanTear', 'glitch', 'split', 'huge', 'build', 'cover', 'ringStack', 'wordCards', 'skylineArc', 'crownRing', 'brickCorridor', 'endCard', 'octCorridor', 'slitScan', 'spokesUp', 'porthole', 'limbTitle', 'quoteCard', 'whisperWord', 'chevronMesh', 'zebraTunnel', 'triLadder', 'hexLines', 'kaleidoLines', 'discWall', 'wireCube', 'boxRoom', 'frameNest', 'lineBevel', 'ringMoire', 'cubeNet', 'outlineTunnel', 'discPop', 'hubSpokes', 'ringBowl', 'hatchDisc', 'balance', 'pickSticks', 'dotSphere', 'laserFan']);
  // main expressions that don't move by themselves (bottom-layer triangles may flip only behind these)
  Engine.SPARSE = new Set(['discPop', 'ridges', 'sunRays', 'lollipops', 'balance', 'wireCube', 'laserCross', 'laserFan', 'laserCurtain', 'laserBounce', 'laserPlane', 'hubSpokes', 'waveBall', 'pickSticks', 'dotSphere', 'cubeNet', 'huge', 'ringBowl', 'hatchDisc', 'stairBars', 'moonPair', 'spokesUp', 'skylineArc']);
  // mains that draw no song text (used when every text item is off / tags hidden, e.g. VJ material)
  Engine.NOTEXT = new Set(['wave', 'counter', 'fanHorizon', 'ringStack', 'softBars', 'pylon', 'facets', 'wordCards', 'skylineArc', 'crownRing', 'brickCorridor', 'octCorridor', 'slitScan', 'moonPair', 'lightBank', 'spokesUp', 'porthole', 'chevronMesh', 'chevronRush', 'zebraTunnel', 'triLadder', 'moireCloth', 'hexLines', 'bendStripes', 'chevronField', 'kaleidoLines', 'arcStack', 'triMosaic', 'lineCorner', 'discWall', 'laserCross', 'laserFan', 'laserCurtain', 'laserBounce', 'laserPlane', 'wireCube', 'boxRoom', 'frameNest', 'lineBevel', 'ringMoire', 'dataWall', 'cubeNet', 'outlineTunnel', 'discPop', 'crossMarks', 'ridges', 'sticks', 'hubSpokes', 'sunRays', 'ringBowl', 'lollipops', 'rockPack', 'circlePack', 'stairBars', 'hatchDisc', 'brickLines', 'blockTilt', 'balance', 'dotGridWave', 'waveBall', 'pickSticks', 'dotSphere']);
  // Playlist mode HUD: one fixed font, 70% of the ZIDOEIZO HUD size (top fs / bottom line bs), closer to the corners (m)
  Engine.PL_HUD = { fs: 14, bs: 18, m: 20, weight: 700, family: '"Space Mono", "Noto Sans JP", "Hiragino Sans", ui-monospace, monospace' };
  Engine.NO_HUD = new Set(); // mains that hide the HUD while they are shown (the HUD setting itself is not changed)
  Engine.SYMMETRIC = new Set(['kaleidoLines', 'hexLines', 'zebraTunnel', 'tunnel', 'octCorridor', 'ringMoire', 'frameNest', 'lineBevel', 'spokesUp', 'radial', 'ring', 'triLadder']);
  Engine.FINE_LINES = new Set(['moireCloth', 'hexLines', 'kaleidoLines', 'triMosaic', 'lineCorner', 'discWall', 'ringMoire', 'hatchDisc', 'zebraTunnel', 'bendStripes', 'chevronField']);
  Engine.TUNNELS = new Set(['tunnel', 'zebraTunnel', 'triLadder', 'hexLines', 'outlineTunnel', 'octCorridor', 'brickCorridor', 'corridor', 'frameNest', 'boxRoom']);
  Engine.STATIC_EXPR = new Set(['grid', 'roughFrame']);
  // 展開のカラー: sections (raw, any order) -> effective colors per row + the change points that are really used.
  // A row with its own colors (ca/cb) changes the colors only when it starts 1 bar (4 beats) or more after the
  // previous change (or the video start); otherwise it keeps the colors in effect (flash safety).
  Engine.MIN_COLOR_GAP = 4;
  Engine.colorPlan = function (sections, base, startBeat) {
    const pos = (r) => (r.bar - 1) * 4 + ((r.beat || 1) - 1) + ((r.sub || 1) - 1) / 4;
    const rows = (sections && sections.length ? sections : [{ bar: 1, beat: 1 }]).map((r, i) => ({ r, i, p: pos(r) })).sort((a, b) => a.p - b.p);
    let A = base.A, B = base.B, last = startBeat || 0;
    const out = new Array(rows.length), changes = [{ pos: -1e9, A, B }];
    rows.forEach((x, k) => {
      const own = k > 0 && !!(x.r.ca && x.r.cb);
      const allowed = k === 0 || x.p - last >= Engine.MIN_COLOR_GAP;
      let applied = false;
      if (own && allowed && (x.r.ca !== A || x.r.cb !== B)) { A = x.r.ca; B = x.r.cb; last = x.p; applied = true; changes.push({ pos: x.p, A, B, fade: x.r.cf | 0 }); }
      out[x.i] = { A, B, own, allowed, applied, pos: x.p, wait: allowed ? 0 : Engine.MIN_COLOR_GAP - (x.p - last) };
    });
    return { rows: out, changes };
  };

  // ---- SEED generations ----
  // A released SEED must always render the same picture, so newer looks are switched on only from a higher SEED up.
  // Each row: from SEED `min` (compared as an int32, like `seed | 0`) the listed features are on. Rows add up:
  // a SEED gets the features of every row whose `min` it reaches.
  // To add new looks: append a row with a higher `min` and a new feature name, and check that feature where the
  // looks are picked. Never change, remove or reorder existing rows (that would change released SEEDs).
  //   newer : set 9 / set 10 mains (SET9), upgraded mains (UPGRADE), per-seed favourites and amounts (seedBias /
  //           seedProfile), newer overlays (OV2), post effects (POSTS2), bottom shapes (BG2), composition check (refineScene)
  //   set12 : set 12 mains (SET12)
  // New SEEDs (first start, シャッフル) are picked from the newest row: min .. min + NEW_SEED_SPAN - 1.
  // tests/seed-regression.cjs checks that SEEDs in every range still render exactly as before.
  Engine.SEED_GENERATIONS = [
    { min: 100000, features: ['newer'] },
    { min: 200000, features: ['set12'] },
  ];
  Engine.NEW_SEED_SPAN = 100000;
  Engine.seedFeatures = function (seed) {
    const s = seed | 0, f = {};
    for (const g of Engine.SEED_GENERATIONS) if (s >= g.min) for (const k of g.features) f[k] = true;
    return f;
  };
  // a new SEED in the newest generation; r is a random number in [0, 1)
  Engine.newSeed = function (r) { const g = Engine.SEED_GENERATIONS; return g[g.length - 1].min + Math.floor(r * Engine.NEW_SEED_SPAN); };
  root.Engine = Engine;
  root.RenderUtil = { tc, S, H: { zoomPulse, textBlock, drawText, ink, knock, measure, fit, fontStr, rand, pickArr, weighted, hash, mulberry32, mkCanvas } };
})(typeof self !== 'undefined' ? self : this);

