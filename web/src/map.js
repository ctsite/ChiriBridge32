// SPDX-License-Identifier: GPL-3.0-or-later
//
// Maps: reads the robot's own map file and draws it.

// ---- Reading ----------------------------------------------------------------
// The file ("RRMap") is little-endian: a header that starts with "rr", then
// blocks of [type u16][header length u16][data length u32][header][data], and
// a digest. Millimetres have y pointing up; the picture is a grid of 50 mm
// cells, its bottom row first.

var MB = {dock: 1, image: 2, path: 3, zones: 6, target: 7, robot: 8, nogo: 9, walls: 10, rooms: 11, nomop: 12, carpet: 17, mop: 18, end: 1024};

// From the file to what CM draws, below, and besides
//   floor: which of the robot's maps it is
//   jobRooms: the rooms of the clean under way, [] for any other
// null for something else than a map. A file cut short gives what it has.
function readMap(buf) {
  var d = new DataView(buf), u = new Uint8Array(buf), n = u.length, at, m = null, bot = {}, mask = null, carpet = null;
  if (n < 20 || u[0] !== 0x72 || u[1] !== 0x72) return null;
  var out = {floor: d.getUint32(12, true), rooms: [], path: [], mopPath: [], robot: null, dock: null, walls: [], nogo: [], nomop: [], zones: [], target: null, jobRooms: []};
  function pose(p, len) {
    if (len < 8) return null;
    var a = len >= 12 ? d.getInt32(p + 8, true) : null;
    if (a > 255) a = (a & 255) - 256; // a byte in a wider field
    return {x: d.getInt32(p, true), y: d.getInt32(p + 4, true), a: a};
  }
  // Shapes of k numbers each; their count is in the block's header.
  function shapes(h, hl, p, len, k) {
    var r = [], c = hl >= 12 ? Math.min(d.getUint32(h + 8, true), Math.floor(len / k / 2)) : 0, i, j, q;
    for (i = 0; i < c; i++) {
      for (q = [], j = 0; j < k; j++) q.push(d.getUint16(p + (i * k + j) * 2, true));
      r.push(q);
    }
    return r;
  }
  for (at = d.getUint16(2, true); at + 8 <= n;) {
    var type = d.getUint16(at, true), hl = d.getUint16(at + 2, true), len = d.getUint32(at + 4, true), p = at + hl, i;
    if (type === MB.end || hl < 8 || p + len > n) break;
    if (type === MB.image) m = image(at, hl, p, len) || m;
    else if (type === MB.dock) out.dock = pose(p, len);
    else if (type === MB.robot) bot = pose(p, len);
    else if (type === MB.path) for (i = 0; i + 4 <= len; i += 4) out.path.push([d.getUint16(p + i, true), d.getUint16(p + i + 2, true)]);
    else if (type === MB.target && len >= 4) out.target = [d.getUint16(p, true), d.getUint16(p + 2, true)];
    else if (type === MB.zones) out.zones = shapes(at, hl, p, len, 4).map(function (q) { return [Math.min(q[0], q[2]), Math.min(q[1], q[3]), Math.max(q[0], q[2]), Math.max(q[1], q[3])]; });
    else if (type === MB.walls) out.walls = shapes(at, hl, p, len, 4);
    else if (type === MB.nogo) out.nogo = shapes(at, hl, p, len, 8);
    else if (type === MB.nomop) out.nomop = shapes(at, hl, p, len, 8);
    else if (type === MB.rooms) { for (i = 0; hl >= 12 && i < len && i < d.getUint32(at + 8, true); i++) if (u[p + i]) out.jobRooms.push(u[p + i]); }
    else if (type === MB.mop) mask = [p, len];
    else if (type === MB.carpet) carpet = [p, len];
    at = p + len;
  }
  if (!m) return null;
  function image(h, hl, p, len) {
    // Newer robots put a count before the four sizes; the longest headers
    // have them at the end.
    var o = [8 + (hl > 24 ? 4 : 0), hl - 16], k, w, ht;
    for (k = 0; k < 2; k++) {
      if (o[k] < 8 || o[k] + 16 > hl) continue;
      ht = d.getInt32(h + o[k] + 8, true); w = d.getInt32(h + o[k] + 12, true);
      if (w > 0 && ht > 0 && w <= 4096 && ht <= 4096 && w * ht <= len) {
        return {top: d.getInt32(h + o[k], true), left: d.getInt32(h + o[k] + 4, true), w: w, h: ht, p: p};
      }
    }
    return null;
  }
  var w = out.w = m.w, h = out.h = m.h, cells = out.cells = new Uint8Array(w * h), rug = carpet && carpet[1] === w * h ? new Uint8Array(w * h) : null, seen = {}, x, y, v;
  out.x0 = m.left * 50; out.y0 = m.top * 50;
  for (y = 0; y < h; y++) for (x = 0; x < w; x++) {
    var from = (h - 1 - y) * w + x, to = y * w + x;
    v = u[m.p + from];
    // 0 outside, 1 wall, 255 floor; else the low bits say what it is.
    if (v === 0) continue;
    if (v === 1 || v !== 255 && (v & 7) === 1) cells[to] = 1;
    else if (v !== 255 && (v & 7) === 7 && v >> 3) { cells[to] = 16 + (v >> 3); seen[v >> 3] = 1; }
    else cells[to] = 2;
    if (rug) rug[to] = u[carpet[0] + from];
  }
  out.carpet = rug;
  for (v in seen) out.rooms.push({id: +v, name: ''});
  // The stretches driven with the mop down, one mark a point.
  if (mask) {
    var run = null;
    for (i = 0; i < out.path.length && i < mask[1]; i++) {
      if (u[mask[0] + i]) { if (!run) out.mopPath.push(run = []); run.push(out.path[i]); } else run = null;
    }
  }
  if (bot && bot.x != null) {
    // Old firmware sends no heading; the last step of the path gives one.
    var l = out.path.length, e = out.path[l - 1], b = out.path[l - 2];
    if (bot.a == null) bot.a = b ? Math.atan2(e[1] - b[1], e[0] - b[0]) * 180 / Math.PI : 0;
    out.robot = bot;
  }
  return out;
}

