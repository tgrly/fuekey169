// Set 6 — composition / layout ideas from WR.mp4 (analog video art) and a film trailer screen recording.
// WR: fan rays over a horizon with ripple arcs, stacked ring pairs scrolling vertically, paint drips from the top,
//     soft vertical colour bars, power-pylon line drawings with cables, low-poly faceted landscape, CRT frame.
// Trailer: word cards on a solid field, one word repeated across a band, skyline in front of a bright dome,
//     jagged crown ring, brick corridor, stacked end card. Two colours only; no characters / faces / logos.
(function () {
  'use strict';
  const { textBlock, drawText, ink, knock, measure, fit, fontStr, rand, pickArr, hash, mkCanvas } = RenderUtil.H;
  const S = RenderUtil.S;
  const P = Engine.prototype;
  const clamp01 = (v) => Math.max(0, Math.min(1, v));
  const easeOut = (t) => 1 - Math.pow(1 - t, 3);
  const u = (a, b, c) => (hash(a | 0, b | 0, c | 0) % 10000) / 10000; // 0..1
  const TAU = Math.PI * 2;
  function level(eng, fc) { // 0..1 loudness around fc.at (fixed while モーション=なし)
    if (!eng.mono || fc.frozen) return 0.5;
    const e = eng.env(fc.at, 0.08, 1, true); return clamp01(Math.max(e.mx[0], -e.mn[0]));
  }
  function words(eng, rng, maxWords) { // a phrase from the song info split into words
    for (let i = 0; i < 10; i++) {
      const t = eng.pickToken(rng).trim(); const w = t.split(/\s+/).filter(Boolean);
      if (w.length >= 2 && w.length <= maxWords) return w;
    }
    const t = eng.pickToken(rng).trim();
    const w = t.split(/\s+/).filter(Boolean);
    if (w.length > 1) return w.slice(0, maxWords);
    const a = Array.from(t); if (a.length >= 4) { const h = Math.ceil(a.length / 2); return [a.slice(0, h).join(''), a.slice(h).join('')]; }
    return [t];
  }
  function techLine(eng) {
    const out = [];
    for (const it of eng.items) { if (!it.on || !it.value) continue; const v = it.value.replace(/\n/g, ' '); if (v.length <= 18) out.push(v.toUpperCase()); }
    return out.length ? out : ['NO SIGNAL'];
  }
  // rounded "CRT" window: knock everything outside a rounded rect
  function crtMask(L, m, r) {
    knock(L); L.beginPath(); L.rect(0, 0, S, S);
    L.roundRect ? L.roundRect(m, m, S - 2 * m, S - 2 * m, r) : L.rect(m, m, S - 2 * m, S - 2 * m);
    L.fill('evenodd');
  }

  // ================================================================= WR.mp4
  // fan of light rays above a horizon + ripple arcs below, inside a rounded CRT window
  P.op_fanHorizon = function (rng) {
    const hy = S * rand(rng, 0.42, 0.6), vx = S * rand(rng, 0.72, 1.02), n = 7 + Math.floor(rng() * 8);
    const rays = Array.from({ length: n }, (_, i) => ({ a0: rand(rng, 0, 1), w: rand(rng, 0.03, 0.12), al: rand(rng, 0.35, 1), sp: rand(rng, -0.25, 0.25) }));
    const gap = rand(rng, 34, 70), lw = rand(rng, 4, 10), dir = rng() < 0.5 ? 1 : -1;
    const mirror = rng() < 0.4, m = rand(rng, 26, 60), lab = pickArr(rng, techLine(this)); const mf = Fonts.mono(rng);
    return (L, fc) => {
      const t = easeOut(clamp01(fc.dphase * 2)), lv = level(this, fc);
      // upper fan: wedges opening to the left from the vanishing point
      const angOf = (r) => Math.PI + 0.02 + ((r.a0 * 0.62 + r.sp * fc.mt * 0.3) % 0.62 + 0.62) % 0.62; // towards upper-left
      const wedge = (ang, w, len, sy) => { L.beginPath(); L.moveTo(vx, hy); L.lineTo(vx + Math.cos(ang - w) * len, hy + sy * Math.sin(ang - w) * len); L.lineTo(vx + Math.cos(ang + w) * len, hy + sy * Math.sin(ang + w) * len); L.closePath(); L.fill(); };
      for (const r of rays) { ink(L, r.al); wedge(angOf(r), r.w, S * 1.6 * t, 1); }
      // lower: ripple arcs centred on the vanishing point, travelling outwards
      ink(L); L.lineWidth = lw * (0.7 + lv * 0.6);
      const off = ((fc.mt * 90 * dir) % gap + gap) % gap;
      L.save(); L.beginPath(); L.rect(0, hy, S, S - hy); L.clip();
      for (let rr = off + gap; rr < S * 1.6 * t + gap; rr += gap) { L.beginPath(); L.ellipse(vx, hy, rr, rr * 0.55, 0, 0, TAU); L.stroke(); }
      L.restore();
      if (mirror) { // faint reflection of the fan below the horizon
        L.save(); L.beginPath(); L.rect(0, hy, S, S - hy); L.clip();
        for (const r of rays) { ink(L, r.al * 0.25); wedge(angOf(r), r.w, S * 1.6 * t, -1); }
        L.restore();
      }
      ink(L); L.fillRect(0, hy - 2, S, 4);
      crtMask(L, m, S * 0.12);
      ink(L); L.font = mf.weight + ' 18px ' + mf.family; L.textBaseline = 'top'; L.fillText(lab, m + 30, m + 24); L.textBaseline = 'alphabetic';
    };
  };

  // vertical column of ring pairs (thick ring + ghost), scrolling up or down; thin X diagonals behind
  P.op_ringStack = function (rng) {
    const R = S * rand(rng, 0.2, 0.3), D = R * rand(rng, 1.25, 1.7), th = R * rand(rng, 0.25, 0.45);
    const dir = rng() < 0.5 ? 1 : -1, sp = rand(rng, 60, 160), gx = rand(rng, -40, 40), gy = rand(rng, 30, 90);
    const halo = rng() < 0.6, cx = S * pickArr(rng, [0.5, 0.5, 0.36, 0.64]);
    return (L, fc) => {
      const lv = level(this, fc);
      ink(L, 0.35); L.lineWidth = 3; L.beginPath(); L.moveTo(0, 0); L.lineTo(S, S); L.moveTo(S, 0); L.lineTo(0, S); L.stroke();
      const off = ((fc.mt * sp * dir) % D + D) % D;
      for (let y = -D + off; y < S + D; y += D) {
        const r = R * (0.92 + lv * 0.16);
        if (halo) { ink(L, 0.3); L.lineWidth = 3; for (let k = 1; k <= 3; k++) { L.beginPath(); L.arc(cx, y, r + th * 0.6 + k * 22, 0, TAU); L.stroke(); } }
        ink(L, 0.45); L.lineWidth = th; L.beginPath(); L.arc(cx + gx, y + gy, r, 0, TAU); L.stroke();
        ink(L); L.beginPath(); L.arc(cx, y, r, 0, TAU); L.stroke();
        L.beginPath(); L.arc(cx, y, r * 0.42, 0, TAU); L.fill();
      }
    };
  };

  // paint drips running down from a band at the top
  P.op_drip = function (rng) {
    const top = S * rand(rng, 0.08, 0.3), n = 8 + Math.floor(rng() * 10);
    const ds = []; let x = -20;
    while (x < S + 20) { const w = rand(rng, 30, 140); ds.push({ x, w, len: rand(rng, 0.2, 0.75), sp: rand(rng, 0.6, 1.4), al: rng() < 0.3 ? 0.5 : 1 }); x += w * rand(rng, 0.7, 1.3); }
    void n; const tk = this.pickShort(rng, 12); const f = Fonts.pick(rng, tk, { tier: 'gothic' }); const flip = rng() < 0.3;
    const b0 = textBlock(f, f.text, S / 2, flip ? S * 0.16 : S * 0.84, S * 0.86, S * 0.2);
    return (L, fc) => {
      L.save(); if (flip) { L.translate(0, S); L.scale(1, -1); }
      ink(L); L.fillRect(0, 0, S, top);
      const g = clamp01(fc.dphase * 1.3) * 0.6 + clamp01(fc.mt * 0.05 % 1) * 0;
      for (const d of ds) {
        const len = (S - top) * d.len * easeOut(clamp01(g * d.sp + 0.15)) + 20 * Math.sin(fc.mt * d.sp);
        ink(L, d.al); const r = d.w / 2;
        L.beginPath(); L.moveTo(d.x, top - 1); L.lineTo(d.x, top + len); L.arc(d.x + r, top + len, r, Math.PI, 0, true); L.lineTo(d.x + d.w, top - 1); L.closePath(); L.fill();
      }
      L.restore();
      ink(L); drawText(L, b0, 'fill');
    };
  };

  // soft vertical bars of varying width (gradient edges), jumping each 16th, with one round blob
  P.op_softBars = function (rng) {
    const n = 4 + Math.floor(rng() * 6); const salt = Math.floor(rng() * 1e5); const blob = rng() < 0.7;
    const by = S * rand(rng, 0.3, 0.75), br = S * rand(rng, 0.08, 0.16);
    return (L, fc) => {
      const q = fc.n16; let x = 0; const ws = []; let tot = 0;
      for (let i = 0; i < n; i++) { const w = 0.4 + u(q >> 1, i, salt); ws.push(w); tot += w; }
      for (let i = 0; i < n; i++) {
        const w = ws[i] / tot * S, a = 0.15 + 0.85 * u(q, i, salt + 7);
        const g = L.createLinearGradient(x, 0, x + w, 0);
        g.addColorStop(0, 'rgba(0,0,0,' + (a * 0.5).toFixed(3) + ')'); g.addColorStop(0.25, 'rgba(0,0,0,' + a.toFixed(3) + ')'); g.addColorStop(0.75, 'rgba(0,0,0,' + a.toFixed(3) + ')'); g.addColorStop(1, 'rgba(0,0,0,' + (a * 0.5).toFixed(3) + ')');
        ink(L); L.fillStyle = g; L.fillRect(x, 0, w + 1, S); x += w;
      }
      void blob; void by; void br; // round blobs removed by request
    };
  };

  // power pylons (lattice towers) seen from below with sagging cables, slow pan + offset ghost
  P.op_pylon = function (rng) {
    const n = 1 + Math.floor(rng() * 3);
    const tw = Array.from({ length: n }, (_, i) => ({ x: (i + 0.5) / n + rand(rng, -0.12, 0.12), sc: rand(rng, 0.55, 1.15) * (n === 1 ? 1.25 : 1), tilt: rand(rng, -0.08, 0.08) }));
    const sp = rand(rng, -40, 40), gx = rand(rng, 12, 30) * (rng() < 0.5 ? -1 : 1), lw = rand(rng, 3, 6);
    const tower = (L, cx, base, h, tilt) => {
      const top = base - h, wb = h * 0.34, wt = h * 0.06;
      L.save(); L.translate(cx, base); L.rotate(tilt); L.translate(-cx, -base);
      const lx = (y) => cx - (wt + (wb - wt) * ((y - top) / h)), rx = (y) => cx + (wt + (wb - wt) * ((y - top) / h));
      L.beginPath(); L.moveTo(lx(base), base); L.lineTo(lx(top), top); L.lineTo(rx(top), top); L.lineTo(rx(base), base);
      const seg = 7; // cross bracing
      for (let k = 0; k < seg; k++) { const y0 = top + h * (k / seg) ** 1.2, y1 = top + h * ((k + 1) / seg) ** 1.2; L.moveTo(lx(y0), y0); L.lineTo(rx(y1), y1); L.moveTo(rx(y0), y0); L.lineTo(lx(y1), y1); L.moveTo(lx(y1), y1); L.lineTo(rx(y1), y1); }
      for (const [fy, aw] of [[0.12, 0.42], [0.27, 0.55], [0.42, 0.36]]) { // cross arms + insulators
        const y = top + h * fy, w = h * aw; L.moveTo(cx - w, y); L.lineTo(cx + w, y); L.moveTo(cx - w, y); L.lineTo(lx(y + h * 0.05), y + h * 0.05); L.moveTo(cx + w, y); L.lineTo(rx(y + h * 0.05), y + h * 0.05);
        for (const s of [-1, 1]) { L.moveTo(cx + s * w * 0.92, y); L.lineTo(cx + s * w * 0.92, y + h * 0.05); }
      }
      L.moveTo(cx, top); L.lineTo(cx, top - h * 0.08);
      L.stroke(); L.restore();
    };
    return (L, fc) => {
      const pan = fc.mt * sp;
      for (const ghost of [1, 0]) {
        ink(L, ghost ? 0.4 : 1); L.lineWidth = ghost ? lw * 0.8 : lw; L.lineJoin = 'miter';
        const ox = ghost ? gx : 0;
        const pts = [];
        for (const t of tw) { const cx = ((t.x * S + pan) % (S * 1.3) + S * 1.3) % (S * 1.3) - S * 0.15 + ox; const h = S * 0.95 * t.sc; tower(L, cx, S * 1.02, h, t.tilt); pts.push([cx, S * 1.02 - h]); }
        // cables: catenaries between neighbouring tower arm tips, plus a few running off-screen
        L.lineWidth = ghost ? 1.5 : 2.5; L.beginPath();
        const arms = [0.12, 0.27, 0.42];
        for (let k = -1; k < pts.length; k++) {
          const a = k < 0 ? [-S * 0.3, S * 0.1] : pts[k], b = k + 1 < pts.length ? pts[k + 1] : [S * 1.3, S * 0.05];
          for (const fy of arms) for (const s of [-1, 1]) {
            const ha = S * 0.95 * (k >= 0 ? tw[k].sc : 0.8), hb = S * 0.95 * (k + 1 < pts.length ? tw[k + 1].sc : 0.8);
            const x0 = a[0] + s * ha * 0.5 * (fy === 0.27 ? 0.55 : 0.4), y0 = a[1] + ha * fy, x1 = b[0] + s * hb * 0.5 * (fy === 0.27 ? 0.55 : 0.4), y1 = b[1] + hb * fy;
            L.moveTo(x0, y0); L.quadraticCurveTo((x0 + x1) / 2, Math.max(y0, y1) + S * 0.12, x1, y1);
          }
        }
        L.stroke();
      }
    };
  };

  // low-poly faceted mountains: jittered grid triangulated, flat shading by facet, drifting sideways
  P.op_facets = function (rng) {
    const dx = S * rand(rng, 0.12, 0.2), rows = 4 + Math.floor(rng() * 3), salt = Math.floor(rng() * 1e5);
    const sky = S * rand(rng, 0.15, 0.4), sp = rand(rng, 30, 90) * (rng() < 0.5 ? -1 : 1), hatch = rng() < 0.5;
    const ridge = (c) => sky + (u(c, 0, salt) * 0.6 + 0.2 * Math.sin(c * 0.9)) * S * 0.35;
    return (L, fc) => {
      const off = fc.mt * sp; const c0 = Math.floor(off / dx) - 1, ncol = Math.ceil(S / dx) + 3;
      const pt = (c, r) => {
        const yTop = ridge(c), y = r === 0 ? yTop : yTop + (S * 1.05 - yTop) * (r / rows) + (u(c, r, salt + 1) - 0.5) * dx * 0.5;
        return [c * dx - off + (r ? (u(c, r, salt + 2) - 0.5) * dx * 0.6 : 0), y];
      };
      for (let ci = 0; ci < ncol; ci++) {
        const c = c0 + ci;
        for (let r = 0; r < rows; r++) {
          const a = pt(c, r), b = pt(c + 1, r), d = pt(c, r + 1), e = pt(c + 1, r + 1);
          for (const [tri, k] of [[[a, b, e], 0], [[a, e, d], 1]]) {
            const s = u(c, r * 2 + k, salt + 5);
            L.beginPath(); L.moveTo(tri[0][0], tri[0][1]); L.lineTo(tri[1][0], tri[1][1]); L.lineTo(tri[2][0], tri[2][1]); L.closePath();
            if (hatch && s < 0.35) { L.save(); L.clip(); ink(L); L.lineWidth = 2; L.beginPath(); for (let y = 0; y < S; y += 9) { L.moveTo(0, y); L.lineTo(S, y); } L.stroke(); L.restore(); }
            else { ink(L, 0.18 + s * 0.82); L.fill(); }
          }
        }
      }
      ink(L); L.lineWidth = 3; L.beginPath(); for (let ci = 0; ci < ncol; ci++) { const p = pt(c0 + ci, 0); ci ? L.lineTo(p[0], p[1]) : L.moveTo(p[0], p[1]); } L.stroke();
    };
  };

  // ================================================================= trailer composition
  // word cards: phrase shown one chunk per 16th, alternating solid card (knocked text) / bare text
  P.op_wordCards = function (rng) {
    const ws = words(this, rng, 4); const f = Fonts.pick(rng, ws.join(' '), { tier: 'gothic' });
    const pairs = rng() < 0.5 && ws.length >= 3; // two words per card
    const chunks = []; for (let i = 0; i < ws.length; i += pairs ? 2 : 1) chunks.push(ws.slice(i, i + (pairs ? 2 : 1)).join(' '));
    const blocks = chunks.map((c) => { const ff = Object.assign({}, f, { text: c }); return textBlock(ff, c, S / 2, S / 2, S * 0.88, S * 0.5); });
    const alt = rng() < 0.6, card = rng() < 0.75;
    return (L, fc) => {
      const k = Math.max(0, fc.k16 || 0); const i = k % blocks.length; const solid = card && (!alt || k % 2 === 0);
      if (solid) { ink(L); L.fillRect(0, 0, S, S); knock(L); } else ink(L);
      drawText(L, blocks[i], 'fill');
    };
  };

  // one word repeated across a band, cropped at both edges, sliding
  P.op_repeatBand = function (rng) {
    const tk = this.pickShort(rng, 8).toUpperCase(); const f = Fonts.pick(rng, tk, { tier: 'gothic' });
    const unit = (f.text || tk) + ' '; const bh = S * rand(rng, 0.32, 0.6), y0 = (S - bh) / 2 + S * rand(rng, -0.15, 0.15);
    const px = fit(f, unit.trim(), S * 10, bh * 0.86); const m = measure(f, unit, px); const sp = rand(rng, 120, 320) * (rng() < 0.5 ? -1 : 1);
    const band = rng() < 0.65, second = rng() < 0.35;
    return (L, fc) => {
      const rows = second ? [[y0 - bh * 0.6, 1], [y0 + bh * 0.6, -1]] : [[y0, 1]];
      for (const [y, d] of rows) {
        const hh = second ? bh * 0.55 : bh, pp = second ? px * 0.55 : px, ww = second ? m.w * 0.55 : m.w;
        if (band) { ink(L); L.fillRect(0, y, S, hh); knock(L); } else ink(L);
        L.font = fontStr(f, pp); L.textBaseline = 'alphabetic';
        const off = ((fc.mt * sp * d) % ww + ww) % ww; const by = y + hh / 2 + (m.asc - m.desc) / 2 * (pp / px);
        for (let x = -ww + off - ww * 0.3; x < S + ww; x += ww) L.fillText(unit, x, by);
      }
    };
  };

  // city skyline silhouette in front of a bright dome / arc of light
  P.op_skylineArc = function (rng) {
    const salt = Math.floor(rng() * 1e5); const bw = []; let x = -10;
    while (x < S + 10) { const w = rand(rng, 30, 120); bw.push({ x, w, h: rand(rng, 0.25, 0.75) * S, ant: rng() < 0.25, step: rng() < 0.35 }); x += w + rand(rng, -6, 14); }
    const cy = S * rand(rng, 0.72, 0.88), R = S * rand(rng, 0.62, 0.85), streaks = rng() < 0.6;
    return (L, fc) => {
      const t = easeOut(clamp01(fc.dphase * 1.6)), lv = level(this, fc);
      ink(L); L.beginPath(); L.ellipse(S / 2, cy, R, R * 1.05, 0, Math.PI, TAU); L.lineTo(S / 2 + R, S); L.lineTo(S / 2 - R, S); L.closePath(); L.fill();
      if (streaks) { knock(L); for (let k = 0; k < 14; k++) { const sx = u(k, Math.floor(fc.mt * 6), salt) * S; L.fillRect(sx, 0, 2, S * (0.2 + u(k, 2, salt) * 0.5)); } }
      knock(L); const par = fc.mt * 14;
      for (const b of bw) { const bx = b.x - par % 40; const top = S - b.h; L.fillRect(bx, top, b.w, b.h); if (b.step) L.fillRect(bx + b.w * 0.2, top - 40, b.w * 0.6, 41); if (b.ant) L.fillRect(bx + b.w / 2 - 2, top - 90, 4, 91); }
      ink(L); L.fillRect(0, S - 26, S, 26);
    };
  };

  // jagged crown ring in perspective (crater seen from above) with mechanical rings around
  P.op_crownRing = function (rng) {
    const n = 18 + Math.floor(rng() * 18), salt = Math.floor(rng() * 1e5); const rx = S * rand(rng, 0.28, 0.36), ry = rx * rand(rng, 0.32, 0.45);
    const cy = S * rand(rng, 0.52, 0.62), sh = rand(rng, 0.25, 0.5) * S;
    return (L, fc) => {
      const lv = level(this, fc), t = easeOut(clamp01(fc.dphase * 1.8));
      ink(L, 0.6); L.lineWidth = 3;
      for (let k = 1; k <= 4; k++) { L.beginPath(); L.ellipse(S / 2, cy + k * 18, rx + k * 60, ry + k * 26, 0, 0, TAU); L.stroke(); }
      // spikes: back half first (lighter), then front half
      for (const front of [false, true]) {
        ink(L, front ? 1 : 0.55); L.beginPath();
        for (let i = 0; i < n; i++) {
          const a0 = (i / n) * TAU, a1 = ((i + 1) / n) * TAU, am = (a0 + a1) / 2; const isFront = Math.sin(am) > 0; if (isFront !== front) continue;
          const hgt = sh * (0.3 + 0.7 * u(i, 0, salt)) * t * (0.75 + 0.35 * Math.sin(fc.mt * 3 + i) * 0.5 + lv * 0.3);
          const x0 = S / 2 + Math.cos(a0) * rx, y0 = cy + Math.sin(a0) * ry, x1 = S / 2 + Math.cos(a1) * rx, y1 = cy + Math.sin(a1) * ry;
          const xm = S / 2 + Math.cos(am) * rx * (1.05 + u(i, 1, salt) * 0.15), ym = cy + Math.sin(am) * ry - hgt;
          L.moveTo(x0, y0); L.lineTo(xm, ym); L.lineTo(x1, y1); L.closePath();
        }
        L.fill();
        if (!front) { knock(L); L.beginPath(); L.ellipse(S / 2, cy, rx * 0.86, ry * 0.8, 0, 0, TAU); L.fill(); }
      }
    };
  };

  // brick corridor in one-point perspective, moving forward
  P.op_brickCorridor = function (rng) {
    const vx = S * rand(rng, 0.4, 0.6), vy = S * rand(rng, 0.4, 0.6), sp = rand(rng, 0.25, 0.6), courses = 14 + Math.floor(rng() * 10);
    const hole = S * rand(rng, 0.08, 0.16);
    return (L, fc) => {
      const z = (fc.mt * sp) % 1; ink(L);
      const corners = [[0, 0], [S, 0], [S, S], [0, S]]; const inner = corners.map(([x, y]) => [vx + (x - S / 2) / S * hole * 2, vy + (y - S / 2) / S * hole * 2]);
      // depth rings (rectangles) — brick course joints, perspective spaced
      L.lineWidth = 3;
      const depth = (f) => corners.map((c, i) => [inner[i][0] + (c[0] - inner[i][0]) * f, inner[i][1] + (c[1] - inner[i][1]) * f]);
      const N = 7;
      for (let k = 0; k < N + 1; k++) {
        const f = Math.pow((k + z) / N, 2.2); if (f > 1.2) continue; const q = depth(f);
        L.beginPath(); q.forEach((p, i) => (i ? L.lineTo(p[0], p[1]) : L.moveTo(p[0], p[1]))); L.closePath(); L.stroke();
        // vertical brick joints between this ring and the next, staggered
        const f2 = Math.pow((k + 1 + z) / N, 2.2), q2 = depth(f2);
        L.beginPath();
        for (let e = 0; e < 4; e++) { const a = q[e], b = q[(e + 1) % 4], a2 = q2[e], b2 = q2[(e + 1) % 4]; const m = 6; for (let j = 1; j < m; j++) { const s = (j + ((k % 2) ? 0.5 : 0)) / m; if (s >= 1) continue; L.moveTo(a[0] + (b[0] - a[0]) * s, a[1] + (b[1] - a[1]) * s); L.lineTo(a2[0] + (b2[0] - a2[0]) * s, a2[1] + (b2[1] - a2[1]) * s); } }
        L.stroke();
      }
      // horizontal courses along the walls (lines toward vanishing point)
      L.lineWidth = 2; L.beginPath();
      for (let e = 0; e < 4; e++) { const a = corners[e], b = corners[(e + 1) % 4], ia = inner[e], ib = inner[(e + 1) % 4]; for (let j = 0; j <= courses; j++) { const s = j / courses; L.moveTo(ia[0] + (ib[0] - ia[0]) * s, ia[1] + (ib[1] - ia[1]) * s); L.lineTo(a[0] + (b[0] - a[0]) * s, a[1] + (b[1] - a[1]) * s); } }
      L.stroke();
      L.beginPath(); inner.forEach((p, i) => (i ? L.lineTo(p[0], p[1]) : L.moveTo(p[0], p[1]))); L.closePath(); L.fill();
    };
  };

  // stacked end card: small caption / medium line / big line / tiny footer row of marks
  P.op_endCard = function (rng) {
    const its = this.items.filter((x) => x.on && x.value);
    const get = (k) => ((its.find((x) => x.label.toLowerCase() === k || x.label.toLowerCase().indexOf(k + ' ') === 0) || {}).value || '').replace(/\n/g, ' ');
    const big = (get('title') || this.pickShort(rng, 16)).toUpperCase(), mid = (get('artist') || this.pickShort(rng, 18)).toUpperCase(), small = pickArr(rng, techLine(this));
    const fb = Fonts.pick(rng, big, { tier: 'gothic' }), fm = Fonts.pick(rng, mid, { tier: 'gothic' }), fs = Fonts.pick(rng, 'A', { tier: 'text' });
    const bB = textBlock(fb, fb.text, S / 2, S * 0.56, S * 0.8, S * 0.16), bM = textBlock(fm, fm.text, S / 2, S * 0.42, S * 0.56, S * 0.07), bS = textBlock(fs, small, S / 2, S * 0.33, S * 0.4, S * 0.03);
    const foot = techLine(this).slice(0, 5); const solid = rng() < 0.6;
    return (L, fc) => {
      if (solid) { ink(L); L.fillRect(0, 0, S, S); knock(L); } else ink(L);
      const t = clamp01(fc.dphase * 3);
      drawText(L, bS, 'fill'); if (t > 0.2) drawText(L, bM, 'fill'); if (t > 0.45) drawText(L, bB, 'fill');
      const mf = fs; L.font = fontStr(mf, 18); L.textAlign = 'center';
      foot.forEach((s, i) => { const x = S * (0.18 + 0.64 * i / Math.max(1, foot.length - 1)); L.fillText(s.slice(0, 14), x, S * 0.93); L.fillRect(x - 18, S * 0.905, 36, 3); });
      L.textAlign = 'left';
    };
  };

  // post: rounded CRT frame + scanlines
  P.postCRT = function (L, p, fc, c) {
    L.drawImage(c, 0, 0);
    L.globalCompositeOperation = 'destination-out';
    for (let y = 0; y < S; y += 4) L.fillRect(0, y, S, 1.4);
    const m = p.gap * 4; L.beginPath(); L.rect(0, 0, S, S); L.roundRect ? L.roundRect(m, m, S - 2 * m, S - 2 * m, S * 0.13) : L.rect(m, m, S - 2 * m, S - 2 * m); L.fill('evenodd');
    void fc;
  };
})();

