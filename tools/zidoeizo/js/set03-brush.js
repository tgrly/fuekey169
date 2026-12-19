// Set 3 — hand-drawn / brush motion graphics (reference: DF.mp4). No faces.
// Rough "boiling" lines (re-jittered ~8 times a second), brush lettering, dotted trails, brush bursts,
// dash patterns, rain streaks, brush-dab mosaics, sticker outlines, stamps, grain.
(function () {
  'use strict';
  const { textBlock, drawText, ink, knock, measure, fit, fontStr, rand, pickArr, weighted, hash } = RenderUtil.H;
  const S = RenderUtil.S;
  const P = Engine.prototype;
  const clamp01 = (v) => Math.max(0, Math.min(1, v));
  const easeOut = (t) => 1 - Math.pow(1 - t, 3);
  const hn = (a, b, c) => (hash(a | 0, b | 0, c | 0) % 10000) / 10000 - 0.5; // -0.5..0.5
  const boil = () => 0; // line boil disabled by request: hand-drawn shapes stay fixed
  const brushFont = (rng, t) => Fonts.pick(rng, t, { weights: { gothic: 0.55, symbol: 0, display: 0.45 } });

  // wobbly polyline between two points
  function roughLine(L, x1, y1, x2, y2, amp, seed, segs) {
    segs = segs || Math.max(3, Math.round(Math.hypot(x2 - x1, y2 - y1) / 40));
    L.beginPath();
    for (let i = 0; i <= segs; i++) { const t = i / segs; const j = i === 0 || i === segs ? 0.3 : 1; L[i ? 'lineTo' : 'moveTo'](x1 + (x2 - x1) * t + hn(seed, i, 1) * amp * j, y1 + (y2 - y1) * t + hn(seed, i, 2) * amp * j); }
    L.stroke();
  }
  function roughRect(L, x, y, w, h, amp, seed, broken) {
    const sides = [[x, y, x + w, y], [x + w, y, x + w, y + h], [x + w, y + h, x, y + h], [x, y + h, x, y]];
    sides.forEach((s, k) => {
      if (!broken) return roughLine(L, s[0] + hn(seed, k, 3) * amp, s[1] + hn(seed, k, 4) * amp, s[2] + hn(seed, k, 5) * amp, s[3] + hn(seed, k, 6) * amp, amp, seed + k * 7);
      // broken: several dashes with gaps
      const n = 3 + ((hash(seed, k, 9) % 4));
      for (let i = 0; i < n; i++) { const a = i / n + 0.02, b = (i + 0.55 + (hash(seed, k * 10 + i, 2) % 40) / 100) / n; roughLine(L, s[0] + (s[2] - s[0]) * a, s[1] + (s[3] - s[1]) * a, s[0] + (s[2] - s[0]) * Math.min(1, b), s[1] + (s[3] - s[1]) * Math.min(1, b), amp, seed + k * 13 + i); }
    });
  }
  // tapered brush stroke (polygon) from (x1,y1) to (x2,y2)
  function brush(L, x1, y1, x2, y2, w0, w1) {
    const a = Math.atan2(y2 - y1, x2 - x1), nx = -Math.sin(a), ny = Math.cos(a);
    L.beginPath(); L.moveTo(x1 + nx * w0, y1 + ny * w0); L.lineTo(x2 + nx * w1, y2 + ny * w1); L.lineTo(x2 - nx * w1, y2 - ny * w1); L.lineTo(x1 - nx * w0, y1 - ny * w0); L.closePath(); L.fill();
  }
  // per-character hand lettering: each glyph wobbles in size / angle / baseline (boils)
  function handText(L, f, text, px, cx, cy, seed, amt) {
    const ch = Array.from(text); L.font = fontStr(f, px); L.textBaseline = 'alphabetic';
    const ws = ch.map((c) => L.measureText(c).width); const tw = ws.reduce((a, b) => a + b, 0);
    let x = cx - tw / 2;
    for (let i = 0; i < ch.length; i++) {
      const s = 1 + hn(seed, i, 11) * 0.22 * amt, r = hn(seed, i, 12) * 0.22 * amt, dy = hn(seed, i, 13) * px * 0.12 * amt;
      L.save(); L.translate(x + ws[i] / 2, cy + dy); L.rotate(r); L.scale(s, s); L.fillText(ch[i], -ws[i] / 2, px * 0.35); L.restore();
      x += ws[i];
    }
  }

  // ---------------------------------------------------------------- hand-drawn broken frame + small caption
  P.op_roughFrame = function (rng) {
    const m = S * rand(rng, 0.05, 0.12); const lw = rand(rng, 4, 16); const broken = rng() < 0.6;
    const tk = this.pickShort(rng, 18); const f = brushFont(rng, tk); const px = Math.min(fit(f, f.text, S * 0.7, S * 0.16), 160);
    const inner = rng() < 0.5;
    return (L, fc) => {
      const b = boil(fc); ink(L); L.lineWidth = lw; L.lineCap = 'round'; L.lineJoin = 'round';
      roughRect(L, m, m, S - 2 * m, S - 2 * m, lw * 1.4, b * 17, broken);
      if (inner) { L.lineWidth = Math.max(2, lw * 0.35); roughRect(L, S * 0.3, S * 0.36, S * 0.4, S * 0.28, 6, b * 19 + 3, true); }
      handText(L, f, f.text, px, S / 2, S / 2, b * 23, 0.8);
    };
  };

  // ---------------------------------------------------------------- dotted / dashed trails that draw themselves
  P.op_dotPath = function (rng) {
    const n = 2 + Math.floor(rng() * 4); const paths = [];
    for (let i = 0; i < n; i++) {
      const p0 = [rng() * S, rng() * S], p3 = [rng() * S, rng() * S], c1 = [rng() * S, rng() * S], c2 = [rng() * S, rng() * S];
      paths.push({ p0, c1, c2, p3, dash: rng() < 0.5, r: rand(rng, 3, 9), gap: rand(rng, 16, 34), dl: rng() * 0.3 });
    }
    const tk = this.pickShort(rng, 10); const f = brushFont(rng, tk); const b0 = textBlock(f, f.text, S / 2, S / 2, S * 0.7, S * 0.3);
    const bez = (p, t) => { const u = 1 - t; return [u * u * u * p.p0[0] + 3 * u * u * t * p.c1[0] + 3 * u * t * t * p.c2[0] + t * t * t * p.p3[0], u * u * u * p.p0[1] + 3 * u * u * t * p.c1[1] + 3 * u * t * t * p.c2[1] + t * t * t * p.p3[1]]; };
    return (L, fc) => {
      ink(L);
      for (const p of paths) {
        const t1 = easeOut(clamp01((fc.dphase - p.dl) * 1.5)); const N = 90;
        for (let k = 0; k < N * t1; k++) {
          const [x, y] = bez(p, k / N);
          if (p.dash) { const [x2, y2] = bez(p, Math.min(1, (k + 0.45) / N)); L.lineWidth = p.r; L.lineCap = 'round'; L.beginPath(); L.moveTo(x, y); L.lineTo(x2, y2); L.stroke(); }
          else { L.beginPath(); L.arc(x, y, p.r * (0.7 + 0.3 * Math.abs(hn(k, 1, 3)) * 2), 0, 6.283); L.fill(); }
        }
      }
      handText(L, f, f.text, b0.px, S / 2, S / 2, boil(fc) * 5, 0.7);
    };
  };

  // ---------------------------------------------------------------- brush burst (radial tapered strokes)
  P.op_splash = function (rng) {
    const n = 40 + Math.floor(rng() * 60); const cx = S * rand(rng, 0.35, 0.65), cy = S * rand(rng, 0.35, 0.65);
    const st = Array.from({ length: n }, () => ({ a: rng() * 6.283, l: rand(rng, 0.15, 0.6), w: rand(rng, 3, 18), r0: rand(rng, 0.03, 0.12), dl: rng() * 0.3 }));
    const tk = this.pickShort(rng, 8); const f = brushFont(rng, tk); const b0 = textBlock(f, f.text, 0, 0, S * 0.32, S * 0.16);
    return (L, fc) => {
      ink(L);
      for (const s of st) {
        const t = easeOut(clamp01((fc.dphase - s.dl) / 0.5)) * Math.min(1.5, fc.energy);
        const r0 = S * s.r0, r1 = r0 + S * s.l * t; if (t <= 0) continue;
        brush(L, cx + Math.cos(s.a) * r0, cy + Math.sin(s.a) * r0, cx + Math.cos(s.a) * r1, cy + Math.sin(s.a) * r1, s.w, 0.5);
      }
      knock(L); L.beginPath(); L.arc(cx, cy, S * 0.16, 0, 6.283); L.fill(); ink(L);
      handText(L, f, f.text, b0.px, cx, cy, boil(fc) * 3, 0.8);
    };
  };

  // ---------------------------------------------------------------- dash pattern field + knocked window with text
  P.op_dashField = function (rng) {
    const cell = pickArr(rng, [26, 34, 44]); const len = cell * rand(rng, 0.35, 0.6); const lw = rand(rng, 4, 9);
    const tk = this.pickShort(rng, 12); const f = brushFont(rng, tk);
    const wx = S * rand(rng, 0.18, 0.3), wy = S * rand(rng, 0.25, 0.38), ww = S - 2 * wx, wh = S - 2 * wy;
    const b0 = textBlock(f, f.text, S / 2, S / 2, ww * 0.85, wh * 0.6);
    return (L, fc) => {
      const b = boil(fc); ink(L); L.lineWidth = lw; L.lineCap = 'round';
      for (let j = 0; j < S / cell; j++) for (let i = 0; i < S / cell; i++) {
        const a = hn(i, j, 41) * 6.283 + fc.mt * 0.4 * (hn(i, j, 42) > 0 ? 1 : -1), x = i * cell + cell / 2 + hn(i, j, b) * 6, y = j * cell + cell / 2 + hn(j, i, b) * 6;
        L.beginPath(); L.moveTo(x - Math.cos(a) * len / 2, y - Math.sin(a) * len / 2); L.lineTo(x + Math.cos(a) * len / 2, y + Math.sin(a) * len / 2); L.stroke();
      }
      const open = easeOut(clamp01(fc.dphase * 2.5));
      knock(L); L.fillRect(S / 2 - ww / 2 * open, S / 2 - wh / 2 * open, ww * open, wh * open);
      ink(L); L.lineWidth = 3; roughRect(L, S / 2 - ww / 2 * open, S / 2 - wh / 2 * open, ww * open, wh * open, 5, b, true);
      if (open > 0.6) handText(L, f, f.text, b0.px, S / 2, S / 2, b * 9, 0.8);
    };
  };

  // ---------------------------------------------------------------- diagonal rain streaks
  P.op_streaks = function (rng) {
    const n = 60 + Math.floor(rng() * 100); const ang = rand(rng, 0.9, 1.35) * (rng() < 0.5 ? 1 : -1) + (rng() < 0.3 ? Math.PI / 2 : 0);
    const st = Array.from({ length: n }, () => ({ x: rng() * S * 1.4 - S * 0.2, off: rng(), l: rand(rng, 30, 200), w: rand(rng, 1, 4), sp: rand(rng, 0.6, 1.6) }));
    const tk = this.pickShort(rng, 14); const f = Fonts.pick(rng, tk, { tier: rng() < 0.5 ? 'text' : 'gothic' }); const b0 = textBlock(f, f.text, S / 2, S / 2, S * 0.7, S * 0.18);
    return (L, fc) => {
      ink(L, 0.85); L.lineCap = 'round';
      const dx = Math.cos(ang), dy = Math.sin(ang);
      for (const s of st) {
        const z = ((s.off + fc.mt * s.sp * 0.6) % 1) * (S * 1.6) - S * 0.3;
        const x = s.x + dx * z, y = -S * 0.1 + Math.abs(dy) * z;
        L.lineWidth = s.w; L.beginPath(); L.moveTo(x, y); L.lineTo(x + dx * s.l, y + Math.abs(dy) * s.l); L.stroke();
      }
      ink(L); drawText(L, b0, 'fill');
    };
  };

  // ---------------------------------------------------------------- stamped letters (one letter per 16th, grungy)
  P.op_stamp = function (rng) {
    const tk = this.pickShort(rng, 8).toUpperCase(); const f = Fonts.pick(rng, tk, { tier: 'gothic' });
    const ch = Array.from(f.text.replace(/\s+/g, '')); const px = fit(f, ch.join(''), S * 0.84, S * 0.4);
    const ws = ch.map((c) => measure(f, c, px).w); const tw = ws.reduce((a, b) => a + b, 0);
    const rots = ch.map(() => rand(rng, -0.18, 0.18)), dys = ch.map(() => rand(rng, -0.08, 0.08) * px);
    return (L, fc) => {
      const shown = Math.min(ch.length, 1 + Math.floor(fc.dphase * ch.length * 1.2));
      let x = S / 2 - tw / 2; ink(L); L.font = fontStr(f, px); L.textBaseline = 'alphabetic';
      for (let i = 0; i < shown; i++) { L.save(); L.translate(x + ws[i] / 2, S / 2 + px * 0.35 + dys[i]); L.rotate(rots[i]); L.fillText(ch[i], -ws[i] / 2, 0); L.restore(); x += ws[i]; }
      // grunge: knock out specks and scratches
      knock(L); const b = 0;
      for (let k = 0; k < 220; k++) { L.beginPath(); L.arc(S / 2 + hn(b, k, 51) * tw, S / 2 + hn(b, k, 52) * px, 1 + (hash(b, k, 53) % 4), 0, 6.283); L.fill(); }
      L.lineWidth = 2; for (let k = 0; k < 10; k++) roughLine(L, S / 2 + hn(k, b, 61) * tw, S / 2 + hn(k, b, 62) * px, S / 2 + hn(k, b, 63) * tw, S / 2 + hn(k, b, 64) * px, 6, b + k, 4);
    };
  };

  // ---------------------------------------------------------------- word with hand-drawn annotation (circle / underline / arrow)
  P.op_annotate = function (rng) {
    const tk = this.pickShort(rng, 12); const f = Fonts.pick(rng, tk, { tier: rng() < 0.5 ? 'text' : 'gothic' });
    const b0 = textBlock(f, f.text, S / 2, S / 2, S * 0.64, S * 0.2); const kind = pickArr(rng, ['circle', 'underline', 'box', 'arrow']);
    const lw = rand(rng, 4, 10);
    return (L, fc) => {
      ink(L); drawText(L, b0, 'fill');
      const t = easeOut(clamp01(fc.dphase * 1.6)); const b = boil(fc); L.lineWidth = lw; L.lineCap = 'round';
      if (kind === 'circle') {
        const rx = b0.w * 0.62, ry = b0.h * 0.95; L.beginPath();
        for (let k = 0; k <= 80 * t; k++) { const a = -Math.PI / 2 + k / 80 * Math.PI * 2.15; const w = 1 + hn(b, k >> 3, 71) * 0.06; L[k ? 'lineTo' : 'moveTo'](S / 2 + Math.cos(a) * rx * w, S / 2 - b0.h * 0.15 + Math.sin(a) * ry * w); }
        L.stroke();
      } else if (kind === 'underline') { roughLine(L, b0.x, b0.y + b0.h * 0.25, b0.x + b0.w * t, b0.y + b0.h * 0.3, 10, b); roughLine(L, b0.x + b0.w * 0.1, b0.y + b0.h * 0.42, b0.x + b0.w * 0.9 * t, b0.y + b0.h * 0.45, 8, b + 1); }
      else if (kind === 'box') roughRect(L, b0.x - 30, b0.y - b0.asc - 26, (b0.w + 60) * t, b0.h + 52, 8, b, false);
      else { const x0 = S * 0.12, y0 = S * 0.85, x1 = b0.x - 20, y1 = b0.y; roughLine(L, x0, y0, x0 + (x1 - x0) * t, y0 + (y1 - y0) * t, 14, b); if (t > 0.95) { roughLine(L, x1, y1, x1 - 50, y1 + 10, 4, b + 2); roughLine(L, x1, y1, x1 - 14, y1 + 48, 4, b + 3); } }
    };
  };

  // ---------------------------------------------------------------- line that draws itself (continuous hand line) + sparkles
  P.op_lineDraw = function (rng) {
    const n = 7 + Math.floor(rng() * 8); const pts = Array.from({ length: n }, () => [rand(rng, 0.08, 0.92) * S, rand(rng, 0.08, 0.92) * S]);
    const sp = 40 + Math.floor(rng() * 60); const lw = rand(rng, 3, 9);
    const tk = this.pickShort(rng, 10); const f = Fonts.pick(rng, tk, { tier: 'serif' }); const b0 = textBlock(f, f.text, S / 2, S * 0.5, S * 0.6, S * 0.14);
    return (L, fc) => {
      ink(L); L.lineWidth = lw; L.lineCap = 'round'; L.lineJoin = 'round';
      const t = easeOut(clamp01(fc.dphase * 1.3)) * (n - 1); const b = boil(fc);
      L.beginPath(); L.moveTo(pts[0][0], pts[0][1]);
      for (let i = 1; i <= Math.floor(t) + 1 && i < n; i++) { const k = Math.min(1, t - (i - 1)); const p = pts[i - 1], q = pts[i]; const mx = (p[0] + q[0]) / 2 + hn(i, 0, 81) * 160, my = (p[1] + q[1]) / 2 + hn(i, 0, 82) * 160; L.quadraticCurveTo(p[0] + (mx - p[0]) * k, p[1] + (my - p[1]) * k, p[0] + (q[0] - p[0]) * k, p[1] + (q[1] - p[1]) * k); }
      L.stroke();
      for (let k = 0; k < sp; k++) { const tw = (hash(k, b, 91) % 100) / 100; if (tw < 0.45) continue; L.beginPath(); L.arc(S / 2 + hn(k, 0, 92) * S, S / 2 + hn(k, 0, 93) * S, 1.5 + tw * 3, 0, 6.283); L.fill(); }
      drawText(L, b0, 'fill');
    };
  };

  // ---------------------------------------------------------------- diagonal brush slashes
  P.op_slashes = function (rng) {
    const n = 10 + Math.floor(rng() * 22); const ang = rand(rng, -1.1, -0.5) * (rng() < 0.5 ? 1 : -1);
    const sl = Array.from({ length: n }, () => ({ x: rng() * S, y: rng() * S, l: rand(rng, 60, 260), w: rand(rng, 8, 30), dl: rng() * 0.5 }));
    const tk = this.pickShort(rng, 10); const f = brushFont(rng, tk); const b0 = textBlock(f, f.text, S / 2, S / 2, S * 0.8, S * 0.36);
    return (L, fc) => {
      ink(L);
      for (const s of sl) { const t = easeOut(clamp01((fc.dphase - s.dl) / 0.35)); if (t <= 0) continue; const dx = Math.cos(ang) * s.l * t, dy = Math.sin(ang) * s.l * t; brush(L, s.x, s.y, s.x + dx, s.y + dy, s.w * 0.5, s.w * 0.22); }
      knock(L); drawText(L, b0, 'stroke', b0.px / 10); ink(L); handText(L, b0.f, b0.text, b0.px, S / 2, S / 2, boil(fc) * 11, 0.6);
    };
  };
})();