// How much of each room the path has covered, 0 to 1: rooms already cleaned
// are told apart from those still to come by it.
function covered(m) {
  if (m._c) return m._c;
  var w = m.w, h = m.h, was = new Uint8Array(w * h), all = {}, hit = {}, i, j, v, r = 3;
  for (i = 0; i < w * h; i++) if ((v = m.cells[i]) >= 16) all[v - 16] = (all[v - 16] || 0) + 1;
  for (i = 1; i < m.path.length; i++) {
    var a = CM.mm2c(m, m.path[i - 1][0], m.path[i - 1][1]), b = CM.mm2c(m, m.path[i][0], m.path[i][1]), n = Math.max(1, Math.ceil(Math.hypot(b[0] - a[0], b[1] - a[1]) / 2));
    if (n > 200) continue; // carried
    for (j = 0; j <= n; j++) {
      var cx = Math.floor(a[0] + (b[0] - a[0]) * j / n), cy = Math.floor(a[1] + (b[1] - a[1]) * j / n), x, y;
      for (y = Math.max(0, cy - r); y <= cy + r && y < h; y++) for (x = Math.max(0, cx - r); x <= cx + r && x < w; x++) {
        v = m.cells[y * w + x];
        if (v >= 16 && !was[y * w + x]) { was[y * w + x] = 1; hit[v - 16] = (hit[v - 16] || 0) + 1; }
      }
    }
  }
  for (v in all) all[v] = (hit[v] || 0) / all[v];
  return (m._c = all);
}

