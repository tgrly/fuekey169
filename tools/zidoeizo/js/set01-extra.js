// Additional VJ expressions, post effects and artwork (cover) styles.
// Everything draws as alpha on the fg layer (ink) or erases it (knock) / inverts it (xor), so only the 2 colors appear.
(function () {
  'use strict';
  const { zoomPulse, textBlock, drawText, ink, knock, measure, fit, fontStr, rand, pickArr, weighted, hash, mkCanvas } = RenderUtil.H;
  const S = RenderUtil.S;
  const P = Engine.prototype;
  const noise = (a, b) => (hash(a | 0, b | 0, 4049) % 10000) / 10000;
  const clamp01 = (v) => Math.max(0, Math.min(1, v));
  const ease = (t) => (t < 0.5 ? 4 * t * t * t : 1 - Math.pow(-2 * t + 2, 3) / 2);
  function xor(ctx) { ink(ctx); ctx.globalCompositeOperation = 'xor'; }
  function split2(s) { let cut = s.lastIndexOf(' ', s.length / 2 + 3); if (cut < 2) cut = Math.ceil(s.length / 2); return [s.slice(0, cut).trim(), s.slice(cut).trim()].filter(Boolean); }
  // stacked, centered text lines around (cx, cy)
  function linesBlock(f, lines, w, h, cx, cy) {
    const bs = lines.map((ln) => textBlock(f, ln, 0, 0, w, h / lines.length));
    const gap = S * 0.012; let tot = bs.reduce((a, b) => a + b.h, 0) + gap * (bs.length - 1);
    let y = cy - tot / 2;
    for (const b of bs) { b.x = cx - b.w / 2; b.y = y + b.asc; y += b.h + gap; }
    return bs;
  }
  function blk(f, text, px, x, y) { return { f, text, px, x, y }; }

  P.scratch = function (i) {
    this._scr = this._scr || [];
    if (!this._scr[i]) { const c = mkCanvas(S, S); this._scr[i] = { c, x: c.getContext('2d') }; }
    const s = this._scr[i]; const X = s.x;
    X.setTransform(1, 0, 0, 1, 0, 0); X.globalAlpha = 1; X.globalCompositeOperation = 'source-over'; X.clearRect(0, 0, S, S); X.fillStyle = X.strokeStyle = '#000';
    return s;
  };

  // ---------------------------------------------------------------- glitch slices
  P.op_glitch = function (rng) {
    const txt = this.pickToken(rng);
    const f = Fonts.pick(rng, txt, { weights: { gothic: 0.7, symbol: 0.15, display: 0.15 } });
    const lines = f.text.length > 10 && rng() < 0.55 ? split2(f.text) : [f.text];
    const blocks = linesBlock(f, lines, S * rand(rng, 0.9, 1.15), S * 0.88, S / 2, S / 2);
    const bands = []; let y = 0;
    while (y < S) { const h = rand(rng, 6, 80); bands.push({ y, h, k: rng() }); y += h; }
    const amp = rand(rng, 40, 200), q0 = pickArr(rng, [12, 24, 48]), inv = rng() < 0.4, vert = rng() < 0.25;
    return (L, fc) => {
      const sc = this.scratch(0);
      for (const b of blocks) drawText(sc.x, b, 'fill');
      const q = Math.floor(fc.mt * q0);
      L.save(); if (vert) { L.translate(S / 2, S / 2); L.rotate(Math.PI / 2); L.translate(-S / 2, -S / 2); }
      ink(L);
      for (const b of bands) {
        const on = noise(q, b.y) < 0.5;
        const dx = on ? (noise(q + 7, b.y) - 0.5) * 2 * amp * fc.energy * (0.35 + fc.phase) : 0;
        L.drawImage(sc.c, 0, b.y, S, b.h, dx, b.y, S, b.h);
        if (inv && b.k < 0.2 && on) { xor(L); L.fillRect(0, b.y, S, b.h); ink(L); }
      }
      L.restore();
    };
  };

  // ---------------------------------------------------------------- kinetic marquee rows
  P.op_marquee = function (rng) {
    const n = 3 + Math.floor(rng() * 6);
    const ws = Array.from({ length: n }, () => rand(rng, 0.5, 1.7)); const tot = ws.reduce((a, b) => a + b, 0);
    const rows = []; let y = 0;
    const sameTok = rng() < 0.5 ? this.pickToken(rng) : null;
    for (let i = 0; i < n; i++) {
      const h = ws[i] / tot * S;
      const tk = sameTok || this.pickToken(rng);
      const f = Fonts.pick(rng, tk);
      const sep = pickArr(rng, ['  —  ', '  /  ', '  ✕  ', '  ●  ', '   ', '  ▲  ']);
      const text = f.text + sep;
      const px = fit(f, text, 1e9, h * 0.8); const m = measure(f, text, px);
      rows.push({ y, h, f, text, px, w: Math.max(40, m.w), base: y + h / 2 + (m.asc - m.desc) / 2, speed: (m.w * rand(rng, 0.3, 1.1)) / (this.beatSec * 4) * (i % 2 ? 1 : -1), band: rng() < 0.3, stroke: rng() < 0.18 });
      y += h;
    }
    return (L, fc) => {
      for (const r of rows) {
        const x0 = -((((fc.mt * r.speed) % r.w) + r.w) % r.w);
        if (r.band) { ink(L); L.fillRect(0, r.y + 1, S, r.h - 2); knock(L); } else ink(L);
        for (let x = x0; x < S; x += r.w) drawText(L, blk(r.f, r.text, r.px, x, r.base), r.stroke && !r.band ? 'stroke' : 'fill');
      }
    };
  };

  // ---------------------------------------------------------------- infinite zoom tunnel
  P.op_tunnel = function (rng) {
    const n = 9 + Math.floor(rng() * 8), ratio = rand(rng, 1.18, 1.42);
    const period = this.beatSec * pickArr(rng, [1, 2, 4]);
    const style = pickArr(rng, ['bands', 'lines', 'text', 'bands', 'fine', 'fine']);
    const rot = rng() < 0.4 ? rand(rng, -0.5, 0.5) : 0, circle = rng() < 0.3;
    const sides = circle ? 0 : pickArr(rng, [4, 4, 6, 3, 8]); // brushed up: hexagon / triangle / octagon tunnels (SIWA / SAS)
    const txt = this.pickShort(rng, 16); const f = Fonts.pick(rng, txt, { tier: 'gothic' });
    const shape = (L, r) => {
      L.beginPath(); if (circle) { L.arc(0, 0, r, 0, Math.PI * 2); return; }
      if (sides === 4) { L.rect(-r, -r, 2 * r, 2 * r); return; }
      for (let i = 0; i <= sides; i++) { const a = -Math.PI / 2 + i * Math.PI * 2 / sides; i ? L.lineTo(Math.cos(a) * r * 1.2, Math.sin(a) * r * 1.2) : L.moveTo(Math.cos(a) * r * 1.2, Math.sin(a) * r * 1.2); }
    };
    return (L, fc) => {
      const z = ((fc.mt / period) % 1 + 1) % 1;
      L.save(); L.translate(S / 2, S / 2); L.rotate(rot * fc.mt);
      for (let i = n; i >= -1; i--) {
        const r = S * 0.03 * Math.pow(ratio, i + z); if (r > S * 1.6 || r < 1) continue;
        if (style === 'bands') { (i % 2 ? knock : ink)(L); shape(L, r); L.fill(); }
        else if (style === 'fine') { // op-art: each step is a bundle of fine lines
          for (let k = 0; k < 4; k++) { const rr = r * (1 + k * (ratio - 1) / 4); ink(L, 0.4 + 0.6 * clamp01(rr / S)); L.lineWidth = Math.max(1.2, rr * 0.01); shape(L, rr); L.stroke(); }
        }
        else {
          ink(L, 0.35 + 0.65 * clamp01(r / S)); L.lineWidth = Math.max(1.5, r * 0.035); shape(L, r); L.stroke();
          if (style === 'text' && r > 40) { const px = r * 0.16; ink(L); const m = measure(f, f.text, px); drawText(L, blk(f, f.text, px, -m.w / 2, -r + px * 1.05), 'fill'); }
        }
      }
      L.restore();
    };
  };

  // ---------------------------------------------------------------- rotating circular text
  P.op_ring = function (rng) {
    const nr = 2 + Math.floor(rng() * 3); const rings = [];
    let R = S * rand(rng, 0.42, 0.47);
    for (let i = 0; i < nr; i++) {
      const tk = this.pickToken(rng); const f = Fonts.pick(rng, tk);
      const sep = pickArr(rng, [' • ', ' — ', ' / ', '  ']);
      let px = R * rand(rng, 0.13, 0.2);
      let str = ''; while (measure(f, str, px).w < 2 * Math.PI * R && str.length < 400) str += f.text + sep;
      const chars = Array.from(str); MCw(f, px);
      const ws = chars.map((c) => measure(f, c, px).w); const tw = ws.reduce((a, b) => a + b, 0) || 1;
      const k = (2 * Math.PI * R) / tw; px *= k; for (let j = 0; j < ws.length; j++) ws[j] *= k;
      rings.push({ R, f, px, chars, ws, speed: rand(rng, 0.15, 0.6) * (i % 2 ? -1 : 1), a0: rng() * 6.28 });
      R -= px * 1.25;
    }
    const inner = R; const ct = this.pickShort(rng, 8); const cf = Fonts.pick(rng, ct, { tier: 'gothic' });
    const cb = textBlock(cf, cf.text, S / 2, S / 2, inner * 1.5, inner * 1.0);
    const disc = rng() < 0.5;
    return (L, fc) => {
      ink(L);
      for (const r of rings) {
        let a = r.a0 + fc.mt * r.speed;
        L.font = fontStr(r.f, r.px); L.textBaseline = 'alphabetic'; L.textAlign = 'center';
        for (let j = 0; j < r.chars.length; j++) {
          const aw = r.ws[j] / r.R; const am = a + aw / 2;
          L.save(); L.translate(S / 2 + Math.cos(am) * r.R, S / 2 + Math.sin(am) * r.R); L.rotate(am + Math.PI / 2);
          L.fillText(r.chars[j], 0, r.px * 0.36); L.restore();
          a += aw;
        }
        L.textAlign = 'left';
      }
      if (disc) { L.beginPath(); L.arc(S / 2, S / 2, inner * 0.92 * (0.9 + 0.1 * (1 - fc.phase)), 0, 6.283); L.fill(); knock(L); }
      drawText(L, cb, 'fill');
    };
  };
  function MCw() { /* placeholder to keep measure cache warm */ }

  // ---------------------------------------------------------------- radial waveform
  P.op_radial = function (rng) {
    const style = pickArr(rng, ['line', 'bars', 'stack', 'bars', 'rays']); // 'rays' = thin sun rays (SCer)
    const r0 = S * rand(rng, 0.16, 0.28), amp = S * rand(rng, 0.1, 0.2);
    const P2 = 200, hist = style === 'stack' ? 6 + Math.floor(rng() * 10) : 1;
    const bins = pickArr(rng, [48, 72, 96, 128]);
    const txt = this.pickShort(rng, 10); const f = Fonts.pick(rng, txt, { tier: 'gothic' });
    const cb = textBlock(f, f.text, S / 2, S / 2, r0 * 1.5, r0 * 0.9);
    const spin = rand(rng, -0.4, 0.4);
    return (L, fc) => {
      L.save(); L.translate(S / 2, S / 2); L.rotate(fc.mt * spin);
      if (style === 'rays') {
        const e = this.env(fc.at, this.beatSec, bins, true); ink(L); L.lineWidth = 2.2; L.beginPath();
        for (let i = 0; i < bins; i++) { const v = Math.min(1, Math.max(e.mx[i], -e.mn[i])); const a = i / bins * Math.PI * 2; L.moveTo(Math.cos(a) * r0, Math.sin(a) * r0); L.lineTo(Math.cos(a) * (r0 + 20 + v * amp * 3), Math.sin(a) * (r0 + 20 + v * amp * 3)); }
        L.stroke();
      } else if (style === 'bars') {
        const e = this.env(fc.at, this.beatSec, bins, true);
        const aw = (Math.PI * 2) / bins;
        ink(L);
        for (let i = 0; i < bins; i++) {
          const v = Math.min(1, Math.max(e.mx[i], -e.mn[i]));
          L.save(); L.rotate(i * aw); L.fillRect(r0, -r0 * aw * 0.35, 6 + v * amp * 2, r0 * aw * 0.7); L.restore();
        }
      } else {
        for (let k = hist - 1; k >= 0; k--) {
          const w = this.wave(fc.at - k * this.beatSec / 8, P2, 2048);
          const rr = r0 * (1 + k * 0.09);
          L.beginPath();
          for (let i = 0; i <= P2; i++) { const a = (i / P2) * Math.PI * 2; const r = rr + w[i % P2] * amp; i ? L.lineTo(Math.cos(a) * r, Math.sin(a) * r) : L.moveTo(Math.cos(a) * r, Math.sin(a) * r); }
          L.closePath(); ink(L, k === 0 ? 1 : 0.25 + 0.6 * (1 - k / hist)); L.lineWidth = k === 0 ? 5 : 1.6; L.stroke();
        }
      }
      L.restore();
      ink(L); L.beginPath(); L.arc(S / 2, S / 2, r0 * 0.86, 0, 6.283); L.lineWidth = 2; L.stroke();
      drawText(L, cb, 'fill');
    };
  };

  // ---------------------------------------------------------------- barcode bars from amplitude
  P.op_barcode = function (rng) {
    const bins = pickArr(rng, [24, 40, 64, 96, 128]); const span = this.beatSec * pickArr(rng, [1, 2, 4]);
    const center = rng() < 0.5, horiz = rng() < 0.3;
    const txt = this.pickToken(rng); const f = Fonts.pick(rng, txt, { weights: { gothic: 0.85, symbol: 0, display: 0.15 } });
    const b = textBlock(f, f.text, S / 2, S / 2, S * 0.92, S * 0.3);
    const label = rng() < 0.6;
    return (L, fc) => {
      const e = this.env(fc.at, span, bins, true); const cw = S / bins;
      L.save(); if (horiz) { L.translate(S / 2, S / 2); L.rotate(Math.PI / 2); L.translate(-S / 2, -S / 2); }
      ink(L);
      for (let i = 0; i < bins; i++) {
        const v = Math.min(1, Math.max(e.mx[i], -e.mn[i]));
        const w = cw * (0.12 + 0.86 * v);
        if (center) { const h = S * (0.08 + 0.9 * v); L.fillRect(i * cw + (cw - w) / 2, (S - h) / 2, w, h); }
        else L.fillRect(i * cw + (cw - w) / 2, 0, w, S);
      }
      L.restore();
      if (label) { xor(L); drawText(L, b, 'fill'); ink(L); }
    };
  };

  // ---------------------------------------------------------------- checker / cell wipe with inverted text
  P.op_checker = function (rng) {
    const n = pickArr(rng, [4, 6, 8, 10, 12]); const mode = pickArr(rng, ['checker', 'diag', 'radial', 'random', 'rows']);
    const fine = rng() < 0.35; // brushed up (SIWA): cells filled with fine lines instead of solid
    const txt = this.pickToken(rng); const f = Fonts.pick(rng, txt, { weights: { gothic: 0.8, symbol: 0.1, display: 0.1 } });
    const lines = f.text.length > 10 && rng() < 0.5 ? split2(f.text) : [f.text];
    const bs = linesBlock(f, lines, S * 0.94, S * 0.6, S / 2, S / 2);
    const c = S / n;
    return (L, fc) => {
      ink(L);
      const ph = ease(fc.dphase);
      for (let y = 0; y < n; y++) for (let x = 0; x < n; x++) {
        let on;
        if (mode === 'checker') on = (x + y + (fc.dphase > 0.5 ? 1 : 0)) % 2 === 0;
        else if (mode === 'diag') on = (x + y) / (2 * n - 2) < ph;
        else if (mode === 'radial') on = Math.hypot(x - (n - 1) / 2, y - (n - 1) / 2) / (n * 0.71) < ph;
        else if (mode === 'rows') on = (y % 2 ? x / n : 1 - x / n) < ph;
        else on = noise(x * 31 + y, fc.step * 7 + Math.floor(fc.phase * 4 * fc.rep)) < 0.5;
        if (on && !fine) L.fillRect(x * c, y * c, c + 0.5, c + 0.5);
        else if (on) { L.save(); L.beginPath(); L.rect(x * c, y * c, c + 0.5, c + 0.5); L.clip(); L.lineWidth = Math.max(2, c * 0.05); L.beginPath(); const vert = (x + y) % 2; for (let k = 0; k < c; k += c / 8) { if (vert) { L.moveTo(x * c + k, y * c); L.lineTo(x * c + k, y * c + c); } else { L.moveTo(x * c, y * c + k); L.lineTo(x * c + c, y * c + k); } } L.stroke(); L.restore(); }
      }
      xor(L); for (const b of bs) drawText(L, b, 'fill'); ink(L);
    };
  };

  // ---------------------------------------------------------------- huge counters
  P.op_counter = function (rng) {
    const kind = pickArr(rng, ['tc', 'bar', 'bpm', 'step', 'pct']);
    const f = rng() < 0.35 ? Fonts.mono(rng) : Fonts.pick(rng, '0123456789', { tier: 'gothic' });
    const tmpl = { tc: '88:88.88', bar: '888.8', bpm: '888', step: '88888', pct: '888%' }[kind];
    const px = fit(f, tmpl, S * 0.94, S * 0.5); const m = measure(f, tmpl, px);
    const lab = { tc: 'TIME', bar: 'BAR', bpm: 'BPM', step: 'STEP 1/' , pct: 'PROGRESS' }[kind];
    const mf = Fonts.mono(rng); const big = rng() < 0.5;
    return (L, fc) => {
      let t;
      if (kind === 'tc') t = fc.tc; else if (kind === 'bar') t = fc.beatLabel.replace('BAR ', ''); else if (kind === 'bpm') t = String(Math.round(this.bpm)).padStart(3, '0');
      else if (kind === 'step') t = String(fc.step).padStart(5, '0'); else t = String(Math.floor(fc.progress * 100)).padStart(3, '0') + '%';
      const x = (S - m.w) / 2, y = S / 2 + (m.asc - m.desc) / 2;
      if (big) { ink(L); L.fillRect(0, S / 2 - m.h * 0.62, S, m.h * 1.24); knock(L); } else ink(L);
      drawText(L, blk(f, t, px, x, y), 'fill');
      ink(L); L.font = mf.weight + ' 22px ' + mf.family; L.textBaseline = 'alphabetic';
      L.fillText(lab + (kind === 'step' ? fc.div * 4 : ''), x, S / 2 - m.h * 0.62 - 14);
      L.fillRect(x, S / 2 + m.h * 0.62 + 12, (S - 2 * x) * (fc.phase), 4);
    };
  };

  // ---------------------------------------------------------------- halftone text
  P.op_halftone = function (rng) {
    const txt = this.pickShort(rng, 12); const f = Fonts.pick(rng, txt, { tier: 'gothic' });
    const cell = pickArr(rng, [14, 18, 22, 28, 36]); const g = Math.ceil(S / cell);
    const SS = 4, G = g * SS; // supersample each cell 4x4 for clean coverage
    const c = mkCanvas(G, G); const x = c.getContext('2d', { willReadFrequently: true });
    const lines = f.text.length > 7 && rng() < 0.6 ? split2(f.text) : [f.text];
    const k = G / (g * cell);
    const bs = linesBlock(f, lines, S * 0.96, S * 0.9, S / 2, S / 2);
    x.setTransform(k, 0, 0, k, 0, 0); x.fillStyle = '#000'; for (const b of bs) drawText(x, b, 'fill');
    const d = x.getImageData(0, 0, G, G).data;
    const dots = [];
    for (let j = 0; j < g; j++) for (let i = 0; i < g; i++) {
      let a = 0; for (let yy = 0; yy < SS; yy++) for (let xx = 0; xx < SS; xx++) a += d[((j * SS + yy) * G + i * SS + xx) * 4 + 3];
      const v = a / (255 * SS * SS); if (v > 0.06) dots.push([i * cell + cell / 2, j * cell + cell / 2, v]);
    }
    const sq = rng() < 0.3, wavey = rng() < 0.6, inv = rng() < 0.25;
    return (L, fc) => {
      if (inv) { ink(L); L.fillRect(0, 0, S, S); knock(L); } else ink(L);
      L.beginPath();
      for (const [px, py, v] of dots) {
        let r = cell * 0.6 * Math.sqrt(v);
        if (wavey) r *= 0.78 + 0.22 * Math.sin(Math.hypot(px - S / 2, py - S / 2) * 0.018 - fc.mt * 7);
        else r *= 0.75 + 0.25 * (1 - fc.dphase);
        if (r < 0.6) continue;
        if (sq) L.rect(px - r, py - r, 2 * r, 2 * r); else { L.moveTo(px + r, py); L.arc(px, py, r, 0, 6.283); }
      }
      L.fill();
    };
  };

  // ---------------------------------------------------------------- card flip
  P.op_flip = function (rng) {
    const rows = pickArr(rng, [1, 2, 3]), cols = pickArr(rng, [1, 2, 3]);
    const cw = S / cols, ch = S / rows; const axis = rng() < 0.5 ? 'x' : 'y';
    const cards = [];
    for (let j = 0; j < rows; j++) for (let i = 0; i < cols; i++) {
      const a = this.pickShort(rng, cols > 1 ? 8 : 14), b2 = this.pickShort(rng, cols > 1 ? 8 : 14);
      const fa = Fonts.pick(rng, a), fb = Fonts.pick(rng, b2);
      const A = textBlock(fa, fa.text, 0, 0, cw * 0.86, ch * 0.7), B = textBlock(fb, fb.text, 0, 0, cw * 0.86, ch * 0.7);
      for (const q of [A, B]) { q.x = -q.w / 2; q.y = q.asc - q.h / 2; }
      cards.push({ cx: i * cw + cw / 2, cy: j * ch + ch / 2, A, B, d: (i + j) / (rows + cols) * 0.4 });
    }
    return (L, fc) => {
      for (const c of cards) {
        const t = ease(clamp01((fc.dphase - c.d) / 0.5)); const ang = t * Math.PI; const s = Math.cos(ang);
        const back = s < 0;
        L.save(); L.translate(c.cx, c.cy); if (axis === 'x') L.scale(1, Math.max(0.02, Math.abs(s))); else L.scale(Math.max(0.02, Math.abs(s)), 1);
        if (back) { ink(L); L.fillRect(-cw / 2 + 4, -ch / 2 + 4, cw - 8, ch - 8); knock(L); drawText(L, c.B, 'fill'); }
        else { ink(L); L.lineWidth = 3; L.strokeRect(-cw / 2 + 4, -ch / 2 + 4, cw - 8, ch - 8); drawText(L, c.A, 'fill'); }
        L.restore();
      }
    };
  };

  // ---------------------------------------------------------------- character rain
  P.op_rain = function (rng) {
    const cell = pickArr(rng, [30, 40, 54, 72]); const cols = Math.ceil(S / cell), rowsN = Math.ceil(S / cell);
    const f = Fonts.pick(rng, 'ABC', { weights: { gothic: 0.35, symbol: 0.55, display: 0.1 } });
    const pool = Array.from(this.tokens.map((t) => t[0]).join('').replace(/\s+/g, '')); if (!pool.length) pool.push('*');
    const colsD = Array.from({ length: cols }, () => ({ sp: rand(rng, 3, 12) / this.beatSec, off: rng() * 40, len: 5 + Math.floor(rng() * 14) }));
    const px = cell * 0.86;
    return (L, fc) => {
      L.font = fontStr(f, px); L.textBaseline = 'middle'; L.textAlign = 'center';
      for (let i = 0; i < cols; i++) {
        const c = colsD[i]; const head = Math.floor(fc.mt * c.sp / 2 + c.off) % (rowsN + c.len);
        for (let k = 0; k < c.len; k++) {
          const r = head - k; if (r < 0 || r >= rowsN) continue;
          const ch = pool[(i * 7 + r * 13 + Math.floor(fc.mt * 4)) % pool.length];
          const x = i * cell + cell / 2, y = r * cell + cell / 2;
          if (k === 0) { ink(L); L.fillRect(i * cell + 1, r * cell + 1, cell - 2, cell - 2); knock(L); L.fillText(ch, x, y); }
          else { ink(L, 1 - k / c.len); L.fillText(ch, x, y); }
        }
      }
      L.textAlign = 'left'; L.textBaseline = 'alphabetic';
    };
  };

  // ---------------------------------------------------------------- stripe wipe with inverted text
  P.op_wipe = function (rng) {
    const n = pickArr(rng, [4, 6, 8, 12, 16, 24]); const vert = rng() < 0.5; const stagger = rand(rng, 0.2, 0.6);
    const style = pickArr(rng, ['grow', 'slide', 'center']);
    const txt = this.pickToken(rng); const f = Fonts.pick(rng, txt, { weights: { gothic: 0.85, symbol: 0.05, display: 0.1 } });
    const lines = f.text.length > 10 && rng() < 0.5 ? split2(f.text) : [f.text];
    const bs = linesBlock(f, lines, S * 0.94, S * 0.62, S / 2, S / 2);
    return (L, fc) => {
      ink(L); const w = S / n;
      L.save(); if (vert) { L.translate(S / 2, S / 2); L.rotate(Math.PI / 2); L.translate(-S / 2, -S / 2); }
      for (let i = 0; i < n; i++) {
        const t = ease(clamp01((fc.dphase - (i / n) * stagger) / (1 - stagger)));
        if (style === 'grow') { const len = S * t; L.fillRect(i % 2 ? S - len : 0, i * w, len, w + 0.5); }
        else if (style === 'slide') L.fillRect((1 - t) * S * (i % 2 ? 1 : -1), i * w, S, w + 0.5);
        else { const len = S * t; L.fillRect((S - len) / 2, i * w, len, w + 0.5); }
      }
      L.restore();
      xor(L); for (const b of bs) drawText(L, b, 'fill'); ink(L);
    };
  };

  // ---------------------------------------------------------------- wallpaper tiles
  P.op_tile = function (rng) {
    const txt = this.pickShort(rng, 10); const f = Fonts.pick(rng, txt);
    const rows = pickArr(rng, [3, 4, 5, 6, 8, 10]); const h = S / rows;
    const b = textBlock(f, f.text, 0, 0, S * 2, h * 0.78); const gap = h * 0.4; const step = b.w + gap;
    const flipAlt = rng() < 0.5, bandAlt = rng() < 0.4, speed = step / (this.beatSec * pickArr(rng, [1, 2, 4]));
    return (L, fc) => {
      for (let r = 0; r < rows; r++) {
        const dir = r % 2 ? 1 : -1; const off = (((fc.mt * speed * dir) % step) + step) % step - step;
        const band = bandAlt && r % 2;
        if (band) { ink(L); L.fillRect(0, r * h, S, h); knock(L); } else ink(L);
        L.save(); L.translate(0, r * h + h / 2);
        if (flipAlt && r % 2) L.scale(1, -1);
        for (let x = off; x < S + step; x += step) drawText(L, blk(b.f, b.text, b.px, x, (b.asc - (b.h - b.asc)) / 2), 'fill');
        L.restore();
      }
    };
  };

  // ================================================================= post effects (applied to the layer)
  P.POSTS = [['slice', 4], ['mirrorX', 3], ['mirrorY', 2], ['quad', 3], ['pixel', 2], ['scan', 3], ['stutter', 2], ['shift', 2], ['grain', 3], ['blocks', 3], ['drag', 2], ['drag3', 2], ['crt', 2], ['kaleido', 2], ['moire', 2], ['nest', 2]]; // ('boil' removed by request)
  P.makePost = function (rng, force, off) {
    const list = off ? this.POSTS.filter((e) => !off.has('p:' + e[0])) : this.POSTS;
    const k0 = weighted(rng, this.POSTS); // keep the random stream identical; then apply the ON/OFF list
    let kind = force || k0;
    if (!force && off && off.has('p:' + kind)) { if (!list.length) return null; kind = list[hash(Math.floor(rng() * 1e6), 3) % list.length][0]; }
    return {
      kind,
      q: pickArr(rng, [8, 12, 24]), amp: rand(rng, 30, 160), block: pickArr(rng, [12, 18, 27, 36]),
      gap: pickArr(rng, [4, 6, 8, 12]), vert: rng() < 0.3, y0: rand(rng, 0.1, 0.7), h: rand(rng, 30, 140), seed: Math.floor(rng() * 1e6)
    };
  };
  P.applyPost = function (L, p, fc) {
    const src = this.scratch(1); src.x.drawImage(this.layer, 0, 0); const c = src.c;
    L.save(); L.setTransform(1, 0, 0, 1, 0, 0); L.globalAlpha = 1; L.globalCompositeOperation = 'source-over';
    L.clearRect(0, 0, S, S); L.imageSmoothingEnabled = false;
    const H = S / 2;
    if (p.kind === 'mirrorX') { L.drawImage(c, 0, 0, H, S, 0, 0, H, S); L.translate(S, 0); L.scale(-1, 1); L.drawImage(c, 0, 0, H, S, 0, 0, H, S); }
    else if (p.kind === 'mirrorY') { L.drawImage(c, 0, 0, S, H, 0, 0, S, H); L.translate(0, S); L.scale(1, -1); L.drawImage(c, 0, 0, S, H, 0, 0, S, H); }
    else if (p.kind === 'quad') {
      for (const [sx, sy] of [[1, 1], [-1, 1], [1, -1], [-1, -1]]) { L.save(); L.translate(sx < 0 ? S : 0, sy < 0 ? S : 0); L.scale(sx, sy); L.drawImage(c, 0, 0, H, H, 0, 0, H, H); L.restore(); }
    } else if (p.kind === 'pixel') {
      const g = Math.ceil(S / p.block);
      this._pix = this._pix || {}; if (!this._pix[g]) this._pix[g] = mkCanvas(g, g);
      const t = this._pix[g], tx = t.getContext('2d'); tx.imageSmoothingEnabled = false; tx.clearRect(0, 0, g, g); tx.drawImage(c, 0, 0, g, g);
      L.drawImage(t, 0, 0, S, S);
    } else if (p.kind === 'scan') {
      L.drawImage(c, 0, 0); L.globalCompositeOperation = 'destination-out';
      const th = Math.max(1, p.gap * 0.45);
      for (let v = 0; v < S; v += p.gap) { if (p.vert) L.fillRect(v, 0, th, S); else L.fillRect(0, v, S, th); }
    } else if (p.kind === 'slice') {
      const q = Math.floor(fc.mt * p.q); let y = 0, i = 0;
      while (y < S) { const h = 10 + noise(p.seed + i, 3) * 70; const on = noise(q + i, p.seed) < 0.45; const dx = on ? (noise(q + i, p.seed + 1) - 0.5) * 2 * p.amp * fc.energy : 0; L.drawImage(c, 0, y, S, h, dx, y, S, h); y += h; i++; }
    } else if (p.kind === 'stutter') {
      L.drawImage(c, 0, 0); const y0 = p.y0 * S, h = p.h; const n = 1 + Math.floor(fc.dphase * 6);
      for (let i = 1; i <= n; i++) { const yy = y0 + h * i; if (yy > S) break; L.clearRect(0, yy, S, h); L.drawImage(c, 0, y0, S, h, 0, yy, S, h); }
    } else if (p.kind === 'grain') { // print / paper texture: knock out random specks
      L.drawImage(c, 0, 0); L.globalCompositeOperation = 'destination-out'; const q = Math.floor(fc.mt * 12);
      for (let k = 0; k < 1400; k++) { const h = hash(q, k, p.seed); L.fillRect(h % S, (h >>> 10) % S, 1 + (h >>> 20) % 3, 1 + (h >>> 22) % 3); }
    } else if (p.kind === 'boil') { // hand-drawn jitter: whole picture wobbles ~8 times a second
      const q = Math.floor(fc.mt * 8); const ox = ((hash(q, 1, p.seed) % 100) / 100 - 0.5) * 8, oy = ((hash(q, 2, p.seed) % 100) / 100 - 0.5) * 8, r = ((hash(q, 3, p.seed) % 100) / 100 - 0.5) * 0.012;
      L.translate(S / 2 + ox, S / 2 + oy); L.rotate(r); L.drawImage(c, -S / 2, -S / 2);
    } else if (p.kind === 'blocks') { // macro-block glitch: some 36px blocks copied from a shifted spot
      L.drawImage(c, 0, 0); const bs = 36, q = Math.floor(fc.mt * 10);
      for (let k = 0; k < 40; k++) { const h = hash(q, k, p.seed); const bx = (h % 30) * bs, by = ((h >>> 5) % 30) * bs, dx = (((h >>> 10) % 7) - 3) * bs, dy = (((h >>> 13) % 3) - 1) * bs; L.clearRect(bx, by, bs, bs); L.drawImage(c, bx + dx, by + dy, bs, bs, bx, by, bs, bs); }
    } else if (p.kind === 'drag') { // pixel drag: a few rows smeared to the right edge
      L.drawImage(c, 0, 0); const q = Math.floor(fc.mt * 8);
      for (let k = 0; k < 8; k++) { const h = hash(q, k, p.seed); const y = h % S, hh = 2 + (h >>> 12) % 12, x = (h >>> 4) % S; L.drawImage(c, x, y, 2, hh, x, y, S - x, hh); }
    } else if (p.kind === 'drag3') { // pixel drag with rows three times as thick
      L.drawImage(c, 0, 0); const q = Math.floor(fc.mt * 8);
      for (let k = 0; k < 8; k++) { const h = hash(q, k, p.seed); const y = h % S, hh = (2 + (h >>> 12) % 12) * 3, x = (h >>> 4) % S; L.drawImage(c, x, y, 2, hh, x, y, S - x, hh); }
    } else if (p.kind === 'crt') { this.postCRT(L, p, fc, c);
    } else if (p.kind === 'kaleido') { this.postKaleido(L, p, fc, c);
    } else if (p.kind === 'moire') { this.postMoire(L, p, fc, c);
    } else if (p.kind === 'nest') { this.postNest(L, p, fc, c);
    } else if (p.kind === 'shift') {
      const dx = (fc.phase * p.amp * 3 * fc.energy) % S; L.drawImage(c, dx, 0); L.drawImage(c, dx - S, 0);
    }
    L.restore();
  };

  // ================================================================= artwork (cover)
  // keep the center square of any png/jpg, luminance at 360x360
  P.prepareCover = function (img) {
    const N = 360; const c = mkCanvas(N, N); const x = c.getContext('2d', { willReadFrequently: true });
    const s = Math.min(img.width, img.height);
    x.drawImage(img, (img.width - s) / 2, (img.height - s) / 2, s, s, 0, 0, N, N);
    const d = x.getImageData(0, 0, N, N).data;
    const lum = new Float32Array(N * N); const hist = new Uint32Array(256);
    for (let i = 0; i < N * N; i++) { const v = 0.299 * d[i * 4] + 0.587 * d[i * 4 + 1] + 0.114 * d[i * 4 + 2]; lum[i] = v / 255; hist[Math.min(255, Math.round(v))]++; }
    // 2% / 98% percentiles for contrast stretch
    let acc = 0, lo = 0, hi = 255; for (let i = 0; i < 256; i++) { acc += hist[i]; if (acc > N * N * 0.02) { lo = i; break; } }
    acc = 0; for (let i = 255; i >= 0; i--) { acc += hist[i]; if (acc > N * N * 0.02) { hi = i; break; } }
    const r = Math.max(8, hi - lo);
    for (let i = 0; i < N * N; i++) lum[i] = clamp01((lum[i] * 255 - lo) / r);
    const cm = this.coverMasks = { N, lum, cache: new Map() };
    // pre-build every style in the background so per-frame switching never stalls
    const jobs = []; for (const st of COVER_STYLES) { jobs.push([st, false]); jobs.push([st, true]); }
    const tick = () => { if (this.coverMasks !== cm || !jobs.length) return; const [st, iv] = jobs.shift(); this.coverMask(st, iv); setTimeout(tick, 0); };
    if (typeof setTimeout !== 'undefined') setTimeout(tick, 0);
  };
  const COVER_STYLES = ['bayer', 'fs', 'threshold', 'halftone', 'lines', 'mosaic', 'ascii', 'contour'];
  P.coverStyles = COVER_STYLES;
  P.coverMask = function (style, inv) {
    const cm = this.coverMasks; const key = style + (inv ? '-' : '+');
    if (cm.cache.has(key)) return cm.cache.get(key);
    const N = cm.N, lum = cm.lum;
    const samp = (u, v) => { const x = Math.min(N - 1, Math.max(0, u * N - 0.5)), y = Math.min(N - 1, Math.max(0, v * N - 0.5)); const x0 = Math.floor(x), y0 = Math.floor(y), x1 = Math.min(N - 1, x0 + 1), y1 = Math.min(N - 1, y0 + 1), fx = x - x0, fy = y - y0; const a = lum[y0 * N + x0] * (1 - fx) + lum[y0 * N + x1] * fx, b = lum[y1 * N + x0] * (1 - fx) + lum[y1 * N + x1] * fx; let l = a * (1 - fy) + b * fy; return inv ? l : 1 - l; }; // returns "ink amount" (dark=1)
    let out;
    const pixMask = (R, fn) => { const c = mkCanvas(R, R); const x = c.getContext('2d'); const o = x.createImageData(R, R); for (let j = 0; j < R; j++) for (let i = 0; i < R; i++) o.data[(j * R + i) * 4 + 3] = fn(i, j, R) ? 255 : 0; x.putImageData(o, 0, 0); return c; };
    if (style === 'bayer') {
      const B8 = [0, 32, 8, 40, 2, 34, 10, 42, 48, 16, 56, 24, 50, 18, 58, 26, 12, 44, 4, 36, 14, 46, 6, 38, 60, 28, 52, 20, 62, 30, 54, 22, 3, 35, 11, 43, 1, 33, 9, 41, 51, 19, 59, 27, 49, 17, 57, 25, 15, 47, 7, 39, 13, 45, 5, 37, 63, 31, 55, 23, 61, 29, 53, 21];
      out = pixMask(270, (i, j, R) => samp((i + 0.5) / R, (j + 0.5) / R) > (B8[(j % 8) * 8 + (i % 8)] + 0.5) / 64);
    } else if (style === 'fs') {
      const R = 216; const buf = new Float32Array(R * R);
      for (let j = 0; j < R; j++) for (let i = 0; i < R; i++) buf[j * R + i] = samp((i + 0.5) / R, (j + 0.5) / R);
      const on = new Uint8Array(R * R);
      for (let j = 0; j < R; j++) for (let i = 0; i < R; i++) {
        const k = j * R + i, o = buf[k], n = o > 0.5 ? 1 : 0, e = o - n; on[k] = n;
        if (i + 1 < R) buf[k + 1] += e * 7 / 16; if (j + 1 < R) { if (i) buf[k + R - 1] += e * 3 / 16; buf[k + R] += e * 5 / 16; if (i + 1 < R) buf[k + R + 1] += e / 16; }
      }
      out = pixMask(R, (i, j) => on[j * R + i]);
    } else if (style === 'threshold') {
      out = pixMask(540, (i, j, R) => samp((i + 0.5) / R, (j + 0.5) / R) > 0.5);
    } else if (style === 'contour') {
      out = pixMask(540, (i, j, R) => Math.floor(samp((i + 0.5) / R, (j + 0.5) / R) * 7) % 2 === 0);
    } else {
      const R = 1080; const c = mkCanvas(R, R); const x = c.getContext('2d'); x.fillStyle = '#000';
      if (style === 'halftone') {
        const cell = 18; x.beginPath();
        for (let j = 0; j < R / cell; j++) for (let i = 0; i < R / cell; i++) {
          const ox = (j % 2) * cell / 2; const cx = i * cell + cell / 2 + ox, cy = j * cell + cell / 2;
          const r = cell * 0.62 * Math.sqrt(samp(cx / R, cy / R)); if (r > 0.5) { x.moveTo(cx + r, cy); x.arc(cx, cy, r, 0, 6.283); }
        }
        x.fill();
      } else if (style === 'lines') {
        const rh = 14;
        for (let j = 0; j < R / rh; j++) for (let i = 0; i < R; i += 4) { const t = rh * 0.95 * samp((i + 2) / R, (j * rh + rh / 2) / R); if (t > 0.4) x.fillRect(i, j * rh + (rh - t) / 2, 4.2, t); }
      } else if (style === 'mosaic') {
        const cell = 27;
        for (let j = 0; j < R / cell; j++) for (let i = 0; i < R / cell; i++) { const v = samp((i + 0.5) * cell / R, (j + 0.5) * cell / R); const lv = Math.round(v * 3) / 3; const s = cell * 0.92 * Math.sqrt(lv); if (s > 1) x.fillRect(i * cell + (cell - s) / 2, j * cell + (cell - s) / 2, s, s); }
      } else if (style === 'ascii') {
        const cell = 24, ramp = ' .:-=+*#%@'; const mf = Fonts.mono();
        x.font = mf.weight + ' ' + (cell * 1.05) + 'px ' + mf.family; x.textAlign = 'center'; x.textBaseline = 'middle';
        for (let j = 0; j < R / cell; j++) for (let i = 0; i < R / cell; i++) { const v = samp((i + 0.5) * cell / R, (j + 0.5) * cell / R); const ch = ramp[Math.min(ramp.length - 1, Math.floor(v * ramp.length))]; if (ch !== ' ') x.fillText(ch, i * cell + cell / 2, j * cell + cell / 2); }
      }
      out = c;
    }
    cm.cache.set(key, out);
    return out;
  };
  // random mode: a new style every video frame; fixed mode: the chosen style
  // Content of a fixed crop frame: every 16th the image inside zooms / shifts to a new spot (frame stays put).
  // The image always covers the frame (scale >= 1); it also keeps growing step by step within the scene.
  P.cropDraw = function (L, m, fx, fy, fw, fh) {
    // fixed frame, image fills it (no zoom / shift); only the style changes every 16th
    L.save(); L.beginPath(); L.rect(fx, fy, fw, fh); L.clip();
    const s2 = Math.max(fw, fh); drawMask(L, m, fx + (fw - s2) / 2, fy + (fh - s2) / 2, s2, s2);
    L.restore();
  };
  P.frameCoverStyles = function (fc, salt, fixed) {
    if (this.coverStyle && this.coverStyle !== 'random') return [fixed, fixed];
    const fi = fc.n16; // a new style every 16th note
    return [COVER_STYLES[hash(this.seed, fi, salt) % COVER_STYLES.length], COVER_STYLES[hash(this.seed, fi, salt + 1) % COVER_STYLES.length]];
  };
  P.pickCoverStyle = function (rng) {
    if (this.coverStyle && this.coverStyle !== 'random') return this.coverStyle;
    return weighted(rng, [['bayer', 3], ['fs', 3], ['threshold', 2], ['halftone', 3], ['lines', 2], ['mosaic', 2], ['ascii', 2], ['contour', 2]]);
  };
  function drawMask(L, m, x, y, w, h) { L.imageSmoothingEnabled = false; L.drawImage(m, x, y, w, h); }

  P.op_cover = function (rng) {
    const fixedStyle = this.pickCoverStyle(rng), inv = rng() < 0.5;
    const mode = weighted(rng, [['full', 3], ['tiles', 2], ['slices', 2], ['mirror', 1.5], ['reveal', 1.5], ['split', 1.5], ['circle', 1.5]]); // no framed panel
    const grow = rand(rng, 0.25, 0.45), salt = Math.floor(rng() * 1e6);
    const sz = S * rand(rng, 0.55, 0.78), px = pickArr(rng, [S * 0.05, S - sz - S * 0.05, (S - sz) / 2]), py = pickArr(rng, [S * 0.05, S - sz - S * 0.05, (S - sz) / 2]);
    const n = pickArr(rng, [2, 3, 4]), strips = pickArr(rng, [6, 9, 12, 16]), vert = rng() < 0.5;
    const title = this.pickShort(rng, 14); const tf = Fonts.pick(rng, title, { tier: 'gothic' });
    return (L, fc) => {
      // style switches every 16th; frames stay fixed, only the image inside zooms / shifts
      const [st1, st2] = this.frameCoverStyles(fc, salt, fixedStyle);
      const m = this.coverMask(st1, inv), mi = this.coverMask(st2, !inv);
      const C = (mk, x, y, w, h, k, g) => this.cropDraw(L, mk, x, y, w, h, fc, salt + k, g == null ? grow : g);
      L.save(); ink(L);
      if (mode === 'full') C(m, 0, 0, S, S, 0);
      else if (mode === 'panel') { C(m, px, py, sz, sz, 0); L.lineWidth = 3; L.strokeRect(px, py, sz, sz); }
      else if (mode === 'tiles') { const c = S / n; for (let j = 0; j < n; j++) for (let i = 0; i < n; i++) C((i + j) % 2 ? mi : m, i * c, j * c, c, c, 1 + j * n + i); }
      else if (mode === 'slices') { const w = S / strips; for (let i = 0; i < strips; i++) { if (vert) C(i % 2 ? mi : m, i * w, 0, w + 0.5, S, 1 + i); else C(i % 2 ? mi : m, 0, i * w, S, w + 0.5, 1 + i); } }
      else if (mode === 'mirror') {
        C(m, 0, 0, S / 2, S, 0);
        L.save(); L.translate(S, 0); L.scale(-1, 1); C(m, 0, 0, S / 2, S, 0); L.restore();
      } else if (mode === 'zoom') C(m, 0, 0, S, S, 0, grow * 2.2);
      else if (mode === 'reveal') {
        const p = (fc.smooth ? ease(fc.dphase) : Math.max(1, Math.ceil(fc.dphase * 4)) / 4) * S;
        if (vert) { C(m, 0, 0, S, Math.max(1, p), 0); C(mi, 0, p, S, Math.max(1, S - p), 1); } else { C(m, 0, 0, Math.max(1, p), S, 0); C(mi, p, 0, Math.max(1, S - p), S, 1); }
        L.fillRect(vert ? 0 : p - 2, vert ? p - 2 : 0, vert ? S : 4, vert ? 4 : S);
      } else if (mode === 'split') {
        if (vert) { C(m, 0, 0, S, S / 2, 0); C(mi, 0, S / 2, S, S / 2, 1); } else { C(m, 0, 0, S / 2, S, 0); C(mi, S / 2, 0, S / 2, S, 1); }
      } else if (mode === 'circle') {
        const r = S * 0.4;
        L.save(); L.beginPath(); L.arc(S / 2, S / 2, r, 0, 6.283); L.clip(); C(m, S / 2 - r, S / 2 - r, 2 * r, 2 * r, 0); L.restore();
        L.lineWidth = 3; L.beginPath(); L.arc(S / 2, S / 2, r + 14, 0, 6.283); L.stroke();
        const mm = measure(tf, tf.text, 34); const bx = { f: tf, text: tf.text, px: 34, x: S / 2 - mm.w / 2, y: S / 2 + r + 60 };
        if (bx.y < S - 70) drawText(L, bx, 'fill');
      }
      L.restore();
    };
  };
  // small artwork panel used as a secondary element
  P.op_coverPanel = function (rng) {
    const fixedStyle = this.pickCoverStyle(rng), inv = rng() < 0.5, salt = Math.floor(rng() * 1e6);
    const sz = S * rand(rng, 0.3, 0.45);
    const x = pickArr(rng, [S * 0.05, S - sz - S * 0.05]), y = pickArr(rng, [S * 0.08, S - sz - S * 0.1]);
    return (L, fc) => {
      knock(L); L.fillRect(x - 6, y - 6, sz + 12, sz + 12); ink(L);
      this.cropDraw(L, this.coverMask(this.frameCoverStyles(fc, salt, fixedStyle)[0], inv), x, y, sz, sz, fc, salt, 0.3);
      L.lineWidth = 2; L.strokeRect(x - 6, y - 6, sz + 12, sz + 12);
    };
  };
})();

