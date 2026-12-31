// SPDX-License-Identifier: GPL-3.0-or-later
//
// The demo's bridge. The page beside it is the one a bridge serves; here its
// requests are answered in the browser, by a made-up home that lasts until the
// page is loaded again. Nothing is sent anywhere. What it begins with comes
// from tools/build_demo.py, what it answers is in docs/http-api.md, and its
// robots do what those of tools/sim/robot.py do.
(() => {
  const D = window.CHB_DEMO, asked = new URLSearchParams(location.search).get('l');
  const tag = String((navigator.languages || [])[0] || navigator.language || '').toLowerCase();
  const lang = D.homes[asked] ? asked : (D.match.find(m => tag.startsWith(m[0]) && D.homes[m[1]]) || [])[1] || D.fallback;
  const G = D.homes[lang], W = D.words[lang];
  const copy = x => JSON.parse(JSON.stringify(x)), sec = () => Date.now() / 1000, later = (s, f) => setTimeout(f, s * 1000), one = p => Array.isArray(p) ? p[0] : p;
  const dist = (a, b) => Math.hypot(a[0] - b[0], a[1] - b[1]), unpack = l => { let n = 0, at = 0; for (let i = 1; i < l.length; i += 2) n += l[i]; const u = new Uint8Array(n); for (let i = 0; i < l.length; i += 2) { u.fill(l[i], at, at + l[i + 1]); at += l[i + 1]; } return u; };

  // ---- the floors, and ways through them ----

  const CELL = 50, LANE = 5, FLOOR = 7;
  class Floor {
    constructor(f) {
      Object.assign(this, f, {cells: unpack(f.cells), rug: unpack(f.rug), free: f.free.map(unpack), kept: {}});
      this.rooms = Object.keys(f.area).map(Number);
    }
    cell([x, y]) { return [Math.floor(x / CELL) - this.left, Math.floor(y / CELL) - this.top]; }
    mm([c, r]) { return [(this.left + c) * CELL + CELL / 2, (this.top + r) * CELL + CELL / 2]; }
    ok(m, c, r) { return c >= 0 && r >= 0 && c < this.w && r < this.h && m[r * this.w + c] === 1; }
    canBe(x, y) { return this.ok(this.free[0], ...this.cell([x, y])); }
    nearest(m, p) {
      if (this.ok(m, ...p)) return p;
      let best = null, far = Infinity;
      for (let i = 0; i < m.length; i++) if (m[i]) { const q = [i % this.w, Math.floor(i / this.w)], d = dist(p, q); if (d < far) { far = d; best = q; } }
      return best;
    }
    clear(m, a, b) {
      const n = Math.max(Math.abs(b[0] - a[0]), Math.abs(b[1] - a[1])) || 1;
      for (let i = 0; i <= n; i++) if (!this.ok(m, Math.round(a[0] + (b[0] - a[0]) * i / n), Math.round(a[1] + (b[1] - a[1]) * i / n))) return false;
      return true;
    }
    // Cells from a to b around the walls, with few turns; without a itself.
    around(m, a, b) {
      if (this.clear(m, a, b)) return [b];
      const w = this.w, at = p => p[1] * w + p[0], came = new Int32Array(w * this.h).fill(-1), todo = [b];
      came[at(b)] = at(b);
      for (let i = 0; i < todo.length && came[at(a)] < 0; i++) {
        const [c, r] = todo[i];
        for (const [x, y] of [[1, 0], [-1, 0], [0, 1], [0, -1], [1, 1], [-1, -1], [1, -1], [-1, 1]]) {
          const n = [c + x, r + y];
          if (this.ok(m, ...n) && came[at(n)] < 0) { came[at(n)] = at([c, r]); todo.push(n); }
        }
      }
      if (came[at(a)] < 0) return [b];
      const way = [a], out = [];
      while (at(way.at(-1)) !== at(b)) { const n = came[at(way.at(-1))]; way.push([n % w, Math.floor(n / w)]); }
      for (let i = 0; i < way.length - 1;) {
        let far = i + 1, step = 1;
        while (far + step < way.length && this.clear(m, way[i], way[far + step])) { far += step; step *= 2; }
        out.push(way[far]);
        i = far;
      }
      return out;
    }
    way(a, b) { const m = this.free[0]; return this.around(m, this.nearest(m, this.cell(a)), this.nearest(m, this.cell(b))).map(p => this.mm(p)); }
    // The way to clean a room (its number) or a box (mm), back and forth.
    lanes(where, wet) {
      const key = where + (wet ? 'w' : '');
      if (this.kept[key]) return this.kept[key];
      const m = this.free[wet ? 1 : 0], w = this.w, box = Array.isArray(where) && [...this.cell(where), ...this.cell(where.slice(2))];
      const inside = box ? (c, r) => c >= box[0] && c <= box[2] && r >= box[1] && r <= box[3] : (c, r) => this.cells[r * w + c] >> 3 === where;
      let spans = [], at = null;
      for (let r = 0; r < this.h; r++) for (let c = 0, from = -1; c <= w; c++) {
        const ok = c < w && m[r * w + c] === 1 && inside(c, r);
        if (ok && from < 0) from = c;
        else if (!ok && from >= 0) { spans.push([r, from, c - 1]); from = -1; }
      }
      const rows = [...new Set(spans.map(s => s[0]))], keep = new Set(rows.filter((r, i) => i % LANE === 0 || i === rows.length - 1)), out = [];
      spans = spans.filter(s => keep.has(s[0]));
      while (spans.length) {
        const cost = s => at ? Math.min(Math.abs(s[1] - at[0]), Math.abs(s[2] - at[0])) + 3 * Math.abs(s[0] - at[1]) : s[0] * 1000 + s[1];
        const s = spans.reduce((a, b) => cost(b) < cost(a) ? b : a);
        spans.splice(spans.indexOf(s), 1);
        let a = [s[1], s[0]], b = [s[2], s[0]];
        if (at && Math.abs(b[0] - at[0]) < Math.abs(a[0] - at[0])) [a, b] = [b, a];
        out.push(...at ? this.around(m, at, a) : [a]);
        if (dist(a, b)) out.push(b);
        at = b;
      }
      return this.kept[key] = out.map(p => this.mm(p));
    }
  }
  const floors = D.floors.map(f => new Floor(f)), metres = l => l.reduce((n, p, i) => i ? n + dist(p, l[i - 1]) / 1000 : 0, 0);

  // A map as a robot sends it ("RRMap"), but for the digest at its end.
  function mapFile(f, flag, m) {
    const parts = [], num = (T, l) => new Uint8Array(new T(l).buffer);
    const block = (type, head, data) => parts.push(num(Uint16Array, [type, 8 + head.length]), num(Uint32Array, [data.length]), head, data);
    const none = new Uint8Array(0), pose = p => num(Int32Array, p.map(Math.round)), shapes = (type, l) => block(type, num(Uint32Array, [l.length]), num(Uint16Array, l.flat().map(Math.round)));
    parts.push(num(Uint16Array, [0x7272, 20]), num(Uint32Array, [0]), num(Uint16Array, [1, 1]), num(Uint32Array, [flag, 1]));
    block(2, m.rooms ? num(Int32Array, [f.rooms.length, f.top, f.left, f.h, f.w]) : num(Int32Array, [f.top, f.left, f.h, f.w]), m.rooms ? f.cells : f.cells.map(c => c > 1 ? 255 : c));
    block(1, none, pose(f.dock));
    block(8, none, pose(m.at));
    block(3, num(Uint32Array, [m.path.length, 4, 0]), num(Uint16Array, m.path.flat().map(Math.round)));
    if (m.boxes && m.boxes.length) shapes(6, m.boxes);
    if (m.target) block(7, none, num(Uint16Array, m.target.map(Math.round)));
    shapes(9, f.nogo); shapes(10, f.walls);
    if (m.active && m.active.length) block(11, num(Uint32Array, [m.active.length]), Uint8Array.from(m.active));
    if (m.mopped) { shapes(12, f.nomop); block(17, none, f.rug); block(18, num(Uint32Array, [m.mopped.length]), Uint8Array.from(m.mopped)); }
    return new Blob(parts, {type: 'application/octet-stream'});
  }

  // ---- robots ----

  class No extends Error { constructor(message = 'invalid status', code = -10007) { super(message); this.said = {code, message}; } }
  const bad = () => new No('Param error', -10005), DRIVE = .3, CLEAN = .12, POINT = 100, FULL_CLEAN = 10200, FULL_CHARGE = 14400, LOW = 20, ENOUGH = 80, WASH_FIRST = 60, WASH = 150, EMPTY = 25;
  // kind: state, with the mop alone, vacuuming before mopping, mopping after it, in_cleaning, clean_type
  const KINDS = {all: [5, 6301, 6302, 6303, 1, 1], zones: [17, 6307, 6308, 6309, 2, 2], rooms: [18, 6304, 6305, 6306, 3, 3], spot: [11, 11, 11, 11, 0, 4]};

  class Robot {
    constructor(v) {
      Object.assign(this, copy(v), copy(v.now), {can: new Set(v.can), act: 'charging', queue: [], tasks: [], path: [], mopped: [], odd: 0, wait: 0, drying: 0, battery: 100, error: 0, clock: sec()});
      this.records.forEach(r => { r.begin = Math.floor(r.begin + sec() - D.at); r.end = Math.floor(r.end + sec() - D.at); });
      this.park(v.flag);
    }
    has(x) { return this.can.has(x); }
    get floor() { return floors[this.flag]; }
    get at() { return [this.x, this.y]; }
    get docked() { return ['charging', 'emptying', 'washing', 'dry_stop'].includes(this.act); }
    get mopping() { return this.has('mop') && this.water !== 200 && !(this.job && this.job.leg && this.job.leg.how === 'vacuum'); }
    get state() {
      if (this.error) return 12;
      if (this.act === 'cleaning') {
        const [normal, alone, first, second] = KINDS[this.job.kind], how = this.job.leg && this.job.leg.how;
        return !this.has('detail') ? normal : how === 'vacuum' ? first : how === 'mop' ? second : this.fan === 105 ? alone : normal;
      }
      if (this.act === 'charging') return this.battery >= 100 && this.has('new') ? 100 : 8;
      if (this.act === 'returning') return dist(this.at, this.floor.dock) < 600 ? 15 : 6;
      return {idle: 3, paused: 10, remote: 7, goto: 16, to_wash: 26, washing: 23, emptying: 22, dry_stop: 202}[this.act];
    }
    park(flag) {
      this.flag = flag;
      [this.x, this.y, this.angle] = this.floor.dock;
      this.act = 'charging'; this.path = []; this.mopped = []; this.target = null;
    }

    // Time passes when somebody looks.
    tick(ahead = 0) {
      const now = sec();
      let left = (now - this.clock) * (this.act === 'remote' ? 1 : D.speed) + ahead, idle = 0;
      this.clock = now;
      while (left > 1e-6 && idle < 100) { const used = this.step(left); idle = used ? 0 : idle + 1; left -= used; }
    }
    step(left) {
      if (this.error) return left;
      const going = ['cleaning', 'returning', 'goto', 'to_wash'].includes(this.act);
      if (going && this.queue.length) return this.drive(left);
      if (going) { this.arrived(); return 0; }
      if (this.act === 'remote') return this.steer(left);
      if (this.docked) {
        const busy = this.act !== 'charging', used = busy ? Math.min(left, this.wait) : this.saved ? Math.min(left, Math.max(0, ENOUGH - this.battery) * FULL_CHARGE / 100 + 1e-3) : left;
        this.battery = Math.min(100, this.battery + 100 * used / FULL_CHARGE);
        this.drying = Math.max(0, this.drying - used);
        if (busy) { this.wait -= used; if (this.wait <= 0) this.dockNext(); } else if (this.saved && this.battery >= ENOUGH) this.goOn();
        return used;
      }
      this.drain(left, .1);
      return left;
    }
    drain(s, how = 1) { this.battery = Math.max(1, this.battery - how * 100 * s / FULL_CLEAN); }
    drive(left) {
      const [x, y, rate] = this.queue[0], far = dist(this.at, [x, y]), speed = rate != null ? CLEAN : DRIVE, step = Math.min(far, POINT - this.odd, left * speed * 1000), s = step / speed / 1000, job = this.job;
      if (far > 0) {
        this.angle = Math.atan2(y - this.y, x - this.x) * 180 / Math.PI;
        this.x += (x - this.x) * step / far;
        this.y += (y - this.y) * step / far;
      }
      this.odd += step;
      if (this.odd >= POINT - 1e-6 || step >= far) this.point();
      if (step >= far) this.queue.shift();
      this.drain(s);
      if (job && this.act === 'cleaning') {
        const wet = this.mopping;
        job.seconds += s;
        if (rate != null) {
          job.done += step / 1000;
          job.area += rate * step / 1000;
          job.wet += wet ? s : 0;
          for (const k of ['main_brush_work_time', 'side_brush_work_time', 'filter_work_time', 'sensor_dirty_time']) this.wear[k] += s;
        }
        const wash = this.settings.smart_wash_params || {};
        if (this.battery <= LOW) this.leave('returning', []);
        else if (wet && this.has('wash') && job.wet >= (wash.smart_wash ? 1500 : wash.wash_interval || 1200)) this.leave('to_wash', ['wash']);
      }
      return s || 1e-6;
    }
    point() { this.odd = 0; this.path.push([this.x, this.y]); this.mopped.push(this.act === 'cleaning' && this.mopping ? 1 : 0); }
    steer(left) {
      if (!this.move) { this.drain(left, .2); return left; }
      const [omega, velocity, rest] = this.move, used = Math.min(left, rest, .1);
      this.angle = (this.angle + omega * used * 180 / Math.PI) % 360;
      const a = this.angle * Math.PI / 180, x = this.x + velocity * used * 1000 * Math.cos(a), y = this.y + velocity * used * 1000 * Math.sin(a);
      if (velocity && this.floor.canBe(x, y)) { this.odd += dist(this.at, [x, y]); this.x = x; this.y = y; if (this.odd >= POINT) this.point(); }
      this.move = rest - used > 1e-6 ? [omega, velocity, rest - used] : null;
      this.drain(used);
      return used;
    }

    // One thing after the other.
    to(p) { return this.floor.way(this.at, p).map(q => [...q, null]); }
    toDock() { const d = this.floor.dock.slice(0, 2); return [...this.to(d), [...d, null]]; }
    leave(act, tasks) { this.saved = [this.x, this.y, this.queue]; this.act = act; this.tasks = tasks; this.queue = this.toDock(); }
    goOn() { const [x, y, rest] = this.saved; this.saved = null; this.act = 'cleaning'; this.queue = [...this.to([x, y]), ...rest]; }
    arrived() {
      if (this.act === 'cleaning') return this.nextLeg();
      if (this.act === 'goto') { this.act = 'idle'; return; }
      [this.x, this.y, this.angle] = this.floor.dock;
      this.dockNext();
    }
    dry(how) { return !this.has('mop') || this.water === 200 || how === 'vacuum'; }
    nextLeg() {
      const job = this.job;
      if (!job.legs.length) return this.finish(true);
      const leg = job.leg = job.legs.shift(), lanes = this.floor.lanes(leg.where, !this.dry(leg.how)), rate = leg.metres ? leg.area / leg.metres : 0;
      if (lanes.length) this.queue = [...this.to(lanes[0]), ...lanes.map(p => [...p, rate])];
    }
    finish(complete, home = true) {
      const job = this.job;
      this.job = this.saved = this.target = null;
      this.queue = [];
      if (job) {
        if (complete) job.done = job.metres;
        const empties = this.has('dust') && this.settings.dust_collection_switch_status.status && job.area > 0;
        if (job.kind !== 'spot' && job.seconds >= 1) {
          this.records.unshift({begin: job.begin, end: Math.floor(sec()), duration: Math.floor(job.seconds), area: Math.floor(job.area), error: 0, complete: +complete, start_type: 2, clean_type: KINDS[job.kind][5],
            finish_reason: complete ? {all: 56, rooms: 52, zones: 55}[job.kind] : 21, dust_collection_status: +!!(empties && home), avoid_count: 0, wash_count: job.washes, map_flag: this.flag, cleaned_area: Math.floor(job.area),
            rooms: job.rooms, boxes: job.boxes, path: this.path, mopped: this.mopped});
          this.total = [this.total[0] + Math.floor(job.seconds), this.total[1] + Math.floor(job.area), this.total[2] + 1];
        }
        this.last = job;
        if (home) this.tasks = [...empties ? ['empty'] : [], ...this.has('wash') && !this.dry() ? ['wash', 'dry'] : []];
      }
      if (home) { this.act = 'returning'; this.queue = this.toDock(); }
    }
    dockNext() {
      const task = this.tasks.shift();
      if (task === 'empty') { this.act = 'emptying'; this.wait = EMPTY; this.wear.dust_collection_work_times++; }
      else if (task === 'wash' || task === 'wash_first') {
        this.act = 'washing'; this.wait = task === 'wash' ? WASH : WASH_FIRST;
        this.wear.cleaning_brush_work_times++; this.wear.strainer_work_times++;
        if (this.job) { this.job.wet = 0; this.job.washes += +(task === 'wash'); }
      } else if (task === 'dry') { if (this.dryer.status) this.drying = this.dryer.on.dry_time; this.dockNext(); }
      else if (this.job && this.saved && this.battery > LOW + 5) this.goOn();
      else this.act = this.job && !this.saved ? 'cleaning' : 'charging';
    }

    // Starting to clean.
    order(rooms) {
      const out = [], first = n => this.floor.lanes(n)[0] || this.at;
      let at = this.at;
      for (rooms = [...rooms]; rooms.length;) {
        const n = rooms.reduce((a, b) => dist(at, first(b)) < dist(at, first(a)) ? b : a);
        rooms.splice(rooms.indexOf(n), 1);
        out.push(n);
        at = this.floor.lanes(n).at(-1) || at;
      }
      return out;
    }
    begin(kind, wheres, repeat = 1, rooms = [], boxes = []) {
      if (this.job) { if (this.act === 'paused') this.resume(); return; }
      if (this.act === 'emptying' || this.act === 'washing') throw new No('action locked');
      if (this.battery < LOW) throw new No('low battery');
      const f = this.floor, legs = [], own = this.has('custom') && (this.fan === 106 || this.water === 204);
      let begin = Math.floor(sec());
      while (this.records.some(r => r.begin === begin)) begin++;
      wheres.forEach((where, i) => {
        const set = own && this.custom[where] || {}, box = Array.isArray(where), again = wheres.slice(0, i).some(w => String(w) === String(where));
        const area = again ? 0 : box ? Math.min((where[2] - where[0]) * (where[3] - where[1]), metres(f.lanes(where)) * 1000 * LANE * CELL) : f.area[where];
        for (let n = 0; n < (set.repeat || repeat); n++) for (const how of set.seq_type === 1 && this.has('sequence') ? ['vacuum', 'mop'] : ['both'])
          legs.push({where, how, metres: metres(f.lanes(where, !this.dry(how))), area: n || how === 'mop' ? 0 : area});
      });
      if (legs.some(l => l.how === 'vacuum')) legs.sort((a, b) => (a.how === 'mop') - (b.how === 'mop'));
      this.job = {kind, begin, legs, rooms, boxes, metres: legs.reduce((n, l) => n + l.metres, 0), done: 0, seconds: 0, area: 0, wet: 0, washes: 0};
      Object.assign(this, {queue: [], saved: null, path: [], mopped: [], target: null, drying: 0, tasks: [], act: 'cleaning'});
      this.point();
      if (dist(this.at, f.dock) < 2 && this.has('wash') && !this.dry(legs[0] && legs[0].how)) { this.tasks = ['wash_first']; this.dockNext(); }
    }
    resume() { if (this.act !== 'paused' || this.error) throw new No(); this.act = this.before; }
    // What was set last wins; the others follow.
    tidy(...set) {
      const own = {fan: [106, 110], water: [204, 209], route: [302, 306]}, wet = this.codes.water.includes(235) ? 235 : 202;
      for (const k in own) if (!set.includes(k) && own[k].includes(this[k]) && !set.some(n => own[n].includes(this[n]))) this[k] = {fan: 102, water: wet, route: 300}[k];
      if (this.has('pure') && this.fan === 105 && this.water === 200) { if (set.includes('fan')) this.water = wet; else this.fan = 102; }
    }
    code(kind, v) { if (!this.codes[kind].includes(v)) throw bad(); return v; }

    call(method, p) {
      this.tick();
      const need = D.needs[method], own = /^(get|set)_(\w+)$/.exec(method), f = DO[method];
      if (need && !this.has(need)) return 'unknown_method';
      if (f) return f(this, p === undefined ? [] : p) ?? ['ok'];
      if (own && this.settings[own[2]]) { if (own[1] === 'get') return copy(this.settings[own[2]]); Object.assign(this.settings[own[2]], one(p)); return ['ok']; }
      return this.asks[method] || 'unknown_method';
    }
  }

  const within = (r, keys) => Object.assign({}, ...['start_hour', 'start_minute', 'end_hour', 'end_minute', 'enabled'].map((k, i) => ({[k]: keys[i]}))), span = (r, keys, more) => r.has('new') ? {...within(r, keys), ...more} : [within(r, keys)];
  const onDock = r => { if (r.act !== 'charging' || r.job) throw new No(); };
  const DO = {
    app_start(r) {
      if (r.job && r.act === 'paused' && ['all', 'spot'].includes(r.job.kind)) return r.resume();
      if (r.job && r.act !== 'paused') return;
      if (r.job) r.finish(false, false);
      const rooms = r.order(r.floor.rooms);
      r.begin('all', rooms, 1, rooms);
    },
    app_stop(r) {
      if ((r.act === 'emptying' || r.act === 'washing') && !r.job) throw new No('action locked');
      if (r.docked && !r.job) return;
      const docked = r.docked;
      r.finish(false, false);
      r.tasks = [];
      r.act = docked ? 'charging' : 'idle';
    },
    app_pause(r) {
      if (['cleaning', 'returning', 'goto', 'to_wash'].includes(r.act)) { r.before = r.act; r.act = 'paused'; }
      else if (r.act === 'remote') r.act = 'idle';
      else if (r.act === 'emptying' || r.act === 'washing') throw new No('action locked');
    },
    app_charge(r) {
      if (r.act === 'returning' && !r.saved || r.docked && !r.job) return;
      if (r.docked) { r.finish(false, false); r.act = 'charging'; }
      else if (r.job) r.finish(false);
      else Object.assign(r, {act: 'returning', tasks: [], target: null, queue: r.toDock()});
    },
    app_segment_clean(r, p) {
      const e = one(p), rooms = [...new Set(Array.isArray(e && e.segments) ? e.segments : p)].filter(n => r.floor.rooms.includes(n));
      if (!rooms.length) throw bad();
      r.begin('rooms', r.order(rooms), e.repeat || 1, rooms);
    },
    app_zoned_clean(r, p) {
      if (!Array.isArray(p) || !p.length || !p.every(z => Array.isArray(z) && z.length === 5)) throw bad();
      const boxes = p.map(([a, b, c, d]) => [Math.min(a, c), Math.min(b, d), Math.max(a, c), Math.max(b, d)]);
      r.begin('zones', p.flatMap((z, i) => Array(Math.min(Math.max(z[4], 1), 3)).fill(boxes[i])), 1, [], boxes);
    },
    app_goto_target(r, p) {
      if (!Array.isArray(p) || p.length !== 2) throw bad();
      if (r.act === 'emptying' || r.act === 'washing') throw new No('action locked');
      if (r.job) r.finish(false, false);
      Object.assign(r, {path: [], mopped: [], target: p, act: 'goto', queue: r.to(p)});
      r.point();
    },
    app_spot(r) { const [x, y] = r.at; r.begin('spot', [[x - 750, y - 750, x + 750, y + 750]]); },
    resume_segment_clean: r => r.resume(), resume_zoned_clean: r => r.resume(),
    find_me() {}, test_sound_volume() {},
    do_scenes_app_start(r, p) { r.how(p); DO.app_start(r); },
    do_scenes_segments(r, p) { const e = r.how(p); DO.app_segment_clean(r, [{segments: e.flatMap(x => x.segs.map(s => s.sid)), repeat: e[0].repeat || 1}]); },
    app_rc_start(r) {
      if (r.act === 'emptying' || r.act === 'washing') throw new No('action locked');
      if (r.job) r.finish(false, false);
      if (r.docked) { const a = r.angle * Math.PI / 180; r.path = []; r.mopped = []; r.x += 400 * Math.cos(a); r.y += 400 * Math.sin(a); }
      Object.assign(r, {act: 'remote', queue: [], move: null});
      r.point();
    },
    app_rc_move(r, p) {
      const m = one(p);
      if (r.act !== 'remote') throw new No();
      r.move = [m.omega, Math.min(Math.max(m.velocity, -.3), .3), Math.min(m.duration, 10000) / 1000];
    },
    app_rc_stop(r) { r.move = null; },
    app_rc_end(r) { if (r.act === 'remote') { r.act = 'idle'; r.move = null; } },
    app_start_collect_dust(r) { onDock(r); r.tasks = ['empty']; r.dockNext(); },
    app_stop_collect_dust(r) { if (r.act === 'emptying') r.dockNext(); },
    app_start_wash(r) { onDock(r); r.tasks = ['wash', 'dry']; r.dockNext(); },
    app_stop_wash(r) { if (r.act === 'washing') { r.tasks = []; r.dockNext(); } },
    app_set_dryer_status(r, p) {
      if (one(p).status) { onDock(r); r.drying = r.dryer.on.dry_time; } else if (r.drying) { r.drying = 0; if (r.act === 'charging') { r.act = 'dry_stop'; r.wait = 5; } }
    },
    app_get_dryer_setting: r => copy(r.dryer),
    app_set_dryer_setting(r, p) { const {on, off, ...rest} = one(p); Object.assign(r.dryer, rest); Object.assign(r.dryer.on, on); Object.assign(r.dryer.off, off); },
    get_custom_mode: r => [r.fan], get_water_box_custom_mode: r => [r.water], get_mop_mode: r => [r.route],
    set_custom_mode(r, p) { r.fan = r.code('fan', one(p)); r.tidy('fan'); },
    set_water_box_custom_mode(r, p) { r.water = r.code('water', one(p).water_box_mode ?? one(p)); r.tidy('water'); },
    set_mop_mode(r, p) { r.route = r.code('route', one(p)); r.tidy('route'); },
    set_clean_motor_mode(r, p) { const m = one(p); r.fan = r.code('fan', m.fan_power); r.water = r.code('water', m.water_box_mode); r.route = r.code('route', m.mop_mode); r.tidy('fan', 'water', 'route'); },
    get_customize_clean_mode: r => r.floor.rooms.map(n => copy(r.custom[n])),
    set_customize_clean_mode(r, p) { for (const e of p) r.custom[e.segment] = copy(e); },
    get_sound_volume: r => [r.volume], change_sound_volume(r, p) { r.volume = one(p); },
    get_led_status: r => [r.led], set_led_status(r, p) { r.led = one(p); },
    get_carpet_mode: r => [copy(r.carpet)], set_carpet_mode(r, p) { Object.assign(r.carpet, one(p)); },
    get_dnd_timer: r => span(r, r.dnd, r.has('dust') ? {actions: r.dnd_actions} : {}), set_dnd_timer(r, p) { r.dnd = [...p, 1]; }, close_dnd_timer(r) { r.dnd[4] = 0; },
    get_valley_electricity_timer: r => span(r, r.valley), set_valley_electricity_timer(r, p) { r.valley = [...p, 1]; }, close_valley_electricity_timer(r) { r.valley[4] = 0; },
    get_consumable: r => [Object.fromEntries(Object.entries(r.wear).map(([k, v]) => [k, Math.floor(v)]))],
    reset_consumable(r, p) { if (!(one(p) in r.wear)) throw bad(); r.wear[one(p)] = 0; },
    load_multi_map(r, p) {
      const flag = one(p);
      if (r.job || r.act !== 'charging' && r.act !== 'idle') throw new No();
      if (!r.rooms[flag]) throw bad();
      if (flag !== r.flag) later(1.5, () => { r.park(flag); r.floorChanged = true; });
    },
    get_status: r => [{msg_ver: 2, state: r.state, battery: Math.floor(r.battery), clean_time: Math.floor((r.job || r.last || {seconds: 0}).seconds), clean_area: Math.floor((r.job || r.last || {area: 0}).area), error_code: r.error, map_present: 1,
      in_cleaning: r.job ? KINDS[r.job.kind][4] : 0, fan_power: r.fan, water_box_mode: r.water, mop_mode: r.route, map_status: r.flag << 2 | 3, dry_status: +(r.drying > 0)}],
    get_clean_summary(r) {
      const ids = r.records.slice(0, 20).map(x => x.begin), [secs, area, count] = r.total;
      return r.has('new') ? {clean_time: secs, clean_area: area, clean_count: count, records: ids} : [secs, area, count, ids];
    },
    get_clean_record(r, p) {
      const x = r.record(one(p));
      if (!r.has('new')) return [[x.begin, x.end, x.duration, x.area, x.error, x.complete]];
      const {rooms, boxes, path, mopped, ...rest} = x;
      return [rest];
    }
  };
  Object.assign(Robot.prototype, {
    // The settings a routine's step brings along; what is to be cleaned.
    how(p) {
      const l = p.data || p, e = l[0];
      if (e.fan_power) this.fan = e.fan_power;
      if (e.water_box_mode && this.has('mop')) this.water = this.codes.water.includes(e.water_box_mode) ? e.water_box_mode : 202;
      if (e.mop_mode) this.route = e.mop_mode;
      this.tidy('fan', 'water', 'route');
      return l;
    },
    record(begin) { const x = this.records.find(y => y.begin === +(begin && begin.start_time || begin)); if (!x) throw new No('no such record', -10005); return x; },
    recordMap(begin) {
      const x = this.record(begin), f = floors[x.map_flag];
      const path = x.path || (x.rooms.length ? x.rooms : x.boxes).flatMap(w => f.lanes(w));
      return mapFile(f, x.map_flag, {rooms: this.has('rooms'), at: f.dock, path, mopped: this.has('mop') && (x.mopped || path.map(() => 1)), active: x.clean_type === 3 ? x.rooms : []});
    },
    map() {
      return mapFile(this.floor, this.flag, {rooms: this.has('rooms'), at: [this.x, this.y, this.angle], path: this.path, mopped: this.has('mop') && this.mopped,
        active: this.job && this.job.kind === 'rooms' ? this.job.rooms : [], boxes: this.job && this.job.kind === 'zones' ? this.job.boxes : [], target: this.target});
    }
  });

  // ---- robots, as the bridge sees them ----

  const PHASES = {2: 'idle', 3: 'idle', 10: 'paused', 6: 'returning', 15: 'returning', 26: 'returning', 22: 'emptying', 23: 'washing', 202: 'drying', 16: 'going', 7: 'driven', 12: 'error'};
  const MOVES = ['cleaning', 'returning', 'going', 'driven'], DOCKED = ['charging', 'charged', 'emptying', 'washing', 'drying'];
  class Vac {
    constructor(v) {
      this.r = new Robot(v);
      this.d = copy(v.detail);
      this.id = this.d.id; this.name = this.d.name;
      this.schedules = copy(v.schedules);
      const soon = new Date(Date.now() + 5 * 864e5);
      for (const s of this.schedules) if (s.once) s.once = {month: soon.getMonth() + 1, day: soon.getDate()};
      this.seq = 1; this.seqAt = sec(); this.looked = 0; this.wanted = 0; this.done = null;
      this.read();
    }
    can(x) { return this.d.caps.includes(x); }
    // Its state; whether something changed.
    read() {
      const r = this.r, was = this.st || {};
      r.tick();
      const s = r.state, dry = r.drying > 0, job = r.job || r.last;
      const st = {state: s, battery: Math.floor(r.battery), error: r.error, fan: r.fan, water: r.has('mop') ? r.water : null, route: r.has('route') ? r.route : null, cleaning: r.job ? KINDS[r.job.kind][4] : 0,
        phase: s === 8 || s === 100 ? dry ? 'drying' : s === 100 || r.battery >= 100 ? 'charged' : 'charging' : PHASES[s] || 'cleaning',
        progress: r.has('progress') ? r.job && r.job.metres ? Math.min(100, Math.floor(100 * r.job.done / r.job.metres)) : 0 : null, area_cm2: job ? Math.floor(job.area / 100) : 0, time_s: job ? Math.floor(job.seconds) : 0,
        map: r.flag, parts: {}};
      st.mode = this.mode(r.fan, st.water, st.route);
      for (const [name, key, life] of D.parts) if (key in r.wear) st.parts[name] = r.wear[key] >= life ? 0 : Math.floor(100.5 - 100 * r.wear[key] / life);
      if (was.cleaning && !st.cleaning && !this.stopped && (st.phase === 'returning' || DOCKED.includes(st.phase))) { this.done = sec(); log('I', 'core', `${this.d.mqtt_topic.split('/')[1]} finished cleaning`); }
      if (st.cleaning && !was.cleaning) this.stopped = false;
      st.room = st.cleaning === 3 && this.one || null;
      if (st.cleaning !== 3 && sec() > (this.oneAt || 0) + 30) this.one = 0;
      this.st = st;
      this.seen = sec();
      const moves = MOVES.includes(st.phase);
      if (moves || st.phase !== was.phase || r.floorChanged || sec() > this.seqAt + 30) { this.seq++; this.seqAt = sec(); if (sec() < this.wanted) emit({type: 'map', id: this.id}); }
      if (r.floorChanged) { r.floorChanged = false; emit({type: 'rooms', id: this.id}); }
      return JSON.stringify(st) !== JSON.stringify(was);
    }
    summary() {
      const {id, model, product, shared, local, dock_error, dock, mop_on, locked, tanks} = this.d;
      return {id, name: this.name, model, product, shared, local, seen_s: Math.floor(sec() - this.seen), dock_error, dock, mop_on, tanks, locked: this.r.settings.child_lock_status ? !!this.r.settings.child_lock_status.lock_status : locked,
        ...this.st, done_s: this.done && Math.floor(sec() - this.done)};
    }
    detail() { return {...this.d, ...this.summary(), rooms: this.r.rooms[this.r.flag], mqtt_topic: G.mqtt.topic + '/' + this.d.mqtt_topic.split('/')[1]}; }
    mode(fan, water, route) {
      if (fan === 110 || water === 209 || route === 306) return 'smart';
      if (fan === 106 || water === 204 || route === 302) return 'custom';
      return !this.can('mop') || water === 200 ? 'vacuum' : fan === 105 && this.can('mop_only') ? 'mop' : 'vacuum_mop';
    }
    codes(mode, {fan, water, route}) {
      if (mode === 'custom' || mode === 'smart') [fan, water, route] = mode === 'custom' ? [106, 204, 302] : [110, 209, 306];
      else {
        const slider = this.can('slider'), wet = water != null && (slider ? water > 220 && water <= 250 : water !== 200 && this.d.waters.includes(water));
        fan = mode === 'mop' ? 105 : fan === 105 || !this.d.fans.includes(fan) ? 102 : fan;
        water = mode === 'vacuum' ? 200 : wet ? water : slider ? 235 : 202;
        if (mode === 'vacuum' || !this.d.routes.includes(route)) route = 300;
      }
      return [fan, this.can('mop') ? water : null, this.can('route') ? route : null];
    }

    // What POST /command holds, as requests to the robot. null: it can't do that.
    command(d) {
      const st = this.st, steps = [];
      if (d.do) {
        const what = d.do, part = what.split('_')[0];
        if (['dust', 'wash', 'dry'].includes(part) && !this.can(part)) return null;
        if (what === 'start' || what === 'resume') {
          this.stopped = false;
          return st.phase === 'paused' ? [[{3: 'resume_segment_clean', 2: 'resume_zoned_clean'}[st.cleaning] || 'app_start']] : what === 'start' ? [['app_start']] : null;
        }
        if (what === 'stop' || what === 'dock') this.stopped = true;
        if (what === 'dock') return [...(['returning', 'washing'].includes(st.phase) ? st.cleaning : MOVES.includes(st.phase)) ? [['app_stop']] : [], ['app_charge']];
        const how = {pause: ['app_pause'], stop: ['app_stop'], locate: ['find_me'], spot: ['app_spot'], dust: ['app_start_collect_dust'], dust_stop: ['app_stop_collect_dust'], wash: ['app_start_wash'],
          wash_stop: ['app_stop_wash'], dry: ['app_set_dryer_status', {status: 1}], dry_stop: ['app_set_dryer_status', {status: 0}]}[what];
        return how ? [how] : undefined;
      }
      if (d.rooms) {
        if (!this.can('rooms')) return null;
        this.stopped = false;
        this.one = d.rooms.length === 1 ? d.rooms[0] : 0; this.oneAt = sec();
        return [...st.cleaning ? [['app_stop']] : [], ['app_segment_clean', [{segments: d.rooms, repeat: Math.min(d.repeat || 1, 3)}]]];
      }
      let {fan, water, route} = d;
      if (d.mode) { if (!this.d.modes.includes(d.mode)) return null; [fan, water, route] = this.codes(d.mode, st); }
      if (fan != null && water != null && route != null) return [['set_clean_motor_mode', [{fan_power: fan, water_box_mode: water, mop_mode: route}]]];
      for (const [m, v] of [['set_custom_mode', fan], ['set_water_box_custom_mode', water], ['set_mop_mode', route]]) if (v != null) steps.push([m, [v]]);
      return steps.length ? steps : undefined;
    }
    carryOut(steps, name) {
      try { for (const [method, params] of steps) if (this.r.call(method, params) === 'unknown_method') throw new No('unknown'); } catch (e) {
        if (!(e instanceof No)) throw e;
        log('W', 'core', `${this.id}: ${name} failed (${e.message})`);
        emit({type: 'refused', id: this.id, what: name});
      }
      this.look();
    }
    look() { if (this.read()) emit({type: 'vac', vac: this.summary()}); }
  }

  // ---- the bridge ----

  let started = Date.now(), away = 0, boots = 7, reason = 'power_on', seq = 0, lines = [], paired = {homekit: 2, matter: 0}, vacs = [];
  const sockets = new Set(), OK = {}, info = G.info, mqtt = G.mqtt, no = (status, error, more) => ({status, data: {error, ...more}}), demo = () => no(403, 'demo');
  const emit = m => { for (const s of [...sockets]) s.say(m); };
  const log = (lv, tag, msg) => { const l = {seq: ++seq, t: new Date().toTimeString().slice(0, 8), lv, tag, msg}; lines = [l, ...lines].slice(0, 400); emit({type: 'log', ...l}); };
  const on = () => info.platform !== 'off' && info.platform, controllers = () => on() ? paired[on()] : 0;
  const summary = () => ({...G.status, uptime_s: Math.floor((Date.now() - started) / 1000), heap_free: 184320 - Math.floor(Math.random() * 4096), rssi: -58 - Math.floor(Math.random() * 3), version: info.version, platform: info.platform, controllers: controllers(), mqtt: mqtt.enabled ? mqtt.state : 'off'});
  function boot() {
    seq = 0; lines = [];
    log('I', 'boot', `ChiriBridge32 ${info.version}, ESP32-S3, restart reason: ${reason}`);
    log('I', 'wifi', `got IP ${info.ip}, RSSI -58 dBm`);
    log('I', 'boot', on() ? `Platform: ${info.platform}` : 'HomeKit and Matter are off');
    if (mqtt.enabled) log('I', 'mqtt', `connected to ${mqtt.host}:${mqtt.port}`);
    for (const v of vacs) log('I', 'core', `${v.d.mqtt_topic.split('/')[1]} answers on the home network`);
  }
  function restart(why, then) {
    later(.4, () => {
      away = Date.now() + 3500;
      for (const s of [...sockets]) s.close();
      later(3.5, () => { started = Date.now(); boots++; reason = why; if (then) then(); boot(); });
    });
    return {status: 202, data: OK};
  }

  for (const v of G.vacs) if (vacs.length < D.on) vacs.push(new Vac(v));
  boot();
  // Upstairs somebody has already begun, so that there is something to see.
  {
    const r = vacs[D.at_work].r;
    r.battery = 88;
    DO.app_segment_clean(r, [{segments: r.floor.rooms.slice(0, 3), repeat: 1}]);
    r.tick(240);
    vacs[D.at_work].read();
  }
  setInterval(() => { if (Date.now() > away) for (const v of vacs) v.look(); }, 1000);
  setInterval(() => { const {heap_free, heap_min, rssi, uptime_s} = summary(); emit({type: 'bridge', heap_free, heap_min, rssi, uptime_s}); }, 10000);

  const find = id => vacs.find(v => v.id === id), schedule = (d, v) => {
    const whole = (x, a, b) => Number.isInteger(x) && x >= a && x <= b;
    if (!whole(d.h, 0, 23) || !whole(d.m, 0, 59) || !Array.isArray(d.days) || !d.days.length) return null;
    const [fan, water, route] = d.mode ? v.codes(d.mode, v.st) : [v.st.fan, v.st.water, v.st.route], s = {fan: d.fan ?? fan, water: d.water ?? water, route: d.route ?? route};
    return {on: d.on !== false, h: d.h, m: d.m, days: [...d.days].sort(), once: null, rooms: d.rooms || [], ...s, mode: v.mode(s.fan, s.water, s.route), repeat: d.repeat || 1, fixed: false};
  };
  const pairing = () => ({...G.pairing[on()], paired: controllers() > 0, controllers: controllers(), ...on() === 'matter' ? {pairings: []} : {}});
  const network = () => ({...G.network, current: G.network.ipv4.mode === 'static' ? {...G.network.current, ...Object.fromEntries(Object.entries(G.network.ipv4).filter(([k, x]) => k !== 'mode' && x))} : G.network.current});

  // Method, path, answer: data for 200, {status, data} for anything else.
  const ROUTES = [
    ['GET', 'info', () => ({...info, vacs: vacs.length})],
    ['GET', 'reach', () => ({via: 'home', product: 'ChiriBridge32', version: info.version})],
    ['PUT', 'lang', d => { info.lang = d.lang; }],
    ['PUT', 'time', () => {}],
    ['GET', 'status', () => ({bridge: summary(), account: G.account, vacs: vacs.map(v => v.summary())})],
    ['GET', 'bridge', () => {
      const s = summary(), b = G.bridge, net = network();
      return {...b, running: {...b.running, uptime_s: s.uptime_s, started_at: Math.floor(started / 1000), restart_reason: reason, boot_count: boots}, memory: {...b.memory, heap_free: s.heap_free},
        network: {...b.network, ...net.current, hostname: info.hostname}, services: {...b.services, platform: info.platform, controllers: s.controllers, mqtt: mqtt.enabled ? {state: mqtt.state, broker: `${mqtt.host}:${mqtt.port}`, tls: mqtt.tls, client_id: mqtt.topic} : {state: 'off', broker: null, tls: false, client_id: null}}};
    }],
    ['GET', 'bridge/debug', () => new Response(G.bridge_debug.replace(/^Platform: .*$/m, `Platform: ${info.platform}, controllers ${controllers()}`))],
    ['POST', 'restart', () => restart('restart')],
    ['GET', 'logs', (d, q) => ({lines: lines.filter(l => l.seq > (+q.get('after') || 0)), seq})],

    // Nothing here is worth counting, so the page never asks about it.
    ['GET', 'usage', () => no(404, 'not_found')],
    ['PUT', 'usage', () => no(404, 'not_found')],

    ['GET', 'network', network],
    ['PUT', 'network', d => {
      const host = d.hostname === null ? G.network.default_hostname : d.hostname ?? G.network.hostname;
      if (!/^[A-Za-z0-9]([A-Za-z0-9-]{0,30}[A-Za-z0-9])?$/.test(host)) return no(400, 'bad_hostname');
      if (d.ipv4 && d.ipv4.mode === 'static' && [d.ipv4.ip, d.ipv4.netmask, d.ipv4.gateway].some(x => !/^(\d{1,3}\.){3}\d{1,3}$/.test(x || ''))) return no(400, 'bad_address');
      G.network.hostname = host; info.hostname = host + '.local';
      if (d.ipv4) G.network.ipv4 = d.ipv4;
      return network();
    }],
    ['GET', 'timezone', () => G.timezone],
    ['PUT', 'timezone', d => Object.assign(G.timezone, d)],
    ['GET', 'wifi/status', () => ({phase: 'joined', error: null, ssid: info.wifi_ssid, ip: info.ip, hostname: info.hostname})],
    ['POST', 'wifi/scan', () => {}],
    ['GET', 'wifi/scan', () => ({scanning: false, networks: G.networks})],

    ['GET', 'mqtt', () => mqtt],
    ['PUT', 'mqtt', d => {
      const {password, topic, ...rest} = d;
      if (rest.enabled !== false && !(rest.host ?? mqtt.host)) return no(400, 'bad_host');
      if (topic && !/^[A-Za-z0-9_-]{1,32}$/.test(topic)) return no(400, 'bad_topic');
      Object.assign(mqtt, rest, {state: mqtt.enabled ? 'connecting' : 'off'});
      if (topic !== undefined) mqtt.topic = topic || mqtt.topic_default;
      if (password !== undefined) mqtt.password = {set: password !== null};
      mqtt.state = mqtt.enabled ? 'connecting' : 'off';
      emit({type: 'mqtt', state: mqtt.state, error: null});
      if (mqtt.enabled) later(1.2, () => { mqtt.state = 'connected'; log('I', 'mqtt', `connected to ${mqtt.host}:${mqtt.port}`); emit({type: 'mqtt', state: 'connected', error: null}); });
      return {status: 202, data: OK};
    }],

    ['GET', 'firmware', () => G.firmware],
    ['PUT', 'firmware', d => Object.assign(G.firmware, {signed_only: d.signed_only})],
    ['PUT', 'firmware/channel', () => G.firmware],
    ['POST', 'firmware/check', () => ({latest: info.version, available: false, newer: false, back: false, notes: []})],

    ['PUT', 'platform', d => {
      if (d.platform !== 'off' && !info.platforms.includes(d.platform) || d.vac && !find(d.vac)) return no(400, 'bad_request');
      const same = d.platform === info.platform, other = d.vac && d.vac !== info.matter_vac;
      if (d.vac) info.matter_vac = d.vac;
      if (same && !other) return;
      return restart(same ? 'matter_vac' : 'platform_switch', () => { info.platform = d.platform; if (d.platform === 'matter' && !info.matter_vac) info.matter_vac = vacs[0] && vacs[0].id; });
    }],
    ['POST', 'platform/start', () => { if (!on()) return no(409, 'no_platform'); }],
    ['GET', 'pairing', () => on() ? pairing() : no(409, 'no_platform')],
    ['DELETE', 'pairing', () => {
      if (!on()) return no(409, 'no_platform');
      const removed = controllers(), hk = on() === 'homekit';
      paired[on()] = 0;
      if (hk) restart('restart');
      return {removed, restart: hk};
    }],
    ['DELETE', 'pairing/(\\d+)', () => no(404, 'not_found')],
    ['PUT', 'setup/screen', () => {}],
    ['POST', 'setup/finish', () => {}],

    ['GET', 'scenes', () => ({scenes: G.scenes.map(([id, name, steps]) => ({id, name, vacs: vacs.filter(v => steps.some(s => G.vacs[s[0]].detail.id === v.id)).map(v => v.id)}))})],
    ['POST', 'scenes/(\\d+)/run', (d, q, id) => {
      const scene = G.scenes.find(s => s[0] === +id);
      if (!scene) return no(404, 'not_found');
      for (const [i, method, params] of scene[2]) { const v = find(G.vacs[i].detail.id); if (v) later(.4, () => v.carryOut([[method, params]], 'scene')); }
      return {status: 202, data: OK};
    }],

    ['GET', 'vacs/found', () => ({found: G.found.map(f => ({...f, added: !!find(f.id)})), max: 6})],
    ['PUT', 'vacs', d => {
      let added = 0;
      for (const id of d.ids || []) { const v = !find(id) && G.vacs.find(x => x.detail.id === id); if (v) { vacs.push(new Vac(v)); added++; } }
      if (added) emit({type: 'vacs'});
      return {added};
    }],
    ['GET', 'vacs/(\\w+)', (d, q, v) => v.detail()],
    ['PATCH', 'vacs/(\\w+)', (d, q, v) => {
      if (d.name != null) v.name = d.name.trim() || v.d.name;
      Object.assign(v.d.show, d.show);
      emit(d.name == null ? {type: 'vac', vac: v.summary()} : {type: 'vacs'});
    }],
    ['DELETE', 'vacs/(\\w+)', (d, q, v) => {
      vacs = vacs.filter(x => x !== v);
      if (info.matter_vac === v.id) info.matter_vac = vacs[0] ? vacs[0].id : null;
      emit({type: 'vacs'});
    }],
    ['POST', 'vacs/(\\w+)/command', (d, q, v) => {
      const steps = v.command(d);
      if (!steps) return steps === null ? no(409, 'unsupported') : no(400, 'bad_request');
      later(.2, () => v.carryOut(steps, d.do || (d.rooms ? 'clean_rooms' : 'mode')));
      return {status: 202, data: OK};
    }],
    ['GET', 'vacs/(\\w+)/map', (d, q, v) => {
      v.wanted = sec() + 30;
      const headers = {'X-Map-Seq': String(v.seq), 'X-Map-Age': String(Math.floor(sec() - v.seqAt)), 'X-Map-State': 'ok'};
      return +q.get('after') === v.seq ? new Response(null, {status: 204, headers}) : new Response(v.r.map(), {headers});
    }],
    ['GET', 'vacs/(\\w+)/records/(\\d+)/map', (d, q, v, begin) => new Response(v.r.recordMap(begin))],
    ['POST', 'vacs/(\\w+)/rpc', (d, q, v) => {
      if (!/^[A-Za-z0-9_.]{1,47}$/.test(d.method || '')) return no(400, 'bad_request');
      if (D.blocked.includes(d.method)) return no(403, 'blocked', {detail: null});
      const result = v.r.call(d.method, d.params);
      if (one(result) === 'unknown_method') return no(409, 'unknown', {detail: null});
      later(.1, () => v.look());
      return {result};
    }],
    ['GET', 'vacs/(\\w+)/schedules', (d, q, v) => ({schedules: v.schedules})],
    ['POST', 'vacs/(\\w+)/schedules', (d, q, v) => { const s = schedule(d, v); if (!s) return no(400, 'bad_request'); v.schedules.push({id: String(Date.now()), ...s}); }],
    ['PUT', 'vacs/(\\w+)/schedules/(\\w+)', (d, q, v, id) => {
      const old = v.schedules.find(s => s.id === id), s = Object.keys(d).join() === 'on' ? d : schedule(d, v);
      if (!old) return no(404, 'not_found');
      if (!s) return no(400, 'bad_request');
      Object.assign(old, s);
    }],
    ['DELETE', 'vacs/(\\w+)/schedules/(\\w+)', (d, q, v, id) => { v.schedules = v.schedules.filter(s => s.id !== id); }],
    ['DELETE', 'vacs/(\\w+)/camera/pin', () => {}],
    ['POST', 'vacs/(\\w+)/camera/(?:alive|stop)', () => {}],

    // No account, password, file or camera has a place here.
    ['POST', 'account(?:/code)?|admin/(?:password|decline)|login|logout|wifi/connect|firmware/(?:install|upload)|backup|restore(?:/check)?|factory-reset', demo],
    ['DELETE', 'account|admin/password', demo],
    ['POST', 'vacs/(\\w+)/camera/start', demo]
  ].map(([method, path, f]) => [method, new RegExp(`^/api/(?:${path})$`), f]);

  D.knows = (method, path) => ROUTES.some(r => r[0] === method && r[1].test(path));  // for test/web/test_demo.mjs

  function answer(method, url, body) {
    const path = decodeURIComponent(url.pathname);
    for (const [m, p, f] of ROUTES) {
      const at = m === method && p.exec(path);
      if (!at) continue;
      let d = {}, [, id, more] = at;
      try { d = JSON.parse(body); } catch { /* none, or a file */ }
      if (path.startsWith('/api/vacs/') && id) { id = find(id); if (!id) return no(404, 'not_found'); }
      try { return f(d || {}, url.searchParams, id, more); } catch (e) {
        if (e instanceof No) return no(409, 'refused', {detail: e.said});
        throw e;
      }
    }
    console.error(`demo: nothing answers ${method} ${path}`);
    return no(404, 'not_found');
  }
  const pack = out => out instanceof Response ? out : new Response(JSON.stringify(out && out.status && 'data' in out ? out.data : out || OK), {status: out && out.data ? out.status : 200, headers: {'Content-Type': 'application/json'}});

  // ---- in the place of the network ----

  const real = window.fetch.bind(window);
  window.fetch = async (to, o = {}) => {
    const url = new URL(to, location.href);
    if (!url.pathname.startsWith('/api/')) return real(to, o);
    const body = o.body instanceof Blob ? await o.body.text() : o.body;
    await new Promise(r => setTimeout(r, 30 + Math.random() * 60));
    if (Date.now() < away) throw new TypeError('no answer');
    return pack(answer(o.method || 'GET', url, body));
  };
  window.WebSocket = class {
    constructor() { setTimeout(() => { if (Date.now() < away) return this.close(); if (this.gone) return; sockets.add(this); if (this.onopen) this.onopen({}); }, 60); }
    say(m) { setTimeout(() => { if (!this.gone && this.onmessage) this.onmessage({data: JSON.stringify(m)}); }); }
    send() {}
    close() { if (this.gone) return; this.gone = true; sockets.delete(this); setTimeout(() => { if (this.onclose) this.onclose({}); }); }
  };
  // Files go up with this one, and the demo takes none.
  window.XMLHttpRequest = class extends window.XMLHttpRequest {
    open(method, to, ...more) {
      const url = new URL(to, location.href);
      this.asks = url.pathname.startsWith('/api/') && [method, url];
      if (!this.asks) super.open(method, to, ...more);
    }
    setRequestHeader(...a) { if (!this.asks) super.setRequestHeader(...a); }
    abort() { this.gone = true; if (!this.asks) super.abort(); }
    send(body) {
      if (!this.asks) return super.send(body);
      setTimeout(() => {
        if (this.gone) return;
        const {status, data} = answer(...this.asks);
        for (const [k, value] of Object.entries({status, responseText: JSON.stringify(data), response: JSON.stringify(data), readyState: 4})) Object.defineProperty(this, k, {value});
        this.dispatchEvent(new Event('load'));
      }, 500);
    }
  };

  // By itself, and not in the website's frame, it says what it is.
  if (window.top === window) {
    document.addEventListener('DOMContentLoaded', () => {
      const bar = document.createElement('div'), a = document.createElement('a'), p = document.createElement('span'), b = document.createElement('button'), s = document.createElement('style');
      bar.lang = W.html;
      bar.id = 'demo-bar';
      a.href = W.home + '#demo'; a.textContent = W.back;
      p.textContent = W.bar;
      b.type = 'button'; b.textContent = W.reset;
      b.onclick = () => location.replace(location.pathname + location.search);
      bar.append(a, p, b);
      s.textContent = '#demo-bar{display:flex;flex-wrap:wrap;align-items:center;gap:0 18px;padding:4px max(16px,env(safe-area-inset-left));background:#3D3566;color:#E4DFF5;font-size:15px;line-height:1.5}' +
        '#demo-bar span{flex:1 1 15em;padding:6px 0}#demo-bar a,#demo-bar button{min-height:44px;display:inline-flex;align-items:center;padding:0;border:0;background:none;color:#fff;font:inherit;text-decoration:underline;text-underline-offset:.2em;cursor:pointer}' +
        '#demo-bar :focus-visible{outline:3px solid #fff;outline-offset:2px;border-radius:4px}' +
        '@media(max-width:640px){#demo-bar{padding-bottom:8px}#demo-bar span{order:1;flex-basis:100%;padding:0;font-size:14px}#demo-bar button{margin-left:auto}}';
      document.head.append(s);
      document.body.prepend(bar);
    });
  }
  info.lang = lang;
})();
