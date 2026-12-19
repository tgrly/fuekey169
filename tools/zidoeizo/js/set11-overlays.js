// Set 11 — new overlays (重ねる要素), bottom shapes (最下層の図形), post effects (画面全体の効果) and brushed-up
// versions of a few older mains. Everything here is used only when SEED >= 100000 (separate random streams in
// render.js buildScene), so SEED 0-99999 render exactly as before. Two colours only, no text, no whole-screen shake.
(function () {
  'use strict';
  const { ink, knock, rand, hash, mkCanvas } = RenderUtil.H;
  const S = RenderUtil.S;
  const P = Engine.prototype;
  const TAU = Math.PI * 2;
  const clamp01 = (v) => Math.max(0, Math.min(1, v));
  const easeOut = (t) => 1 - Math.pow(1 - t, 3);
  const easeIO = (t) => (t < 0.5 ? 4 * t * t * t : 1 - Math.pow(-2 * t + 2, 3) / 2);
  const u = (a, b, c) => (hash(a | 0, b | 0, c | 0) % 10000) / 10000;
  const xor = (L, a) => { ink(L, a); L.globalCompositeOperation = 'xor'; };
  const level = (eng, fc) => { if (!eng.mono || fc.frozen) return 0.5; const e = eng.env(fc.at, 0.08, 1, true); return clamp01(Math.max(e.mx[0], -e.mn[0])); };
  const beatPos = (eng, fc) => { const b = Math.max(0, (fc.at - (eng.offset || 0)) / (eng.beatSec || 0.5)); return [Math.floor(b), b - Math.floor(b)]; };
  const beam = (L, x0, y0, x1, y1, w, a) => { ink(L, 0.16 * (a == null ? 1 : a)); L.lineWidth = w * 5; L.lineCap = 'round'; L.beginPath(); L.moveTo(x0, y0); L.lineTo(x1, y1); L.stroke(); ink(L, a == null ? 1 : a); L.lineWidth = w; L.beginPath(); L.moveTo(x0, y0); L.lineTo(x1, y1); L.stroke(); L.lineCap = 'butt'; };

  // ================================================================= overlays (重ねる要素)
  // camera viewfinder: corner brackets, centre cross, a blinking dot and a level bar (no letters)
  P.op_ov_viewfinder = function (rng) {
    const m = S * rand(rng, 0.05, 0.08), arm = S * 0.09;
    return (L, fc) => {
      xor(L); const a = m, b = S - m;
      for (const [x, y, sx, sy] of [[a, a, 1, 1], [b, a, -1, 1], [b, b, -1, -1], [a, b, 1, -1]]) { L.fillRect(x, y, sx * arm, sy * 6); L.fillRect(x, y, sx * 6, sy * arm); }
      L.fillRect(S / 2 - 26, S / 2 - 2, 52, 4); L.fillRect(S / 2 - 2, S / 2 - 26, 4, 52);
      if ((Math.floor(fc.at * 2) % 2) === 0) { L.beginPath(); L.arc(a + 34, a + 40, 11, 0, TAU); L.fill(); }
      const lv = level(this, fc); for (let i = 0; i < 12; i++) { if (i / 12 > lv) break; L.fillRect(b - 30, b - 40 - i * 14, 14, 9); }
      L.lineWidth = 3; L.strokeRect(b - 120, a + 26, 70, 30); L.fillRect(b - 50, a + 34, 6, 14); L.fillRect(b - 114, a + 32, 40 * (0.4 + 0.6 * lv), 18); // battery
    };
  };
  // scanner bar sweeping down once per bar, with thin trailing lines
  P.op_ov_scanBar = function (rng) {
    const thick = S * rand(rng, 0.02, 0.05), vert = rng() < 0.3;
    return (L, fc) => {
      const [b, ph] = beatPos(this, fc), t = ((b % 4) + ph) / 4, pos = -thick + (S + thick * 2) * t;
      xor(L);
      if (vert) { L.fillRect(pos, 0, thick, S); for (let k = 1; k <= 4; k++) L.fillRect(pos - k * 22, 0, 3, S); }
      else { L.fillRect(0, pos, S, thick); for (let k = 1; k <= 4; k++) L.fillRect(0, pos - k * 22, S, 3); }
    };
  };
  Engine.OV2 = ['viewfinder', 'scanBar']; // reticle removed (v90)

  // ================================================================= bottom shapes (最下層の図形)
  const BG2 = {
    hexagon: (L) => { for (let i = 0; i < 6; i++) { const a = i / 6 * TAU + Math.PI / 6; const x = S / 2 + Math.cos(a) * S * 0.5, y = S / 2 + Math.sin(a) * S * 0.5; i ? L.lineTo(x, y) : L.moveTo(x, y); } L.closePath(); },
    cross: (L) => { const w = S * 0.28; L.rect(S / 2 - w / 2, 0, w, S); L.rect(0, S / 2 - w / 2, S / 2 - w / 2, w); L.rect(S / 2 + w / 2, S / 2 - w / 2, S / 2 - w / 2, w); },
    rings: (L) => { for (let k = 5; k >= 1; k--) { L.moveTo(S / 2 + k * S * 0.1, S / 2); L.arc(S / 2, S / 2, k * S * 0.1, 0, TAU, k % 2 === 0); } },
    diagBands: (L) => { for (let i = -2; i < 3; i += 2) { const o = i * S * 0.26; L.moveTo(o, S); L.lineTo(o + S * 0.26, S); L.lineTo(o + S * 1.26, 0); L.lineTo(o + S, 0); L.closePath(); } }
  };
  Engine.BG2 = Object.keys(BG2);
  const drawBg0 = P.drawBgShape;
  P.drawBgShape = function (L, g, fc) {
    if (!BG2[g.kind]) return drawBg0.call(this, L, g, fc);
    L.save(); ink(L); L.globalCompositeOperation = 'xor'; L.beginPath(); BG2[g.kind](L); L.fill('evenodd'); L.restore();
  };

  // ================================================================= post effects (画面全体の効果)
  const B4 = [0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5];
  let PB = {};
  const pbuf = (k, w, h) => { let c = PB[k]; if (!c || c.width !== w || c.height !== h) c = PB[k] = mkCanvas(w, h); const x = c.getContext('2d', { willReadFrequently: true }); x.setTransform(1, 0, 0, 1, 0, 0); x.globalAlpha = 1; x.globalCompositeOperation = 'source-over'; x.clearRect(0, 0, w, h); return x; };
  const POST2 = {
    // LED matrix: the picture sampled on a grid and redrawn as round dots sized by coverage
    ledDots(L, p, fc, c) {
      const g = 60, cs = S / g, x = pbuf('led', g, g); x.imageSmoothingEnabled = true; x.drawImage(c, 0, 0, g, g); const d = x.getImageData(0, 0, g, g).data;
      L.fillStyle = '#000'; L.beginPath();
      for (let j = 0; j < g; j++) for (let i = 0; i < g; i++) { const a = d[(j * g + i) * 4 + 3] / 255; if (a < 0.06) continue; const r = cs * 0.5 * Math.sqrt(a) * 0.95; L.moveTo((i + 0.5) * cs + r, (j + 0.5) * cs); L.arc((i + 0.5) * cs, (j + 0.5) * cs, r, 0, TAU); }
      L.fill(); void p; void fc;
    },
    // zoom (radial) blur from the centre, stronger on the beat
    zoomBlur(L, p, fc, c) {
      const [, ph] = beatPos(this, fc), k = 0.05 + 0.1 * Math.pow(1 - ph, 2), n = 5;
      L.globalAlpha = 1; L.drawImage(c, 0, 0);
      for (let i = 1; i <= n; i++) { const s = 1 + k * i / n; L.globalAlpha = 0.5 * (1 - i / (n + 1)); L.drawImage(c, S / 2 - S * s / 2, S / 2 - S * s / 2, S * s, S * s); }
      L.globalAlpha = 1; void p;
    },
    // edge detection look: shapes become outlines (picture minus a shrunk copy of itself)
    edge(L, p, fc, c) {
      const r = 5, E = this.scratch(2), X = E.x; X.drawImage(c, 0, 0); X.globalCompositeOperation = 'destination-in';
      for (const [dx, dy] of [[r, 0], [-r, 0], [0, r], [0, -r]]) X.drawImage(c, dx, dy);
      L.drawImage(c, 0, 0); L.globalCompositeOperation = 'destination-out'; L.drawImage(E.c, 0, 0); L.globalCompositeOperation = 'source-over'; void p; void fc;
    },
    // ordered (Bayer) dither: soft / tinted areas become a 1-bit dot pattern, chunky pixels
    dither(L, p, fc, c) {
      const R = 270, x = pbuf('dth', R, R); x.imageSmoothingEnabled = true; x.drawImage(c, 0, 0, R, R); const im = x.getImageData(0, 0, R, R), d = im.data;
      for (let j = 0; j < R; j++) for (let i = 0; i < R; i++) { const q = (j * R + i) * 4 + 3; d[q] = d[q] / 255 > (B4[(j % 4) * 4 + (i % 4)] + 0.5) / 16 ? 255 : 0; }
      x.putImageData(im, 0, 0); L.imageSmoothingEnabled = false; L.drawImage(x.canvas, 0, 0, S, S); void p; void fc;
    }
  };
  Engine.POSTS2 = Object.keys(POST2);
  const applyPost0 = P.applyPost;
  P.applyPost = function (L, p, fc) {
    if (!POST2[p.kind]) return applyPost0.call(this, L, p, fc);
    const src = this.scratch(1); src.x.drawImage(this.layer, 0, 0); const c = src.c;
    L.save(); L.setTransform(1, 0, 0, 1, 0, 0); L.globalAlpha = 1; L.globalCompositeOperation = 'source-over'; L.clearRect(0, 0, S, S);
    POST2[p.kind].call(this, L, p, fc, c);
    L.restore();
  };

  // ================================================================= brushed-up mains (used instead of the old ones when SEED >= 100000)
  // wireCube -> tesseract: a 4D hypercube turning in two planes, projected to 3D then 2D, vertex dots, inner/outer cube emphasised
  P.op_wireCube_v2 = function (rng) {
    const sc = S * rand(rng, 0.15, 0.18), V = [];
    for (let i = 0; i < 16; i++) V.push([(i & 1) ? 1 : -1, (i & 2) ? 1 : -1, (i & 4) ? 1 : -1, (i & 8) ? 1 : -1]);
    const E = []; for (let i = 0; i < 16; i++) for (let b = 0; b < 4; b++) { const j = i ^ (1 << b); if (j > i) E.push([i, j, b]); }
    return (L, fc) => {
      const a = fc.mt * 0.55, bb = fc.mt * 0.35, ry = fc.mt * 0.3 + 0.5, rx = 0.45, lv = level(this, fc);
      const pts = V.map(([x, y, z, w]) => {
        let x1 = x * Math.cos(a) - w * Math.sin(a), w1 = x * Math.sin(a) + w * Math.cos(a); let y1 = y * Math.cos(bb) - w1 * Math.sin(bb); w1 = y * Math.sin(bb) + w1 * Math.cos(bb);
        const k4 = 3.2 / (3.2 - w1); let X = x1 * k4, Y = y1 * k4, Z = z * k4;
        const X2 = X * Math.cos(ry) + Z * Math.sin(ry), Z2 = -X * Math.sin(ry) + Z * Math.cos(ry), Y2 = Y * Math.cos(rx) - Z2 * Math.sin(rx), Z3 = Y * Math.sin(rx) + Z2 * Math.cos(rx);
        const k3 = 5 / (5 + Z3); return [S / 2 + X2 * sc * k3, S / 2 + Y2 * sc * k3, w1, Z3];
      });
      L.lineCap = 'round';
      for (const [i, j, b] of E) { const p = pts[i], q = pts[j], dep = (p[3] + q[3]) / 2; ink(L, b === 3 ? 0.45 : clamp01(0.95 - dep * 0.12)); L.lineWidth = b === 3 ? 2.5 : 5; L.beginPath(); L.moveTo(p[0], p[1]); L.lineTo(q[0], q[1]); L.stroke(); }
      ink(L); for (const p of pts) { L.beginPath(); L.arc(p[0], p[1], 7 + lv * 6 + (p[2] > 0 ? 3 : 0), 0, TAU); L.fill(); }
      L.lineCap = 'butt';
    };
  };
  // dotSphere -> larger sphere of round dots sized by depth, surface pushed out by the sound, a turning equator ring
  P.op_dotSphere_v2 = function (rng) {
    const n = 700 + Math.floor(rng() * 300), R0 = S * rand(rng, 0.3, 0.36), salt = Math.floor(rng() * 1e5);
    const pts = Array.from({ length: n }, (_, i) => { const y = 1 - (i + 0.5) / n * 2, r = Math.sqrt(1 - y * y), a = i * 2.39996; return [Math.cos(a) * r, y, Math.sin(a) * r, u(i, 1, salt)]; });
    return (L, fc) => {
      const lv = level(this, fc), [, ph] = beatPos(this, fc), R = R0 * (0.92 + 0.08 * Math.pow(1 - ph, 3)), ry = fc.mt * 0.5, rx = 0.35 + Math.sin(fc.mt * 0.2) * 0.15;
      const proj = [];
      for (const [x, y, z, w] of pts) { const bump = 1 + lv * 0.22 * Math.max(0, Math.sin(w * 30 + fc.mt * 4)); const a = x * Math.cos(ry) + z * Math.sin(ry), c = -x * Math.sin(ry) + z * Math.cos(ry), b = y * Math.cos(rx) - c * Math.sin(rx), d = y * Math.sin(rx) + c * Math.cos(rx); proj.push([a * bump, b * bump, d]); }
      proj.sort((p, q) => q[2] - p[2]);
      for (const [a, b, d] of proj) { const k = 3 / (3 + d), s = (1.5 + (1 - d) * 3.2) * k; ink(L, d > 0 ? 0.35 : 1); L.beginPath(); L.arc(S / 2 + a * R * k, S / 2 + b * R * k, s, 0, TAU); L.fill(); }
    };
  };
  // laserBounce -> several beams bouncing off the screen edges continuously (glowing), sparks where they hit
  P.op_laserBounce_v2 = function (rng) {
    const n = 2 + Math.floor(rng() * 3), salt = Math.floor(rng() * 1e5), B = [];
    for (let i = 0; i < n; i++) B.push({ x: rng(), y: rng(), a: rng() * TAU, v: rand(rng, 0.7, 1.3) });
    const tri = (v) => { const m = ((v % 2) + 2) % 2; return m > 1 ? 2 - m : m; };
    return (L, fc) => {
      const lv = level(this, fc);
      for (const [i, b] of B.entries()) {
        const len = 5.2, NP = 80, pts = []; // v90: twice as fast, twice as long
        for (let k = 0; k <= NP; k++) { const t = fc.mt * 0.7 * b.v - k * len / NP; pts.push([S * tri(b.x + Math.cos(b.a) * t), S * tri(b.y + Math.sin(b.a) * t)]); }
        ink(L, 0.14); L.lineWidth = (5 + lv * 3) * 5; L.lineJoin = 'round'; L.lineCap = 'round'; L.beginPath(); pts.forEach((q, k) => (k ? L.lineTo(q[0], q[1]) : L.moveTo(q[0], q[1]))); L.stroke();
        L.lineCap = 'butt'; L.lineWidth = 5 + lv * 3; for (let k = 0; k < NP; k++) { ink(L, 1 - k / (NP * 1.1)); L.beginPath(); L.moveTo(pts[k][0], pts[k][1]); L.lineTo(pts[k + 1][0], pts[k + 1][1]); L.stroke(); }
        ink(L); L.beginPath(); L.arc(pts[0][0], pts[0][1], 9 + lv * 6, 0, TAU); L.fill();
        for (let k = 1; k < NP; k++) { const [x, y] = pts[k]; if (x < 4 || x > S - 4 || y < 4 || y > S - 4) { ink(L, 1 - k / NP); for (let s = 0; s < 6; s++) { const a = s / 6 * TAU + u(k, s, salt + i); L.fillRect(x + Math.cos(a) * 14, y + Math.sin(a) * 14, 5, 5); } } }
      }
    };
  };
  // discPop -> disc that pops on the beat, sound-reactive size, shockwave rings and a burst of particles
  P.op_discPop_v2 = function (rng) {
    const cx = S * rand(rng, 0.38, 0.62), cy = S * rand(rng, 0.38, 0.62), R = S * rand(rng, 0.14, 0.22), n = 36 + Math.floor(rng() * 24), salt = Math.floor(rng() * 1e5);
    return (L, fc) => {
      const [b, ph] = beatPos(this, fc), lv = level(this, fc), pop = easeOut(clamp01(ph * 3)), r = R * (0.7 + 0.3 * pop) * (0.9 + lv * 0.2);
      for (let k = 0; k < 3; k++) { const t = clamp01(ph * 1.2 - k * 0.12); if (t <= 0) continue; ink(L, (1 - t) * 0.9); L.lineWidth = 10 * (1 - t) + 2; L.beginPath(); L.arc(cx, cy, r + t * S * 0.45, 0, TAU); L.stroke(); }
      ink(L); L.beginPath(); L.arc(cx, cy, r, 0, TAU); L.fill();
      for (let i = 0; i < n; i++) { const a = u(i, b, salt) * TAU, sp = 0.4 + u(i, b + 1, salt) * 0.6, d = r + easeOut(ph) * S * 0.38 * sp, s = (4 + u(i, 3, salt) * 10) * (1 - ph * 0.7); ink(L, 1 - ph * 0.6); L.save(); L.translate(cx + Math.cos(a) * d, cy + Math.sin(a) * d); L.rotate(a); L.fillRect(-s, -s * 0.35, s * 2, s * 0.7); L.restore(); }
    };
  };
  Engine.UPGRADE = { wireCube: 'wireCube_v2', dotSphere: 'dotSphere_v2', laserBounce: 'laserBounce_v2', discPop: 'discPop_v2' };
})();

