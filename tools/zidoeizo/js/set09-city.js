// Set 9 — city scenes (added for SEED 100000 and up; SEED 0-99999 keep the earlier set unchanged).
// subway passing the platform, one flickering street lamp seen from below, top-down city turning clockwise,
// desktop folder being dragged in a circle (names from the song info), 3D station exit sign (arrows + digits only),
// riding an up escalator (first-person) between empty down escalators.
// Two colours only (ink / knock on the layer). No people. Letters only on the desktop (song info); the exit sign uses digits and arrows only.
(function () {
  'use strict';
  const { ink, knock, rand, pickArr, hash, fontStr, fit } = RenderUtil.H;
  const S = RenderUtil.S;
  const P = Engine.prototype;
  const TAU = Math.PI * 2;
  const clamp01 = (v) => Math.max(0, Math.min(1, v));
  const easeIO = (t) => (t < 0.5 ? 4 * t * t * t : 1 - Math.pow(-2 * t + 2, 3) / 2);
  const u = (a, b, c) => (hash(a | 0, b | 0, c | 0) % 10000) / 10000;
  const poly = (L, p) => { L.beginPath(); L.moveTo(p[0][0], p[0][1]); for (let i = 1; i < p.length; i++) L.lineTo(p[i][0], p[i][1]); L.closePath(); };
  const rrect = (L, x, y, w, h, r) => { r = Math.min(r, w / 2, h / 2); L.beginPath(); L.moveTo(x + r, y); L.arcTo(x + w, y, x + w, y + h, r); L.arcTo(x + w, y + h, x, y + h, r); L.arcTo(x, y + h, x, y, r); L.arcTo(x, y, x + w, y, r); L.closePath(); };
  const lerp = (a, b, t) => a + (b - a) * t;
  const lp = (p, q, t) => [lerp(p[0], q[0], t), lerp(p[1], q[1], t)];
  // flicker: on/off per light, from the song time (deterministic for export), ~14 changes per second
  const flick = (fc, i, salt, rate, pOff) => u(Math.floor(fc.at * (rate || 14)), i, salt) >= (pOff == null ? 0.35 : pOff);
  // simple perspective camera (y up). yaw / pitch in radians, f = focal length in px
  function cam(x, y, z, yaw, pitch, f) {
    const cy = Math.cos(yaw), sy = Math.sin(yaw), cp = Math.cos(pitch), sp = Math.sin(pitch);
    return (p) => {
      let X = p[0] - x, Y = p[1] - y, Z = p[2] - z;
      const x1 = X * cy - Z * sy, z1 = X * sy + Z * cy;
      const y2 = Y * cp - z1 * sp, z2 = Y * sp + z1 * cp;
      const zz = Math.max(0.05, z2);
      return [S / 2 + f * x1 / zz, S / 2 - f * y2 / zz, zz];
    };
  }

  // private buffers for the subway (separate from the shared scratch used by the video page)
  const SB = {};
  const sbuf = (k, w, h) => { let c = SB[k]; if (!c || c.width !== w || c.height !== h) c = SB[k] = RenderUtil.H.mkCanvas(w, h); const x = c.getContext('2d'); x.setTransform(1, 0, 0, 1, 0, 0); x.globalAlpha = 1; x.globalCompositeOperation = 'source-over'; x.imageSmoothingEnabled = true; x.imageSmoothingQuality = 'low'; x.clearRect(0, 0, w, h); return x; };

  // ---------------- subway passing the platform (right -> left): stainless cars, lit interiors, dark tunnel behind ----------------
  P.op_subway = function (rng) {
    // camera / station geometry (shared by the train and the platform so the perspective matches)
    const FJ = S * 0.9, EYE = 1.6, CY = 3.0, ZE = 4.2, ZT = 4.45, PX = (rng(), 0); // pillar removed (v93)
    const PJ = (x, y, z) => [S / 2 + FJ * x / z, S / 2 - FJ * (y - EYE) / z];
    const top = PJ(0, 3.25, ZT)[1], bot = PJ(0, -0.25, ZT)[1], H = bot - top, carL = H * 4.3, gap = S * 0.035, speed = rand(rng, 1.6, 2.3), stripe = rand(rng, 0.56, 0.62), doors = 4;
    // glass with the lit interior seen through it: hand rail + straps, opposite windows (dark tunnel), seat backs, a door pole
    const glass = (L, x, y, w, h, pole) => {
      L.save(); rrect(L, x, y, w, h, Math.min(w, h) * 0.12); L.clip();
      knock(L); L.fillRect(x, y, w, h);
      ink(L, 0.86); L.fillRect(x, y + h * 0.2, w, h * 0.42); // opposite windows
      knock(L); for (let k = 1; k < 3; k++) L.fillRect(x + w * k / 3 - 3, y + h * 0.2, 6, h * 0.42); // their pillars
      ink(L); L.fillRect(x, y + h * 0.08, w, 3); // hand rail
      for (let k = 0; k < 5; k++) { const sx = x + w * (k + 0.5) / 5; L.fillRect(sx - 1, y + h * 0.08, 2, h * 0.12); L.lineWidth = 2.5; L.beginPath(); L.arc(sx, y + h * 0.25, h * 0.045, 0, TAU); L.stroke(); }
      ink(L, 0.55); L.fillRect(x, y + h * 0.84, w, h * 0.16); ink(L, 0.75); L.fillRect(x, y + h * 0.84, w, 3); // seat backs
      if (pole) { ink(L); L.fillRect(x + w * pole - 3, y, 6, h); }
      ink(L, 0.13); poly(L, [[x + w * 0.1, y], [x + w * 0.32, y], [x + w * 0.02, y + h], [x - w * 0.2, y + h]]); L.fill(); // reflection
      ink(L, 0.08); poly(L, [[x + w * 0.42, y], [x + w * 0.5, y], [x + w * 0.2, y + h], [x + w * 0.12, y + h]]); L.fill();
      L.restore();
      ink(L); L.lineWidth = 4; rrect(L, x, y, w, h, Math.min(w, h) * 0.12); L.stroke();
    };
    const scene = (L, fc) => {
      const per = carL + gap, off = ((fc.mt * S * speed) % per + per) % per;
      // tunnel wall behind the train: dark, cable trays and small wall lamps
      ink(L, 0.9); L.fillRect(0, 0, S, S);
      knock(L, 0.35); L.fillRect(0, PJ(0, 3.4, 7)[1], S, 3); L.fillRect(0, PJ(0, 2.6, 7)[1], S, 2); // cable trays on the far wall (seen in the gaps)
      for (let c = -1; c < 3; c++) {
        const x0 = c * per - off + S * 0.3, x1 = x0 + carL; if (x1 < -gap || x0 > S) continue;
        const rt = top + H * 0.035; // roof line
        // gangway bellows to the next car
        ink(L); L.fillRect(x1 - 4, top + H * 0.12, gap + 8, H * 0.7); knock(L, 0.4); for (let g = 1; g < 5; g++) L.fillRect(x1 + gap * g / 5 - 1, top + H * 0.13, 2, H * 0.68);
        // body: light stainless, rounded ends
        knock(L); rrect(L, x0, rt, carL, bot - rt, S * 0.03); L.fill();
        ink(L, 0.34); rrect(L, x0, rt, carL, bot - rt, S * 0.03); L.fill();
        // roof: curved top edge + air-conditioning units
        ink(L, 0.3); L.fillRect(x0 + 8, rt + 2, carL - 16, H * 0.03);
        for (const a of [0.24, 0.76]) { const ax = x0 + carL * a - carL * 0.08; ink(L, 0.8); rrect(L, ax, top - H * 0.02, carL * 0.16, H * 0.06, 6); L.fill(); knock(L, 0.5); for (let g = 1; g < 9; g++) L.fillRect(ax + carL * 0.16 * g / 9 - 1, top - H * 0.01, 2, H * 0.04); }
        // corrugated lower panels + letterboard ribs
        ink(L, 0.22); L.lineWidth = 1.5;
        for (let x = x0 + 14; x < x1 - 14; x += 10) { L.beginPath(); L.moveTo(x, top + H * 0.6); L.lineTo(x, bot - H * 0.09); L.stroke(); }
        for (let k = 0; k < 3; k++) L.fillRect(x0 + 10, top + H * (0.08 + k * 0.025), carL - 20, 1.5);
        // colour stripe (two bands)
        ink(L); L.fillRect(x0 + 2, top + H * stripe, carL - 4, H * 0.05); L.fillRect(x0 + 2, top + H * (stripe + 0.065), carL - 4, H * 0.014);
        // doors (double leaf) and windows between them
        const dw = carL * 0.085, dy0 = top + H * 0.15, dy1 = bot - H * 0.075, slot = carL / doors;
        for (let d = 0; d < doors; d++) {
          const dx = x0 + slot * (d + 0.5) - dw / 2;
          knock(L); L.fillRect(dx, dy0, dw, dy1 - dy0); ink(L, 0.4); L.fillRect(dx, dy0, dw, dy1 - dy0);
          ink(L); L.lineWidth = 4; L.strokeRect(dx, dy0, dw, dy1 - dy0); L.fillRect(dx + dw / 2 - 2, dy0, 4, dy1 - dy0);
          glass(L, dx + dw * 0.1, dy0 + H * 0.05, dw * 0.32, H * 0.36, 0); glass(L, dx + dw * 0.58, dy0 + H * 0.05, dw * 0.32, H * 0.36, 0);
          ink(L); L.fillRect(dx + dw * 0.4, top + H * 0.105, dw * 0.2, H * 0.022); // door lamp
          ink(L, 0.5); L.fillRect(dx - 6, dy0, 3, dy1 - dy0); L.fillRect(dx + dw + 3, dy0, 3, dy1 - dy0); // door pockets
          // windows to the right of this door (two panes), end windows before the first door
          const wx0 = dx + dw + carL * 0.025, wx1 = (d < doors - 1 ? x0 + slot * (d + 1.5) - dw / 2 : x1) - carL * 0.025, ww = (wx1 - wx0 - carL * 0.012) / 2;
          if (d < doors - 1) { glass(L, wx0, top + H * 0.2, ww, H * 0.33, 0.9); glass(L, wx0 + ww + carL * 0.012, top + H * 0.2, ww, H * 0.33, 0); }
          else glass(L, wx0, top + H * 0.2, wx1 - wx0, H * 0.33, 0);
          if (d === 0) { const ex0 = x0 + carL * 0.025, ex1 = dx - carL * 0.025; glass(L, ex0, top + H * 0.2, ex1 - ex0, H * 0.33, 0); }
        }
        // underframe shadow + body outline
        ink(L, 0.75); L.fillRect(x0 + 6, bot - H * 0.06, carL - 12, H * 0.06);
        ink(L); L.lineWidth = 3; rrect(L, x0, rt, carL, bot - rt, S * 0.03); L.stroke();
      }
    };
    const front = (L) => {
      // the station in perspective: camera on the platform facing the track (vanishing point = screen centre)
      const pq = (pts) => { poly(L, pts.map(([x, y, z]) => PJ(x, y, z))); };
      const seg = (p, q) => { const a = PJ(...p), b = PJ(...q); L.beginPath(); L.moveTo(a[0], a[1]); L.lineTo(b[0], b[1]); L.stroke(); };
      const XL = 9; // half width (beyond the screen edges)
      // ceiling over the platform (Y = CY, from the camera to the platform edge) + fascia
      ink(L, 0.9); pq([[-XL, CY, 1.2], [XL, CY, 1.2], [XL, CY, ZE], [-XL, CY, ZE]]); L.fill();
      knock(L, 0.14); L.lineWidth = 1.5; for (let z = 2.6; z < ZE; z += 0.5) seg([-XL, CY, z], [XL, CY, z]); for (let x = -8.4; x <= 8.4; x += 1.2) seg([x, CY, 1.2], [x, CY, ZE]);
      for (const [z0, z1] of [[2.75, 2.9], [3.45, 3.58]]) for (let x = -8.5; x < 8.5; x += 1.7) { knock(L); pq([[x, CY - 0.01, z0], [x + 1.2, CY - 0.01, z0], [x + 1.2, CY - 0.01, z1], [x, CY - 0.01, z1]]); L.fill(); } // fluorescent fixtures
      ink(L); pq([[-XL, CY, ZE], [XL, CY, ZE], [XL, CY - 0.1, ZE], [-XL, CY - 0.1, ZE]]); L.fill();
      // platform floor (Y = 0) from the edge towards the camera
      knock(L); pq([[-XL, 0, ZE], [XL, 0, ZE], [XL, 0, 1.0], [-XL, 0, 1.0]]); L.fill();
      ink(L); pq([[-XL, 0, ZE], [XL, 0, ZE], [XL, -0.12, ZE], [-XL, -0.12, ZE]]); L.fill(); // edge face
      ink(L, 0.35); pq([[-XL, 0, ZE - 0.02], [XL, 0, ZE - 0.02], [XL, 0, ZE - 0.12], [-XL, 0, ZE - 0.12]]); L.fill(); // edge marking
      ink(L, 0.85); pq([[-XL, 0, 3.95], [XL, 0, 3.95], [XL, 0, 3.65], [-XL, 0, 3.65]]); L.fill(); // tactile strip
      knock(L); for (let z = 3.9; z > 3.66; z -= 0.08) for (let x = -6; x <= 6; x += 0.1) { const c = PJ(x, 0, z); const rx = FJ * 0.022 / z, ry = rx * EYE / z; if (c[0] < -10 || c[0] > S + 10) continue; L.beginPath(); L.ellipse(c[0], c[1], rx, ry, 0, 0, TAU); L.fill(); }
      ink(L, 0.3); L.lineWidth = 1.5; for (let z = 3.3; z > 1.2; z -= 0.45) seg([-XL, 0, z], [XL, 0, z]); for (let x = -8.4; x <= 8.4; x += 0.6) seg([x, 0, 3.6], [x, 0, 1.0]); // tile seams
      // soft reflections of the ceiling lights on the polished floor
      for (const zr of [2.0, 1.55]) { const y = PJ(0, 0, zr)[1], g = L.createLinearGradient(0, y - S * 0.03, 0, y + S * 0.03); g.addColorStop(0, 'rgba(0,0,0,0)'); g.addColorStop(0.5, 'rgba(0,0,0,0.07)'); g.addColorStop(1, 'rgba(0,0,0,0)'); ink(L); L.fillStyle = g; L.fillRect(0, y - S * 0.03, S, S * 0.06); }
    };
    // long-exposure look: the moving train is smeared sideways (horizontal blur) with a faint sharp ghost,
    // the platform stays sharp, then the bright parts bloom into the dark (overexposure)
    return (L, fc) => {
      const A = sbuf('sw', S, S); scene(A, fc);
      let cur = A.canvas, w = S; for (let i = 0; i < 6; i++) { const nw = Math.max(8, w >> 1), x = sbuf('sh' + i, nw, S); x.drawImage(cur, 0, 0, w, S, 0, 0, nw, S); cur = x.canvas; w = nw; }
      ink(L); L.imageSmoothingEnabled = true; L.drawImage(cur, 0, 0, w, S, 0, 0, S, S);
      ink(L, 0.1); L.drawImage(A.canvas, 0, 0);
      // bloom of the moving train only (v92: the platform / ceiling / pillar stay sharp, only a faint glow of the lights)
      const bloom = (drawMap, passes) => {
        const n0 = S >> 3, M0 = sbuf('sm0', n0, n0); drawMap(M0); M0.globalAlpha = 1; M0.globalCompositeOperation = 'source-over';
        let c2 = M0.canvas, w2 = n0; const lv = [null, null, [c2, n0]];
        for (let i = 3; i < 6; i++) { const nw = Math.max(4, w2 >> 1), x = sbuf('sb' + i, nw, nw); x.drawImage(c2, 0, 0, w2, w2, 0, 0, nw, nw); c2 = x.canvas; w2 = nw; lv.push([c2, nw]); }
        for (const [k, al] of passes) {
          const [src, n] = lv[k], m = sbuf('sm' + k, n, n); m.fillStyle = '#000'; m.fillRect(0, 0, n, n); m.globalCompositeOperation = 'destination-out'; m.drawImage(src, 0, 0); m.globalCompositeOperation = 'source-over';
          knock(L, al); L.imageSmoothingEnabled = true; L.drawImage(m.canvas, 0, 0, n, n, 0, 0, S, S);
        }
      };
      bloom((M0) => M0.drawImage(cur, 0, 0, w, S, 0, 0, S >> 3, S >> 3), [[2, 0.55], [4, 0.55]]);
      front(L);
      bloom((M0) => { M0.save(); M0.scale((S >> 3) / S, (S >> 3) / S); front(M0); M0.restore(); }, [[2, 0.14]]);
    };
  };

  // ---------------- one street lamp at night seen from just below (first-person, looking up), close-up, realistic, flickering ----------------
  // dark night sky, the light itself = the bright colour (knocked out of the dark): bloom, lit wires / branches as silhouettes,
  // tapered pole with rim light, LED module in the lens, bracket and bolts. Brightness levels: steady / buzzing / failing.
  P.op_streetLamps = function (rng) {
    const salt = Math.floor(rng() * 1e5), side = rng() < 0.5 ? 1 : -1, kind = rng() < 0.65 ? 0 : 1, F = S * 2.1, twigs = (rng(), false); // branches removed (v85)
    const hull = (Q) => { const p = Q.slice().sort((a, b) => a[0] - b[0] || a[1] - b[1]); const cr = (o, a, b) => (a[0] - o[0]) * (b[1] - o[1]) - (a[1] - o[1]) * (b[0] - o[0]); const lo = [], up = []; for (const q of p) { while (lo.length >= 2 && cr(lo[lo.length - 2], lo[lo.length - 1], q) <= 0) lo.pop(); lo.push(q); } for (let i = p.length - 1; i >= 0; i--) { const q = p[i]; while (up.length >= 2 && cr(up[up.length - 2], up[up.length - 1], q) <= 0) up.pop(); up.push(q); } up.pop(); lo.pop(); return lo.concat(up); };
    const px = side * 0.95, pz = 3.6, Hp = 5.3, hx = side * -0.2, hz = 3.0, Hh = 5.42;
    const ax = (hx - px) / Math.hypot(hx - px, hz - pz), az = (hz - pz) / Math.hypot(hx - px, hz - pz), bx = -az, bz = ax;
    // tree branches (screen space, from the corner opposite the pole): fixed per scene
    const BR = [];
    if (twigs) { const grow = (x, y, a, len, w, d) => { const x2 = x + Math.cos(a) * len, y2 = y + Math.sin(a) * len; BR.push([x, y, x2, y2, w]); if (d <= 0) return; const n = 2 + (rng() < 0.4 ? 1 : 0); for (let i = 0; i < n; i++) grow(x2, y2, a + (rng() - 0.5) * 1.1, len * (0.55 + rng() * 0.2), w * 0.62, d - 1); };
      const sx0 = side > 0 ? -20 : S + 20; grow(sx0, S * (0.05 + rng() * 0.25), side > 0 ? 0.25 + rng() * 0.3 : Math.PI - 0.25 - rng() * 0.3, S * 0.26, 22, 4); }
    return (L, fc) => {
      const pr = cam(0, 1.6, 0, Math.sin(fc.mt * 0.21) * 0.05, 0.86 + Math.sin(fc.mt * 0.17) * 0.03, F);
      const W = (a, b, y) => pr([hx + ax * a + bx * b, y, hz + az * a + bz * b]);
      // brightness: steady stretches, fast buzzing, slow failing (per ~1.1 s)
      const mode = u(Math.floor(fc.at * 0.9), 7, salt);
      let I = 1;
      if (mode >= 0.42 && mode < 0.8) { const r = u(Math.floor(fc.at * 15), 1, salt); I = r < 0.38 ? 0 : r < 0.6 ? 0.4 : 1; }
      else if (mode >= 0.8) { const r = u(Math.floor(fc.at * 5), 2, salt); I = r < 0.3 ? 0 : r < 0.55 ? 0.25 : 0.85; }
      const lc = W(0.06, 0, Hh - 0.07);
      const glow = (r, stops) => { const g = L.createRadialGradient(lc[0], lc[1], 0, lc[0], lc[1], r); for (const [o, a] of stops) g.addColorStop(o, 'rgba(0,0,0,' + Math.max(0, Math.min(1, a)).toFixed(3) + ')'); knock(L); L.fillStyle = g; L.fillRect(0, 0, S, S); };
      // night sky (dark), slightly lighter low in the view, faint clouds
      ink(L, 0.93); L.fillRect(0, 0, S, S);
      { const g = L.createLinearGradient(0, S * 0.55, 0, S); g.addColorStop(0, 'rgba(0,0,0,0)'); g.addColorStop(1, 'rgba(0,0,0,0.12)'); knock(L); L.fillStyle = g; L.fillRect(0, 0, S, S); }
      for (let i = 0; i < 4; i++) { const cx = S * u(i, 21, salt), cy = S * (0.1 + 0.5 * u(i, 22, salt)), rr = S * (0.25 + 0.2 * u(i, 23, salt)); const g = L.createRadialGradient(cx, cy, 0, cx, cy, rr); g.addColorStop(0, 'rgba(0,0,0,0.07)'); g.addColorStop(1, 'rgba(0,0,0,0)'); knock(L); L.fillStyle = g; L.save(); L.translate(cx, cy); L.scale(1.8, 0.6); L.translate(-cx, -cy); L.fillRect(cx - rr, cy - rr, rr * 2, rr * 2); L.restore(); }
      // the light spilling into the air (wide soft glow)
      if (I > 0) glow(S * 0.75, [[0, 0.9 * I], [0.12, 0.62 * I], [0.35, 0.26 * I], [0.7, 0.07 * I], [1, 0]]);
      // overhead wires and branches: dark silhouettes, a thin lit edge near the lamp
      ink(L); L.lineWidth = 3;
      for (const [y0, z0, z1] of [[8.4, 4.4, 5.6], [8.9, 5.4, 3.9], [9.6, 6.5, 7.2]]) { L.beginPath(); for (let i = 0; i <= 40; i++) { const t = i / 40, x = -8 + 16 * t, y = y0 - 0.5 * 4 * t * (1 - t), z = lerp(z0, z1, t), p = pr([x, y, z]); i ? L.lineTo(p[0], p[1]) : L.moveTo(p[0], p[1]); } L.stroke(); }
      if (BR.length) { ink(L); L.lineCap = 'round'; for (const [x1, y1, x2, y2, w] of BR) { L.lineWidth = Math.max(1.5, w); L.beginPath(); L.moveTo(x1, y1); L.lineTo(x2, y2); L.stroke(); }
        if (I > 0) { knock(L, 0.35 * I); for (const [x1, y1, x2, y2, w] of BR) { const d = Math.hypot((x1 + x2) / 2 - lc[0], (y1 + y2) / 2 - lc[1]); if (d > S * 0.55 || w < 3) continue; const nx = (lc[0] - (x1 + x2) / 2) / d, ny = (lc[1] - (y1 + y2) / 2) / d; L.lineWidth = Math.max(1, w * 0.18); L.beginPath(); L.moveTo(x1 + nx * w * 0.35, y1 + ny * w * 0.35); L.lineTo(x2 + nx * w * 0.35, y2 + ny * w * 0.35); L.stroke(); } }
        L.lineCap = 'butt'; }
      // pole + curved arm as a tapered tube
      const tube = (pts, r0, r1, sh) => {
        const pp = pts.map((p, i) => { const r = lerp(r0, r1, i / (pts.length - 1)); const q = pr([p[0] + (sh || 0), p[1], p[2]]); return [q[0], q[1], r * F / q[2]]; });
        const A = [], B = [];
        for (let i = 0; i < pp.length; i++) { const a = pp[Math.max(0, i - 1)], b = pp[Math.min(pp.length - 1, i + 1)]; let dx = b[0] - a[0], dy = b[1] - a[1]; const l = Math.hypot(dx, dy) || 1; dx /= l; dy /= l; A.push([pp[i][0] - dy * pp[i][2], pp[i][1] + dx * pp[i][2]]); B.push([pp[i][0] + dy * pp[i][2], pp[i][1] - dx * pp[i][2]]); }
        poly(L, A.concat(B.reverse())); L.fill();
      };
      const axis = []; for (let i = 0; i <= 24; i++) axis.push([px, (Hp - 0.6) * i / 24, pz]);
      for (let i = 1; i <= 16; i++) { const t = i / 16, q0 = [px, Hp - 0.6, pz], q1 = [px, Hp + 0.12, pz], q2 = [hx - ax * 0.45, Hh + 0.1, hz - az * 0.45]; const m = (k) => (1 - t) * (1 - t) * q0[k] + 2 * t * (1 - t) * q1[k] + t * t * q2[k]; axis.push([m(0), m(1), m(2)]); }
      ink(L); tube(axis, 0.13, 0.05);
      if (I > 0) { // rim light along the side facing the lamp, fading down the pole
        const pts = axis.map((p) => pr([p[0] - side * 0.075 * (1 - Math.min(1, Math.max(0, (p[1] - Hp + 0.6) / 0.7))), p[1] + (p[1] > Hp - 0.6 ? 0.06 : 0), p[2] - 0.03]));
        L.lineCap = 'butt'; L.lineJoin = 'round';
        for (let i = 10; i < pts.length - 1; i++) { const t = (i - 10) / (pts.length - 11), w = Math.max(1.5, 0.028 * F / pts[i][2]); knock(L, I * (0.06 + 0.5 * t * t)); L.lineWidth = w; L.beginPath(); L.moveTo(pts[i][0], pts[i][1]); L.lineTo(pts[i + 1][0], pts[i + 1][1]); L.stroke(); }
        L.lineCap = 'butt';
      }
      // lamp head
      let shell, under, lens, rim, dots = [];
      if (kind === 0) { // long LED "cobra" head
        shell = []; under = [];
        for (const [a, b] of [[-0.52, -0.2], [0.55, -0.2], [0.55, 0.2], [-0.52, 0.2]]) { under.push(W(a, b, Hh - 0.07)); shell.push(W(a * 0.9, b * 0.7, Hh + 0.14)); }
        rim = [W(-0.36, -0.17, Hh - 0.072), W(0.5, -0.17, Hh - 0.072), W(0.5, 0.17, Hh - 0.072), W(-0.36, 0.17, Hh - 0.072)];
        lens = [W(-0.3, -0.14, Hh - 0.075), W(0.45, -0.14, Hh - 0.075), W(0.45, 0.14, Hh - 0.075), W(-0.3, 0.14, Hh - 0.075)];
        for (let i = 0; i < 9; i++) for (let j = 0; j < 4; j++) dots.push([-0.26 + i * 0.087, -0.105 + j * 0.07]);
      } else { // round disc head
        shell = []; under = []; lens = []; rim = [];
        for (let i = 0; i < 32; i++) { const t = i / 32 * TAU, c = Math.cos(t), s = Math.sin(t); under.push(W(c * 0.46, s * 0.46, Hh - 0.06)); shell.push(W(c * 0.3, s * 0.3, Hh + 0.16)); rim.push(W(c * 0.4, s * 0.4, Hh - 0.063)); lens.push(W(c * 0.35, s * 0.35, Hh - 0.065)); }
        for (let r = 0; r < 4; r++) for (let i = 0; i < Math.max(1, r * 7); i++) { const t = i / Math.max(1, r * 7) * TAU + r * 0.3; dots.push([Math.cos(t) * r * 0.08, Math.sin(t) * r * 0.08]); }
      }
      const sil = hull(shell.concat(under));
      ink(L); poly(L, sil); L.fill();
      knock(L, 0.1 + 0.25 * I); L.lineWidth = 3; L.lineJoin = 'round'; poly(L, under); L.stroke(); // underside edge catching the light
      ink(L); poly(L, rim); L.fill();
      knock(L, 0.1 + 0.72 * I); poly(L, lens); L.fill(); // diffuser
      ink(L, 0.25 * (1 - 0.6 * I)); for (const [a, b] of dots) { const p = W(a, b, Hh - 0.077); L.beginPath(); L.arc(p[0], p[1], 0.03 * F / p[2], 0, TAU); L.fill(); } // reflector cups
      knock(L, 0.08 + 0.92 * I); for (const [a, b] of dots) { const p = W(a, b, Hh - 0.078); L.beginPath(); L.arc(p[0], p[1], 0.014 * F / p[2], 0, TAU); L.fill(); } // LED chips
      ink(L); L.lineWidth = 3; poly(L, lens); L.stroke(); L.lineJoin = 'miter';
      // bloom: the brightest part bleeds over the housing edge
      if (I > 0) glow(S * 0.22, [[0, 0.75 * I], [0.35, 0.4 * I], [1, 0]]);
    };
  };

  // ---------------- city seen from above (realistic), turning clockwise ----------------
  // asphalt roads with lane dashes and crosswalks, sidewalks, cars driving, parking lots, cast shadows,
  // buildings in perspective from above (walls with floors / window columns, shaded by a fixed sun), parapets and rooftop stair housings
  P.op_cityTop = function (rng) {
    const N = 9, cell = S * 0.2, rw = cell * 0.24, bs = cell - rw, salt = Math.floor(rng() * 1e5), B = [], BL = [], CARS = [];
    const sd = [0.6, 0.8]; // sun direction (fixed to the city)
    for (let gy = 0; gy < N; gy++) for (let gx = 0; gx < N; gx++) {
      const cx = (gx - (N - 1) / 2) * cell, cy = (gy - (N - 1) / 2) * cell;
      const lot = u(gx, gy, salt + 11) < 0.09 && !(gx === 4 && gy === 4);
      BL.push({ x: cx, y: cy, lot, salt: gx * 31 + gy });
      if (lot) continue;
      const mode = Math.floor(u(gx, gy, salt) * 3);
      const subs = mode === 0 ? [[0, 0, 1, 1]] : mode === 1 ? (u(gx, gy, salt + 3) < 0.5 ? [[-0.25, 0, 0.5, 1], [0.25, 0, 0.5, 1]] : [[0, -0.25, 1, 0.5], [0, 0.25, 1, 0.5]]) : [[-0.25, -0.25, 0.5, 0.5], [0.25, -0.25, 0.5, 0.5], [-0.25, 0.25, 0.5, 0.5], [0.25, 0.25, 0.5, 0.5]];
      subs.forEach(([ox, oy, sw, sh], j) => {
        const w = bs * sw * (0.74 + 0.2 * u(j, gx * 7 + gy, salt)), h = bs * sh * (0.74 + 0.2 * u(j + 9, gx, gy + salt)), tall = Math.pow(u(j + 3, gx, gy * 5 + salt), 2);
        B.push({ x: cx + ox * bs, y: cy + oy * bs, w, h, z: 0.1 + tall * 0.9 * (mode === 0 ? 1 : 0.8), roof: u(j, gx + 40, gy + salt), eq: u(j, gx + 70, gy + salt), ex: u(j, gx + 90, gy + salt) });
      });
    }
    B.sort((a, b) => a.z - b.z);
    const ext = (N / 2) * cell;
    for (let i = 0; i <= N; i++) for (let o = 0; o < 2; o++) for (let k = 0; k < 3; k++) CARS.push({ o, v: (i - N / 2) * cell, dir: k % 2 ? 1 : -1, p0: u(i * 3 + k, o, salt + 5) * ext * 2, sp: S * (0.16 + 0.12 * u(i, k + o * 7, salt + 6)), kind: u(k, i + o * 13, salt + 7) });
    const area = (p) => { let s = 0; for (let i = 0; i < p.length; i++) { const q = p[(i + 1) % p.length]; s += p[i][0] * q[1] - q[0] * p[i][1]; } return s; };
    const hull = (Q) => { const p = Q.slice().sort((a, b) => a[0] - b[0] || a[1] - b[1]); const cr = (o, a, b) => (a[0] - o[0]) * (b[1] - o[1]) - (a[1] - o[1]) * (b[0] - o[0]); const lo = [], up = []; for (const q of p) { while (lo.length >= 2 && cr(lo[lo.length - 2], lo[lo.length - 1], q) <= 0) lo.pop(); lo.push(q); } for (let i = p.length - 1; i >= 0; i--) { const q = p[i]; while (up.length >= 2 && cr(up[up.length - 2], up[up.length - 1], q) <= 0) up.pop(); up.push(q); } up.pop(); lo.pop(); return lo.concat(up); };
    const CN = [[-1, -1], [1, -1], [1, 1], [-1, 1]], NRM = [[0, -1], [1, 0], [0, 1], [-1, 0]];
    return (L, fc) => {
      const a = fc.mt * 0.22 + u(salt, 2, 3) * TAU, ca = Math.cos(a), sa = Math.sin(a), K = 0.5;
      const rot = (x, y) => [S / 2 + x * ca - y * sa, S / 2 + x * sa + y * ca];
      const lift = (p, z) => [S / 2 + (p[0] - S / 2) * (1 + z * K), S / 2 + (p[1] - S / 2) * (1 + z * K)];
      const rectW = (x, y, w, h) => CN.map(([sx, sy]) => rot(x + sx * w / 2, y + sy * h / 2));
      const segW = (x0, y0, x1, y1) => { const p = rot(x0, y0), q = rot(x1, y1); L.beginPath(); L.moveTo(p[0], p[1]); L.lineTo(q[0], q[1]); L.stroke(); };
      // asphalt
      ink(L, 0.84); L.fillRect(0, 0, S, S);
      // blocks: sidewalk + curb; parking lots
      for (const bl of BL) {
        const p = rectW(bl.x, bl.y, bs, bs); knock(L); poly(L, p); L.fill(); ink(L, 0.12); poly(L, p); L.fill();
        ink(L, 0.45); L.lineWidth = 1.5; poly(L, rectW(bl.x, bl.y, bs * 0.9, bs * 0.9)); L.stroke();
        if (bl.lot) {
          ink(L, 0.3); poly(L, rectW(bl.x, bl.y, bs * 0.84, bs * 0.84)); L.fill();
          knock(L, 0.8); L.lineWidth = 1.5; for (let r = 0; r < 2; r++) for (let k = 0; k <= 8; k++) { const xx = bl.x - bs * 0.4 + k * bs * 0.1, y0 = bl.y + (r ? bs * 0.06 : -bs * 0.4); segW(xx, y0, xx, y0 + bs * 0.34); }
          for (let r = 0; r < 2; r++) for (let k = 0; k < 8; k++) if (u(k, r, bl.salt + salt) < 0.6) { const q = rectW(bl.x - bs * 0.35 + k * bs * 0.1, bl.y + (r ? bs * 0.23 : -bs * 0.23), bs * 0.065, bs * 0.15); knock(L); poly(L, q); L.fill(); ink(L, 0.7); L.lineWidth = 1.2; poly(L, q); L.stroke(); }
        }
      }
      // lane dashes (between intersections) + crosswalks
      for (let i = 0; i <= N; i++) {
        const v = (i - N / 2) * cell;
        for (let j = 0; j < N; j++) {
          const c = (j - (N - 1) / 2) * cell, t0 = c - bs / 2 + cell * 0.07, t1 = c + bs / 2 - cell * 0.07;
          knock(L, 0.75); L.lineWidth = 2.5; L.setLineDash([cell * 0.05, cell * 0.05]); segW(v, t0, v, t1); segW(t0, v, t1, v); L.setLineDash([]);
          knock(L, 0.85);
          for (const te of [c - bs / 2 + cell * 0.03, c + bs / 2 - cell * 0.03]) for (let s = 0; s < 6; s++) { const off = -rw * 0.42 + s * rw * 0.168 + rw * 0.04; poly(L, rectW(v + off, te, rw * 0.08, cell * 0.04)); L.fill(); poly(L, rectW(te, v + off, cell * 0.04, rw * 0.08)); L.fill(); }
        }
      }
      // cars
      for (const cr of CARS) {
        const span = ext * 2 + cell, t = ((cr.p0 + cr.dir * fc.mt * cr.sp) % span + span) % span - span / 2, lane = cr.dir * rw * 0.22;
        const cl = cell * (cr.kind < 0.15 ? 0.17 : 0.1), cw = rw * 0.3, x = cr.o ? t : cr.v + lane, y = cr.o ? cr.v + lane : t;
        const q = cr.o ? rectW(x, y, cl, cw) : rectW(x, y, cw, cl);
        knock(L); poly(L, q); L.fill(); ink(L); L.lineWidth = 1.5; poly(L, q); L.stroke();
        const fw = cr.o ? rectW(x + cr.dir * cl * 0.18, y, cl * 0.16, cw * 0.8) : rectW(x, y + cr.dir * cl * 0.18, cw * 0.8, cl * 0.16); ink(L, 0.7); poly(L, fw); L.fill();
      }
      // cast shadows
      ink(L, 0.3);
      for (const b of B) { const base = CN.map(([sx, sy]) => [b.x + sx * b.w / 2, b.y + sy * b.h / 2]); const sl = b.z * cell * 0.9; const pts = base.concat(base.map((p) => [p[0] - sd[0] * sl, p[1] - sd[1] * sl])).map((p) => rot(p[0], p[1])); poly(L, hull(pts)); L.fill(); }
      // buildings
      for (const b of B) {
        const base = CN.map(([sx, sy]) => rot(b.x + sx * b.w / 2, b.y + sy * b.h / 2)), top = base.map((p) => lift(p, b.z)), ab = area(base);
        knock(L); poly(L, hull(base.concat(top))); L.fill();
        for (let i = 0; i < 4; i++) {
          const j = (i + 1) % 4, f = [base[i], base[j], top[j], top[i]]; if (area(f) * ab <= 0) continue;
          const nw = NRM[i], sh = 0.42 - 0.26 * (nw[0] * sd[0] + nw[1] * sd[1]);
          ink(L, sh); poly(L, f); L.fill();
          const nf = Math.max(2, Math.round(b.z * 14)), len = (i % 2 ? b.h : b.w), nc = Math.max(2, Math.round(len / (cell * 0.055)));
          knock(L, 0.5); L.lineWidth = 1.4; L.beginPath();
          for (let k = 1; k < nf; k++) { const t = k / nf, p = lp(base[i], top[i], t), q = lp(base[j], top[j], t); L.moveTo(p[0], p[1]); L.lineTo(q[0], q[1]); }
          L.stroke(); knock(L, 0.3); L.lineWidth = 1; L.beginPath();
          for (let k = 1; k < nc; k++) { const s = k / nc, p = lp(base[i], base[j], s), q = lp(top[i], top[j], s); L.moveTo(p[0], p[1]); L.lineTo(q[0], q[1]); }
          L.stroke(); ink(L); L.lineWidth = 1.5; poly(L, f); L.stroke();
        }
        // roof: parapet, dark glass roofs on some towers, a stair housing on taller ones
        knock(L); poly(L, top); L.fill(); ink(L, b.roof < 0.2 ? 0.78 : 0.1); poly(L, top); L.fill();
        const cxT = top.reduce((s, p) => s + p[0], 0) / 4, cyT = top.reduce((s, p) => s + p[1], 0) / 4, inner = top.map((p) => [lerp(p[0], cxT, 0.1), lerp(p[1], cyT, 0.1)]);
        ink(L, 0.55); L.lineWidth = 1.5; poly(L, inner); L.stroke();
        ink(L); L.lineWidth = 2; poly(L, top); L.stroke();
        if (b.roof >= 0.2 && b.z > 0.3 && b.eq < 0.55) {
          const ew = b.w * 0.24, eh = b.h * 0.2, ex = b.x + (b.ex - 0.5) * b.w * 0.4, ey = b.y + (b.eq - 0.27) * b.h * 0.6;
          const eb = CN.map(([sx, sy]) => lift(rot(ex + sx * ew / 2, ey + sy * eh / 2), b.z)), et = CN.map(([sx, sy]) => lift(rot(ex + sx * ew / 2, ey + sy * eh / 2), b.z + 0.035));
          ink(L, 0.5); poly(L, hull(eb.concat(et))); L.fill(); knock(L); poly(L, et); L.fill(); ink(L, 0.15); poly(L, et); L.fill(); ink(L); L.lineWidth = 1.2; poly(L, et); L.stroke();
        }
      }
    };
  };

  // ---------------- desktop: one folder dragged around in a circle (names from the song info, icons not aligned) ----------------
  function folder(L, x, y, w) {
    const h = w * 0.74, t = w * 0.38;
    L.beginPath(); L.moveTo(x, y + h * 0.12); L.lineTo(x, y + h); L.lineTo(x + w, y + h); L.lineTo(x + w, y + h * 0.12); L.lineTo(x + t + w * 0.08, y + h * 0.12); L.lineTo(x + t, y); L.lineTo(x + w * 0.06, y); L.closePath();
  }
  P.op_desktopDrag = function (rng) {
    const salt = Math.floor(rng() * 1e5), fw = S * 0.12, D0 = -S * 0.35, D1 = S * 1.35, F = [];
    for (let guard = 0; F.length < 22 && guard < 900; guard++) { // a desktop bigger than the screen, icons not aligned
      const x = D0 + (D1 - D0 - fw) * u(guard, 1, salt), y = D0 + S * 0.08 + (D1 - D0 - S * 0.3) * u(guard, 2, salt);
      if (F.every((f) => Math.abs(f.x - x) > fw * 1.4 || Math.abs(f.y - y) > fw * 1.25)) F.push({ x, y });
    }
    const one = (t) => String(t || '').replace(/\s*\n\s*/g, ' ').trim();
    const cut = (t, n) => (t.length > n ? t.slice(0, n - 1) + '…' : t);
    for (const f of F) { f.t = cut(one(this.pickShort(rng, 16)), 16) || '+'; f.f = Fonts.pick(rng, f.t, { tier: 'gothic' }); }
    // the dragged folder: the mp3 file name + ".mp3"
    const fi = (this.items || []).find((x) => x.key === 'file' && x.on && x.value);
    const base = one(fi ? fi.value : this.pickShort(rng, 16)) || 'untitled';
    const dt = (base.length > 22 ? base.slice(0, 21) + '…' : base) + '.mp3', dF = Fonts.pick(rng, dt, { tier: 'gothic' });
    const R = S * rand(rng, 0.22, 0.3), dir = rng() < 0.5 ? 1 : -1, c0 = [S * 0.5, S * 0.5];
    const label = (L, t, f, cx, y, maxW, sel) => { // file name under an icon (selected = knocked out of a dark pill)
      const px = Math.min(fit(f, t, maxW, fw * 0.2), sel ? fw * 0.19 : fw * 0.16); L.font = fontStr(f, px); L.textAlign = 'center'; L.textBaseline = 'middle';
      if (sel) { const w = Math.min(maxW, L.measureText(t).width) + px * 0.9; ink(L); rrect(L, cx - w / 2, y - px * 0.72, w, px * 1.44, px * 0.4); L.fill(); knock(L); }
      else ink(L);
      L.fillText(t, cx, y);
    };
    return (L, fc) => {
      const a = dir * fc.mt * 2.2, fx = c0[0] + R * Math.cos(a) - fw / 2, fy = c0[1] + R * Math.sin(a) - fw * 0.37; // dragged folder position on the desktop
      L.save(); L.translate(S / 2 - fw / 2 - fx, S / 2 - fw * 0.37 - fy); // the view follows it: the folder stays in the middle
      ink(L); L.lineWidth = 6; L.strokeRect(D0, D0, D1 - D0, D1 - D0); // screen edge of the desktop
      L.fillRect(D0, D0, D1 - D0, S * 0.04); knock(L); for (let i = 0; i < 4; i++) L.fillRect(D1 - S * (0.25 - i * 0.05), D0 + S * 0.012, S * 0.025, S * 0.016);
      ink(L); L.lineWidth = 4; rrect(L, S * 0.22, D1 - S * 0.12, S * 0.56, S * 0.09, 22); L.stroke();
      for (let i = 0; i < 7; i++) { ink(L, i % 2 ? 0.85 : 1); rrect(L, S * (0.245 + i * 0.077), D1 - S * 0.105, S * 0.06, S * 0.06, 14); i % 3 === 1 ? (L.lineWidth = 4, L.stroke()) : L.fill(); }
      for (const f of F) { ink(L); folder(L, f.x, f.y, fw); L.fill(); knock(L); L.fillRect(f.x + fw * 0.08, f.y + fw * 0.2, fw * 0.84, 4); label(L, f.t, f.f, f.x + fw / 2, f.y + fw * 0.9, fw * 1.55, false); }
      ink(L, 0.5); for (let k = 1; k < 14; k++) { const b = a - dir * k * 0.09; L.beginPath(); L.arc(c0[0] + R * Math.cos(b), c0[1] + R * Math.sin(b), 4, 0, TAU); L.fill(); } // trail
      L.restore();
      // the dragged folder (fixed in the middle) + selection + name + cursor
      const cx = S / 2 - fw / 2, cy = S / 2 - fw * 0.37;
      ink(L, 0.4); folder(L, cx + 10, cy + 12, fw); L.fill();
      knock(L); rrect(L, cx - 10, cy - 10, fw + 20, fw * 0.74 + 20, 10); L.fill(); ink(L); L.lineWidth = 3; rrect(L, cx - 10, cy - 10, fw + 20, fw * 0.74 + 20, 10); L.stroke();
      ink(L); folder(L, cx, cy, fw); L.fill(); knock(L); L.fillRect(cx + fw * 0.08, cy + fw * 0.2, fw * 0.84, 4);
      label(L, dt, dF, cx + fw / 2, cy + fw * 0.98, fw * 2.6, true);
      const px = cx + fw * 0.55, py = cy + fw * 0.45; const ar = [[0, 0], [0, 46], [12, 35], [21, 54], [29, 50], [20, 32], [36, 32]].map(([x, y]) => [px + x, py + y]);
      knock(L); L.lineWidth = 10; poly(L, ar); L.stroke(); ink(L); poly(L, ar); L.fill();
    };
  };
  // ---------------- station exit sign in 3D (arrows + digits only), the camera drifts around it ----------------
  P.op_exitSign = function (rng) {
    const salt = Math.floor(rng() * 1e5), cells = 3, nums = [], arrows = [];
    for (let i = 0; i < cells; i++) { nums.push(String(1 + Math.floor(u(i, 1, salt) * 12))); arrows.push(Math.floor(u(i, 2, salt) * 5)); }
    const yaw0 = rand(rng, -0.5, 0.5);
    // sign face textures (knocked shapes / digits), drawn once
    const TS = 300, TW = Math.round(3.4 * TS), TH = Math.round(0.9 * TS);
    const mkT = () => { const c = RenderUtil.H.mkCanvas(TW, TH), x = c.getContext('2d'); x.scale(TS, TS); x.fillStyle = '#000'; return [c, x]; };
    const [TK, tk] = mkT(), [TI, ti] = mkT();
    const tri = (L, img, sp, dp) => {
      const [[x0, y0], [x1, y1], [x2, y2]] = sp, [[X0, Y0], [X1, Y1], [X2, Y2]] = dp;
      const den = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0); if (Math.abs(den) < 1e-6) return;
      const a = ((X1 - X0) * (y2 - y0) - (X2 - X0) * (y1 - y0)) / den, b = ((Y1 - Y0) * (y2 - y0) - (Y2 - Y0) * (y1 - y0)) / den;
      const c = ((X2 - X0) * (x1 - x0) - (X1 - X0) * (x2 - x0)) / den, e = ((Y2 - Y0) * (x1 - x0) - (Y1 - Y0) * (x2 - x0)) / den;
      const mx = (X0 + X1 + X2) / 3, my = (Y0 + Y1 + Y2) / 3, ex = (q) => [q[0] + Math.sign(q[0] - mx) * 0.5, q[1] + Math.sign(q[1] - my) * 0.5];
      L.save(); L.beginPath(); const q = dp.map(ex); L.moveTo(q[0][0], q[0][1]); L.lineTo(q[1][0], q[1][1]); L.lineTo(q[2][0], q[2][1]); L.closePath(); L.clip();
      L.transform(a, b, c, e, X0 - a * x0 - c * y0, Y0 - b * x0 - e * y0);
      const bx0 = Math.max(0, Math.floor(Math.min(x0, x1, x2) - 2)), by0 = Math.max(0, Math.floor(Math.min(y0, y1, y2) - 2)), bx1 = Math.min(img.width, Math.ceil(Math.max(x0, x1, x2) + 2)), by1 = Math.min(img.height, Math.ceil(Math.max(y0, y1, y2) + 2));
      if (bx1 > bx0 && by1 > by0) L.drawImage(img, bx0, by0, bx1 - bx0, by1 - by0, bx0, by0, bx1 - bx0, by1 - by0); L.restore();
    };
    const drawArrow = (L, k, x, y, s) => { // 0 left 1 up 2 right 3 up-left 4 up-right
      L.save(); L.translate(x, y); L.rotate([Math.PI, -Math.PI / 2, 0, -Math.PI * 0.75, -Math.PI / 4][k]);
      poly(L, [[-s * 0.5, -s * 0.14], [s * 0.1, -s * 0.14], [s * 0.1, -s * 0.36], [s * 0.55, 0], [s * 0.1, s * 0.36], [s * 0.1, s * 0.14], [-s * 0.5, s * 0.14]]); L.fill(); L.restore();
    };
    { const w = 3.4, h = 0.9, cw = w / cells;
      for (let i = 0; i < cells; i++) {
        const x0 = i * cw;
        if (i) tk.fillRect(x0 - 0.008, 0.08, 0.016, h - 0.16);
        drawArrow(tk, arrows[i], x0 + cw * 0.27, h / 2, h * 0.62);
        tk.beginPath(); tk.arc(x0 + cw * 0.7, h / 2, h * 0.3, 0, TAU); tk.fill();
        ti.setTransform(1, 0, 0, 1, 0, 0); ti.font = '800 ' + (h * 0.34 * TS).toFixed(1) + 'px Arial, Helvetica, sans-serif'; ti.textAlign = 'center'; ti.textBaseline = 'middle'; ti.fillText(nums[i], (x0 + cw * 0.7) * TS, (h / 2 + h * 0.02) * TS);
      } }
    return (L, fc) => {
      const yaw = yaw0 + Math.sin(fc.mt * 0.35) * 0.5, D = 4.2 + Math.sin(fc.mt * 0.23) * 0.4, pr = cam(Math.sin(yaw) * -D, 0.15, -Math.cos(yaw) * D, yaw, 0.03, S * 0.95);
      const w = 3.4, h = 0.9, d = 0.3, cy = 0;
      const V = (x, y, z) => pr([x, y + cy, z]);
      const c = [V(-w / 2, h / 2, -d / 2), V(w / 2, h / 2, -d / 2), V(w / 2, -h / 2, -d / 2), V(-w / 2, -h / 2, -d / 2), V(-w / 2, h / 2, d / 2), V(w / 2, h / 2, d / 2), V(w / 2, -h / 2, d / 2), V(-w / 2, -h / 2, d / 2)];
      // corridor behind / below the sign: ceiling and floor lines in perspective, wall edges, floor guide line
      const line = (p, q) => { const a = V(...p), b = V(...q); if (a[2] > 0.15 && b[2] > 0.15) { L.beginPath(); L.moveTo(a[0], a[1]); L.lineTo(b[0], b[1]); L.stroke(); } };
      ink(L, 0.55); L.lineWidth = 2;
      for (let k = -4; k <= 4; k++) { line([k * 1.2, 2.3, -1], [k * 1.2, 2.3, 30]); line([k * 1.2, -2.6, -1], [k * 1.2, -2.6, 30]); }
      for (let z = 0; z < 30; z += 2) { line([-5, -2.6, z], [5, -2.6, z]); line([-5, 2.3, z], [5, 2.3, z]); }
      ink(L); L.lineWidth = 4; for (const x of [-5, 5]) { line([x, -2.6, -1], [x, -2.6, 30]); line([x, 2.3, -1], [x, 2.3, 30]); line([x, -2.6, 12], [x, 2.3, 12]); }
      ink(L, 0.85); { const g = [V(-0.35, -2.6, -0.5), V(0.35, -2.6, -0.5), V(0.35, -2.6, 30), V(-0.35, -2.6, 30)]; if (g.every((p) => p[2] > 0.15)) { poly(L, g); L.fill(); } }
      // ceiling + hanging rods
      ink(L); L.fillRect(0, 0, S, S * 0.05); L.lineWidth = 6;
      for (const x of [-w * 0.35, w * 0.35]) { const a = V(x, h / 2, 0), b = V(x, 4, 0); L.beginPath(); L.moveTo(a[0], a[1]); L.lineTo(b[0], Math.min(b[1], S * 0.05)); L.stroke(); }
      // side / top / bottom faces first (darker), then the front face
      const faces = [[[1, 5, 6, 2], 0.55], [[0, 4, 7, 3], 0.55], [[0, 1, 5, 4], 0.35], [[3, 2, 6, 7], 0.75]];
      knock(L); for (const f of [[0, 1, 2, 3], ...faces.map((x) => x[0])]) { poly(L, f.map((i) => c[i])); L.fill(); } // clear the lines behind the sign
      for (const [f, a] of faces) { const p = f.map((i) => c[i]); ink(L, a); poly(L, p); L.fill(); ink(L); L.lineWidth = 2; poly(L, p); L.stroke(); }
      const fr = [c[0], c[1], c[2], c[3]]; ink(L); poly(L, fr); L.fill();
      // content in the front plane: textures mapped with a perspective-correct mesh
      const NXm = 12, NYm = 4, G = [];
      for (let j = 0; j <= NYm; j++) { const row = []; for (let i = 0; i <= NXm; i++) { const q = V(-w / 2 + w * i / NXm, h / 2 - h * j / NYm, -d / 2); row.push([q[0], q[1]]); } G.push(row); }
      const mesh = (img) => { for (let j = 0; j < NYm; j++) for (let i = 0; i < NXm; i++) { const sx0 = i / NXm * TW, sx1 = (i + 1) / NXm * TW, sy0 = j / NYm * TH, sy1 = (j + 1) / NYm * TH; tri(L, img, [[sx0, sy0], [sx1, sy0], [sx1, sy1]], [G[j][i], G[j][i + 1], G[j + 1][i + 1]]); tri(L, img, [[sx0, sy0], [sx1, sy1], [sx0, sy1]], [G[j][i], G[j + 1][i + 1], G[j + 1][i]]); } };
      knock(L); mesh(TK); ink(L); mesh(TI);
    };
  };

  // ---------------- riding an up escalator (first-person), empty down escalators on both sides ----------------
  P.op_escalator = function (rng) {
    const th = 0.5, tn = Math.tan(th), st = 0.42, speed = rand(rng, 0.9, 1.3), salt = Math.floor(rng() * 1e5);
    return (L, fc) => {
      const zc = fc.mt * speed, eye = 1.55; // we move up with our steps
      const pr = cam(0, zc * tn + eye, zc, 0, th - 0.06, S * 0.62);
      const P3 = (x, h, z) => pr([x, z * tn + h, z]); // h = height above the slope
      const seg = (a, b) => { if (a[2] < 0.25 || b[2] < 0.25) return; L.beginPath(); L.moveTo(a[0], a[1]); L.lineTo(b[0], b[1]); L.stroke(); };
      const q = (pts) => { if (pts.some((p) => p[2] < 0.25)) return false; poly(L, pts); return true; };
      const zMax = zc + 26;
      // ceiling parallel to the slope: cross beams (pass by) + two light strips
      ink(L); L.lineWidth = 3;
      for (let z = Math.ceil((zc + 0.5) / 1.6) * 1.6; z < zMax; z += 1.6) seg(P3(-3.4, 3.4, z), P3(3.4, 3.4, z));
      for (const x of [-1.2, 1.2]) { const pts = [P3(x - 0.18, 3.38, zc + 0.6), P3(x + 0.18, 3.38, zc + 0.6), P3(x + 0.18, 3.38, zMax), P3(x - 0.18, 3.38, zMax)]; if (q(pts)) L.fill(); }
      // side walls (outer edges)
      L.lineWidth = 2; for (const x of [-3.4, 3.4]) { seg(P3(x, 0, zc + 0.5), P3(x, 0, zMax)); seg(P3(x, 3.4, zc + 0.5), P3(x, 3.4, zMax)); for (let z = Math.ceil(zc / 2.4) * 2.4; z < zMax; z += 2.4) seg(P3(x, 0, z), P3(x, 3.4, z)); }
      // one escalator: steps between x0..x1, step phase (our steps move with us, the down ones go the other way)
      const run = (x0, x1, phase) => {
        const k0 = Math.floor((zc + 0.4 - phase) / st), k1 = Math.floor((zMax - phase) / st);
        for (let k = k1; k >= k0; k--) {
          const z = k * st + phase; if (z < zc + 0.4) continue;
          const tread = [P3(x0, 0, z), P3(x1, 0, z), P3(x1, 0, z + st), P3(x0, 0, z + st)].map((p, i) => i < 2 ? p : p);
          const riser = [P3(x0, -st * tn, z + st), P3(x1, -st * tn, z + st), P3(x1, 0, z + st), P3(x0, 0, z + st)];
          if (q(riser)) { ink(L, 0.82); L.fill(); knock(L); L.lineWidth = 1.5; for (let g = 1; g < 10; g++) { const gx = x0 + (x1 - x0) * g / 10; seg(P3(gx, -st * tn, z + st), P3(gx, 0, z + st)); } }
          if (q([P3(x0, 0, z), P3(x1, 0, z), P3(x1, -st * tn, z + st), P3(x0, -st * tn, z + st)])) { knock(L); L.fill(); ink(L); L.lineWidth = 1.5; L.stroke(); }
          ink(L, 0.6); L.lineWidth = 1; for (let g = 1; g < 8; g++) { const gx = x0 + (x1 - x0) * g / 8; seg(P3(gx, 0, z), P3(gx, -st * tn, z + st)); } // cleats
          ink(L); L.lineWidth = 3; seg(P3(x0, 0, z), P3(x1, 0, z)); // nosing
        }
      };
      const dn = (((-zc) % st) + st) % st; // down escalators move the other way (they slide past us at twice our speed)
      run(-2.9, -1.7, dn); run(1.7, 2.9, dn);
      run(-0.55, 0.55, ((zc % st) + st) % st); // our steps move with us
      // balustrades: glass + black handrails, the inner ones beside us
      for (const [xa, xb] of [[-3.05, -1.55], [1.55, 3.05], [-0.7, -0.7], [0.7, 0.7]]) {
        for (const x of xa === xb ? [xa] : [xa, xb]) {
          const g = [P3(x, 0.05, zc + 0.6), P3(x, 0.05, zMax), P3(x, 0.95, zMax), P3(x, 0.95, zc + 0.6)];
          if (q(g)) { ink(L, 0.2); L.fill(); }
          ink(L); L.lineWidth = Math.abs(x) < 1 ? 14 : 8; L.lineCap = 'round'; seg(P3(x, 1.0, zc + 0.45), P3(x, 1.0, zMax)); L.lineCap = 'butt';
          L.lineWidth = 2; for (let z = Math.ceil(zc / 3) * 3; z < zMax; z += 3) seg(P3(x, 0.05, z), P3(x, 0.95, z));
        }
      }
      // the top landing far ahead (comb plate line)
      ink(L); L.lineWidth = 4; seg(P3(-3.4, 0, zMax), P3(3.4, 0, zMax));
    };
  };

  const mulberry = RenderUtil.H.mulberry32;
  // ================= v81: video page / phone scrolling / café menu (text from the song info) =================
  const UI = (w) => ({ family: '"Inter", "Noto Sans JP", "Hiragino Sans", "Yu Gothic", sans-serif', weight: w || 500 });
  const vals = (eng) => (eng.items || []).filter((x) => x.on && x.value).map((x) => ({ key: x.key, label: String(x.label || x.key || ''), value: String(x.value).replace(/\s*\n\s*/g, ' ').trim() })).filter((x) => x.value);
  const ell = (L, t, w) => { if (L.measureText(t).width <= w) return t; let a = 0, b = t.length; while (a < b) { const m = (a + b + 1) >> 1; if (L.measureText(t.slice(0, m) + '…').width <= w) a = m; else b = m - 1; } return t.slice(0, a) + '…'; };
  const wrapN = (L, t, w, n) => { const out = []; let cur = ''; const words = /\s/.test(t) ? t.split(/(\s+)/) : Array.from(t);
    for (const wd of words) { const nx = cur + wd; if (L.measureText(nx).width <= w || !cur) cur = nx; else { out.push(cur.trim()); cur = wd.trimStart(); if (out.length === n - 1) break; } }
    const rest = out.length === n - 1 ? t.slice(out.join('').length).trim() || cur : cur; if (rest) out.push(out.length === n - 1 ? ell(L, rest.trim(), w) : rest.trim()); return out.slice(0, n).map((l) => ell(L, l, w)); };
  const comma = (n) => String(Math.max(0, Math.floor(n))).replace(/\B(?=(\d{3})+(?!\d))/g, ',');
  const mmss = (t) => { t = Math.max(0, t); return Math.floor(t / 60) + ':' + String(Math.floor(t % 60)).padStart(2, '0'); };
  const txt = (L, t, x, y, px, wt, al, bl) => { L.font = fontStr(UI(wt), px); L.textAlign = al || 'left'; L.textBaseline = bl || 'middle'; L.fillText(t, x, y); };
  let SCR = null;
  const scratch = () => { if (!SCR) SCR = RenderUtil.H.mkCanvas(S, S); const x = SCR.getContext('2d'); x.setTransform(1, 0, 0, 1, 0, 0); x.globalAlpha = 1; x.globalCompositeOperation = 'source-over'; x.clearRect(0, 0, S, S); return x; };
  const NEST = ['tunnel', 'ring', 'radial', 'wave', 'checker', 'halftone', 'swarm', 'corridor', 'neonLines', 'fanHorizon', 'ringStack', 'octCorridor', 'chevronMesh', 'zebraTunnel', 'hexLines', 'laserFan', 'wireCube', 'dotSphere', 'huge', 'stack', 'glitch', 'marquee', 'split', 'barcode', 'subway', 'cityTop', 'escalator', 'exitSign', 'sunRays', 'discWall', 'boxRoom', 'outlineTunnel'];
  const stillFc = (eng, at) => Object.assign({ at, phase: 0.5, beat: 8, beatInBar: 0, beatLabel: 'BAR 000.0', tc: '00:00.00', progress: 0.3, div: 1, step: 8, dur: eng.beatSec }, eng.fcExtra(at), { k16: 0, dphase: 0.5, bphase: 0.5, seed: eng.seed, smooth: true, energy: 1, rep: 1 });

  // ---------------- a video page like a video site (no logo): another element plays small, recommendations on the right ----------------
  P.op_videoPage = function (rng) {
    const eng = this, salt = Math.floor(rng() * 1e5), V = vals(this);
    const pool = NEST.filter((k) => typeof this['op_' + k] === 'function' && !(this.off && this.off.has('m:' + k)));
    const pk = (r) => pool[Math.floor(r * pool.length) % pool.length] || 'tunnel';
    const playing = this['op_' + pk(rng())](mulberry(hash(salt, 1, this.seed | 0)));
    const fi = V.find((x) => x.key === 'file'), title = fi ? fi.value : (V[0] ? V[0].value : 'untitled');
    const artist = (V.find((x) => /artist|tpe1/i.test(x.key + ' ' + x.label)) || V.find((x) => x.key !== 'file') || { value: title }).value;
    const recT = V.filter((x) => x.key !== 'file'); const rec = [];
    for (let i = 0; i < 8; i++) { const a = recT.length ? recT[(i + Math.floor(u(salt, 4, 0) * 97)) % recT.length] : { value: title }, b = recT.length ? recT[(i * 3 + 1) % recT.length] : { value: artist }; rec.push({ t: a.value, ch: b.value, v: (1 + Math.floor(u(i, 5, salt) * 980)) / 10, k: pk(u(i, 6, (eng.seed | 0) + 77)), d: 60 + Math.floor(u(i, 7, salt) * 600) }); }
    // thumbnails: other elements as still images (rendered once per seed / song info)
    const key = (this.seed | 0) + ':' + V.map((x) => x.value).join('|').length + '';
    if (!this._vpThumb || this._vpThumb.key !== key) {
      const th = [];
      for (let i = 0; i < 8; i++) {
        const x = scratch(); try { const op = this['op_' + rec[i].k](mulberry(hash(20 + i, 5, this.seed | 0))); x.save(); op(x, stillFc(this, 12 + i * 1.7)); x.restore(); } catch (e) { /* skip */ }
        const c = RenderUtil.H.mkCanvas(240, 240), cx = c.getContext('2d'); cx.drawImage(SCR, 0, 0, S, S, 0, 0, 240, 240); th.push(c);
      }
      this._vpThumb = { key, th };
    }
    const TH = this._vpThumb.th, views = this.seed | 0, likes = Math.floor((this.seed | 0) * 0.7), dur = this.duration || 1;
    return (L, fc) => {
      const at = Math.max(0, Math.min(dur, fc.at)), M = 26;
      // top bar: menu, search, icons (no logo)
      ink(L); for (let i = 0; i < 3; i++) L.fillRect(M + 4, 26 + i * 9, 30, 3.5);
      L.lineWidth = 2.5; rrect(L, S * 0.3, 18, S * 0.36, 44, 22); L.stroke(); L.beginPath(); L.moveTo(S * 0.6, 18); L.lineTo(S * 0.6, 62); L.stroke();
      L.beginPath(); L.arc(S * 0.63, 37, 9, 0, TAU); L.stroke(); L.beginPath(); L.moveTo(S * 0.636, 44); L.lineTo(S * 0.645, 52); L.stroke();
      ink(L, 0.45); txt(L, 'Search', S * 0.32, 40, 19, 400);
      ink(L); L.beginPath(); L.arc(S - M - 18, 40, 18, 0, TAU); L.fill(); L.lineWidth = 2.5; rrect(L, S - M - 92, 26, 26, 24, 6); L.stroke();
      // player: the other element playing (cropped 16:9), controls over it
      const px = M, py = 84, pw = S * 0.645, ph = pw; // square player
      const sx = scratch(); try { sx.save(); playing(sx, fc); sx.restore(); } catch (e) { /* ignore */ }
      L.save(); rrect(L, px, py, pw, ph, 14); L.clip(); knock(L); L.fillRect(px, py, pw, ph); ink(L); L.globalCompositeOperation = 'source-over'; L.drawImage(SCR, 0, 0, S, S, px, py, pw, ph);
      ink(L, 0.82); L.fillRect(px, py + ph - 54, pw, 54);
      const prog = at / dur; knock(L, 0.5); L.fillRect(px + 14, py + ph - 60, pw - 28, 5); knock(L); L.fillRect(px + 14, py + ph - 60, (pw - 28) * prog, 5); L.beginPath(); L.arc(px + 14 + (pw - 28) * prog, py + ph - 57.5, 9, 0, TAU); L.fill();
      const cy = py + ph - 27; L.fillRect(px + 22, cy - 11, 6, 22); L.fillRect(px + 34, cy - 11, 6, 22); // pause (it is playing)
      poly(L, [[px + 62, cy - 10], [px + 78, cy], [px + 62, cy + 10]]); L.fill(); L.fillRect(px + 79, cy - 10, 3.5, 20);
      poly(L, [[px + 100, cy - 5], [px + 107, cy - 5], [px + 115, cy - 12], [px + 115, cy + 12], [px + 107, cy + 5], [px + 100, cy + 5]]); L.fill(); L.lineWidth = 2.5; L.beginPath(); L.arc(px + 117, cy, 9, -0.9, 0.9); L.stroke();
      txt(L, mmss(at) + ' / ' + mmss(dur), px + 140, cy, 17, 500);
      L.lineWidth = 3; L.beginPath(); L.arc(pw - 30 + px, cy, 8, 0, TAU); L.stroke(); for (let i = 0; i < 6; i++) { const a = i / 6 * TAU; L.fillRect(pw - 30 + px + Math.cos(a) * 11 - 2, cy + Math.sin(a) * 11 - 2, 4, 4); }
      for (const [dx, dy] of [[-1, -1], [1, -1], [1, 1], [-1, 1]]) { const ox = px + pw - 70 + dx * 9, oy = cy + dy * 8; L.fillRect(ox - (dx < 0 ? 0 : 7), oy - (dy < 0 ? 0 : 2.5), 7, 2.5); L.fillRect(ox - (dx < 0 ? 0 : 2.5), oy - (dy < 0 ? 0 : 7), 2.5, 7); }
      L.restore();
      // title, channel row, like / share pills, description
      ink(L); L.font = fontStr(UI(700), 30); const tl = wrapN(L, title, pw, 2); tl.forEach((l, i) => txt(L, l, px, py + ph + 36 + i * 38, 30, 700));
      let y = py + ph + 36 + tl.length * 38 + 26;
      ink(L, 0.85); L.beginPath(); L.arc(px + 24, y, 24, 0, TAU); L.fill();
      ink(L); L.font = fontStr(UI(700), 20); txt(L, ell(L, artist, pw * 0.25), px + 60, y - 10, 20, 700); ink(L, 0.55); txt(L, comma(Math.floor(views / 37) + 12) + ' subscribers', px + 60, y + 14, 15, 400);
      ink(L); rrect(L, px + pw * 0.34, y - 20, 150, 40, 20); L.fill(); knock(L); txt(L, 'Subscribe', px + pw * 0.34 + 75, y, 16, 700, 'center');
      const lx = px + pw - 300; ink(L, 0.1); rrect(L, lx, y - 20, 190, 40, 20); L.fill(); ink(L); L.lineWidth = 2;
      rrect(L, lx + 16, y - 3, 7, 14, 1.5); L.fill(); poly(L, [[lx + 25, y - 3], [lx + 31, y - 14], [lx + 35, y - 12], [lx + 33, y - 3], [lx + 42, y - 3], [lx + 42, y + 11], [lx + 25, y + 11]]); L.fill(); // like icon
      txt(L, comma(likes), lx + 50, y, 17, 600); L.fillRect(lx + 140, y - 12, 2, 24);
      L.save(); L.translate(lx + 166, y); L.rotate(Math.PI); rrect(L, -10, -3, 7, 14, 1.5); L.stroke(); poly(L, [[-1, -3], [5, -14], [9, -12], [7, -3], [16, -3], [16, 11], [-1, 11]]); L.stroke(); L.restore();
      ink(L, 0.1); rrect(L, lx + 200, y - 20, 100, 40, 20); L.fill(); ink(L); poly(L, [[lx + 218, y + 8], [lx + 218, y - 2], [lx + 228, y - 2], [lx + 228, y - 9], [lx + 240, y + 2], [lx + 228, y + 12], [lx + 228, y + 6]]); L.fill(); txt(L, 'Share', lx + 246, y, 16, 600);
      y += 40; ink(L, 0.08); rrect(L, px, y, pw, S - y - M, 14); L.fill();
      ink(L); txt(L, comma(views) + ' views', px + 18, y + 26, 17, 700);
      ink(L, 0.75); let dy = y + 56; for (const it of V.filter((x) => x.key !== 'file').slice(0, 6)) { if (dy > S - M - 16) break; L.font = fontStr(UI(400), 16); txt(L, ell(L, it.label + '  ' + it.value, pw - 36), px + 18, dy, 16, 400); dy += 26; }
      // recommendations: still images of other elements + song-info titles
      const rx = px + pw + 22, rw = S - M - rx, tw = 122, thh = tw; // square thumbnails
      for (let i = 0; i < 8; i++) {
        const ry = py + i * (thh + 14); if (ry > S) break; const r = rec[i];
        L.save(); rrect(L, rx, ry, tw, thh, 8); L.clip(); knock(L); L.fillRect(rx, ry, tw, thh); ink(L); L.drawImage(TH[i], rx, ry, tw, thh); L.restore();
        ink(L, 0.8); rrect(L, rx + tw - 46, ry + thh - 24, 40, 18, 4); L.fill(); knock(L); txt(L, mmss(r.d), rx + tw - 26, ry + thh - 15, 12, 600, 'center');
        ink(L); L.font = fontStr(UI(700), 15); wrapN(L, r.t, rw - tw - 10, 2).forEach((l, k) => txt(L, l, rx + tw + 10, ry + 12 + k * 19, 15, 700));
        ink(L, 0.55); L.font = fontStr(UI(400), 12.5); txt(L, ell(L, r.ch, rw - tw - 10), rx + tw + 10, ry + 64, 12.5, 400); txt(L, (r.v >= 100 ? (r.v / 100).toFixed(1) + 'M' : comma(r.v * 10) + 'K') + ' views', rx + tw + 10, ry + 82, 12.5, 400);
      }
    };
  };

  // ---------------- a smartphone screen showing the song info, flicked so the list scrolls (no hands) ----------------
  P.op_phoneScroll = function (rng) {
    const salt = Math.floor(rng() * 1e5), V = vals(this), every = rng() < 0.5 ? 1 : 2;
    const fi = V.find((x) => x.key === 'file'), head = fi ? fi.value : 'INFO';
    const hh = 9 + Math.floor(u(salt, 1, 2) * 12), mm = Math.floor(u(salt, 2, 3) * 60), clock = hh + ':' + String(mm).padStart(2, '0');
    const W = S * 0.5, H = S * 0.94, X = (S - W) / 2, Y = (S - H) / 2, R = 64, sx = X + 16, sy = Y + 16, sw = W - 32, sh = H - 32, top = sy + 150;
    const rows = []; { const m = RenderUtil.H.mkCanvas(8, 8).getContext('2d'); for (const it of (V.length ? V : [{ label: 'FILE', value: head }])) { m.font = fontStr(UI(600), 25); const ls = wrapN(m, it.value, sw - 64, 3); rows.push({ lab: it.label, ls, h: 46 + ls.length * 34 + 20 }); } }
    const contentH = Math.max(sh, rows.reduce((s, r) => s + r.h, 0) + 40);
    const beatSec = this.beatSec || 0.5;
    const D = (k) => (u(k, 9, salt) < 0.18 ? -1 : 1) * sh * (0.35 + 0.75 * u(k, 10, salt));
    return (L, fc) => {
      // flick every 1-2 beats: fast start, inertial slow-down
      const b = Math.max(0, fc.at / beatSec / every), k = Math.floor(b), tau = b - k;
      let off = 0; for (let i = 0; i < k; i++) off += D(i); off += D(k) * (1 - Math.pow(1 - tau, 4));
      off = ((off % contentH) + contentH) % contentH;
      // phone body
      ink(L); rrect(L, X, Y, W, H, R); L.fill(); knock(L); rrect(L, sx, sy, sw, sh, R - 14); L.fill();
      ink(L); L.fillRect(X - 6, Y + H * 0.2, 6, 70); L.fillRect(X - 6, Y + H * 0.3, 6, 70); L.fillRect(X + W, Y + H * 0.25, 6, 110);
      L.save(); rrect(L, sx, sy, sw, sh, R - 14); L.clip();
      // scrolling list (repeats)
      L.save(); L.beginPath(); L.rect(sx, top, sw, sh - (top - sy)); L.clip();
      for (let rep = -1; rep <= 2; rep++) {
        let y = top + 20 - off + rep * contentH;
        for (const r of rows) {
          if (y + r.h > top - 10 && y < sy + sh) {
            ink(L, 0.5); txt(L, r.lab.toUpperCase(), sx + 32, y + 22, 17, 600);
            ink(L); r.ls.forEach((l, i) => txt(L, l, sx + 32, y + 58 + i * 34, 25, 600));
            ink(L, 0.18); L.fillRect(sx + 32, y + r.h - 1, sw - 64, 2);
          }
          y += r.h;
        }
      }
      L.restore();
      // status bar + island + header
      knock(L); L.fillRect(sx, sy, sw, top - sy); ink(L);
      txt(L, clock, sx + 46, sy + 36, 21, 700); rrect(L, sx + sw / 2 - 62, sy + 16, 124, 36, 18); L.fill();
      for (let i = 0; i < 4; i++) L.fillRect(sx + sw - 128 + i * 7, sy + 42 - (i + 1) * 4.5, 4.5, (i + 1) * 4.5);
      L.lineWidth = 2; rrect(L, sx + sw - 70, sy + 26, 34, 17, 5); L.stroke(); L.fillRect(sx + sw - 67, sy + 29, 22, 11); L.fillRect(sx + sw - 34, sy + 31, 3, 7);
      L.lineWidth = 4; L.lineCap = 'round'; L.beginPath(); L.moveTo(sx + 44, sy + 92); L.lineTo(sx + 32, sy + 104); L.lineTo(sx + 44, sy + 116); L.stroke(); L.lineCap = 'butt';
      L.font = fontStr(UI(700), 27); txt(L, ell(L, head, sw - 130), sx + 62, sy + 104, 27, 700);
      ink(L, 0.18); L.fillRect(sx, top - 2, sw, 2);
      // scroll indicator (visible while moving), home indicator
      const vis = tau < 0.8 ? 0.55 : 0.55 * (1 - (tau - 0.8) / 0.2), th = Math.max(50, (sh - 170) * sh / contentH), ty = top + 8 + (sh - 180 - th) * (off / contentH);
      ink(L, vis); rrect(L, sx + sw - 12, ty, 6, th, 3); L.fill();
      ink(L); rrect(L, sx + sw / 2 - 70, sy + sh - 22, 140, 7, 4); L.fill();
      L.restore();
    };
  };

  // new set (only picked when SEED >= 100000; the old SEED range keeps the old set)
  Engine.SET9 = [['subway', 6], ['streetLamps', 6], ['cityTop', 6], ['desktopDrag', 6], ['exitSign', 6], ['escalator', 6], ['videoPage', 6], ['phoneScroll', 6]];
  for (const k of ['subway', 'streetLamps', 'cityTop', 'exitSign', 'escalator']) Engine.NOTEXT.add(k);
  for (const k of ['cityTop', 'exitSign', 'desktopDrag', 'phoneScroll', 'videoPage']) Engine.CENTER_MOTIF.add(k);
  Engine.NO_HUD.add('videoPage'); // the video page has its own player UI: no HUD while it is shown
})();