// ---- Drawing ----------------------------------------------------------------
// Draws one map into an element and turns touches into choices:
//
//   {w, h, x0, y0, cells: Uint8Array(w*h), rooms: [{id, name}], path: [[x, y]...],
//    mopPath: [path...], robot: {x, y, a}, dock: {x, y, a}, walls: [[x1, y1, x2, y2]...],
//    nogo: [[x1, y1 ... x4, y4]...], nomop: [...], zones: [[x1, y1, x2, y2]...], target: [x, y],
//    carpet: Uint8Array(w*h) or null}
//
// A cell is 50 mm and holds 0 outside, 1 wall, 2 floor without a room, or
// 16 + the room's id, the top row first; cell (0, 0)'s top-left corner is at
// x0, y0 + h * 50. An angle is in degrees, 0 along +x, counter-clockwise.
//
// Nothing is kept in the DOM between draws but the two canvases: the zoom,
// the pan, the turn and every choice live in the options object the page
// hands to mount(), so a redraw of the page loses nothing.
//
//   CM.mount(el, {
//     map, view: {k, x, y, rot},         zoom (1 = whole map), pan in px, quarter turns
//     mode: 'room' | 'zone' | 'goto' | 'view',
//     sel: [room ids, in order], zones: [[x1, y1, x2, y2]...] in mm, zsel: index or -1,
//     target: [x, y] or null,
//     job: {rooms: [ids], done: [ids]} or null,   what the robot is cleaning now
//     live: bool, off: bool, lang: string,
//     on: {change(), room(id), zone(), target(), bad(key)}
//   })
var CM = (function () {
  var CELL = 50, ROOM0 = 16, NCOL = 6, PAD = 14, MAXK = 6, MINZ = 500, MAXZONES = 5;
  var TOK = ['--bg', '--card', '--text', '--sub', '--accent', '--btn', '--tint', '--bad', '--badbg', '--dusk', '--duskbg',
    '--m-floor', '--m-wall', '--m-sel', '--m-ink', '--m-halo', '--m-off', '--m-path', '--m-swath', '--m-mop', '--m-carpet', '--m-bot', '--m-botl',
    '--m-r1', '--m-r2', '--m-r3', '--m-r4', '--m-r5', '--m-r6'];
  var css = {}, cssKey = '';
  var still = window.matchMedia ? window.matchMedia('(prefers-reduced-motion: reduce)') : {matches: false};

  // Colours come from the style sheet, never from here.
  function readCss() {
    var cs = getComputedStyle(document.documentElement), k = '';
    TOK.forEach(function (n) { css[n] = cs.getPropertyValue(n).trim(); k += css[n]; });
    if (k === cssKey) return false;
    cssKey = k;
    return true;
  }
  function rgb(s) {
    var m = /^#(..)(..)(..)$/.exec(s);
    if (m) return [parseInt(m[1], 16), parseInt(m[2], 16), parseInt(m[3], 16), 1];
    m = /rgba?\(([^)]+)\)/.exec(s);
    if (!m) return [128, 128, 128, 1];
    var p = m[1].split(/[\s,\/]+/).map(Number);
    return [p[0], p[1], p[2], p[3] == null ? 1 : p[3]];
  }
  function mix(a, b, t) { return [a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t, 1]; }

  // A step on the screen (x right, y up) as a step on the map, which may be
  // turned by quarter turns clockwise.
  function scr2map(rot, dx, dy) { return rot === 0 ? [dx, dy] : rot === 1 ? [-dy, dx] : rot === 2 ? [-dx, -dy] : [dy, -dx]; }
  function mm2c(m, x, y) { return [(x - m.x0) / CELL, m.h - (y - m.y0) / CELL]; }
  function c2mm(m, cx, cy) { return [m.x0 + cx * CELL, m.y0 + (m.h - cy) * CELL]; }

  // What is worked out once per map: the box that holds it, and for each
  // room a colour unlike its neighbours' and the cell its name sits on.
  function prep(m) {
    if (m._p) return m._p;
    var w = m.w, h = m.h, c = m.cells, x, y, v, i, R = {}, x1 = w, y1 = h, x2 = 0, y2 = 0;
    for (y = 0; y < h; y++) for (x = 0; x < w; x++) {
      v = c[y * w + x];
      if (!v) continue;
      if (x < x1) x1 = x; if (x > x2) x2 = x; if (y < y1) y1 = y; if (y > y2) y2 = y;
      if (v < ROOM0) continue;
      var r = R[v - ROOM0] || (R[v - ROOM0] = {n: 0, sx: 0, sy: 0, x1: w, y1: h, x2: 0, y2: 0, nb: {}});
      r.n++; r.sx += x; r.sy += y;
      if (x < r.x1) r.x1 = x; if (x > r.x2) r.x2 = x; if (y < r.y1) r.y1 = y; if (y > r.y2) r.y2 = y;
      // Neighbours: the next room to the right and below, across a wall.
      for (var d = 0; d < 2; d++) for (i = 1; i <= 6; i++) {
        var nx = x + (d ? 0 : i), ny = y + (d ? i : 0);
        if (nx >= w || ny >= h) break;
        var o = c[ny * w + nx];
        if (o === v) break;
        if (o >= ROOM0) { r.nb[o - ROOM0] = 1; (R[o - ROOM0] || (R[o - ROOM0] = {n: 0, sx: 0, sy: 0, x1: w, y1: h, x2: 0, y2: 0, nb: {}})).nb[v - ROOM0] = 1; break; }
      }
    }
    if (x2 < x1) { x1 = y1 = 0; x2 = w - 1; y2 = h - 1; }
    var used = [0, 0, 0, 0, 0, 0];
    var ids = Object.keys(R).map(Number).sort(function (a, b) { return Object.keys(R[b].nb).length - Object.keys(R[a].nb).length || a - b; });
    ids.forEach(function (id) {
      // A colour no neighbour has, and of those the one used least so far.
      var taken = {}, col = -1, k;
      for (var n in R[id].nb) if (R[n].col != null) taken[R[n].col] = 1;
      for (k = 0; k < NCOL; k++) if (!taken[k] && (col < 0 || used[k] < used[col])) col = k;
      if (col < 0) col = id % NCOL;
      used[col]++;
      R[id].col = col;
      // The name goes on the room's own cell nearest its middle.
      var gx = R[id].sx / R[id].n, gy = R[id].sy / R[id].n, best = 1e9;
      for (y = R[id].y1; y <= R[id].y2; y += 2) for (x = R[id].x1; x <= R[id].x2; x += 2) {
        if (c[y * w + x] !== id + ROOM0) continue;
        var dd = (x - gx) * (x - gx) + (y - gy) * (y - gy);
        if (dd < best) { best = dd; R[id].lx = x + .5; R[id].ly = y + .5; }
      }
    });
    return (m._p = {x1: x1, y1: y1, x2: x2 + 1, y2: y2 + 1, R: R});
  }

  // The cells as a picture, one pixel a cell; drawn enlarged without
  // smoothing, so that a cell stays a square.
  function raster(m, o) {
    var key = cssKey + '|' + o.sel.join(',') + '|' + (o.job ? o.job.rooms.join(',') : '-');
    if (m._r && m._rk === key) return m._r;
    var p = prep(m), w = m.w, h = m.h, c = m.cells, cv = m._r || document.createElement('canvas');
    cv.width = w; cv.height = h;
    var g = cv.getContext('2d'), im = g.createImageData(w, h), d = im.data, i, v, id, col;
    var rug = rgb(css['--m-carpet']), floor = rgb(css['--m-floor']), wall = rgb(css['--m-wall']), acc = rgb(css['--accent']), line = rgb(css['--m-sel']), room = [];
    for (i = 1; i <= NCOL; i++) room.push(rgb(css['--m-r' + i]));
    var selAt = {}, inJob = null;
    o.sel.forEach(function (s) { selAt[s] = 1; });
    if (o.job && o.job.rooms.length) { inJob = {}; o.job.rooms.forEach(function (s) { inJob[s] = 1; }); }
    for (i = 0; i < w * h; i++) {
      v = c[i];
      if (!v) continue;
      if (v === 1) col = wall;
      else if (v < ROOM0) col = floor;
      else {
        id = v - ROOM0;
        col = room[p.R[id].col];
        // Rooms that aren't part of this cleaning step back.
        if (inJob && !inJob[id]) col = mix(col, floor, .72);
        if (selAt[id]) {
          var x = i % w, y = (i - x) / w;
          var edge = c[i - 1] !== v || c[i + 1] !== v || c[i - w] !== v || c[i + w] !== v ||
            c[i - 2] !== v || c[i + 2] !== v || c[i - 2 * w] !== v || c[i + 2 * w] !== v;
          col = edge && x > 1 && y > 1 ? line : mix(col, acc, .3);
        }
      }
      // Carpets show as a weave.
      if (m.carpet && m.carpet[i] && v > 1 && (i % w + Math.floor(i / w)) % 3 === 0) col = mix(col, rug, rug[3]);
      d[i * 4] = col[0]; d[i * 4 + 1] = col[1]; d[i * 4 + 2] = col[2]; d[i * 4 + 3] = 255;
    }
    g.putImageData(im, 0, 0);
    m._r = cv; m._rk = key;
    return cv;
  }

  // ---- From cells to the screen and back ----
  function geo(st) {
    var o = st.o, p = prep(o.map), odd = o.view.rot & 1;
    var bw = p.x2 - p.x1, bh = p.y2 - p.y1;
    var fit = Math.min((st.W - 2 * PAD) / (odd ? bh : bw), (st.H - 2 * PAD) / (odd ? bw : bh));
    var a = o.view.rot * Math.PI / 2;
    return {s: fit * o.view.k, cos: Math.round(Math.cos(a)), sin: Math.round(Math.sin(a)), bx: (p.x1 + p.x2) / 2, by: (p.y1 + p.y2) / 2,
      tx: st.W / 2 + o.view.x, ty: st.H / 2 + o.view.y, fit: fit, bw: odd ? bh : bw, bh: odd ? bw : bh};
  }
  function toScr(g, cx, cy) {
    var x = (cx - g.bx) * g.s, y = (cy - g.by) * g.s;
    return [g.tx + x * g.cos - y * g.sin, g.ty + x * g.sin + y * g.cos];
  }
  function toCell(g, sx, sy) {
    var x = sx - g.tx, y = sy - g.ty;
    return [(x * g.cos + y * g.sin) / g.s + g.bx, (-x * g.sin + y * g.cos) / g.s + g.by];
  }
  function inCells(ctx, st, g) {
    var d = st.dpr, s = g.s * d;
    ctx.setTransform(s * g.cos, s * g.sin, -s * g.sin, s * g.cos, d * (g.tx - (g.bx * g.cos - g.by * g.sin) * g.s), d * (g.ty - (g.bx * g.sin + g.by * g.cos) * g.s));
  }
  function inPx(ctx, st) { ctx.setTransform(st.dpr, 0, 0, st.dpr, 0, 0); }
  // The map can't be pushed out of sight.
  function clamp(st) {
    var v = st.o.view, g = geo(st);
    var mx = Math.max(0, (g.bw * g.s - st.W) / 2 + PAD * 2), my = Math.max(0, (g.bh * g.s - st.H) / 2 + PAD * 2);
    v.x = Math.max(-mx, Math.min(mx, v.x)); v.y = Math.max(-my, Math.min(my, v.y));
  }
  function zoomAt(st, f, sx, sy) {
    var v = st.o.view, g = geo(st), c = toCell(g, sx, sy), was = v.k;
    v.k = Math.max(1, Math.min(MAXK, v.k * f));
    if (v.k === 1) { v.x = v.y = 0; } else {
      var p = toScr(geo(st), c[0], c[1]);
      v.x += sx - p[0]; v.y += sy - p[1];
    }
    clamp(st);
    // The page draws the frame differently once the map is enlarged.
    if ((was > 1) !== (v.k > 1)) st.o.on.change();
  }

  function poly(ctx, m, q) {
    ctx.beginPath();
    for (var i = 0; i < q.length; i += 2) { var c = mm2c(m, q[i], q[i + 1]); if (i) ctx.lineTo(c[0], c[1]); else ctx.moveTo(c[0], c[1]); }
    ctx.closePath();
  }
  function line(ctx, m, pts) {
    ctx.beginPath();
    for (var i = 0; i < pts.length; i++) { var c = mm2c(m, pts[i][0], pts[i][1]); if (i) ctx.lineTo(c[0], c[1]); else ctx.moveTo(c[0], c[1]); }
  }
  function font(px, w) { return w + ' ' + px + 'px -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, "PingFang TC", "Noto Sans CJK TC", "Microsoft JhengHei", sans-serif'; }

  // ---- The layers, bottom to top ----
  // Base: cells, what was mopped, what was swept, carpets, no-mop and no-go
  // areas, virtual walls, the path's line, the zones of the running job,
  // the dock, the rooms' names.
  function drawBase(st) {
    var o = st.o, m = o.map, ctx = st.bx, g = geo(st), px = 1 / g.s, i, c;
    inPx(ctx, st);
    ctx.clearRect(0, 0, st.W, st.H);
    inCells(ctx, st, g);
    ctx.imageSmoothingEnabled = false;
    ctx.drawImage(raster(m, o), 0, 0);
    ctx.lineJoin = ctx.lineCap = 'round';
    (m.mopPath || []).forEach(function (q) { line(ctx, m, q); ctx.strokeStyle = css['--m-mop']; ctx.lineWidth = 6.2; ctx.stroke(); });
    if (m.path && m.path.length > 1) { line(ctx, m, m.path); ctx.strokeStyle = css['--m-swath']; ctx.lineWidth = 6.8; ctx.stroke(); }
    (m.nomop || []).forEach(function (q) {
      poly(ctx, m, q); ctx.fillStyle = css['--duskbg']; ctx.fill();
      ctx.setLineDash([5 * px, 4 * px]); ctx.strokeStyle = css['--dusk']; ctx.lineWidth = 1.6 * px; ctx.stroke(); ctx.setLineDash([]);
    });
    (m.nogo || []).forEach(function (q) {
      poly(ctx, m, q); ctx.fillStyle = css['--badbg']; ctx.fill();
      ctx.strokeStyle = css['--bad']; ctx.lineWidth = 1.6 * px; ctx.stroke();
    });
    (m.walls || []).forEach(function (q) {
      line(ctx, m, [[q[0], q[1]], [q[2], q[3]]]); ctx.strokeStyle = css['--bad']; ctx.lineWidth = 2.6 * px; ctx.stroke();
    });
    if (m.path && m.path.length > 1) { line(ctx, m, m.path); ctx.strokeStyle = css['--m-path']; ctx.lineWidth = 1.1 * px; ctx.stroke(); }
    if (o.job) (m.zones || []).forEach(function (q) {
      poly(ctx, m, [q[0], q[1], q[2], q[1], q[2], q[3], q[0], q[3]]); ctx.fillStyle = css['--tint']; ctx.fill();
      ctx.setLineDash([6 * px, 4 * px]); ctx.strokeStyle = css['--accent']; ctx.lineWidth = 1.6 * px; ctx.stroke(); ctx.setLineDash([]);
    });
    inPx(ctx, st);
    if (m.dock) {
      c = mm2c(m, m.dock.x, m.dock.y); c = toScr(g, c[0], c[1]);
      ctx.fillStyle = css['--text']; ctx.beginPath(); ctx.arc(c[0], c[1], 8.5, 0, 7); ctx.fill();
      ctx.fillStyle = css['--card']; ctx.beginPath();
      [[.8, -5], [-3.4, .9], [-.4, .9], [-.9, 5], [3.4, -1], [.3, -1]].forEach(function (p, n) { if (n) ctx.lineTo(c[0] + p[0], c[1] + p[1]); else ctx.moveTo(c[0] + p[0], c[1] + p[1]); });
      ctx.closePath(); ctx.fill();
    }
    // Names stay upright whichever way the map is turned.
    var p = prep(m), order = {}, done = {};
    o.sel.forEach(function (id, n) { order[id] = n + 1; });
    if (o.job) (o.job.done || []).forEach(function (id) { done[id] = 1; });
    ctx.textAlign = 'center'; ctx.textBaseline = 'middle';
    // A name steps aside when the robot is standing on it.
    var bot = m.robot ? toScr(g, mm2c(m, m.robot.x, m.robot.y)[0], mm2c(m, m.robot.x, m.robot.y)[1]) : null, botR = Math.max(8, 3.5 * g.s) + 3;
    (m.rooms || []).forEach(function (rm) {
      var r = p.R[rm.id];
      if (!r) return;
      var at = toScr(g, r.lx, r.ly), odd = o.view.rot & 1;
      var roomW = ((odd ? r.y2 - r.y1 : r.x2 - r.x1) + 1) * g.s, y = at[1];
      ctx.font = font(12, 600);
      var fits = ctx.measureText(rm.name).width < roomW - 8;
      if (order[rm.id]) {
        var by = fits ? y - 9 : y;
        ctx.fillStyle = css['--btn']; ctx.beginPath(); ctx.arc(at[0], by, 10, 0, 7); ctx.fill();
        ctx.fillStyle = '#fff'; ctx.font = font(12, 700); ctx.fillText(order[rm.id], at[0], by + .5);
        y += 10;
      }
      if (!fits) return;
      ctx.font = font(12, 600);
      ctx.fillStyle = css['--m-ink'];
      ctx.globalAlpha = o.job && o.job.rooms.length && o.job.rooms.indexOf(rm.id) < 0 ? .66 : 1;
      var name = (done[rm.id] ? '✓ ' : '') + rm.name;
      if (bot && Math.abs(bot[0] - at[0]) < ctx.measureText(name).width / 2 + botR && Math.abs(bot[1] - y) < 8 + botR) {
        // Below the robot if the room has that much floor left, else above it.
        var e1 = toScr(g, r.x1, r.y1)[1], e2 = toScr(g, r.x2 + 1, r.y2 + 1)[1], lo = Math.min(e1, e2) + 9, hi = Math.max(e1, e2) - 9;
        y = bot[1] + botR + 9 <= hi ? bot[1] + botR + 9 : bot[1] - botR - 9 >= lo ? bot[1] - botR - 9 : y;
      }
      ctx.lineJoin = 'round'; ctx.lineWidth = 3; ctx.strokeStyle = css['--m-halo']; ctx.strokeText(name, at[0], y);
      ctx.fillText(name, at[0], y);
      ctx.globalAlpha = 1;
    });
  }

  // Top: the zones and the spot being chosen, and the robot. Drawn on its
  // own canvas, so that the robot's ring can move without redrawing the map.
  function drawTop(st, now) {
    var o = st.o, m = o.map, ctx = st.tx, g = geo(st), px = 1 / g.s, c, i;
    inPx(ctx, st);
    ctx.clearRect(0, 0, st.W, st.H);
    if (o.mode === 'zone') {
      inCells(ctx, st, g);
      o.zones.forEach(function (q, n) {
        poly(ctx, m, [q[0], q[1], q[2], q[1], q[2], q[3], q[0], q[3]]);
        ctx.fillStyle = css['--tint']; ctx.fill();
        ctx.strokeStyle = css['--accent']; ctx.lineWidth = (n === o.zsel ? 2.4 : 1.6) * px; ctx.stroke();
      });
      inPx(ctx, st);
      o.zones.forEach(function (q, n) {
        var cs = corners(m, g, q), tl = [Math.min(cs[0][0], cs[2][0]), Math.min(cs[0][1], cs[2][1])];
        if (n === o.zsel) cs.forEach(function (p) {
          ctx.fillStyle = '#fff'; ctx.strokeStyle = css['--btn']; ctx.lineWidth = 2.5;
          ctx.beginPath(); ctx.arc(p[0], p[1], 7, 0, 7); ctx.fill(); ctx.stroke();
        });
        ctx.fillStyle = css['--btn']; ctx.beginPath(); ctx.arc(tl[0] + 14, tl[1] + 14, 9, 0, 7); ctx.fill();
        ctx.fillStyle = '#fff'; ctx.font = font(12, 700); ctx.textAlign = 'center'; ctx.textBaseline = 'middle'; ctx.fillText(n + 1, tl[0] + 14, tl[1] + 14.5);
      });
    }
    var tg = o.mode === 'goto' ? o.target : o.job && m.target;
    if (tg) {
      c = mm2c(m, tg[0], tg[1]); c = toScr(g, c[0], c[1]);
      ctx.fillStyle = css['--btn']; ctx.strokeStyle = '#fff'; ctx.lineWidth = 2;
      ctx.beginPath(); ctx.moveTo(c[0], c[1]);
      ctx.bezierCurveTo(c[0] - 4, c[1] - 7, c[0] - 10, c[1] - 11, c[0] - 10, c[1] - 18);
      ctx.arc(c[0], c[1] - 18, 10, Math.PI, 0);
      ctx.bezierCurveTo(c[0] + 10, c[1] - 11, c[0] + 4, c[1] - 7, c[0], c[1]);
      ctx.fill(); ctx.stroke();
      ctx.fillStyle = '#fff'; ctx.beginPath(); ctx.arc(c[0], c[1] - 18, 3.6, 0, 7); ctx.fill();
    }
    if (!m.robot) return;
    // The robot glides to where the last map put it.
    var want = mm2c(m, m.robot.x, m.robot.y), at = st.bot || (st.bot = {x: want[0], y: want[1], a: m.robot.a});
    if (still.matches || Math.abs(want[0] - at.x) + Math.abs(want[1] - at.y) > 30) { at.x = want[0]; at.y = want[1]; at.a = m.robot.a; }
    else {
      at.x += (want[0] - at.x) * .18; at.y += (want[1] - at.y) * .18;
      var da = ((m.robot.a - at.a + 540) % 360) - 180;
      at.a += da * .2;
    }
    c = toScr(g, at.x, at.y);
    var r = Math.max(8, 3.5 * g.s), ang = -at.a * Math.PI / 180 + o.view.rot * Math.PI / 2;
    if (o.live && !o.off) {
      // The ring: once every 2.6 s, only while the robot reports that it cleans.
      var ph = still.matches ? .45 : (now % 2600) / 2600;
      ctx.strokeStyle = css['--dusk']; ctx.lineWidth = 2; ctx.globalAlpha = (1 - ph) * .8;
      ctx.beginPath(); ctx.arc(c[0], c[1], r * (1.15 + ph * 1.5), 0, 7); ctx.stroke(); ctx.globalAlpha = 1;
    }
    ctx.fillStyle = o.off ? css['--m-off'] : css['--m-bot']; ctx.strokeStyle = css['--m-botl']; ctx.lineWidth = 1.6;
    if (o.off) ctx.setLineDash([3, 3]);
    ctx.beginPath(); ctx.arc(c[0], c[1], r, 0, 7); ctx.fill(); ctx.stroke(); ctx.setLineDash([]);
    ctx.beginPath(); ctx.arc(c[0] + Math.cos(ang) * r * .3, c[1] + Math.sin(ang) * r * .3, r * .34, 0, 7); ctx.stroke();
  }
  function corners(m, g, q) {
    return [[q[0], q[3]], [q[2], q[3]], [q[2], q[1]], [q[0], q[1]]].map(function (p) { var c = mm2c(m, p[0], p[1]); return toScr(g, c[0], c[1]); });
  }

  function size(st) {
    var r = st.host.getBoundingClientRect(), d = Math.min(3, window.devicePixelRatio || 1);
    if (r.width === st.W && r.height === st.H && d === st.dpr) return false;
    st.W = r.width; st.H = r.height; st.dpr = d;
    [st.base, st.top].forEach(function (c) { c.width = Math.round(r.width * d); c.height = Math.round(r.height * d); });
    return true;
  }
  function redraw(st) {
    if (!st.W || !st.o.map) return;
    drawBase(st);
    drawTop(st, performance.now());
  }
  function loop(st) {
    if (st.raf) return;
    st.raf = requestAnimationFrame(function tick(now) {
      st.raf = 0;
      if (!document.contains(st.host) || !st.o.map) return;
      drawTop(st, now);
      var m = st.o.map, w = m.robot && mm2c(m, m.robot.x, m.robot.y);
      var moving = w && st.bot && Math.abs(w[0] - st.bot.x) + Math.abs(w[1] - st.bot.y) > .05;
      if ((st.o.live && !st.o.off && !still.matches || moving) && !document.hidden) st.raf = requestAnimationFrame(tick);
    });
  }

  // ---- Touches ----
  function at(st, e) { var r = st.host.getBoundingClientRect(); return [e.clientX - r.left, e.clientY - r.top]; }
  function zoneHit(st, p) {
    var o = st.o, g = geo(st), i, j;
    if (o.zsel >= 0 && o.zones[o.zsel]) {
      var cs = corners(o.map, g, o.zones[o.zsel]);
      for (j = 0; j < 4; j++) if (Math.hypot(cs[j][0] - p[0], cs[j][1] - p[1]) < 22) return {z: o.zsel, corner: j};
    }
    var c = toCell(g, p[0], p[1]), mm = c2mm(o.map, c[0], c[1]);
    for (i = o.zones.length - 1; i >= 0; i--) {
      var q = o.zones[i];
      if (mm[0] >= q[0] && mm[0] <= q[2] && mm[1] >= q[1] && mm[1] <= q[3]) return {z: i};
    }
    return null;
  }
  function norm(q) { return [Math.min(q[0], q[2]), Math.min(q[1], q[3]), Math.max(q[0], q[2]), Math.max(q[1], q[3])].map(function (v) { return Math.round(v / 50) * 50; }); }
  function bind(st) {
    var el = st.top, ptr = {}, n = 0, drag = null, start = null, moved = false, pinch = 0;
    el.addEventListener('pointerdown', function (e) {
      if (e.button) return;
      var o = st.o, p = at(st, e);
      ptr[e.pointerId] = p; n = Object.keys(ptr).length;
      try { el.setPointerCapture(e.pointerId); } catch (x) { /* not everywhere */ }
      if (n === 2) {
        // A second finger always moves and zooms; a zone being drawn is dropped.
        if (drag && drag.k === 'draw') { o.zones.splice(drag.z, 1); o.zsel = -1; o.on.zone(); }
        drag = null; pinch = 0;
        return;
      }
      start = p; moved = false; drag = null;
      if (o.mode === 'zone') {
        var h = zoneHit(st, p), g = geo(st), c = toCell(g, p[0], p[1]), mm = c2mm(o.map, c[0], c[1]);
        if (h && h.corner != null) drag = {k: 'size', z: h.z, corner: h.corner};
        else if (h) { drag = {k: 'move', z: h.z, mm: mm, q: o.zones[h.z].slice()}; if (o.zsel !== h.z) { o.zsel = h.z; o.on.zone(); } }
        else if (o.zones.length < MAXZONES) drag = {k: 'new', mm: mm};
      } else if (o.view.k > 1) drag = {k: 'pan'};
    });
    el.addEventListener('pointermove', function (e) {
      if (!ptr[e.pointerId]) return;
      var o = st.o, p = at(st, e), was = ptr[e.pointerId], g, c, mm, q;
      ptr[e.pointerId] = p;
      if (n === 2) {
        var ids = Object.keys(ptr), a = ptr[ids[0]], b = ptr[ids[1]], dist = Math.hypot(a[0] - b[0], a[1] - b[1]);
        if (pinch) zoomAt(st, dist / pinch, (a[0] + b[0]) / 2, (a[1] + b[1]) / 2);
        pinch = dist;
        o.view.x += (p[0] - was[0]) / 2; o.view.y += (p[1] - was[1]) / 2;
        clamp(st); redraw(st);
        return;
      }
      if (!start || !drag) return;
      if (!moved && Math.hypot(p[0] - start[0], p[1] - start[1]) < 8) return;
      moved = true;
      if (drag.k === 'pan') { o.view.x += p[0] - was[0]; o.view.y += p[1] - was[1]; clamp(st); redraw(st); return; }
      g = geo(st); c = toCell(g, p[0], p[1]); mm = c2mm(o.map, c[0], c[1]);
      if (drag.k === 'new') {
        o.zones.push([drag.mm[0], drag.mm[1], mm[0], mm[1]]);
        drag = {k: 'draw', z: o.zones.length - 1, mm: drag.mm};
        o.zsel = drag.z;
      }
      if (drag.k === 'draw') o.zones[drag.z] = norm([drag.mm[0], drag.mm[1], mm[0], mm[1]]);
      else if (drag.k === 'move') {
        q = drag.q;
        o.zones[drag.z] = norm([q[0] + mm[0] - drag.mm[0], q[1] + mm[1] - drag.mm[1], q[2] + mm[0] - drag.mm[0], q[3] + mm[1] - drag.mm[1]]);
      } else if (drag.k === 'size') {
        // The corner under the finger moves; the one across stays.
        q = o.zones[drag.z];
        var k = drag.corner, fx = k === 0 || k === 3 ? q[2] : q[0], fy = k < 2 ? q[1] : q[3];
        var nx = Math.abs(mm[0] - fx) < MINZ ? fx + (mm[0] < fx ? -MINZ : MINZ) : mm[0], ny = Math.abs(mm[1] - fy) < MINZ ? fy + (mm[1] < fy ? -MINZ : MINZ) : mm[1];
        var nq = norm([fx, fy, nx, ny]);
        // Which corner it is now, after crossing over.
        drag.corner = (nx < fx ? (ny > fy ? 0 : 3) : (ny > fy ? 1 : 2));
        o.zones[drag.z] = nq;
      }
      drawTop(st, performance.now());
    });
    function end(e) {
      if (!ptr[e.pointerId]) return;
      var o = st.o, p = ptr[e.pointerId];
      delete ptr[e.pointerId]; n = Object.keys(ptr).length; pinch = 0;
      if (n || e.type === 'pointercancel') { drag = null; if (!n) o.on.change(); return; }
      if (drag && drag.k === 'draw') {
        var q = o.zones[drag.z];
        // Too small to be meant: taken back.
        if (q[2] - q[0] < MINZ || q[3] - q[1] < MINZ) { o.zones.splice(drag.z, 1); o.zsel = -1; }
        o.on.zone();
      } else if (drag && (drag.k === 'move' || drag.k === 'size') && moved) o.on.zone();
      else if (!moved && start) tap(st, p);
      else o.on.change();
      drag = null; start = null;
    }
    el.addEventListener('pointerup', end);
    el.addEventListener('pointercancel', end);
    el.addEventListener('dblclick', function (e) { var p = at(st, e); zoomAt(st, e.shiftKey ? .5 : 2, p[0], p[1]); redraw(st); });
    // A trackpad's pinch comes as a wheel with ctrlKey; a plain wheel scrolls the page.
    el.addEventListener('wheel', function (e) {
      if (!e.ctrlKey && !e.metaKey) return;
      e.preventDefault();
      var p = at(st, e);
      zoomAt(st, Math.exp(-e.deltaY / 200), p[0], p[1]); redraw(st);
    }, {passive: false});
    // Keys, for the map itself: + and - zoom, 0 shows all, arrows move the
    // enlarged map, the chosen zone (Shift: its size) or the spot.
    st.host.addEventListener('keydown', function (e) {
      var o = st.o, k = e.key, dx = k === 'ArrowLeft' ? -1 : k === 'ArrowRight' ? 1 : 0, dy = k === 'ArrowUp' ? 1 : k === 'ArrowDown' ? -1 : 0;
      if (k === '+' || k === '=') zoomAt(st, 1.5, st.W / 2, st.H / 2);
      else if (k === '-') zoomAt(st, 1 / 1.5, st.W / 2, st.H / 2);
      else if (k === '0') { o.view.k = 1; o.view.x = o.view.y = 0; o.on.change(); }
      else if (!dx && !dy) return;
      else if (o.mode === 'zone' && o.zones[o.zsel]) {
        var q = o.zones[o.zsel], d = 100, mv = scr2map(o.view.rot, dx, dy), odd = o.view.rot & 1;
        // Shift: right is wider and down is taller, as they look on the screen.
        var gw = (odd ? -dy : dx) * d, gh = (odd ? dx : -dy) * d;
        o.zones[o.zsel] = e.shiftKey ? [q[0], q[1], q[0] + Math.max(MINZ, q[2] - q[0] + gw), q[1] + Math.max(MINZ, q[3] - q[1] + gh)] :
          [q[0] + mv[0] * d, q[1] + mv[1] * d, q[2] + mv[0] * d, q[3] + mv[1] * d];
        o.on.zone();
      } else if (o.mode === 'goto' && o.target) {
        var s = e.shiftKey ? 500 : 100, tv = scr2map(o.view.rot, dx, dy);
        o.target = [o.target[0] + tv[0] * s, o.target[1] + tv[1] * s];
        o.on.target(o.target);
      } else if (o.view.k > 1) { o.view.x -= dx * 40; o.view.y += dy * 40; clamp(st); }
      else return;
      e.preventDefault();
      redraw(st);
    });
  }
  function cellAt(m, c) {
    var x = Math.floor(c[0]), y = Math.floor(c[1]);
    return x < 0 || y < 0 || x >= m.w || y >= m.h ? 0 : m.cells[y * m.w + x];
  }
  function tap(st, p) {
    var o = st.o, g = geo(st), c = toCell(g, p[0], p[1]), v = cellAt(o.map, c);
    if (o.mode === 'room') {
      // A tap on a thin wall or a table leg still means the room around it.
      for (var r = 1; v < ROOM0 && r <= 3; r++) for (var a = 0; a < 8 && v < ROOM0; a++) v = cellAt(o.map, [c[0] + Math.cos(a * Math.PI / 4) * r, c[1] + Math.sin(a * Math.PI / 4) * r]);
      if (v >= ROOM0) o.on.room(v - ROOM0);
    } else if (o.mode === 'goto') {
      if (v >= 2) o.on.target(c2mm(o.map, c[0], c[1]).map(Math.round)); else o.on.bad('gotoBad');
    } else if (o.mode === 'zone') {
      var h = zoneHit(st, p), z = h ? h.z : -1;
      if (z !== o.zsel) { o.zsel = z; o.on.zone(); }
    }
  }

  function mount(host, o) {
    var st = host._cm;
    if (!st) {
      st = host._cm = {host: host, base: document.createElement('canvas'), top: document.createElement('canvas')};
      st.top.style.cssText = 'position:absolute;inset:0';
      host.appendChild(st.base); host.appendChild(st.top);
      st.bx = st.base.getContext('2d'); st.tx = st.top.getContext('2d');
      st.o = o;
      bind(st);
      if (window.ResizeObserver) new ResizeObserver(function () { if (size(st)) redraw(st); }).observe(host);
    }
    if (st.o.map !== o.map) st.bot = null;
    st.o = o;
    readCss();
    size(st);
    if (!o.map) { inPx(st.bx, st); st.bx.clearRect(0, 0, st.W, st.H); inPx(st.tx, st); st.tx.clearRect(0, 0, st.W, st.H); return; }
    clamp(st);
    redraw(st);
    loop(st);
  }
  // A new zone for somebody who can't drag: 1.5 m square, in the middle of
  // what is on screen.
  function newZone(o) {
    var p = prep(o.map), c = c2mm(o.map, (p.x1 + p.x2) / 2, (p.y1 + p.y2) / 2), n = o.zones.length * 300;
    return norm([c[0] - 750 + n, c[1] - 750 - n, c[0] + 750 + n, c[1] + 750 - n]);
  }
  // The middle of a room, in mm: where "go to this room" leads.
  function roomSpot(m, id) { var r = prep(m).R[id]; return r ? c2mm(m, r.lx, r.ly).map(Math.round) : null; }
  // The room a spot is in, or -1.
  function roomAt(m, x, y) { var v = cellAt(m, mm2c(m, x, y)); return v >= ROOM0 ? v - ROOM0 : -1; }
  // Whether any of a zone is floor.
  function zoneOk(m, q) {
    var a = mm2c(m, q[0], q[3]), b = mm2c(m, q[2], q[1]);
    for (var y = Math.floor(a[1]); y <= b[1]; y += 2) for (var x = Math.floor(a[0]); x <= b[0]; x += 2) if (cellAt(m, [x, y]) >= 2) return true;
    return false;
  }
  return {mount: mount, newZone: newZone, roomSpot: roomSpot, roomAt: roomAt, zoneOk: zoneOk, mm2c: mm2c, c2mm: c2mm, scr2map: scr2map, CELL: CELL, ROOM0: ROOM0, MAXZONES: MAXZONES};
})();