// ---- v90: composition check + per-seed character (SEED >= 100000 only) ----
(function () {
  'use strict';
  const { hash, mkCanvas } = RenderUtil.H;
  const P = Engine.prototype;
  const u = (a, b, c) => (hash(a | 0, b | 0, c | 0) % 10000) / 10000;
  const G = 48; let MB = null;
  const mbuf = () => { if (!MB) MB = mkCanvas(G, G); const x = MB.getContext('2d', { willReadFrequently: true }); x.setTransform(1, 0, 0, 1, 0, 0); x.globalAlpha = 1; x.globalCompositeOperation = 'source-over'; x.imageSmoothingEnabled = true; x.clearRect(0, 0, G, G); return x; };
  // each seed favours its own handful of mains (x3.2), keeps others normal or rare, so seeds feel different from each other
  Engine.seedBias = (seed, k) => { const r = u(seed, hash(k.length, k.charCodeAt(0), k.charCodeAt(k.length - 1)) + k.length * 131, 4242); return r < 0.22 ? 3.2 : r < 0.62 ? 1 : 0.35; };
  // per-seed amounts of the newer overlays / post effects / bottom shapes (x0.5 .. x1.5)
  Engine.seedProfile = (seed) => ({ ov: 0.5 + u(seed, 1, 4343), post: 0.5 + u(seed, 2, 4343), bg: 0.5 + u(seed, 3, 4343) });
  // measure where the main object and every secondary layer (wipe / scatter text / overlay / bottom shape) put ink,
  // sampled in the middle of the step on a 48x48 grid; a secondary that sits on top of the main object
  // (more than half of the smaller one shared) is dropped, so objects never pile up on each other
  P.refineScene = function (prim, ops, bg, beat) {
    const at = (this.offset || 0) + (beat + 0.5) * (this.beatSec || 0.5);
    const fc = Object.assign({ at, phase: 0.5, bphase: 0.5, beat, beatInBar: ((beat % 4) + 4) % 4, beatLabel: 'BAR 000.0', tc: '00:00.00', progress: 0.5, div: 1, step: beat, dur: this.beatSec }, this.fcExtra(at), { k16: 0, dphase: 0.5, p16: 0, seed: this.seed, smooth: true, energy: 1, rep: 1 });
    const grab = (sc) => { const m = mbuf(); m.drawImage(sc.c, 0, 0, G, G); return m.getImageData(0, 0, G, G).data; };
    const mask = (draw, both) => { // footprint = ink the layer adds, plus (for layers that cut panels out) what it knocks away
      const sc = this.scratch(3); try { sc.x.save(); draw(sc.x); sc.x.restore(); } catch (e) { return null; }
      const d = grab(sc), a = new Uint8Array(G * G); let n = 0;
      for (let i = 0; i < G * G; i++) if (d[i * 4 + 3] > 40) { a[i] = 1; n++; }
      if (both) {
        const s2 = this.scratch(3); s2.x.fillStyle = '#000'; s2.x.fillRect(0, 0, RenderUtil.S, RenderUtil.S); try { s2.x.save(); draw(s2.x); s2.x.restore(); } catch (e) { return { a, n }; }
        const d2 = grab(s2); for (let i = 0; i < G * G; i++) if (!a[i] && d2[i * 4 + 3] < 215) { a[i] = 1; n++; }
      }
      return { a, n };
    };
    const M = mask((x) => ops[0](x, fc)); if (!M || M.n < 6) return { ops, bg };
    // region of the main object = its ink grown by 2 cells (so a dense pattern counts as filling the screen)
    const R = new Uint8Array(G * G); let rn = 0;
    for (let j = 0; j < G; j++) for (let i = 0; i < G; i++) { let hit = 0; for (let dj = -2; dj <= 2 && !hit; dj++) for (let di = -2; di <= 2; di++) { const x = i + di, y = j + dj; if (x >= 0 && y >= 0 && x < G && y < G && M.a[y * G + x]) { hit = 1; break; } } if (hit) { R[j * G + i] = 1; rn++; } }
    const clash = (B) => { if (!B || B.n < 6) return false; let k = 0; for (let i = 0; i < G * G; i++) if (R[i] && B.a[i]) k++; return Math.max(k / B.n, k / rn) > 0.6; };
    const keep = [ops[0]];
    for (let i = 1; i < ops.length; i++) { const o = ops[i]; if (!o.layer) { keep.push(o); continue; } if (clash(mask((x) => o(x, fc), true))) continue; keep.push(o); }
    if (bg && clash(mask((x) => this.drawBgShape(x, bg, fc)))) { // try a few other shapes that leave the main object free
      const OFF = this.off || new Set(), alts = ['halfDisc', 'ridge', 'chevron', 'diagBands', 'cross', 'rings', 'hexagon', 'disc', 'tri', 'rhombus'].filter((k) => k !== bg.kind && !OFF.has('b:' + k));
      const ord = alts.map((k, i) => [k, u(this.seed, beat * 31 + i, 4545)]).sort((p, q) => p[1] - q[1]).slice(0, 5).map((e) => e[0]);
      let found = null; for (const k of ord) { const g = Object.assign({}, bg, { kind: k, flip: false }); if (!clash(mask((x) => this.drawBgShape(x, g, fc)))) { found = g; break; } }
      bg = found;
    }
    return { ops: keep, bg };
  };
})();

