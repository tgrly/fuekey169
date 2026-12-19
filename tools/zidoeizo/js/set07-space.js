// Set 7 — composition / layout ideas from two film trailers (2001_4K.mp4, 2001.mp4).
// Space: aligned celestial bodies, planet limb in a corner, octagonal corridor with light panels,
// slit-scan streak planes, a small + large moon pair, a bank of light panels, spokes seen from below, a centred slab in a
// symmetric room, a flare star, a round porthole. Ending typography (allowed by request): limb title, quote card on a horizon
// band, a tiny whispered word, a credit (billing) block, an "available on" card.
// Two colours only. No faces, characters, eyes or logos.
(function () {
  'use strict';
  const { ink, knock, fontStr, rand, pickArr, hash } = RenderUtil.H;
  const S = RenderUtil.S;
  const P = Engine.prototype;
  const clamp01 = (v) => Math.max(0, Math.min(1, v));
  const easeOut = (t) => 1 - Math.pow(1 - t, 3);
  const u = (a, b, c) => (hash(a | 0, b | 0, c | 0) % 10000) / 10000;
  const TAU = Math.PI * 2;

  // ---- song info helpers ----
  function info(eng, label) {
    const it = eng.items.find((x) => x.on && x.value && (x.label.toUpperCase() === label || x.label.toUpperCase().indexOf(label + ' ') === 0));
    return it ? it.value.replace(/\n/g, ' ') : '';
  }
  function shortList(eng, max) {
    const out = [];
    for (const it of eng.items) { if (!it.on || !it.value) continue; const v = it.value.replace(/\n/g, ' '); if (v.length <= max) out.push(v.toUpperCase()); }
    return out.length ? out : ['+'];
  }
  function quoteText(eng, rng) { // the comment if short enough, else title / file name
    const c = info(eng, 'COMMENT'); if (c && c.length <= 60) return c.toUpperCase();
    return (info(eng, 'TITLE') || eng.pickShort(rng, 40)).toUpperCase();
  }
  // ---- tracked (letter-spaced) text, drawn per character ----
  function trackedWidth(L, f, text, px, tr) {
    L.font = fontStr(f, px); let w = 0; const ch = Array.from(text);
    for (const c of ch) w += L.measureText(c).width + tr * px;
    return w - tr * px;
  }
  function tracked(L, f, text, px, x, y, tr, align) {
    L.font = fontStr(f, px); L.textAlign = 'left'; L.textBaseline = 'alphabetic';
    const w = trackedWidth(L, f, text, px, tr); let cx = align === 'left' ? x : align === 'right' ? x - w : x - w / 2;
    for (const c of Array.from(text)) { L.fillText(c, cx, y); cx += L.measureText(c).width + tr * px; }
    return w;
  }
  function fitTracked(L, f, text, tr, maxW, maxPx) { const w = trackedWidth(L, f, text, 100, tr); return Math.min(maxPx, w ? 100 * maxW / w : maxPx); }
  const fadeA = (fc, inK, outK) => fc.frozen ? 1 : clamp01(Math.min(fc.dphase * inK, (1 - fc.dphase) * outK + 0.35));

  // ================================================================= space compositions

  // octagonal corridor receding to the centre, lit panels on every frame, slow forward motion
  P.op_octCorridor = function (rng) {
    const sides = pickArr(rng, [8, 8, 6]), sp = rand(rng, 0.25, 0.55), N = 8, rot = sides === 8 ? Math.PI / 8 : 0, inner = S * rand(rng, 0.06, 0.1);
    return (L, fc) => {
      const z = (fc.mt * sp) % 1; const poly = (r) => { L.beginPath(); for (let i = 0; i < sides; i++) { const a = rot + i * TAU / sides; const x = S / 2 + Math.cos(a) * r, y = S / 2 + Math.sin(a) * r; i ? L.lineTo(x, y) : L.moveTo(x, y); } L.closePath(); };
      for (let k = N; k >= 0; k--) {
        const f = Math.pow((k + z) / N, 2.4), r = inner + f * S * 0.85; if (r > S * 1.2) continue;
        ink(L, 0.25 + 0.75 * Math.min(1, f * 1.5)); L.lineWidth = Math.max(2, f * 26); poly(r); L.stroke();
        // lit panels between frames: short bars along each side
        ink(L, Math.min(1, f * 1.6)); for (let i = 0; i < sides; i++) { if ((i + k) % 2) continue; const a = rot + (i + 0.5) * TAU / sides; const rr = r * Math.cos(Math.PI / sides) * 0.94; const x = S / 2 + Math.cos(a) * rr, y = S / 2 + Math.sin(a) * rr; L.save(); L.translate(x, y); L.rotate(a + Math.PI / 2); L.fillRect(-r * 0.12, -f * 10, r * 0.24, Math.max(2, f * 18)); L.restore(); }
      }
      ink(L); L.lineWidth = 2; L.beginPath(); for (let i = 0; i < sides; i++) { const a = rot + i * TAU / sides; L.moveTo(S / 2 + Math.cos(a) * inner, S / 2 + Math.sin(a) * inner); L.lineTo(S / 2 + Math.cos(a) * S, S / 2 + Math.sin(a) * S); } L.stroke();
      poly(inner); L.fill();
    };
  };

  // slit-scan: two planes of light streaks rushing out from a central horizon (mirrored up / down)
  P.op_slitScan = function (rng) {
    const n = 40 + Math.floor(rng() * 40), salt = Math.floor(rng() * 1e5), sp = rand(rng, 0.6, 1.4), vert = rng() < 0.3;
    return (L, fc) => {
      L.save(); if (vert) { L.translate(S / 2, S / 2); L.rotate(Math.PI / 2); L.translate(-S / 2, -S / 2); }
      const h = S / 2;
      for (let i = 0; i < n; i++) {
        const x0 = u(i, 0, salt) * S, d = (fc.mt * sp * (0.5 + u(i, 1, salt)) + u(i, 2, salt)) % 1, len = 0.05 + u(i, 3, salt) * 0.3;
        for (const s of [-1, 1]) {
          const z0 = d, z1 = Math.min(1.3, d + len); // perspective: y = h + s * h * z^2, x spreads from centre
          const y0 = h + s * h * z0 * z0 * 1.1, y1 = h + s * h * z1 * z1 * 1.1, xs0 = S / 2 + (x0 - S / 2) * (0.1 + z0 * 1.4), xs1 = S / 2 + (x0 - S / 2) * (0.1 + z1 * 1.4);
          const w0 = 1 + z0 * 14, w1 = 1 + z1 * 14;
          ink(L, 0.3 + 0.7 * u(i, 4, salt)); L.beginPath(); L.moveTo(xs0 - w0, y0); L.lineTo(xs1 - w1, y1); L.lineTo(xs1 + w1, y1); L.lineTo(xs0 + w0, y0); L.closePath(); L.fill();
        }
      }
      ink(L); L.fillRect(0, h - 2, S, 4);
      L.restore();
    };
  };

  // a small and a large moon, off-centre, on a fine star field; phase shadow moves slowly
  P.op_moonPair = function (rng) {
    const R = S * rand(rng, 0.17, 0.26), r = R * rand(rng, 0.12, 0.2), salt = Math.floor(rng() * 1e5), side = rng() < 0.5 ? 1 : -1;
    const bx = S / 2 + side * S * rand(rng, 0.12, 0.22), sx = S / 2 - side * S * rand(rng, 0.1, 0.25), by = S * rand(rng, 0.42, 0.56);
    return (L, fc) => {
      ink(L, 0.7); for (let k = 0; k < 160; k++) { const sz = u(k, 2, salt) < 0.9 ? 2 : 4; L.fillRect(u(k, 0, salt) * S, u(k, 1, salt) * S, sz, sz); }
      const ph = 0.35 + 0.3 * Math.sin(fc.mt * 0.3);
      for (const [x, y, rr] of [[bx, by, R], [sx, by + R * 0.1, r]]) {
        knock(L); L.beginPath(); L.arc(x, y, rr * 1.05, 0, TAU); L.fill();
        ink(L); L.beginPath(); L.arc(x, y, rr, 0, TAU); L.fill();
        knock(L, 0.9); L.beginPath(); L.arc(x - side * rr * (2 * ph), y, rr * 1.02, 0, TAU); L.fill();
        if (rr > 40) { knock(L, 0.35); for (let k = 0; k < 9; k++) { const a = u(k, 6, salt) * TAU, d = Math.sqrt(u(k, 7, salt)) * rr * 0.8; L.beginPath(); L.arc(x + Math.cos(a) * d, y + Math.sin(a) * d, rr * (0.04 + u(k, 8, salt) * 0.1), 0, TAU); L.fill(); } }
      }
    };
  };

  // bank of glowing panels (grid of rounded lights) that switch on in sequence and flicker
  P.op_lightBank = function (rng) {
    const cols = pickArr(rng, [3, 4, 4, 5]), rows = pickArr(rng, [2, 3, 3, 4]), salt = Math.floor(rng() * 1e5);
    const W = S * rand(rng, 0.45, 0.8), x0 = S * rand(rng, 0.08, 0.92) - W / 2, y0 = S * rand(rng, 0.25, 0.45), gap = W / cols * 0.16, dir = rng() < 0.5;
    return (L, fc) => {
      const cw = W / cols, ch = cw * 0.68, X0 = Math.max(S * 0.05, Math.min(S * 0.95 - W, x0)); const on = Math.floor(clamp01(fc.dphase * 1.6) * cols * rows + 0.999);
      for (let j = 0; j < rows; j++) for (let i = 0; i < cols; i++) {
        const idx = dir ? j * cols + i : i * rows + j; if (idx >= on) continue;
        const fl = u(Math.floor(fc.mt * 12), idx, salt) < 0.08 ? 0.35 : 1;
        const x = X0 + i * cw + gap / 2, y = y0 + j * (ch + gap), g = L.createRadialGradient(x + (cw - gap) / 2, y + ch / 2, 0, x + (cw - gap) / 2, y + ch / 2, cw * 0.9);
        g.addColorStop(0, 'rgba(0,0,0,' + (0.35 * fl) + ')'); g.addColorStop(1, 'rgba(0,0,0,0)'); ink(L); L.fillStyle = g; L.fillRect(x - cw * 0.4, y - ch * 0.5, cw * 1.8, ch * 2);
        ink(L, fl); L.beginPath(); L.roundRect ? L.roundRect(x, y, cw - gap, ch, 10) : L.rect(x, y, cw - gap, ch); L.fill();
      }
      ink(L, 0.6); L.fillRect(X0, y0 + rows * (ch + gap) + 10, W, 4); L.fillRect(X0 + W * 0.15, y0 + rows * (ch + gap) + 14, 4, S);
    };
  };

  // looking up into a hub: thick spokes radiating from a small centre, slowly rotating, rim ring at the edge
  P.op_spokesUp = function (rng) {
    const n = pickArr(rng, [6, 8, 8, 12]), sp = rand(rng, 0.1, 0.3) * (rng() < 0.5 ? -1 : 1), w0 = rand(rng, 8, 20), w1 = rand(rng, 50, 120);
    return (L, fc) => {
      const a0 = fc.mt * sp; ink(L);
      for (let i = 0; i < n; i++) {
        const a = a0 + i * TAU / n, ca = Math.cos(a), sa = Math.sin(a), nx = -sa, ny = ca, R = S;
        L.beginPath(); L.moveTo(S / 2 + nx * w0, S / 2 + ny * w0); L.lineTo(S / 2 + ca * R + nx * w1, S / 2 + sa * R + ny * w1); L.lineTo(S / 2 + ca * R - nx * w1, S / 2 + sa * R - ny * w1); L.lineTo(S / 2 - nx * w0, S / 2 - ny * w0); L.closePath(); L.fill();
      }
      knock(L); L.beginPath(); L.arc(S / 2, S / 2, 26, 0, TAU); L.fill();
      ink(L); L.lineWidth = 4; L.beginPath(); L.arc(S / 2, S / 2, 40, 0, TAU); L.stroke();
      L.lineWidth = 30; L.beginPath(); L.arc(S / 2, S / 2, S * 0.62, 0, TAU); L.stroke();
    };
  };

  // round porthole in a dark wall: inside, a small room in perspective; indicator lights below
  P.op_porthole = function (rng) {
    const R = S * rand(rng, 0.24, 0.34), cx = S * rand(rng, 0.42, 0.58), cy = S * rand(rng, 0.38, 0.48), salt = Math.floor(rng() * 1e5);
    return (L, fc) => {
      ink(L); L.fillRect(0, 0, S, S);
      knock(L); L.beginPath(); L.arc(cx, cy, R, 0, TAU); L.fill();
      // room inside the window: back wall rectangle + floor lines (drawn in ink, clipped)
      L.save(); L.beginPath(); L.arc(cx, cy, R, 0, TAU); L.clip();
      const dx = Math.sin(fc.mt * 0.4) * R * 0.08, bw = R * 0.9, bh = R * 0.8, bx = cx - bw / 2 + dx, by = cy - bh * 0.55;
      ink(L); L.lineWidth = 3; L.strokeRect(bx, by, bw, bh);
      L.beginPath(); for (const [x, y] of [[bx, by], [bx + bw, by], [bx, by + bh], [bx + bw, by + bh]]) { L.moveTo(x, y); L.lineTo(cx + (x - cx) * 3, cy + (y - cy) * 3); } L.stroke();
      L.beginPath(); for (let k = 1; k < 5; k++) { const y = by + bh + k * k * 10; L.moveTo(cx - R, y); L.lineTo(cx + R, y); } L.stroke();
      L.fillRect(bx + bw * 0.45 + dx * 0.5, by + bh * 0.5, bw * 0.08, bh * 0.5); // a small standing block in the room
      L.restore();
      ink(L); L.lineWidth = 10; L.beginPath(); L.arc(cx, cy, R + 12, 0, TAU); L.stroke();
      // indicator lights in the dark wall
      knock(L); const q = Math.floor(fc.mt * 4); for (let i = 0; i < 12; i++) { if (u(q, i, salt) < 0.3) continue; const x = S * 0.12 + (i % 6) * S * 0.04, y = S * 0.82 + Math.floor(i / 6) * 26; L.fillRect(x, y, S * 0.025, 12); }
      for (let i = 0; i < 6; i++) { if (u(q + 1, i, salt) < 0.3) continue; L.fillRect(S * 0.7 + i * S * 0.035, S * 0.86, S * 0.02, 10); }
    };
  };

  // ================================================================= ending typography
  // planet limb in a corner + a thin, widely tracked title line
  P.op_limbTitle = function (rng) {
    const title = (info(this, 'TITLE') || this.pickShort(rng, 24)).toUpperCase(); const f = Fonts.ending('geo');
    const corner = pickArr(rng, ['br', 'bl', 'tr']), R = S * rand(rng, 0.36, 0.52), tr = rand(rng, 0.18, 0.32);
    const sub = (info(this, 'ARTIST') || '').toUpperCase(); const sf = Fonts.ending('quote');
    return (L, fc) => {
      const cx = corner[1] === 'r' ? S + R * 0.3 : -R * 0.3, cy = corner[0] === 'b' ? S + R * 0.3 : -R * 0.3;
      const g = L.createRadialGradient(cx, cy, R * 0.9, cx, cy, R * 1.12); g.addColorStop(0, 'rgba(0,0,0,0.35)'); g.addColorStop(1, 'rgba(0,0,0,0)'); ink(L); L.fillStyle = g; L.fillRect(0, 0, S, S);
      ink(L); L.beginPath(); L.arc(cx, cy, R, 0, TAU); L.fill(); // lit crescent facing the screen centre
      knock(L); L.beginPath(); L.arc(cx + (corner[1] === 'r' ? 1 : -1) * R * 0.09, cy + (corner[0] === 'b' ? 1 : -1) * R * 0.06, R * 0.99, 0, TAU); L.fill();
      ink(L, 0.18); L.beginPath(); L.arc(cx + (corner[1] === 'r' ? 1 : -1) * R * 0.09, cy + (corner[0] === 'b' ? 1 : -1) * R * 0.06, R * 0.99, 0, TAU); L.fill();
      const a = fadeA(fc, 3, 3); ink(L, a);
      const px = fitTracked(L, f, title, tr, S * 0.8, 92); const ty = corner[0] === 'b' ? S * 0.44 : S * 0.6;
      tracked(L, f, title, px, S / 2, ty, tr, 'center');
      if (sub) { const sp = fitTracked(L, sf, sub, 0.25, S * 0.5, 30); tracked(L, sf, sub, sp, S / 2, ty - px * 1.1, 0.25, 'center'); }
    };
  };

  // quote card on a horizon band: two lines of tracked caps in quotes + tiny attribution
  P.op_quoteCard = function (rng) {
    const q = quoteText(this, rng); const f = Fonts.ending('quote');
    const words = q.split(/\s+/); const mid = Math.ceil(words.length / 2);
    const lines = q.length > 22 && words.length > 1 ? ['“' + words.slice(0, mid).join(' '), words.slice(mid).join(' ') + '”'] : ['“' + q + '”'];
    const by = (info(this, 'ARTIST') || pickArr(rng, shortList(this, 20))).toUpperCase(); const hz = S * rand(rng, 0.55, 0.7), band = rng() < 0.75, mountains = rng() < 0.6, salt = Math.floor(rng() * 1e5);
    return (L, fc) => {
      if (band) { // sky gradient band above the horizon, dark ground below with a ridge
        const g = L.createLinearGradient(0, hz - S * 0.42, 0, hz); g.addColorStop(0, 'rgba(0,0,0,0)'); g.addColorStop(1, 'rgba(0,0,0,0.85)');
        ink(L); L.fillStyle = g; L.fillRect(0, hz - S * 0.42, S, S * 0.42);
        if (mountains) { knock(L); L.beginPath(); L.moveTo(0, hz); for (let i = 0; i <= 12; i++) L.lineTo(i * S / 12, hz - u(i, 0, salt) * S * 0.05); L.lineTo(S, hz + 2); L.closePath(); L.fill(); }
        ink(L, 0.9); L.beginPath(); L.arc(S * 0.5, hz, 10, Math.PI, TAU); L.fill();
      }
      const a = fadeA(fc, 3, 2.5); ink(L, a); const tr = 0.12;
      const px = Math.min(...lines.map((l) => fitTracked(L, f, l, tr, S * 0.86, 62)));
      const y0 = band ? hz - S * 0.24 : S * 0.46;
      lines.forEach((l, i) => tracked(L, f, l, px, S / 2, y0 + i * px * 1.3, tr, 'center'));
      tracked(L, f, by, Math.max(18, px * 0.4), S / 2, y0 + lines.length * px * 1.3 + px * 0.2, 0.18, 'center');
    };
  };

  // a tiny word in the void, fading in and out (trailer caption)
  P.op_whisperWord = function (rng) {
    const t = this.pickShort(rng, 22).toUpperCase(); const f = Fonts.ending(pickArr(rng, ['quote', 'geo'])), tr = rand(rng, 0.12, 0.25);
    const y = S * pickArr(rng, [0.5, 0.5, 0.42, 0.6]);
    return (L, fc) => { ink(L, fadeA(fc, 2.5, 2)); const px = fitTracked(L, f, t, tr, S * 0.6, 46); tracked(L, f, t, px, S / 2, y, tr, 'center'); };
  };

})();

