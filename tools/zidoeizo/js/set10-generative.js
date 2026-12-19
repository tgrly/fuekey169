// Set 10 — classic generative / VJ-software looks (SEED 100000 and up only; SEED 0-99999 unchanged).
// oscilloscope Lissajous, strange attractor (Lorenz / Halvorsen / Aizawa), flow field, Truchet tiles, metaballs, Voronoi, instanced cube field.
// Two colours only (ink / knock on the layer), no text, no whole-screen shake.
(function () {
  'use strict';
  const { ink, knock, rand, hash } = RenderUtil.H;
  const S = RenderUtil.S;
  const P = Engine.prototype;
  const TAU = Math.PI * 2;
  const u = (a, b, c) => (hash(a | 0, b | 0, c | 0) % 10000) / 10000;
  const easeIO = (t) => (t < 0.5 ? 4 * t * t * t : 1 - Math.pow(-2 * t + 2, 3) / 2);
  const beatPos = (eng, fc) => { const b = Math.max(0, (fc.at - (eng.offset || 0)) / (eng.beatSec || 0.5)); return [Math.floor(b), b - Math.floor(b)]; };

  // ---------------- oscilloscope X-Y Lissajous figure with phosphor afterglow ----------------
  P.op_lissajous = function (rng) {
    const R = [[1, 2], [2, 3], [3, 4], [3, 5], [4, 5], [5, 6], [1, 3]][Math.floor(rng() * 7)], drift = rand(rng, 0.25, 0.5), grid = rng() < 0.7;
    return (L, fc) => {
      const [, ph] = beatPos(this, fc), amp = S * 0.4 * (0.86 + 0.14 * Math.pow(1 - ph, 3)), cx = S / 2, cy = S / 2;
      if (grid) { // scope graticule
        ink(L, 0.22); L.lineWidth = 1.5;
        for (let i = -5; i <= 5; i++) { L.beginPath(); L.moveTo(cx + i * S * 0.09, S * 0.05); L.lineTo(cx + i * S * 0.09, S * 0.95); L.stroke(); L.beginPath(); L.moveTo(S * 0.05, cy + i * S * 0.09); L.lineTo(S * 0.95, cy + i * S * 0.09); L.stroke(); }
        ink(L, 0.4); for (let i = -25; i <= 25; i++) { L.fillRect(cx + i * S * 0.018 - 1, cy - 5, 2, 10); L.fillRect(cx - 5, cy + i * S * 0.018 - 1, 10, 2); }
      }
      const trace = (d, w, al) => { ink(L, al); L.lineWidth = w; L.lineJoin = 'round'; L.beginPath(); for (let i = 0; i <= 720; i++) { const t = i / 720 * TAU; const x = cx + amp * Math.sin(R[0] * t + d), y = cy + amp * Math.sin(R[1] * t); i ? L.lineTo(x, y) : L.moveTo(x, y); } L.stroke(); };
      const d0 = fc.mt * drift;
      for (let k = 5; k >= 1; k--) trace(d0 - k * 0.05, 3, 0.1 + 0.05 * (5 - k)); // afterglow
      trace(d0, 18, 0.12); trace(d0, 4.5, 1); // glow + beam
    };
  };

  // ---------------- strange attractor (Lorenz / Halvorsen / Aizawa) turning in 3D, a bright head running along it ----------------
  P.op_attractor = function (rng) {
    const kind = Math.floor(rng() * 3), N = 16000, pts = new Float32Array(N * 3);
    let x = 0.1, y = 0, z = 0; if (kind === 1) { x = -1.48; y = -1.51; z = 2.04; }
    const fd = (x, y, z) => {
      if (kind === 0) return [10 * (y - x), x * (28 - z) - y, x * y - 8 / 3 * z];
      if (kind === 1) { const a = 1.4; return [-a * x - 4 * y - 4 * z - y * y, -a * y - 4 * z - 4 * x - z * z, -a * z - 4 * x - 4 * y - x * x]; }
      const a = 0.95, b = 0.7, c = 0.6, d = 3.5, e = 0.25, f = 0.1; return [(z - b) * x - d * y, d * x + (z - b) * y, c + a * z - z * z * z / 3 - (x * x + y * y) * (1 + e * z) + f * z * x * x * x]; // Aizawa
    };
    const step = (dt) => { // RK4
      const k1 = fd(x, y, z), k2 = fd(x + k1[0] * dt / 2, y + k1[1] * dt / 2, z + k1[2] * dt / 2), k3 = fd(x + k2[0] * dt / 2, y + k2[1] * dt / 2, z + k2[2] * dt / 2), k4 = fd(x + k3[0] * dt, y + k3[1] * dt, z + k3[2] * dt);
      x += (k1[0] + 2 * k2[0] + 2 * k3[0] + k4[0]) * dt / 6; y += (k1[1] + 2 * k2[1] + 2 * k3[1] + k4[1]) * dt / 6; z += (k1[2] + 2 * k2[2] + 2 * k3[2] + k4[2]) * dt / 6;
    };
    const dt = kind === 0 ? 0.008 : kind === 1 ? 0.006 : 0.012;
    for (let i = 0; i < 1500; i++) step(dt);
    let mn = [1e9, 1e9, 1e9], mx = [-1e9, -1e9, -1e9];
    for (let i = 0; i < N; i++) { step(dt); pts[i * 3] = x; pts[i * 3 + 1] = y; pts[i * 3 + 2] = z; for (let k = 0; k < 3; k++) { const v = pts[i * 3 + k]; if (v < mn[k]) mn[k] = v; if (v > mx[k]) mx[k] = v; } }
    const c = [0, 1, 2].map((k) => (mn[k] + mx[k]) / 2), sc = 2 / Math.max(mx[0] - mn[0], mx[1] - mn[1], mx[2] - mn[2]);
    for (let i = 0; i < N; i++) for (let k = 0; k < 3; k++) pts[i * 3 + k] = (pts[i * 3 + k] - c[k]) * sc;
    const tilt = rand(rng, 0.3, 0.7), spd = rand(rng, 0.25, 0.45);
    return (L, fc) => {
      const a = fc.mt * spd, ca = Math.cos(a), sa = Math.sin(a), ct = Math.cos(tilt), st = Math.sin(tilt), f = S * 1.2, D = 3.6;
      const pj = (i) => { const X = pts[i * 3], Y = kind !== 1 ? pts[i * 3 + 2] : pts[i * 3 + 1], Z = kind !== 1 ? pts[i * 3 + 1] : pts[i * 3 + 2]; const x1 = X * ca + Z * sa, z1 = -X * sa + Z * ca; const y2 = Y * ct - z1 * st, z2 = Y * st + z1 * ct + D; return [S / 2 + f * x1 / z2, S / 2 - f * y2 / z2, z2]; };
      L.lineWidth = 1.6; L.lineJoin = 'round';
      const CH = 140; // chunks with depth-dependent strength
      for (let s0 = 0; s0 < N - 1; s0 += CH) { const p0 = pj(s0); ink(L, Math.max(0.2, Math.min(0.85, 1.25 - (p0[2] - D) * 0.6 - 0.35))); L.beginPath(); L.moveTo(p0[0], p0[1]); for (let i = s0 + 1; i <= Math.min(N - 1, s0 + CH); i++) { const p = pj(i); L.lineTo(p[0], p[1]); } L.stroke(); }
      const head = Math.floor(fc.mt * 260) % N; ink(L); L.lineWidth = 5; L.lineCap = 'round'; L.beginPath();
      for (let k = 0; k < 160; k++) { const p = pj((head - k + N) % N); k ? L.lineTo(p[0], p[1]) : L.moveTo(p[0], p[1]); } L.stroke(); L.lineCap = 'butt';
      const hp = pj(head); L.beginPath(); L.arc(hp[0], hp[1], 11, 0, TAU); L.fill();
    };
  };

  // ---------------- flow field: streamlines through a smoothly changing vector field ----------------
  P.op_flowField = function (rng) {
    const salt = Math.floor(rng() * 1e5), k1 = rand(rng, 0.004, 0.007), k2 = rand(rng, 0.003, 0.006), sw = rand(rng, 1.2, 2.2), n = 17;
    const seeds = []; for (let j = 0; j < n; j++) for (let i = 0; i < n; i++) seeds.push([(i + 0.15 + 0.7 * u(i, j, salt)) * S / n, (j + 0.15 + 0.7 * u(j, i, salt + 1)) * S / n, u(i * 7, j, salt + 2)]);
    return (L, fc) => {
      const t = fc.mt * 0.35, [, ph] = beatPos(this, fc), len = 26 + 14 * Math.pow(1 - ph, 2);
      const ang = (x, y) => Math.sin(x * k1 + t) * sw + Math.cos(y * k2 - t * 0.7) * sw + Math.sin((x - y) * 0.0021 + t * 0.4) * 1.3;
      L.lineCap = 'round';
      for (const [sx, sy, w] of seeds) {
        let x = sx, y = sy; ink(L, 0.45 + 0.55 * w); L.lineWidth = 1.5 + w * 4; L.beginPath(); L.moveTo(x, y);
        for (let k = 0; k < len; k++) { const a = ang(x, y); x += Math.cos(a) * 9; y += Math.sin(a) * 9; L.lineTo(x, y); }
        L.stroke(); L.beginPath(); L.arc(x, y, 2.5 + w * 3, 0, TAU); L.fill();
      }
      L.lineCap = 'butt';
    };
  };

  // ---------------- Truchet tiles: quarter-circle tiles, some turn 90° on every beat ----------------
  P.op_truchet = function (rng) {
    const n = [6, 8, 10, 12][Math.floor(rng() * 4)], salt = Math.floor(rng() * 1e5), filled = rng() < 0.45;
    return (L, fc) => {
      const [b, ph] = beatPos(this, fc), c = S / n, e = easeIO(Math.min(1, ph * 2.2));
      for (let j = 0; j < n; j++) for (let i = 0; i < n; i++) {
        const o1 = u(b, i * 31 + j, salt) < 0.5 ? 0 : 1, o0 = b > 0 ? (u(b - 1, i * 31 + j, salt) < 0.5 ? 0 : 1) : o1;
        L.save(); L.translate((i + 0.5) * c, (j + 0.5) * c); L.rotate(o1 !== o0 ? o0 * Math.PI / 2 + e * Math.PI / 2 : o1 * Math.PI / 2);
        if (filled) { // Smith tile with alternating fill (checker parity keeps the pattern continuous)
          const par = (i + j) % 2; ink(L); if (par) { L.fillRect(-c / 2, -c / 2, c, c); knock(L); }
          L.beginPath(); L.moveTo(-c / 2, -c / 2); L.arc(-c / 2, -c / 2, c / 2, 0, Math.PI / 2); L.closePath(); L.fill();
          L.beginPath(); L.moveTo(c / 2, c / 2); L.arc(c / 2, c / 2, c / 2, Math.PI, Math.PI * 1.5); L.closePath(); L.fill();
        } else {
          ink(L); L.lineWidth = c * 0.17; L.lineCap = 'butt';
          L.beginPath(); L.arc(-c / 2, -c / 2, c / 2, 0, Math.PI / 2); L.stroke(); L.beginPath(); L.arc(c / 2, c / 2, c / 2, Math.PI, Math.PI * 1.5); L.stroke();
        }
        L.restore();
      }
    };
  };

  // ---------------- metaballs: blobs that merge and split (filled marching squares + an outer iso line) ----------------
  P.op_metaballs = function (rng) {
    const nb = 5 + Math.floor(rng() * 4), B = []; for (let i = 0; i < nb; i++) B.push({ ax: rand(rng, 0.18, 0.36), ay: rand(rng, 0.18, 0.36), fx: rand(rng, 0.4, 1.1), fy: rand(rng, 0.4, 1.1), p: rng() * TAU, r: rand(rng, 0.07, 0.13) });
    const G = 84, cs = S / G, F = new Float32Array((G + 1) * (G + 1)), rings = rng() < 0.7;
    return (L, fc) => {
      const [, ph] = beatPos(this, fc), pulse = 1 + 0.12 * Math.pow(1 - ph, 3), t = fc.mt * 0.6;
      const bs = B.map((b) => [S * (0.5 + b.ax * Math.sin(t * b.fx + b.p)), S * (0.5 + b.ay * Math.cos(t * b.fy + b.p * 1.3)), Math.pow(b.r * S * pulse, 2)]);
      for (let j = 0; j <= G; j++) for (let i = 0; i <= G; i++) { const x = i * cs, y = j * cs; let v = 0; for (const [bx, by, r2] of bs) { const dx = x - bx, dy = y - by; v += r2 / (dx * dx + dy * dy + 1); } F[j * (G + 1) + i] = v; }
      const cell = (th, fill) => {
        L.beginPath();
        for (let j = 0; j < G; j++) for (let i = 0, run = -1; i <= G; i++) {
          const v = i < G ? [F[j * (G + 1) + i], F[j * (G + 1) + i + 1], F[(j + 1) * (G + 1) + i + 1], F[(j + 1) * (G + 1) + i]] : [0, 0, 0, 0];
          const ins = v.map((a) => a >= th); const k = ins.filter(Boolean).length;
          if (k === 4) { if (run < 0) run = i; continue; } // whole cells inside: merged into one rectangle per run
          if (run >= 0) { if (fill) L.rect(run * cs - 0.5, j * cs - 0.5, (i - run) * cs + 1, cs + 1); run = -1; }
          if (k === 0 || i === G) continue;
          const cx = [i * cs, (i + 1) * cs, (i + 1) * cs, i * cs], cy = [j * cs, j * cs, (j + 1) * cs, (j + 1) * cs], pts = [];
          for (let q = 0; q < 4; q++) { const r = (q + 1) % 4; if (ins[q] && fill) pts.push([cx[q], cy[q]]); if (ins[q] !== ins[r]) { const tt = (th - v[q]) / (v[r] - v[q]); pts.push([cx[q] + (cx[r] - cx[q]) * tt, cy[q] + (cy[r] - cy[q]) * tt]); } }
          if (fill) { if (pts.length >= 3) { L.moveTo(pts[0][0], pts[0][1]); for (let m = 1; m < pts.length; m++) L.lineTo(pts[m][0], pts[m][1]); L.closePath(); } }
          else for (let m = 0; m + 1 < pts.length; m += 2) { L.moveTo(pts[m][0], pts[m][1]); L.lineTo(pts[m + 1][0], pts[m + 1][1]); }
        }
        if (fill) L.fill(); else L.stroke();
      };
      if (rings) { ink(L, 0.55); L.lineWidth = 3; cell(0.45, false); ink(L, 0.3); L.lineWidth = 2; cell(0.25, false); }
      ink(L); L.lineWidth = 1; cell(1, true);
    };
  };

  // ---------------- Voronoi cells around moving seeds (outlines, some cells filled) ----------------
  P.op_voronoi = function (rng) {
    const n = 14 + Math.floor(rng() * 14), salt = Math.floor(rng() * 1e5), Sd = [];
    for (let i = 0; i < n; i++) Sd.push({ x: rng(), y: rng(), a: rng() * TAU, r: rand(rng, 0.03, 0.09), w: rand(rng, 0.3, 0.9) * (rng() < 0.5 ? 1 : -1) });
    const clip = (poly, nx, ny, d) => { const out = []; for (let i = 0; i < poly.length; i++) { const p = poly[i], q = poly[(i + 1) % poly.length], sp = p[0] * nx + p[1] * ny - d, sq = q[0] * nx + q[1] * ny - d; if (sp <= 0) out.push(p); if ((sp <= 0) !== (sq <= 0)) { const t = sp / (sp - sq); out.push([p[0] + (q[0] - p[0]) * t, p[1] + (q[1] - p[1]) * t]); } } return out; };
    return (L, fc) => {
      const [b] = beatPos(this, fc), t = fc.mt;
      const pts = Sd.map((s) => [S * (s.x + s.r * Math.cos(t * s.w + s.a)), S * (s.y + s.r * Math.sin(t * s.w * 1.3 + s.a))]);
      for (let i = 0; i < n; i++) {
        let pl = [[-4, -4], [S + 4, -4], [S + 4, S + 4], [-4, S + 4]]; const [px, py] = pts[i];
        for (let j = 0; j < n && pl.length; j++) { if (j === i) continue; const [qx, qy] = pts[j], nx = qx - px, ny = qy - py, d = (nx * (qx + px) + ny * (qy + py)) / 2; pl = clip(pl, nx, ny, d); }
        if (pl.length < 3) continue;
        const fill = u(b, i, salt) < 0.22;
        L.beginPath(); L.moveTo(pl[0][0], pl[0][1]); for (let k = 1; k < pl.length; k++) L.lineTo(pl[k][0], pl[k][1]); L.closePath();
        if (fill) { ink(L, 0.9); L.fill(); }
        ink(L); L.lineWidth = 5; L.lineJoin = 'round'; L.stroke();
        if (fill) knock(L); else ink(L); L.beginPath(); L.arc(px, py, 7, 0, TAU); L.fill();
      }
    };
  };

  // ---------------- instanced cube field: an isometric grid of boxes whose heights ripple out from the centre ----------------
  P.op_cubeField = function (rng) {
    const n = 9 + Math.floor(rng() * 4), mode = Math.floor(rng() * 3), salt = Math.floor(rng() * 1e5);
    return (L, fc) => {
      const [, ph] = beatPos(this, fc), kick = 1 + 0.35 * Math.pow(1 - ph, 3), t = fc.mt * 2.4;
      const cw = S * 0.62 / n, iso = (gx, gy, h) => [S / 2 + (gx - gy) * cw * 0.866, S * 0.42 + (gx + gy) * cw * 0.5 - h - (n - 1) * cw * 0.5 + S * 0.1];
      for (let s = 0; s <= 2 * (n - 1); s++) for (let gx = Math.max(0, s - n + 1); gx <= Math.min(n - 1, s); gx++) { // back to front
        const gy = s - gx, dx = gx - (n - 1) / 2, dy = gy - (n - 1) / 2, d = Math.hypot(dx, dy);
        const wv = mode === 0 ? Math.sin(d * 0.9 - t) : mode === 1 ? Math.sin(dx * 0.7 + t) * Math.cos(dy * 0.7 - t * 0.8) : Math.sin((dx + dy) * 0.6 - t);
        const h = cw * (0.35 + (1.6 + 0.9 * u(gx, gy, salt)) * (0.5 + 0.5 * wv) * kick);
        const top = [iso(gx, gy, h), iso(gx + 1, gy, h), iso(gx + 1, gy + 1, h), iso(gx, gy + 1, h)];
        const b1 = iso(gx + 1, gy + 1, 0), bl = iso(gx, gy + 1, 0), br = iso(gx + 1, gy, 0);
        const left = [top[3], top[2], b1, bl], right = [top[2], top[1], br, b1];
        const fillP = (p, al) => { knock(L); L.beginPath(); L.moveTo(p[0][0], p[0][1]); for (let k = 1; k < p.length; k++) L.lineTo(p[k][0], p[k][1]); L.closePath(); L.fill(); if (al > 0) { ink(L, al); L.fill(); } ink(L); L.lineWidth = 2; L.stroke(); };
        fillP(left, 0.62); fillP(right, 0.88); fillP(top, 0);
      }
    };
  };

  // only picked when SEED >= 100000 (same gate as set 9)
  Engine.SET9.push(['lissajous', 6], ['attractor', 6], ['flowField', 6], ['truchet', 6], ['metaballs', 6], ['voronoi', 6], ['cubeField', 6]);
  for (const k of ['lissajous', 'attractor', 'flowField', 'truchet', 'metaballs', 'voronoi', 'cubeField']) Engine.NOTEXT.add(k);
  for (const k of ['lissajous', 'attractor', 'cubeField']) Engine.CENTER_MOTIF.add(k);
})();

