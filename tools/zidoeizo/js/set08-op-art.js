// Set 8 — from the source videos of the 5 YouTube references (SAS / SIWA / SP / SPu / SCer).
// SAS : chevrons over a zigzag wave mesh, chevron rush from both sides, striped-facet tunnel with a glowing frame,
//       triangle tunnel with ladder edges, warped moiré cloth.
// SIWA: op-art fine-line surfaces — hexagon line tunnel, bending diagonal stripes, chevron field, kaleidoscope panels,
//       stacked arcs, hatched triangle mosaic, perspective line corner, disc window in a lined wall.
// SP  : laser installation — crossing beams from emitters, beam fan, vertical beam curtain, bouncing beam, floor plane.
// SPu : wireframe cube drawn edge by edge, box room with data panels, nested bevel frames, fine-line bevel frame,
//       ring moiré, data-block wall, cube net folding, outline tunnel to an off-centre vanishing point.
// SCer: flat geometric animation — disc with particle ring, + / × marks, mountain ridges, drifting sticks, hub & spokes,
//       sun with rays, ring with half disc, EQ ridge with a ball, lollipops, packed polygons, circle packing,
//       stair bars, hatched disc, brick lines, tilted blocks, balance, dot-grid wave, wave & ball, pick-up sticks,
//       dot sphere, comb lines with a lens.
// Two colours only (ink / knock / xor on the layer). No faces, no characters, no logos.
(function () {
  'use strict';
  const { textBlock, drawText, ink, knock, fit, fontStr, rand, pickArr, hash } = RenderUtil.H;
  const S = RenderUtil.S;
  const P = Engine.prototype;
  const TAU = Math.PI * 2;
  const clamp01 = (v) => Math.max(0, Math.min(1, v));
  const easeOut = (t) => 1 - Math.pow(1 - t, 3);
  const easeIO = (t) => (t < 0.5 ? 4 * t * t * t : 1 - Math.pow(-2 * t + 2, 3) / 2);
  const u = (a, b, c) => (hash(a | 0, b | 0, c | 0) % 10000) / 10000;
  const xor = (L, a) => { ink(L, a); L.globalCompositeOperation = 'xor'; };
  function level(eng, fc) { if (!eng.mono || fc.frozen) return 0.5; const e = eng.env(fc.at, 0.08, 1, true); return clamp01(Math.max(e.mx[0], -e.mn[0])); }
  function bands(eng, fc, n) { // n amplitude bins over the last beat
    if (!eng.mono) return new Array(n).fill(0.4);
    const e = eng.env(fc.frozen ? fc.at : fc.at, eng.beatSec, n, true); const o = []; for (let i = 0; i < n; i++) o.push(clamp01(Math.max(e.mx[i], -e.mn[i]))); return o;
  }
  // parallel hatch lines over the whole screen (call inside a clip)
  // parallel hatch lines over the current clip, drawn as a rotated pattern fill (much faster than stroking every line)
  const PAT = new Map();
  function hatch(L, ang, gap, lw, off) {
    const g = Math.max(3, Math.round(gap)), w = Math.max(1, Math.min(g - 1, Math.round(lw))), key = g + '|' + w;
    let c = PAT.get(key);
    if (!c) { c = (typeof OffscreenCanvas !== 'undefined') ? new OffscreenCanvas(8, g) : Object.assign(document.createElement('canvas'), { width: 8, height: g }); const x = c.getContext('2d'); x.fillStyle = '#000'; x.fillRect(0, 0, 8, w); PAT.set(key, c); }
    const pat = L.createPattern(c, 'repeat');
    if (pat.setTransform) pat.setTransform(new DOMMatrix().translateSelf(S / 2, S / 2).rotateSelf(ang * 180 / Math.PI).translateSelf(0, ((off || 0) % g + g) % g));
    const fs = L.fillStyle; L.fillStyle = pat; L.fillRect(0, 0, S, S); L.fillStyle = fs;
  }
  const poly = (L, pts) => { L.beginPath(); pts.forEach((p, i) => (i ? L.lineTo(p[0], p[1]) : L.moveTo(p[0], p[1]))); L.closePath(); };
  const glowLine = (L, x0, y0, x1, y1, w, a) => { // two-pass "beam": soft wide + crisp core
    ink(L, 0.22 * (a == null ? 1 : a)); L.lineWidth = w * 6; L.lineCap = 'round'; L.beginPath(); L.moveTo(x0, y0); L.lineTo(x1, y1); L.stroke();
    ink(L, a == null ? 1 : a); L.lineWidth = w; L.beginPath(); L.moveTo(x0, y0); L.lineTo(x1, y1); L.stroke();
  };

  // ================================================================= SAS
  // zigzag wave mesh in perspective (a "mountain" of zigzag rows) with a solid chevron rising in the middle
  P.op_chevronMesh = function (rng) {
    const rows = 10 + Math.floor(rng() * 8), teeth = 18 + Math.floor(rng() * 14), salt = Math.floor(rng() * 1e5);
    const peak = rand(rng, 0.12, 0.3), arrow = rng() < 0.85;
    return (L, fc) => {
      const lv = level(this, fc), t = easeOut(clamp01(fc.dphase * 1.6));
      const cy = S * 0.62, sp = fc.mt * 1.2;
      L.lineJoin = 'miter';
      for (let r = 0; r < rows; r++) {
        const z = (r + (sp % 1)) / rows; const yb = cy + (z - 0.5) * S * 0.5, wdt = S * (0.35 + z * 0.65), amp = 6 + z * 26 * (0.6 + lv);
        ink(L, 0.25 + 0.75 * z); L.lineWidth = 1.2 + z * 3; L.beginPath();
        for (let i = 0; i <= teeth; i++) {
          const fx = i / teeth, x = S / 2 + (fx - 0.5) * wdt; const ridge = -Math.max(0, 1 - Math.abs(fx - 0.5) * 2) * S * peak * (1 - z * 0.6);
          const y = yb + ridge + (i % 2 ? amp : -amp) * (0.6 + 0.4 * u(i, r, salt));
          i ? L.lineTo(x, y) : L.moveTo(x, y);
        }
        L.stroke();
      }
      if (arrow) { // solid chevron (arrow head) rising from the bottom
        const h = S * 0.36 * t, w = S * 0.22, y0 = S + 4 - h * 0.15, tip = S - h;
        ink(L); poly(L, [[S / 2, tip], [S / 2 + w, S + 4], [S / 2 + w * 0.55, S + 4], [S / 2, tip + h * 0.42], [S / 2 - w * 0.55, S + 4], [S / 2 - w, S + 4]]); L.fill(); void y0;
      }
    };
  };

  // chevron rush: stacks of chevrons from the left (>>>) and right (<<<) sliding toward the centre
  P.op_chevronRush = function (rng) {
    const n = 4 + Math.floor(rng() * 4), th = rand(rng, 40, 80), gap = rand(rng, 1.6, 2.4), striped = rng() < 0.5, vert = rng() < 0.25;
    return (L, fc) => {
      L.save(); if (vert) { L.translate(S / 2, S / 2); L.rotate(Math.PI / 2); L.translate(-S / 2, -S / 2); }
      const off = (fc.mt * 160) % (th * gap);
      for (const side of [-1, 1]) {
        for (let i = -1; i < n + 1; i++) {
          const x = S / 2 + side * (S * 0.08 + i * th * gap - off) * 1; if ((side < 0 && x > S / 2) || (side > 0 && x < S / 2)) continue;
          const tip = x + side * th * 1.2 * -1, hgt = S * 0.38;
          const pts = [[x, S / 2 - hgt], [tip, S / 2], [x, S / 2 + hgt], [x + side * th, S / 2 + hgt], [tip + side * th, S / 2], [x + side * th, S / 2 - hgt]];
          ink(L, striped && i % 2 ? 0.45 : 1); poly(L, pts); L.fill();
        }
      }
      L.restore();
    };
  };

  // tunnel of striped facets around a square opening, with a glowing square frame turning in the middle
  P.op_zebraTunnel = function (rng) {
    const N = 7, sides = pickArr(rng, [4, 4, 6]), salt = Math.floor(rng() * 1e5), spin = rand(rng, -0.4, 0.4);
    return (L, fc) => {
      const z = (fc.mt * 0.5) % 1; L.save(); L.translate(S / 2, S / 2); L.rotate(fc.mt * spin * 0.3);
      const ring = (r) => Array.from({ length: sides }, (_, i) => { const a = Math.PI / sides + i * TAU / sides; return [Math.cos(a) * r, Math.sin(a) * r]; });
      for (let k = N; k >= 0; k--) {
        const f0 = Math.pow((k + z) / N, 2.2), f1 = Math.pow((k + 1 + z) / N, 2.2), r0 = 30 + f0 * S, r1 = 30 + f1 * S;
        const a = ring(r0), b = ring(r1);
        for (let i = 0; i < sides; i++) {
          const j = (i + 1) % sides; L.save(); poly(L, [a[i], a[j], b[j], b[i]]); L.clip();
          const ang = (u(k, i, salt) - 0.5) * 2.4 + (i * TAU) / sides;
          if (u(k + 9, i, salt) < 0.25) { ink(L, 0.9); L.fillRect(-S, -S, 2 * S, 2 * S); }
          else { ink(L, 0.95); hatch(L, ang, 10 + f0 * 40, 3 + f0 * 16, fc.mt * 30); }
          L.restore();
        }
      }
      L.restore();
      // glowing frame
      const t = fc.dphase, sc = S * (0.12 + 0.14 * easeOut(t)), ang = fc.mt * 0.8;
      L.save(); L.translate(S / 2, S / 2); L.rotate(ang);
      knock(L); L.fillRect(-sc * 1.25, -sc * 1.25, sc * 2.5, sc * 2.5);
      ink(L); L.lineWidth = sc * 0.28; L.strokeRect(-sc, -sc, sc * 2, sc * 2);
      ink(L, 0.25); L.lineWidth = sc * 0.6; L.strokeRect(-sc, -sc, sc * 2, sc * 2);
      L.restore();
    };
  };

  // triangle tunnel with ladder (dashed) edges, zooming
  P.op_triLadder = function (rng) {
    const N = 6, up = rng() < 0.6, spin = rng() < 0.4 ? rand(rng, -0.3, 0.3) : 0;
    return (L, fc) => {
      const z = (fc.mt * 0.45) % 1; L.save(); L.translate(S / 2, S * 0.56); L.rotate(fc.mt * spin + (up ? 0 : Math.PI));
      for (let k = N; k >= 0; k--) {
        const r = 20 + Math.pow((k + z) / N, 2.3) * S * 1.1; const pts = [0, 1, 2].map((i) => { const a = -Math.PI / 2 + i * TAU / 3; return [Math.cos(a) * r, Math.sin(a) * r]; });
        const w = 4 + r * 0.05;
        for (let i = 0; i < 3; i++) {
          const [x0, y0] = pts[i], [x1, y1] = pts[(i + 1) % 3]; const len = Math.hypot(x1 - x0, y1 - y0), ux = (x1 - x0) / len, uy = (y1 - y0) / len;
          ink(L, 0.4 + 0.6 * clamp01(r / S)); L.lineWidth = w * 0.5; L.beginPath(); L.moveTo(x0, y0); L.lineTo(x1, y1); L.stroke();
          L.lineWidth = w; L.beginPath(); const step = Math.max(10, r * 0.06);
          for (let d = step * 0.5; d < len; d += step) { const px = x0 + ux * d, py = y0 + uy * d; L.moveTo(px - uy * w, py + ux * w); L.lineTo(px + uy * w * 1.8, py - ux * w * 1.8); }
          L.stroke();
        }
      }
      L.restore();
    };
  };

  // warped moiré cloth: two fields of fine lines, one bent by a travelling sine
  P.op_moireCloth = function (rng) {
    const gap = rand(rng, 9, 14), a2 = rand(rng, 0.05, 0.25), amp = rand(rng, 20, 70), k = rand(rng, 0.004, 0.012);
    return (L, fc) => {
      ink(L); L.lineWidth = gap * 0.45; L.beginPath();
      for (let y = -gap; y < S + gap; y += gap) { L.moveTo(0, y); for (let x = 0; x <= S + 36; x += 36) L.lineTo(x, y + Math.sin(x * k + fc.mt * 1.3 + y * 0.004) * amp * (0.5 + 0.5 * Math.sin(y * 0.006 + fc.mt))); }
      L.stroke();
      xor(L, 1); L.lineWidth = gap * 0.45; L.save(); L.translate(S / 2, S / 2); L.rotate(a2 + Math.sin(fc.mt * 0.3) * 0.05); L.beginPath();
      for (let y = -S; y < S; y += gap) { L.moveTo(-S, y); L.lineTo(S, y); } L.stroke(); L.restore();
    };
  };

  // ================================================================= SIWA (op art, fine lines)
  // hexagon line tunnel: many concentric thin hexagons rushing outward, a small dark hole in the centre
  P.op_hexLines = function (rng) {
    const sides = pickArr(rng, [6, 6, 8, 4]), n = 36 + Math.floor(rng() * 30), cx = S * rand(rng, 0.42, 0.58), cy = S * rand(rng, 0.42, 0.58);
    return (L, fc) => {
      const z = (fc.mt * 0.35) % 1; ink(L);
      L.beginPath();
      for (let k = 0; k < n; k++) {
        const f = (k + z) / n, r = 12 + Math.pow(f, 2) * S * 1.1; for (let i = 0; i <= sides; i++) { const a = Math.PI / 2 + i * TAU / sides; const x = cx + Math.cos(a) * r, y = cy + Math.sin(a) * r; i ? L.lineTo(x, y) : L.moveTo(x, y); }
      }
      L.lineWidth = 2.2; L.stroke();
      L.lineWidth = 1.4; L.beginPath(); for (let i = 0; i < sides; i++) { const a = Math.PI / 2 + i * TAU / sides; L.moveTo(cx, cy); L.lineTo(cx + Math.cos(a) * S, cy + Math.sin(a) * S); } L.stroke();
      L.beginPath(); L.arc(cx, cy, 9, 0, TAU); L.fill();
    };
  };

  // bending diagonal stripes of varying width (op-art), scrolling
  P.op_bendStripes = function (rng) {
    const w0 = rand(rng, 18, 46), ang = pickArr(rng, [0.6, -0.6, 0.9, -0.9, 0.35]), bend = rand(rng, 0, 0.4), salt = Math.floor(rng() * 1e5);
    return (L, fc) => {
      L.save(); L.translate(S / 2, S / 2); L.rotate(ang); ink(L);
      const off = (fc.mt * 90) % (w0 * 2);
      for (let x = -S - w0 * 2 + off; x < S; x += w0 * 2) {
        const ww = w0 * (0.55 + 0.45 * Math.sin(x * 0.01 + fc.mt * 0.7)); L.beginPath();
        for (let y = -S; y <= S; y += 40) { const dx = Math.sin(y * 0.004 + fc.mt) * S * bend * 0.2; y === -S ? L.moveTo(x + dx, y) : L.lineTo(x + dx, y); }
        for (let y = S; y >= -S; y -= 40) { const dx = Math.sin(y * 0.004 + fc.mt) * S * bend * 0.2; L.lineTo(x + dx + ww, y); }
        L.closePath(); L.fill();
      }
      L.restore(); void salt;
    };
  };

  // full-screen chevron (zigzag) stripes moving up/down
  P.op_chevronField = function (rng) {
    const gap = rand(rng, 40, 90), teeth = pickArr(rng, [2, 3, 4, 6]), th = rand(rng, 0.3, 0.55), dir = rng() < 0.5 ? 1 : -1, vert = rng() < 0.4;
    return (L, fc) => {
      L.save(); if (vert) { L.translate(S / 2, S / 2); L.rotate(Math.PI / 2); L.translate(-S / 2, -S / 2); }
      ink(L); const off = ((fc.mt * 80 * dir) % gap + gap) % gap, tw = S / teeth, h = tw * 0.5;
      for (let y = -gap * 2 + off - h; y < S + gap; y += gap) {
        L.beginPath(); for (let i = 0; i <= teeth * 2; i++) L.lineTo(i * tw / 2, y + (i % 2 ? h : 0));
        for (let i = teeth * 2; i >= 0; i--) L.lineTo(i * tw / 2, y + (i % 2 ? h : 0) + gap * th);
        L.closePath(); L.fill();
      }
      L.restore();
    };
  };

  // kaleidoscope: 8 triangular panels (mirror symmetric), each filled with fine lines at its own angle
  P.op_kaleidoLines = function (rng) {
    const salt = Math.floor(rng() * 1e5), gap = rand(rng, 7, 13), split = pickArr(rng, [8, 8, 12, 6]);
    return (L, fc) => {
      const q = Math.floor(fc.mt * 2); const R = S * 0.75;
      for (let i = 0; i < split; i++) {
        const a0 = i * TAU / split, a1 = (i + 1) * TAU / split;
        L.save(); poly(L, [[S / 2, S / 2], [S / 2 + Math.cos(a0) * R * 1.5, S / 2 + Math.sin(a0) * R * 1.5], [S / 2 + Math.cos(a1) * R * 1.5, S / 2 + Math.sin(a1) * R * 1.5]]); L.clip();
        const base = (i % 2 ? -1 : 1) * (0.3 + u(q, i >> 1, salt) * 1.2);
        if (u(q, i, salt + 3) < 0.15) { ink(L); L.fillRect(0, 0, S, S); } else { ink(L); hatch(L, a0 + base, gap, gap * 0.4, fc.mt * 18 * (i % 2 ? 1 : -1)); }
        L.restore();
      }
      ink(L); L.lineWidth = 4; L.beginPath(); for (let i = 0; i < split; i++) { const a = i * TAU / split; L.moveTo(S / 2, S / 2); L.lineTo(S / 2 + Math.cos(a) * S, S / 2 + Math.sin(a) * S); } L.stroke();
    };
  };

  // stacked arcs (half bands) like a radiating signal, growing outward
  P.op_arcStack = function (rng) {
    const n = 5 + Math.floor(rng() * 4), th = rand(rng, 0.35, 0.6), cx = S * rand(rng, 0.35, 0.65), dir = pickArr(rng, [-1, 1]), span = rand(rng, 0.5, 0.85);
    return (L, fc) => {
      const gap = S * 0.09, off = (fc.mt * 50) % gap, cy = dir < 0 ? S * 0.12 : S * 0.88;
      ink(L);
      for (let k = 0; k < n + 1; k++) {
        const r = gap * (k + 1) + off; const a0 = (dir < 0 ? Math.PI / 2 : -Math.PI / 2) - Math.PI * span / 2, a1 = a0 + Math.PI * span;
        L.beginPath(); L.arc(cx, cy, r + gap * th / 2, a0, a1); L.arc(cx, cy, Math.max(1, r - gap * th / 2), a1, a0, true); L.closePath(); L.fill();
      }
    };
  };

  // triangle mosaic: equilateral grid, each triangle solid, empty or fine-hatched at its own angle
  P.op_triMosaic = function (rng) {
    const n = pickArr(rng, [3, 4, 5]), salt = Math.floor(rng() * 1e5);
    return (L, fc) => {
      const side = S / n * 1.2, h = side * Math.sqrt(3) / 2, q = fc.n16 >> 1;
      for (let r = -1; r < S / h + 1; r++) for (let c = -2; c < S / (side / 2) + 2; c++) {
        const up = (r + c) % 2 === 0, x = c * side / 2, y = r * h;
        const pts = up ? [[x, y + h], [x + side / 2, y], [x + side, y + h]] : [[x, y], [x + side, y], [x + side / 2, y + h]];
        const v = u(c + 50, r + 50, salt + q);
        if (v < 0.25) { ink(L); poly(L, pts); L.fill(); }
        else if (v < 0.85) { L.save(); poly(L, pts); L.clip(); ink(L); hatch(L, u(c, r, salt) * Math.PI, 8 + u(r, c, salt) * 6, 3, fc.mt * 12); L.restore(); }
      }
    };
  };

  // perspective room corner made of planes of fine lines (two walls + floor), slowly turning
  P.op_lineCorner = function (rng) {
    const gap = rand(rng, 8, 14), vx0 = rand(rng, 0.3, 0.7), floor = rng() < 0.7;
    return (L, fc) => {
      const vx = S * (vx0 + Math.sin(fc.mt * 0.3) * 0.12), vy = S * 0.42, bot = S * 0.78;
      const planes = [[[0, 0], [vx, vy], [vx, bot], [0, S]], [[S, 0], [vx, vy], [vx, bot], [S, S]]];
      if (floor) planes.push([[0, S], [vx, bot], [S, S]]);
      planes.forEach((pl, i) => {
        L.save(); poly(L, pl); L.clip(); ink(L, i === 2 ? 0.7 : 1);
        L.lineWidth = gap * 0.42; L.beginPath();
        if (i < 2) { const x0 = i ? S : 0; for (let k = 0; k <= 40; k++) { const f = k / 40; L.moveTo(x0, f * S); L.lineTo(vx, vy + (bot - vy) * f); } }
        else { for (let k = 0; k < 26; k++) { const f = Math.pow(k / 26, 1.6); const y = bot + (S - bot) * f; L.moveTo(0, y); L.lineTo(S, y); } }
        L.stroke(); L.restore();
      });
      ink(L); L.lineWidth = 5; L.beginPath(); L.moveTo(vx, 0); L.lineTo(vx, bot); L.lineTo(0, S + bot); L.moveTo(vx, bot); L.lineTo(S, S + bot); L.stroke(); void gap;
    };
  };

  // disc window in a wall of vertical fine lines; the disc slides and breathes
  P.op_discWall = function (rng) {
    const gap = rand(rng, 6, 11), R0 = S * rand(rng, 0.18, 0.3), ring = rng() < 0.6, solid = rng() < 0.5;
    return (L, fc) => {
      const lv = level(this, fc); const cx = S * (0.5 + Math.sin(fc.mt * 0.5) * 0.18), cy = S / 2, R = R0 * (0.95 + lv * 0.15);
      ink(L); L.lineWidth = gap * 0.45; L.beginPath(); for (let x = 0; x < S; x += gap) { L.moveTo(x, 0); L.lineTo(x, S); } L.stroke();
      knock(L); L.beginPath(); L.arc(cx, cy, R * (ring ? 1.18 : 1.02), 0, TAU); L.fill();
      if (ring) { ink(L); L.lineWidth = gap * 0.45; L.beginPath(); for (let r = R * 1.02; r < R * 1.18; r += gap) L.arc(cx, cy, r, 0, TAU), L.moveTo(cx + r + gap, cy); L.stroke(); }
      if (solid) { ink(L); L.beginPath(); L.arc(cx, cy, R * 0.98, 0, TAU); L.fill(); }
      else { L.save(); L.beginPath(); L.arc(cx, cy, R, 0, TAU); L.clip(); ink(L); hatch(L, 0, gap, gap * 0.45, fc.mt * 20); L.restore(); }
    };
  };

  // ================================================================= SP (lasers)
  P.op_laserCross = function (rng) {
    const n = 3 + Math.floor(rng() * 4), salt = Math.floor(rng() * 1e5);
    const em = Array.from({ length: n }, (_, i) => { const side = i % 4; const t = u(i, 1, salt); return side === 0 ? [t * S, S + 4] : side === 1 ? [S + 4, t * S] : side === 2 ? [-4, t * S] : [t * S, -4]; });
    return (L, fc) => {
      const lv = level(this, fc);
      em.forEach(([x, y], i) => {
        const base = Math.atan2(S / 2 - y, S / 2 - x), a = base + Math.sin(fc.mt * (0.4 + u(i, 2, salt)) + i) * 0.7;
        const len = S * 1.8 * easeOut(clamp01(fc.dphase * 2.5 + u(i, 3, salt) * 0.3));
        glowLine(L, x, y, x + Math.cos(a) * len, y + Math.sin(a) * len, 3 + lv * 3);
        if (u(i, 4, salt) < 0.5) glowLine(L, x, y, x + Math.cos(a + 0.06) * len, y + Math.sin(a + 0.06) * len, 1.6, 0.7);
        ink(L); L.beginPath(); L.arc(x, y, 9, 0, TAU); L.fill();
      });
    };
  };
  P.op_laserFan = function (rng) {
    const n = 10 + Math.floor(rng() * 16), corner = pickArr(rng, [[S * 0.95, S * 0.75], [S * 0.05, S * 0.8], [S / 2, S * 1.02], [S * 0.9, S * 0.1]]), spread = rand(rng, 0.5, 1.1);
    return (L, fc) => {
      const [x, y] = corner, base = Math.atan2(S * 0.45 - y, S * 0.5 - x) + Math.sin(fc.mt * 0.6) * 0.35;
      const open = spread * (0.35 + 0.65 * easeOut(clamp01(fc.dphase * 1.5)));
      for (let i = 0; i < n; i++) { const a = base + (i / (n - 1) - 0.5) * open; glowLine(L, x, y, x + Math.cos(a) * S * 2, y + Math.sin(a) * S * 2, i % 3 ? 1.8 : 3.2, i % 3 ? 0.7 : 1); }
      ink(L); L.beginPath(); L.arc(x, y, 12, 0, TAU); L.fill();
    };
  };
  P.op_laserCurtain = function (rng) {
    const n = 5 + Math.floor(rng() * 9), salt = Math.floor(rng() * 1e5), horiz = rng() < 0.3, conv = rng() < 0.4;
    return (L, fc) => {
      L.save(); if (horiz) { L.translate(S / 2, S / 2); L.rotate(Math.PI / 2); L.translate(-S / 2, -S / 2); }
      const sp = 0.4 + 0.6 * easeIO(clamp01(fc.dphase * 1.4));
      for (let i = 0; i < n; i++) {
        const f = (i + 0.5) / n - 0.5, x = S / 2 + f * S * 0.95 * sp, wob = Math.sin(fc.mt * 1.2 + i) * 10;
        const top = conv ? S / 2 + f * S * 0.15 : x + wob;
        glowLine(L, top, -10, x + wob, S + 10, u(i, 0, salt) < 0.3 ? 5 : 2, u(i, 1, salt) < 0.3 ? 0.6 : 1);
      }
      L.restore();
    };
  };
  P.op_laserBounce = function (rng) {
    const k = 5 + Math.floor(rng() * 5), salt = Math.floor(rng() * 1e5);
    const pts = Array.from({ length: k }, (_, i) => [S * (0.08 + 0.84 * u(i, 0, salt)), S * (i % 2 ? 0.12 + 0.2 * u(i, 1, salt) : 0.68 + 0.25 * u(i, 1, salt))]);
    return (L, fc) => {
      const t = clamp01(fc.dphase * 1.3) * (k - 1);
      for (let i = 0; i < k - 1; i++) {
        if (i > t) break; const f = Math.min(1, t - i); const [x0, y0] = pts[i], [x1, y1] = pts[i + 1];
        const dx = Math.sin(fc.mt + i) * 6;
        glowLine(L, x0 + dx, y0, x0 + dx + (x1 - x0) * f, y0 + (y1 - y0) * f, 2.6);
      }
      ink(L); pts.forEach(([x, y], i) => { if (i <= t + 1) { L.fillRect(x - 6, y - 6, 12, 12); } });
    };
  };
  P.op_laserPlane = function (rng) {
    const n = 14 + Math.floor(rng() * 14), src = [S * rand(rng, 0.2, 0.8), S * rand(rng, 0.42, 0.55)];
    return (L, fc) => {
      const sweep = Math.sin(fc.mt * 0.8) * 0.25;
      for (let i = 0; i < n; i++) { const f = i / (n - 1); const x1 = -S * 0.2 + f * S * 1.4, y1 = S * (1.05 + sweep * (f - 0.5)); glowLine(L, src[0], src[1], x1, y1, 1.6, 0.5 + 0.5 * (i % 2)); }
      glowLine(L, 0, src[1], S, src[1], 2.4);
      ink(L); L.beginPath(); L.arc(src[0], src[1], 8, 0, TAU); L.fill();
    };
  };

  // ================================================================= SPu (wireframes)
  const CUBE_E = [[0, 1], [1, 2], [2, 3], [3, 0], [4, 5], [5, 6], [6, 7], [7, 4], [0, 4], [1, 5], [2, 6], [3, 7]];
  function cubePts(rx, ry, sc, cx, cy) {
    const v = [[-1, -1, -1], [1, -1, -1], [1, 1, -1], [-1, 1, -1], [-1, -1, 1], [1, -1, 1], [1, 1, 1], [-1, 1, 1]];
    return v.map(([x, y, z]) => {
      let a = x * Math.cos(ry) + z * Math.sin(ry), c = -x * Math.sin(ry) + z * Math.cos(ry); let b = y * Math.cos(rx) - c * Math.sin(rx); c = y * Math.sin(rx) + c * Math.cos(rx);
      const p = 4 / (4 + c); return [cx + a * sc * p, cy + b * sc * p];
    });
  }
  // wireframe cube drawn edge by edge, then turning
  P.op_wireCube = function (rng) {
    const sc = S * rand(rng, 0.2, 0.3), dbl = rng() < 0.5, order = CUBE_E.map((e, i) => [e, u(i, 1, 77)]).sort((a, b) => a[1] - b[1]).map((e) => e[0]);
    return (L, fc) => {
      const t = clamp01(fc.dphase * 1.6) * 12, rx = 0.4 + fc.mt * 0.35, ry = 0.6 + fc.mt * 0.5;
      for (const [s2, k] of dbl ? [[1.0, 1], [0.62, 0.5]] : [[1.0, 1]]) {
        const p = cubePts(rx * (k === 1 ? 1 : -1), ry, sc * s2, S / 2, S / 2); ink(L, k); L.lineWidth = 6; L.lineCap = 'square';
        order.forEach(([a, b], i) => { if (i > t) return; const f = Math.min(1, t - i); L.beginPath(); L.moveTo(p[a][0], p[a][1]); L.lineTo(p[a][0] + (p[b][0] - p[a][0]) * f, p[a][1] + (p[b][1] - p[a][1]) * f); L.stroke(); });
      }
    };
  };
  // one-point box room: back wall + 4 side faces as wire, some faces filled with striped data blocks
  P.op_boxRoom = function (rng) {
    const salt = Math.floor(rng() * 1e5), d = rand(rng, 0.25, 0.42);
    return (L, fc) => {
      const vx = S * (0.5 + Math.sin(fc.mt * 0.4) * 0.08), vy = S * (0.5 + Math.cos(fc.mt * 0.3) * 0.06), w = S * d, q = fc.n16;
      const B = [[vx - w, vy - w * 0.75], [vx + w, vy - w * 0.75], [vx + w, vy + w * 0.75], [vx - w, vy + w * 0.75]], F = [[S * 0.06, S * 0.08], [S * 0.94, S * 0.08], [S * 0.94, S * 0.92], [S * 0.06, S * 0.92]];
      for (let i = 0; i < 4; i++) { // side faces
        const j = (i + 1) % 4, face = [F[i], F[j], B[j], B[i]];
        if (u(q >> 1, i, salt) < 0.45) { L.save(); poly(L, face); L.clip(); ink(L, 0.85); const n = 4 + (u(i, 2, salt) * 6 | 0); for (let k = 0; k < n; k++) { const f0 = k / n; if (u(q, k + i * 9, salt) < 0.45) continue; const a = [F[i][0] + (B[i][0] - F[i][0]) * f0, F[i][1] + (B[i][1] - F[i][1]) * f0]; const b = [F[j][0] + (B[j][0] - F[j][0]) * f0, F[j][1] + (B[j][1] - F[j][1]) * f0]; const f1 = (k + 0.7) / n; const c = [F[j][0] + (B[j][0] - F[j][0]) * f1, F[j][1] + (B[j][1] - F[j][1]) * f1]; const e = [F[i][0] + (B[i][0] - F[i][0]) * f1, F[i][1] + (B[i][1] - F[i][1]) * f1]; poly(L, [a, b, c, e]); L.fill(); } L.restore(); }
      }
      ink(L); L.lineWidth = 3; poly(L, B); L.stroke(); poly(L, F); L.stroke(); L.beginPath(); for (let i = 0; i < 4; i++) { L.moveTo(F[i][0], F[i][1]); L.lineTo(B[i][0], B[i][1]); } L.stroke();
      if (u(q >> 2, 9, salt) < 0.5) { L.save(); poly(L, B); L.clip(); ink(L); hatch(L, 0, 12, 5, fc.mt * 30); L.restore(); }
    };
  };
  // nested bevel frames stepping inward (frame inside frame), each a thick border with bevel corner lines
  P.op_frameNest = function (rng) {
    const n = 4 + Math.floor(rng() * 4), ratio = rand(rng, 0.68, 0.8), th = rand(rng, 0.05, 0.1), spin = rng() < 0.4 ? rand(rng, -0.3, 0.3) : 0;
    return (L, fc) => {
      const step = Math.floor(fc.dphase * n * 1.2); L.save(); L.translate(S / 2, S / 2); L.rotate(fc.mt * spin);
      let r = S * 0.46;
      for (let k = 0; k < n; k++) {
        if (k > step && !fc.frozen) break; const t = r * th * 2;
        ink(L); L.fillRect(-r, -r * 0.8, 2 * r, 2 * r * 0.8); knock(L); L.fillRect(-r + t, -r * 0.8 + t, 2 * r - 2 * t, 2 * r * 0.8 - 2 * t);
        ink(L); L.lineWidth = 2; L.beginPath(); for (const [sx, sy] of [[-1, -1], [1, -1], [1, 1], [-1, 1]]) { L.moveTo(sx * r, sy * r * 0.8); L.lineTo(sx * (r - t), sy * (r * 0.8 - t)); } L.stroke();
        r *= ratio;
      }
      L.restore();
    };
  };
  // a thick frame built from many fine parallel lines (line-stack bevel), turning in 3D-ish skew
  P.op_lineBevel = function (rng) {
    const lines = 12 + Math.floor(rng() * 12), sides = pickArr(rng, [4, 4, 6]), salt = Math.floor(rng() * 1e5);
    return (L, fc) => {
      L.save(); L.translate(S / 2, S / 2); L.rotate(fc.mt * 0.25 + u(salt, 1, 1)); L.scale(1, 0.7 + 0.3 * Math.cos(fc.mt * 0.5));
      ink(L); L.lineWidth = 2;
      for (let k = 0; k < lines; k++) { const r = S * (0.22 + 0.2 * k / lines); L.beginPath(); for (let i = 0; i <= sides; i++) { const a = Math.PI / sides + i * TAU / sides; const x = Math.cos(a) * r, y = Math.sin(a) * r; i ? L.lineTo(x, y) : L.moveTo(x, y); } L.stroke(); }
      L.lineWidth = 4; L.beginPath(); for (let i = 0; i < sides; i++) { const a = Math.PI / sides + i * TAU / sides; L.moveTo(Math.cos(a) * S * 0.22, Math.sin(a) * S * 0.22); L.lineTo(Math.cos(a) * S * 0.42, Math.sin(a) * S * 0.42); } L.stroke();
      L.restore();
    };
  };
  // two sets of concentric circles interfering (moiré); the centres drift apart and back
  P.op_ringMoire = function (rng) {
    const gap = rand(rng, 24, 34), panel = rng() < 0.5, salt = Math.floor(rng() * 1e5);
    return (L, fc) => {
      const d = S * (0.08 + 0.18 * (0.5 + 0.5 * Math.sin(fc.mt * 0.6))), ang = fc.mt * 0.2 + u(salt, 0, 1) * TAU;
      const c1 = [S / 2 + Math.cos(ang) * d, S / 2 + Math.sin(ang) * d], c2 = [S / 2 - Math.cos(ang) * d, S / 2 - Math.sin(ang) * d];
      if (panel) { const q = fc.n16; ink(L); for (let k = 0; k < 6; k++) { if (u(q, k, salt) < 0.5) continue; L.fillRect(S * 0.3, S * (0.3 + k * 0.067), S * 0.4 * u(q, k + 6, salt), S * 0.045); } }
      ink(L); L.lineWidth = gap * 0.42; L.beginPath(); for (let r = gap; r < S * 0.95; r += gap) { L.moveTo(c1[0] + r, c1[1]); L.arc(c1[0], c1[1], r, 0, TAU); } L.stroke();
      xor(L); L.lineWidth = gap * 0.42; L.beginPath(); for (let r = gap; r < S * 0.95; r += gap) { L.moveTo(c2[0] + r, c2[1]); L.arc(c2[0], c2[1], r, 0, TAU); } L.stroke();
    };
  };
  // wall of data blocks: grid cells, each a pattern of horizontal stripes, flickering per 16th
  P.op_dataWall = function (rng) {
    const cols = pickArr(rng, [3, 4, 5, 6]), rows = pickArr(rng, [3, 4, 6]), salt = Math.floor(rng() * 1e5), lines = rng() < 0.5;
    return (L, fc) => {
      const cw = S / cols, ch = S / rows, q = fc.n16, scroll = (fc.mt * 40) % ch;
      for (let r = -1; r < rows + 1; r++) for (let c = 0; c < cols; c++) {
        const x = c * cw, y = r * ch + scroll; const n = 3 + (u(c, r, salt) * 6 | 0);
        for (let k = 0; k < n; k++) { const on = u(q, c * 31 + r * 7 + k, salt) < 0.6; if (!on) continue; const w = cw * (0.25 + 0.7 * u(q >> 1, c + k, r + salt)); ink(L, u(c, k, r) < 0.3 ? 0.5 : 1); L.fillRect(x + 6, y + 6 + k * (ch - 12) / n, w - 12, (ch - 12) / n * 0.62); }
      }
      if (lines) { ink(L); L.lineWidth = 3; L.beginPath(); for (let c = 0; c <= cols; c++) { L.moveTo(c * cw, 0); L.lineTo(c * cw, S); } for (let r = 0; r <= rows; r++) { L.moveTo(0, r * ch + scroll); L.lineTo(S, r * ch + scroll); } L.stroke(); }
    };
  };
  // cube net (cross of six squares) folding out from the centre square
  P.op_cubeNet = function (rng) {
    const s = S * rand(rng, 0.19, 0.23), salt = Math.floor(rng() * 1e5), stripes = rng() < 0.6;
    const cells = [[0, 0], [0, -1], [-1, 0], [1, 0], [0, 1], [0, 2]];
    return (L, fc) => {
      const t = easeOut(clamp01(fc.dphase * 1.5)); const cx = S / 2, cy = S / 2 - s * 0.5;
      cells.forEach(([gx, gy], i) => {
        const k = i === 0 ? 1 : clamp01(t * 6 - i + 1); if (k <= 0) return;
        const x = cx + gx * s - s / 2, y = cy + gy * s - s / 2;
        L.save(); L.translate(cx - s / 2 + (x - (cx - s / 2)) * 1, cy - s / 2 + (y - (cy - s / 2)) * 1);
        // fold: scale from the shared edge with the centre square
        if (i) { const ox = gx < 0 ? s : gx > 0 ? 0 : s / 2, oy = gy < 0 ? s : gy > 0 ? 0 : s / 2; L.translate(ox, oy); L.scale(gx ? k : 1, gy ? k : 1); L.translate(-ox, -oy); }
        ink(L); L.lineWidth = 3; L.strokeRect(2, 2, s - 4, s - 4);
        if (stripes) { for (let j = 0; j < 5; j++) if (u(fc.n16, i * 5 + j, salt) < 0.6) L.fillRect(8, 8 + j * (s - 16) / 5, (s - 16) * (0.3 + 0.7 * u(i, j, salt)), (s - 16) / 5 * 0.6); }
        else if (i % 2 === 0) L.fillRect(8, 8, s - 16, s - 16);
        L.restore();
      });
    };
  };
  // outline tunnel: nested rectangles (single lines) toward an off-centre vanishing point, some coloured bars on walls
  P.op_outlineTunnel = function (rng) {
    const n = 14, vx0 = rand(rng, 0.25, 0.75), vy0 = rand(rng, 0.3, 0.7), salt = Math.floor(rng() * 1e5);
    return (L, fc) => {
      const z = (fc.mt * 0.6) % 1, vx = S * vx0, vy = S * vy0;
      for (let k = 0; k < n; k++) {
        const f = Math.pow((k + z) / n, 2); const x0 = vx + (0 - vx) * f, y0 = vy + (0 - vy) * f, x1 = vx + (S - vx) * f, y1 = vy + (S - vy) * f;
        ink(L, 0.3 + 0.7 * f); L.lineWidth = 1 + f * 4; L.strokeRect(x0, y0, x1 - x0, y1 - y0);
        if (u(k, Math.floor(fc.mt * 0.6 - k / n + 9), salt) < 0.2) { ink(L, 0.8); L.fillRect(x0, y1 - (y1 - y0) * 0.06, (x1 - x0) * 0.5, (y1 - y0) * 0.06); }
      }
      ink(L); L.lineWidth = 2; L.beginPath(); for (const [x, y] of [[0, 0], [S, 0], [S, S], [0, S]]) { L.moveTo(x, y); L.lineTo(vx, vy); } L.stroke();
    };
  };

  // ================================================================= SCer (flat geometric animation)
  P.op_discPop = function (rng) {
    const cx = S * rand(rng, 0.3, 0.7), cy = S * rand(rng, 0.3, 0.6), R = S * rand(rng, 0.12, 0.22), n = 18 + Math.floor(rng() * 20), salt = Math.floor(rng() * 1e5), ringOn = rng() < 0.7;
    return (L, fc) => {
      const t = easeOut(clamp01(fc.dphase * 2)), lv = level(this, fc), r = R * (0.15 + 0.85 * t) * (0.95 + lv * 0.1);
      ink(L); L.beginPath(); L.arc(cx, cy, r, 0, TAU); L.fill();
      if (ringOn) for (let i = 0; i < n; i++) { const a = i / n * TAU + fc.mt * 0.4 + u(i, 0, salt) * 0.2, d = r * (1.35 + u(i, 1, salt) * 0.25), s = 6 + u(i, 2, salt) * 12; L.save(); L.translate(cx + Math.cos(a) * d, cy + Math.sin(a) * d); L.rotate(a * 2 + fc.mt); ink(L, u(i, 3, salt) < 0.4 ? 0.5 : 1); L.fillRect(-s / 2, -s / 3, s, s * 0.66); L.restore(); }
    };
  };
  P.op_crossMarks = function (rng) {
    const n = 30 + Math.floor(rng() * 50), salt = Math.floor(rng() * 1e5), big = 1 + Math.floor(rng() * 3);
    return (L, fc) => {
      ink(L);
      for (let i = 0; i < n; i++) { const x = u(i, 0, salt) * S, y = u(i, 1, salt) * S, s = 6 + u(i, 2, salt) * 8, rot = u(i, 3, salt) < 0.5 ? 0 : Math.PI / 4; L.save(); L.translate(x, y + Math.sin(fc.mt + i) * 6); L.rotate(rot); L.fillRect(-s, -1.5, 2 * s, 3); L.fillRect(-1.5, -s, 3, 2 * s); L.restore(); }
      for (let i = 0; i < big; i++) { const x = S * (0.3 + 0.4 * u(i, 5, salt)), y = S * (0.3 + 0.4 * u(i, 6, salt)), s = S * (0.08 + 0.1 * u(i, 7, salt)) * easeOut(clamp01(fc.dphase * 2 + 0.2)), w = s * 0.32; L.save(); L.translate(x, y); L.rotate(fc.mt * (u(i, 8, salt) - 0.5) * 2 + (i % 2) * Math.PI / 4); L.fillRect(-s, -w / 2, 2 * s, w); L.fillRect(-w / 2, -s, w, 2 * s); L.restore(); }
    };
  };
  P.op_ridges = function (rng) {
    const layers = 3, salt = Math.floor(rng() * 1e5), high = rng() < 0.4;
    return (L, fc) => {
      for (let l = 0; l < layers; l++) {
        const base = S * (high ? 0.35 + l * 0.18 : 0.62 + l * 0.12), amp = S * (0.08 - l * 0.015), off = fc.mt * (20 + l * 25);
        ink(L, l === layers - 1 ? 1 : 0.35 + l * 0.25); L.beginPath(); L.moveTo(0, S);
        for (let x = -60; x <= S + 60; x += 60) { const c = Math.floor((x + off) / 60); const fx = c * 60 - off; L.lineTo(fx, base - amp * (0.3 + u(c, l, salt))); }
        L.lineTo(S, S); L.closePath(); L.fill();
      }
      ink(L); L.beginPath(); L.arc(S * 0.5 + Math.sin(fc.mt * 0.4) * S * 0.2, S * (high ? 0.18 : 0.4), 7, 0, TAU); L.fill();
    };
  };
  P.op_sticks = function (rng) {
    const n = 18 + Math.floor(rng() * 20), salt = Math.floor(rng() * 1e5);
    return (L, fc) => {
      for (let i = 0; i < n; i++) {
        const x = ((u(i, 0, salt) * S + fc.mt * (20 + u(i, 1, salt) * 50)) % (S + 80)) - 40, y = u(i, 2, salt) * S, w = 8 + u(i, 3, salt) * 18, h = 30 + u(i, 4, salt) * 70, r = fc.mt * (u(i, 5, salt) - 0.5) * 2 + u(i, 6, salt) * 3;
        L.save(); L.translate(x, y); L.rotate(r); const k = u(i, 7, salt);
        if (k < 0.7) { ink(L, k < 0.2 ? 0.5 : 1); L.fillRect(-w / 2, -h / 2, w, h); } else { ink(L); L.lineWidth = 3; L.beginPath(); L.moveTo(0, -h * 0.6); L.lineTo(0, h * 0.6); L.stroke(); }
        L.restore();
      }
    };
  };
  P.op_hubSpokes = function (rng) {
    const n = 7 + Math.floor(rng() * 10), salt = Math.floor(rng() * 1e5);
    return (L, fc) => {
      const cx = S / 2, cy = S / 2, t = easeOut(clamp01(fc.dphase * 2));
      ink(L); L.lineWidth = 2.5; L.beginPath();
      const ends = [];
      for (let i = 0; i < n; i++) { const a = u(i, 0, salt) * TAU + fc.mt * (u(i, 1, salt) - 0.5) * 0.8, d = S * (0.15 + 0.3 * u(i, 2, salt)) * t; const x = cx + Math.cos(a) * d, y = cy + Math.sin(a) * d; ends.push([x, y, 10 + u(i, 3, salt) * 14]); L.moveTo(cx, cy); L.lineTo(x, y); }
      L.stroke();
      ends.forEach(([x, y, s], i) => { ink(L, i % 3 ? 1 : 0.5); L.save(); L.translate(x, y); L.rotate(fc.mt + i); L.fillRect(-s / 2, -s / 2, s, s); L.restore(); });
      ink(L); L.beginPath(); L.arc(cx, cy, 22, 0, TAU); L.fill();
    };
  };
  P.op_sunRays = function (rng) {
    const side = pickArr(rng, [1, -1]), R = S * rand(rng, 0.12, 0.2), n = 8 + Math.floor(rng() * 14), salt = Math.floor(rng() * 1e5);
    return (L, fc) => {
      const cx = side > 0 ? S * 0.92 : S * 0.08, cy = S * rand(mulb(salt), 0.35, 0.55), b = bands(this, fc, n);
      ink(L); L.lineWidth = 2;
      L.beginPath(); for (let i = 0; i < n; i++) { const a = Math.PI + (side > 0 ? 0 : Math.PI) + (i / (n - 1) - 0.5) * 1.6 + Math.sin(fc.mt * 0.3) * 0.05; const len = S * (0.35 + 0.5 * b[i]); L.moveTo(cx + Math.cos(a) * R * 1.15, cy + Math.sin(a) * R * 1.15); L.lineTo(cx + Math.cos(a) * len, cy + Math.sin(a) * len); } L.stroke();
      L.beginPath(); L.arc(cx, cy, R, 0, TAU); L.fill(); void salt;
    };
  };
  const mulb = (s) => { let a = s >>> 0; return () => { a = (a + 0x6D2B79F5) >>> 0; let t = a; t = Math.imul(t ^ (t >>> 15), t | 1); t ^= t + Math.imul(t ^ (t >>> 7), t | 61); return ((t ^ (t >>> 14)) >>> 0) / 4294967296; }; };
  P.op_ringBowl = function (rng) {
    const R = S * rand(rng, 0.2, 0.28), salt = Math.floor(rng() * 1e5), n = 10 + Math.floor(rng() * 12);
    return (L, fc) => {
      const cx = S / 2, cy = S * 0.42, lv = level(this, fc);
      ink(L); L.beginPath(); L.arc(cx, cy, R, 0, TAU); L.arc(cx, cy, R * 0.72, 0, TAU, true); L.fill();
      L.beginPath(); L.arc(cx, S + R * 0.25, R * 0.55 * (0.9 + lv * 0.2), Math.PI, TAU); L.fill();
      L.save(); L.beginPath(); L.arc(cx, cy, R * 0.68, 0, TAU); L.clip(); L.lineWidth = 2;
      for (let i = 0; i < n; i++) { const a = fc.mt * 0.6 + i, x = cx + Math.cos(a * 0.7 + i) * R * 0.4, y = cy + R * 0.35 - (i % 4) * 10, s = 10 + u(i, 0, salt) * 14; L.save(); L.translate(x, y); L.rotate(a); L.strokeRect(-s / 2, -s / 3, s, s * 0.66); L.restore(); }
      L.restore();
    };
  };

  P.op_lollipops = function (rng) {
    const n = 3 + Math.floor(rng() * 5), salt = Math.floor(rng() * 1e5);
    return (L, fc) => {
      const b = bands(this, fc, n);
      for (let i = 0; i < n; i++) { const x = S * (i + 0.5) / n, h = S * (0.3 + 0.3 * b[i]) + Math.sin(fc.mt * 2 + i) * 10, r = S * 0.045 + S * 0.02 * u(i, 0, salt); ink(L); L.lineWidth = 3; L.beginPath(); L.moveTo(x, S); L.lineTo(x + Math.sin(fc.mt + i) * 12, S - h); L.stroke(); L.beginPath(); L.arc(x + Math.sin(fc.mt + i) * 12, S - h, r, 0, TAU); L.fill(); }
    };
  };
  P.op_rockPack = function (rng) {
    const salt = Math.floor(rng() * 1e5), cells = 5 + Math.floor(rng() * 3);
    return (L, fc) => {
      const c = S / cells, q = fc.n16 >> 1, off = fc.mt * 18;
      for (let gy = -1; gy < cells + 1; gy++) for (let gx = -1; gx < cells + 1; gx++) {
        const cx = gx * c + c / 2 + (u(gx, gy, salt) - 0.5) * c * 0.3, cy = gy * c + c / 2 + (u(gy, gx, salt) - 0.5) * c * 0.3 + (off % c);
        const k = 5 + (u(gx, gy, salt + 1) * 3 | 0), pts = []; for (let i = 0; i < k; i++) { const a = i / k * TAU + u(i, gx, gy) * 0.5; const r = c * (0.36 + 0.12 * u(i, gy, gx + salt)); pts.push([cx + Math.cos(a) * r, cy + Math.sin(a) * r]); }
        const v = u(gx + q, gy, salt + 7); ink(L, v < 0.12 ? 0.45 : 1); poly(L, pts); if (v < 0.9) L.fill(); else { L.lineWidth = 4; L.stroke(); }
      }
    };
  };
  P.op_circlePack = function (rng) {
    const salt = Math.floor(rng() * 1e5), n = 120;
    // pre-pack once (greedy)
    const cs = []; const r2 = mulb(salt);
    for (let tries = 0; tries < 2500 && cs.length < n; tries++) { const x = r2() * S, y = r2() * S; let rmax = 90; for (const c of cs) { rmax = Math.min(rmax, Math.hypot(x - c[0], y - c[1]) - c[2] - 6); if (rmax < 8) break; } if (rmax >= 8) cs.push([x, y, rmax * (0.6 + 0.4 * r2())]); }
    return (L, fc) => {
      const t = clamp01(fc.dphase * 1.4); ink(L);
      cs.forEach(([x, y, r], i) => { const k = clamp01(t * 3 - (i / cs.length) * 2); if (k <= 0) return; L.beginPath(); L.arc(x, y + Math.sin(fc.mt * 0.8 + i) * 3, r * easeOut(k), 0, TAU); L.fill(); });
    };
  };
  P.op_stairBars = function (rng) {
    const n = 6 + Math.floor(rng() * 4), two = rng() < 0.7, dir = pickArr(rng, [1, -1]);
    return (L, fc) => {
      const h = S * 0.035, gap = h * 1.6, t = easeOut(clamp01(fc.dphase * 1.5)), y0 = S / 2 - n * gap / 2;
      for (let i = 0; i < n; i++) {
        const x = S * 0.12 + dir * i * S * 0.035 + (dir < 0 ? S * 0.3 : 0), y = y0 + i * gap, w = S * 0.32 * t;
        ink(L, two ? 0.45 : 1); L.fillRect(x, y, w * 0.55, h); ink(L); L.fillRect(x + w * 0.62, y, w, h);
      }
    };
  };
  P.op_hatchDisc = function (rng) {
    const R = S * rand(rng, 0.22, 0.32), gap = rand(rng, 12, 20), two = rng() < 0.4;
    return (L, fc) => {
      for (const [cx, sgn] of two ? [[S * 0.32, 1], [S * 0.68, -1]] : [[S / 2, 1]]) {
        const r = two ? R * 0.7 : R; ink(L); L.lineWidth = 3; L.beginPath(); L.arc(cx, S / 2, r, 0, TAU); L.stroke();
        L.save(); L.beginPath(); L.arc(cx, S / 2, r - 4, 0, TAU); L.clip(); ink(L); hatch(L, 0.6 * sgn + fc.mt * 0.25 * sgn, gap, 2.5, 0); L.restore();
        if (Math.sin(fc.mt * 0.8) > 0.2) { ink(L); L.beginPath(); L.arc(cx + r * 0.88, S / 2, 12, 0, TAU); L.fill(); }
      }
    };
  };
  P.op_brickLines = function (rng) {
    const cols = 5 + Math.floor(rng() * 4), salt = Math.floor(rng() * 1e5), lw = rand(rng, 6, 12);
    return (L, fc) => {
      const cw = S / cols, off = (fc.mt * 30) % S; ink(L);
      for (let c = 0; c <= cols; c++) { L.fillRect(c * cw - lw / 2, 0, lw, S); }
      for (let c = 0; c < cols; c++) for (let k = 0; k < 6; k++) { const y = ((u(c, k, salt) * S + off * (c % 2 ? 1 : -1)) % S + S) % S; L.fillRect(c * cw, y, cw * (u(k, c, salt) < 0.5 ? 0.6 : 1), lw); }
      const q = Math.floor(fc.mt * 2); const dc = (u(q, 1, salt) * cols) | 0; L.beginPath(); L.arc(dc * cw + cw / 2, S * (0.2 + 0.6 * u(q, 2, salt)), 7, 0, TAU); L.fill();
    };
  };
  P.op_blockTilt = function (rng) {
    const n = 3 + Math.floor(rng() * 3), salt = Math.floor(rng() * 1e5);
    return (L, fc) => {
      const q = fc.n16 >> 1;
      for (let i = 0; i < n; i++) {
        const x = S * u(q, i, salt), y = S * u(q, i + 9, salt), w = S * (0.3 + 0.45 * u(i, 1, salt)), h = S * (0.14 + 0.3 * u(i, 2, salt)), a = (u(q, i + 20, salt) - 0.5) * 1.6;
        L.save(); L.translate(x, y); L.rotate(a + Math.sin(fc.mt * 0.5 + i) * 0.04); xor(L); if (u(i, 3, salt) < 0.3) { poly(L, [[-w / 2, h / 2], [0, -h], [w / 2, h / 2]]); L.fill(); } else L.fillRect(-w / 2, -h / 2, w, h); L.restore();
      }
      ink(L); L.beginPath(); L.arc(S * (0.3 + 0.4 * u(q, 50, salt)), S * (0.3 + 0.4 * u(q, 51, salt)), 9, 0, TAU); L.fill();
    };
  };
  P.op_balance = function (rng) {
    const salt = Math.floor(rng() * 1e5), w = S * rand(rng, 0.35, 0.5);
    return (L, fc) => {
      const a = Math.sin(fc.mt * 1.1) * 0.22 * (0.5 + level(this, fc)); const fx = S / 2, fy = S * 0.62;
      ink(L); poly(L, [[fx, fy], [fx + S * 0.14, S * 0.92], [fx - S * 0.14, S * 0.92]]); L.fill();
      L.save(); L.translate(fx, fy - 14); L.rotate(a); L.fillRect(-w / 2, -10, w, 20);
      const bx = Math.sin(fc.mt * 1.1 - 0.5) * w * 0.35; L.beginPath(); L.arc(bx, -10 - S * 0.04, S * 0.04, 0, TAU); L.fill();
      L.beginPath(); L.arc(0, -10, S * 0.035, Math.PI, TAU); L.fill(); L.restore(); void salt;
    };
  };
  P.op_dotGridWave = function (rng) {
    const n = 18 + Math.floor(rng() * 10), cx0 = rand(rng, 0.2, 0.8), cy0 = rand(rng, 0.2, 0.8), sq = rng() < 0.4;
    return (L, fc) => {
      const g = S / n, cx = S * cx0, cy = S * cy0; ink(L);
      for (let y = 0; y < n; y++) for (let x = 0; x < n; x++) { const px = (x + 0.5) * g, py = (y + 0.5) * g, d = Math.hypot(px - cx, py - cy) / S; const s = g * 0.45 * (0.15 + 0.85 * (0.5 + 0.5 * Math.sin(d * 18 - fc.mt * 3))); if (sq) L.fillRect(px - s / 2, py - s / 2, s, s); else { L.beginPath(); L.arc(px, py, s / 2, 0, TAU); L.fill(); } }
    };
  };
  P.op_waveBall = function (rng) {
    const stripes = 10 + Math.floor(rng() * 10), amp = S * rand(rng, 0.05, 0.1);
    return (L, fc) => {
      ink(L); const h = S / stripes; for (let i = 0; i < stripes; i++) if (i % 2) L.fillRect(0, i * h, S, h * 0.55);
      const yAt = (x) => S * 0.8 + Math.sin(x * 0.008 + fc.mt * 0.9) * amp + Math.sin(x * 0.019 - fc.mt * 0.4) * amp * 0.4;
      knock(L); L.beginPath(); L.moveTo(0, S); for (let x = 0; x <= S; x += 12) L.lineTo(x, yAt(x)); L.lineTo(S, S); L.closePath(); L.fill();
      const bx = ((fc.mt * 120) % (S + 120)) - 60, r = S * 0.045; knock(L); L.beginPath(); L.arc(bx, yAt(bx) - r, r * 1.25, 0, TAU); L.fill(); ink(L); L.beginPath(); L.arc(bx, yAt(bx) - r, r, 0, TAU); L.fill();
    };
  };
  P.op_pickSticks = function (rng) {
    const n = 4 + Math.floor(rng() * 4), len = S * rand(rng, 0.28, 0.4), salt = Math.floor(rng() * 1e5), floor = rng() < 0.5;
    return (L, fc) => {
      const cx = S / 2, cy = floor ? S * 0.55 : S / 2;
      for (let i = 0; i < n; i++) { const a = u(i, 0, salt) * Math.PI + fc.mt * (u(i, 1, salt) - 0.5) * 0.9; ink(L, i % 2 ? 0.55 : 1); L.lineWidth = 12; L.lineCap = 'butt'; L.beginPath(); L.moveTo(cx - Math.cos(a) * len, cy - Math.sin(a) * len); L.lineTo(cx + Math.cos(a) * len, cy + Math.sin(a) * len); L.stroke(); }
      if (floor) { ink(L); L.fillRect(0, S * 0.86, S, 14); L.beginPath(); L.arc(cx + Math.sin(fc.mt) * S * 0.1, S * 0.86 - S * 0.04, S * 0.04, 0, TAU); L.fill(); }
    };
  };
  P.op_dotSphere = function (rng) {
    const n = 260 + Math.floor(rng() * 200), R0 = S * rand(rng, 0.22, 0.34);
    const pts = Array.from({ length: n }, (_, i) => { const y = 1 - (i + 0.5) / n * 2, r = Math.sqrt(1 - y * y), a = i * 2.39996; return [Math.cos(a) * r, y, Math.sin(a) * r]; });
    return (L, fc) => {
      const R = R0 * (0.55 + 0.45 * easeIO(clamp01(fc.dphase * 1.2))) * (0.95 + level(this, fc) * 0.1), ry = fc.mt * 0.6, rx = 0.4;
      for (const [x, y, z] of pts) { const a = x * Math.cos(ry) + z * Math.sin(ry), c = -x * Math.sin(ry) + z * Math.cos(ry), b = y * Math.cos(rx) - c * Math.sin(rx), d = y * Math.sin(rx) + c * Math.cos(rx); const s = 2 + (d + 1) * 3.2; ink(L, d < 0 ? 0.4 : 1); L.fillRect(S / 2 + a * R - s / 2, S / 2 + b * R - s / 2, s, s); }
    };
  };

  // ================================================================= overlays (重ねる要素), drawn on top of the main expression
  P.op_marksOverlay = function (rng) { // a sparse sprinkle of + and × marks
    const n = 14 + Math.floor(rng() * 16), salt = Math.floor(rng() * 1e5);
    return (L, fc) => { xor(L); for (let i = 0; i < n; i++) { const x = u(i, 0, salt) * S, y = u(i, 1, salt) * S, s = 8 + u(i, 2, salt) * 10; L.save(); L.translate(x, y); L.rotate(u(i, 3, salt) < 0.5 ? 0 : Math.PI / 4 + fc.mt * 0.3); L.fillRect(-s, -2, 2 * s, 4); L.fillRect(-2, -s, 4, 2 * s); L.restore(); } };
  };
  P.op_beamsOverlay = function (rng) { // one or two laser beams crossing everything (inverted where they cross)
    const n = 1 + Math.floor(rng() * 2), salt = Math.floor(rng() * 1e5);
    return (L, fc) => { xor(L); L.lineWidth = 5; L.beginPath(); for (let i = 0; i < n; i++) { const y0 = S * u(i, 0, salt), y1 = S * u(i, 1, salt) + Math.sin(fc.mt * 0.7 + i) * S * 0.15; L.moveTo(-10, y0); L.lineTo(S + 10, y1); } L.stroke(); };
  };

  // ================================================================= extra post effects (画面全体の効果)
  P.postKaleido = function (L, p, fc, c) { // 8-way kaleidoscope: one 45° wedge mirrored around the centre
    const H = S / 2;
    for (let i = 0; i < 8; i++) {
      L.save(); L.translate(H, H); L.rotate((i + (i % 2)) * Math.PI / 4); if (i % 2) L.scale(1, -1); // odd wedges: mirrored copy
      L.beginPath(); L.moveTo(0, 0); L.lineTo(S, 0); L.lineTo(S * Math.cos(Math.PI / 4), S * Math.sin(Math.PI / 4)); L.closePath(); L.clip();
      L.drawImage(c, -H, -H); L.restore();
    }
    void fc; void p;
  };
  P.postMoire = function (L, p, fc, c) { // fine rotated line screen knocked out of the picture
    L.drawImage(c, 0, 0); L.save(); L.globalCompositeOperation = 'destination-out'; L.translate(S / 2, S / 2); L.rotate(0.3 + fc.mt * 0.05); L.lineWidth = 3; L.beginPath(); for (let y = -S; y < S; y += 8) { L.moveTo(-S, y); L.lineTo(S, y); } L.stroke(); L.restore(); void p;
  };
  P.postNest = function (L, p, fc, c) { // frame-in-frame: the picture repeated smaller inside itself
    L.drawImage(c, 0, 0);
    for (let k = 1; k <= 2; k++) { const s = Math.pow(0.55, k), o = S * (1 - s) / 2; L.clearRect(o - 6, o - 6, S * s + 12, S * s + 12); L.drawImage(c, o, o, S * s, S * s); L.fillStyle = '#000'; L.globalAlpha = 1; L.lineWidth = 4; L.strokeStyle = '#000'; L.strokeRect(o - 3, o - 3, S * s + 6, S * s + 6); }
    void fc; void p;
  };
})();

