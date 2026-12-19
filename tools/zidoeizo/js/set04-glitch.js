// Set 4 — digital glitch / technical-label style (reference: IR.mp4).
// Cropped spec labels, fan lines, thin neon line grids, noise bars, diagonal bands, pixel smears,
// low-res blocky text, datamosh blocks, scan tears, sparse voids, corner brackets. Two colours only.
(function () {
  'use strict';
  const { textBlock, drawText, ink, knock, measure, fit, fontStr, rand, pickArr, weighted, hash, mkCanvas } = RenderUtil.H;
  const S = RenderUtil.S;
  const P = Engine.prototype;
  const clamp01 = (v) => Math.max(0, Math.min(1, v));
  const easeOut = (t) => 1 - Math.pow(1 - t, 3);
  const u = (a, b, c) => (hash(a | 0, b | 0, c | 0) % 10000) / 10000; // 0..1
  const techFont = (rng, t) => (rng() < 0.5 ? Fonts.pick(rng, t, { tier: 'text' }) : Fonts.mono(rng));
  // technical-looking strings from the song info ("105MM", "44.1 KHZ", "BAR 012"...)
  function techTokens(eng) {
    const out = [];
    for (const it of eng.items) { if (!it.on || !it.value) continue; const v = it.value.replace(/\n/g, ' '); if (v.length <= 14) out.push(v.toUpperCase()); out.push(it.label.toUpperCase()); }
    return out.length ? out : ['+'];
  }

  // ---------------------------------------------------------------- big label seen through shifting crop windows + rule
  P.op_cropLabel = function (rng) {
    const tk = this.pickShort(rng, 8).toUpperCase(); const f = techFont(rng, tk);
    const b0 = textBlock(f, f.text || tk, S / 2, S / 2, S * 1.2, S * 0.36);
    const subs = techTokens(this).slice(0, 6); const sf = Fonts.pick(rng, 'A', { tier: 'text' });
    const nw = 2 + Math.floor(rng() * 3); const salt = Math.floor(rng() * 1e5);
    return (L, fc) => {
      const sc = this.scratch(0); drawText(sc.x, b0, 'fill');
      sc.x.font = fontStr(sf, 54); sc.x.textBaseline = 'top'; subs.forEach((t, i) => sc.x.fillText(t, S * 0.58, S * 0.62 + i * 60));
      ink(L);
      for (let k = 0; k < nw; k++) { // windows jump to new crops every 16th
        const x = u(fc.n16, k, salt) * S * 0.7, y = u(fc.n16, k, salt + 1) * S * 0.6, w = S * (0.25 + u(fc.n16, k, salt + 2) * 0.45), h = S * (0.12 + u(fc.n16, k, salt + 3) * 0.3);
        const sx = Math.max(0, Math.min(S - w, x + (u(fc.n16, k, salt + 4) - 0.5) * 300)), sy = Math.max(0, Math.min(S - h, b0.y - b0.asc + (u(fc.n16, k, salt + 5) - 0.3) * 260));
        L.drawImage(sc.c, sx, sy, w, h, x, y, w, h);
        if (k === 0) { L.fillRect(x, y - 14, w * 0.6, 6); L.fillRect(x + w * 0.3, y - 60, 4, 46); }
      }
    };
  };

  // ---------------------------------------------------------------- fan lines from a point + label
  P.op_fan = function (rng) {
    const n = 4 + Math.floor(rng() * 8); const cx = S * rand(rng, 0.3, 0.7), top = S * rand(rng, 0.12, 0.35);
    const ls = Array.from({ length: n }, () => ({ a: rand(rng, -0.45, 0.45), l: rand(rng, 0.35, 0.65), w: rand(rng, 3, 8), sp: rand(rng, 0.5, 2) }));
    const tk = pickArr(rng, techTokens(this)); const f = techFont(rng, tk); const px = Math.min(110, fit(f, tk, S * 0.5, S * 0.1));
    return (L, fc) => {
      ink(L); L.lineCap = 'butt';
      for (const s of ls) {
        const a = s.a + Math.sin(fc.mt * s.sp) * 0.05; const len = S * s.l * easeOut(clamp01(fc.dphase * 2));
        L.lineWidth = s.w; L.beginPath(); L.moveTo(cx + Math.sin(a) * 40, top + 60); L.lineTo(cx + Math.sin(a) * len, top + 60 + Math.cos(a) * len); L.stroke();
      }
      L.fillRect(cx - S * 0.12, top, S * 0.24, 8); L.fillRect(cx - 3, 0, 6, top);
      L.font = fontStr(f, px); L.textBaseline = 'top'; L.textAlign = 'center'; L.fillText(f.text || tk, cx, top + 18); L.textAlign = 'left'; L.textBaseline = 'alphabetic';
    };
  };

  // ---------------------------------------------------------------- thin neon line grid / crosshair that slides
  P.op_neonLines = function (rng) {
    const nv = 1 + Math.floor(rng() * 4), nh = 1 + Math.floor(rng() * 4); const salt = Math.floor(rng() * 1e5);
    const lw = rand(rng, 2, 6); const bracket = rng() < 0.5;
    const mf = Fonts.mono(rng); const tags = techTokens(this);
    return (L, fc) => {
      ink(L);
      const t = easeOut(clamp01(fc.dphase * 2.2));
      for (let i = 0; i < nv; i++) { const x = S * (0.08 + 0.84 * u(fc.step, i, salt)); L.fillRect(x, 0, lw, S * t); }
      for (let j = 0; j < nh; j++) { const y = S * (0.08 + 0.84 * u(fc.step, j, salt + 3)); L.fillRect(0, y, S * t, lw); }
      if (bracket) {
        const x = S * 0.12, y = S * 0.18, w = S * 0.6 * t + 40, h = S * 0.5 * t + 40;
        L.fillRect(x, y, lw * 2, h); L.fillRect(x, y + h, w, lw * 2);
      }
      L.font = mf.weight + ' 16px ' + mf.family; L.textBaseline = 'top';
      for (let k = 0; k < 3; k++) L.fillText(tags[(fc.step + k) % tags.length], S * (0.1 + 0.84 * u(fc.step, k, salt + 9)) + 8, S * (0.08 + 0.84 * u(fc.step, k, salt + 3)) + 10);
      L.textBaseline = 'alphabetic';
    };
  };

  // ---------------------------------------------------------------- small flickering noise bars in a dark void
  P.op_noiseBars = function (rng) {
    const n = 2 + Math.floor(rng() * 6); const salt = Math.floor(rng() * 1e5);
    const bars = Array.from({ length: n }, () => ({ x: rand(rng, 0.05, 0.6) * S, y: rand(rng, 0.08, 0.9) * S, w: rand(rng, 0.15, 0.45) * S, h: rand(rng, 18, 60) }));
    const tk = pickArr(rng, techTokens(this)); const mf = Fonts.mono(rng);
    return (L, fc) => {
      const q = Math.floor(fc.mt * 20);
      for (let k = 0; k < bars.length; k++) {
        const b = bars[k]; if (u(q, k, salt) < 0.25) continue; // flicker
        const dx = (u(q, k, salt + 1) - 0.5) * 60;
        for (let x = 0; x < b.w; x += 3 + (hash(q, k, x) % 5)) { const h = hash(q, k * 991 + x, salt); ink(L, 0.3 + (h % 70) / 100); L.fillRect(b.x + dx + x, b.y, 2 + h % 4, b.h * (0.4 + ((h >>> 8) % 60) / 100)); }
        ink(L); L.fillRect(b.x + dx, b.y + b.h + 2, b.w * (0.3 + u(q, k, salt + 2) * 0.7), 2);
      }
      ink(L); L.font = mf.weight + ' 18px ' + mf.family; L.fillText(tk, bars[0].x, bars[0].y - 12);
    };
  };

  // ---------------------------------------------------------------- thick diagonal bands sweeping, text inverted inside
  P.op_diagBands = function (rng) {
    const n = 1 + Math.floor(rng() * 3); const ang = rand(rng, 0.35, 0.7) * (rng() < 0.5 ? 1 : -1);
    const bs = Array.from({ length: n }, (_, i) => ({ w: rand(rng, 0.08, 0.22) * S, off: i * rand(rng, 0.18, 0.3) * S }));
    const tk = this.pickShort(rng, 12); const f = Fonts.pick(rng, tk, { tier: 'gothic' }); const b0 = textBlock(f, f.text, S / 2, S / 2, S * 0.9, S * 0.4);
    return (L, fc) => {
      ink(L); drawText(L, b0, 'stroke', 2);
      L.save(); L.translate(S / 2, S / 2); L.rotate(ang);
      const sweep = (fc.dphase * 2 - 1) * S * 1.1;
      for (const b of bs) { xor(L); L.fillRect(-S, sweep + b.off - S * 0.3, S * 2, b.w); }
      L.restore(); ink(L);
    };
  };
  function xor(L) { ink(L); L.globalCompositeOperation = 'xor'; }

  // ---------------------------------------------------------------- pixel drag / smear: rows of the text dragged sideways to the edge
  P.op_smear = function (rng) {
    const tk = this.pickShort(rng, 10); const f = Fonts.pick(rng, tk, { tier: rng() < 0.5 ? 'gothic' : 'text' }); const b0 = textBlock(f, f.text, S / 2, S / 2, S * 0.8, S * 0.3);
    const rows = 6 + Math.floor(rng() * 14); const salt = Math.floor(rng() * 1e5); const dirR = rng() < 0.5;
    return (L, fc) => {
      const sc = this.scratch(0); drawText(sc.x, b0, 'fill');
      ink(L); L.drawImage(sc.c, 0, 0);
      const q = Math.floor(fc.mt * 10);
      for (let k = 0; k < rows; k++) {
        const y = b0.y - b0.asc + u(q, k, salt) * b0.h; const h = (2 + u(q, k, salt + 1) * 10) * 2; // rows twice as thick
        const sx = b0.x + u(q, k, salt + 2) * b0.w; const len = (dirR ? S - sx : sx) * easeOut(clamp01(fc.dphase * 1.5 + u(k, 0, salt) * 0.3));
        // stretch a 2px column of the row across the drag length
        if (dirR) L.drawImage(sc.c, sx, y, 2, h, sx, y, len, h); else L.drawImage(sc.c, sx, y, 2, h, sx - len, y, len, h);
      }
    };
  };

  // ---------------------------------------------------------------- low-resolution blocky text (heavy compression look)
  P.op_lowres = function (rng) {
    const tk = this.pickShort(rng, 8); const f = Fonts.pick(rng, tk, { tier: 'gothic' });
    const g = pickArr(rng, [36, 54, 72, 96]); const c = mkCanvas(g, g); const x = c.getContext('2d');
    const b0 = textBlock(f, f.text, S / 2, S / 2, S * 0.92, S * 0.5);
    x.setTransform(g / S, 0, 0, g / S, 0, 0); x.fillStyle = '#000'; drawText(x, b0, 'fill');
    const salt = Math.floor(rng() * 1e5);
    return (L, fc) => {
      ink(L); L.imageSmoothingEnabled = false;
      const cell = S / g; const q = Math.floor(fc.mt * 6);
      // whole image, then a few macro-block rows displaced
      L.drawImage(c, 0, 0, S, S);
      for (let k = 0; k < 5; k++) { const ry = Math.floor(u(q, k, salt) * g); const rh = 1 + Math.floor(u(q, k, salt + 1) * 4); const dx = Math.round((u(q, k, salt + 2) - 0.5) * 10) * cell; knock(L); L.fillRect(0, ry * cell, S, rh * cell); ink(L); L.drawImage(c, 0, ry, g, rh, dx, ry * cell, S, rh * cell); }
      L.imageSmoothingEnabled = true;
    };
  };

  // ---------------------------------------------------------------- datamosh: macro blocks slide along "motion vectors"
  P.op_datamosh = function (rng) {
    const tk = this.pickShort(rng, 10); const f = Fonts.pick(rng, tk); const b0 = textBlock(f, f.text, S / 2, S / 2, S * 0.9, S * 0.45);
    const bs = pickArr(rng, [24, 36, 54]); const salt = Math.floor(rng() * 1e5); const flow = rand(rng, 0.2, 0.7);
    return (L, fc) => {
      const sc = this.scratch(0); drawText(sc.x, b0, 'fill');
      ink(L); L.imageSmoothingEnabled = false;
      const t = fc.dphase * fc.energy;
      for (let j = 0; j < S / bs; j++) for (let i = 0; i < S / bs; i++) {
        const mv = u(i, j, salt) < flow; const vx = mv ? (u(i, j, salt + 1) - 0.5) * 160 : 0, vy = mv ? (u(i, j, salt + 2) - 0.5) * 60 : 0;
        L.drawImage(sc.c, i * bs, j * bs, bs, bs, i * bs + vx * t, j * bs + vy * t, bs, bs);
      }
      L.imageSmoothingEnabled = true;
    };
  };

  // ---------------------------------------------------------------- scan tear: rows wobble + thin noise lines across
  P.op_scanTear = function (rng) {
    const tk = this.pickShort(rng, 10); const f = Fonts.pick(rng, tk, { tier: 'gothic' }); const b0 = textBlock(f, f.text, S / 2, S / 2, S * 0.9, S * 0.5);
    const amp = rand(rng, 10, 60), freq = rand(rng, 0.01, 0.05), salt = Math.floor(rng() * 1e5);
    return (L, fc) => {
      const sc = this.scratch(0); drawText(sc.x, b0, 'fill');
      ink(L); const rh = 4;
      for (let y = 0; y < S; y += rh) { const dx = Math.sin(y * freq + fc.mt * 6) * amp * (0.4 + fc.dphase); L.drawImage(sc.c, 0, y, S, rh, dx, y, S, rh); }
      const q = Math.floor(fc.mt * 14);
      for (let k = 0; k < 6; k++) { const y = u(q, k, salt) * S; ink(L, 0.4 + u(q, k, salt + 1) * 0.6); L.fillRect(0, y, S, 1 + u(q, k, salt + 2) * 3); }
    };
  };

  // ---------------------------------------------------------------- corner brackets that slide in, with coordinates
  P.op_brackets = function (rng) {
    const lw = rand(rng, 3, 8), len = rand(rng, 40, 120); const mf = Fonts.mono(rng);
    const tk = this.pickShort(rng, 12); const f = Fonts.pick(rng, tk, { tier: 'text' }); const px = Math.min(90, fit(f, tk, S * 0.5, S * 0.1));
    return (L, fc) => {
      ink(L); const t = easeOut(clamp01(fc.dphase * 1.8)); const m = S * (0.4 - 0.3 * t);
      const corners = [[m, m, 1, 1], [S - m, m, -1, 1], [m, S - m, 1, -1], [S - m, S - m, -1, -1]];
      for (const [x, y, sx, sy] of corners) { L.fillRect(x, y, sx * len, sy * lw); L.fillRect(x, y, sx * lw, sy * len); }
      L.font = mf.weight + ' 16px ' + mf.family; L.textBaseline = 'top';
      L.fillText('X ' + (fc.at * 123.4 % 999).toFixed(2), m + 10, m + 16); L.fillText('Y ' + (fc.at * 77.7 % 999).toFixed(2), m + 10, m + 38);
      L.textBaseline = 'alphabetic'; L.font = fontStr(f, px); L.textAlign = 'center'; L.fillText(f.text, S / 2, S / 2 + px * 0.35); L.textAlign = 'left';
    };
  };

  // ---------------------------------------------------------------- spec sheet: big value + columns of small caps, bleeding off the edge
  P.op_spec = function (rng) {
    const big = pickArr(rng, techTokens(this).filter((t) => t.length <= 8).concat(['105MM'])); const f = Fonts.pick(rng, big, { tier: 'text' });
    const px = fit(f, big, S * 1.3, S * 0.3); const sf = Fonts.pick(rng, 'A', { tier: 'text' }); const lines = techTokens(this);
    const ox = S * rand(rng, -0.2, 0.15), oy = S * rand(rng, 0.15, 0.4);
    return (L, fc) => {
      ink(L); const slide = (1 - easeOut(clamp01(fc.dphase * 2))) * 120;
      drawText(L, blk(f, big, px, ox + slide, oy + px * 0.8), 'fill');
      L.fillRect(ox + slide, oy - 10, S * 0.5, 10);
      L.textBaseline = 'top';
      const col = lines.filter((t) => t.length <= 16).slice(0, 7);
      col.forEach((t, i) => { const fs2 = Math.min(38, fit(sf, t, S * 0.4, 38)); L.font = fontStr(sf, fs2); L.fillText(t, S * 0.55 - slide, oy + px + 30 + i * 46); });
      L.textBaseline = 'alphabetic';
    };
  };
  const blk = (f, text, px, x, y) => ({ f, text, px, x, y });
})();

