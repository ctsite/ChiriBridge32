// SPDX-License-Identifier: GPL-3.0-or-later
//
// The robots: the list, one robot's page with its map, what it can be told
// to do, and what the bridge asks it for.

// ---- What is known ----------------------------------------------------------
// S.vacs: the summaries of /api/status, kept up to date by events; at is when
// each came, for the ages in it. The rest is asked for when a page needs it:
// D[id] the robot's detail, MP[id] its map, RD[id][key] its answers.
var D = {}, MP = {}, RD = {};

function vac(id) {
  var l = S.vacs || [];
  for (var i = 0; i < l.length; i++) if (l[i].id === id) return l[i];
  return null;
}
function single() { return (S.vacs || []).length === 1; }
function can(r, cap) { return !!D[r.id] && D[r.id].caps.indexOf(cap) >= 0; }
function stamp(v) { v.at = Date.now(); return v; }

function loadVacs() {
  return api('GET', '/api/status').then(function (r) {
    if (!r.ok) { if (!S.vacs) S.vacsErr = errText(r); return r; }
    S.vacsErr = '';
    S.vacs = (r.data.vacs || []).map(stamp);
    S.bridge = r.data.bridge;
    if (r.data.account) S.info.account = r.data.account;
    S.vacs.forEach(settle);
    return r;
  });
}
function loadDetail(id) {
  return api('GET', '/api/vacs/' + enc(id)).then(function (r) {
    if (r.ok) D[id] = r.data;
    return r;
  });
}
function loadScenes() {
  return api('GET', '/api/scenes').then(function (r) { if (r.ok) S.scenes = r.data.scenes || []; });
}

EV.vac = function (m) {
  var i, l = S.vacs || [];
  for (i = 0; i < l.length; i++) if (l[i].id === m.vac.id) { l[i] = stamp(m.vac); settle(l[i]); return; }
  loadVacs();
};
EV.vacs = function () { D = {}; loadVacs().then(only).then(function () { if (S.scr === 'robot') enter(); R(); }); };
EV.rooms = function (m) { if (D[m.id]) loadDetail(m.id).then(R); };
EV.map = function (m) { if (S.scr === 'robot' && S.arg === m.id && wantsMap()) loadMap(m.id); };
EV.scenes = function () { if (S.scenes) loadScenes().then(R); };
EV.refused = function (m) {
  var r = vac(m.id);
  if (S.pend && S.pend.id === m.id) refuse(r && /^(busy|base)$/.test(grp(r)) ? t('cmdBusy', {state: stateText(r)}) : t('cmdRefused0', {cmd: t(CMD[S.pend.v][1])}));
  else toast(t('refusedAny', {name: vacName(m.id)}));
};

// Asks the robot itself; resolves like api(), the answer in data.result.
function rpc(id, method, params, o) {
  return api('POST', '/api/vacs/' + enc(id) + '/rpc', {method: method, params: params === undefined ? [] : params}, o || {timeout: 30000});
}
// Why a robot didn't do something.
function whyText(r) {
  var d = r.data && r.data.detail;
  if (r.error === 'refused' && d) return t('why', {why: d.message || (typeof d === 'string' ? d : JSON.stringify(d))});
  return errText(r);
}
// Many answers come in a list of one.
function first(x) { return Array.isArray(x) ? x[0] : x; }

// One answer of a robot, kept: {v} or {err}, with the request under way in
// busy. One after the other: the bridge has two hands for such requests, and
// the map and the commands need one of them.
var line = Promise.resolve();
function got(r, key) { var a = RD[r.id] && RD[r.id][key]; return a && 'v' in a ? a.v : null; }
function state(r, key) { return (RD[r.id] || {})[key] || {}; }
function want(r, key, ask, read, fresh) {
  var all = RD[r.id] || (RD[r.id] = {}), a = all[key] || (all[key] = {});
  if (a.busy || (a.t && Date.now() - a.t < (fresh || 0))) return;
  a.busy = true;
  line = line.then(function () {
    return ask().then(function (x) {
      a.busy = false;
      if (x.ok) { a.t = Date.now(); a.err = ''; try { a.v = read(x.data); } catch (e) { a.err = t('e.generic', {code: 'answer'}); } } else { a.err = x.error; a.res = x; }
      R();
    });
  });
}
function wantRpc(r, key, method, params, read, fresh) {
  want(r, key, function () { return rpc(r.id, method, params); }, function (d) { return read(d.result); }, fresh);
}
// Changes something: shown at once, taken back when the robot doesn't agree.
function change(r, key, v, method, params, after) {
  var a = (RD[r.id] || {})[key];
  if (!a) return;
  var was = a.v;
  a.v = v;
  a.n = (a.n || 0) + 1;
  var n = a.n;
  rpc(r.id, method, params).then(function (x) {
    if (x.ok) { if (after) after(); return; }
    if (a.n === n) a.v = was;
    toast(whyText(x));
  });
}
// The last of a row of quick changes, as from a slider.
var soons = {};
function soon(key, fn) { clearTimeout(soons[key]); soons[key] = setTimeout(fn, 400); }

// ---- What it is doing -----------------------------------------------------------

// Each phase belongs to one group, and the group decides the buttons.
var GROUP = {idle: 'ready', charging: 'docked', charged: 'docked', cleaning: 'work', mapping: 'work', going: 'work', paused: 'paused', returning: 'home',
  emptying: 'base', washing: 'base', drying: 'base', error: 'error', offline: 'off', driven: 'rc', busy: 'busy'};
function grp(r) { return r.seen_s == null ? 'off' : GROUP[r.phase] || 'busy'; }
function docked(r) { var g = grp(r); return g === 'docked' || g === 'base'; }
function canPick(r) { var g = grp(r); return g === 'ready' || g === 'docked' || r.phase === 'drying'; }
function stateText(r) { return grp(r) === 'off' ? t('state.101') : r.phase === 'drying' ? t('state.dry') : r.state == null ? t('stUnknown') : te('state.', r.state, 'stateOther'); }
function seen(r) { return r.seen_s == null ? null : r.seen_s + since(r.at); }
function durText(s) { var m = Math.round(s / 60); return m >= 60 && m % 60 === 0 ? t('u.h', {n: m / 60}) : m < 60 ? t('u.min', {n: m}) : t('u.hm', {h: Math.floor(m / 60), m: m % 60}); }
function areaText(cm2) { return t('u.m2', {n: num(cm2 / 10000)}); }

// A day as people say it, and its time.
function dayText(d, brief) {
  var a = new Date(d.getFullYear(), d.getMonth(), d.getDate()), b = new Date(S.now), n = Math.round((new Date(b.getFullYear(), b.getMonth(), b.getDate()) - a) / 86400000);
  if (n >= -1 && n <= 1) return t(n === 0 ? 'today' : n === 1 ? 'yesterday' : 'tomorrow');
  return d.toLocaleDateString(LANGS[S.lang].html, d.getFullYear() === b.getFullYear() || brief ? {month: 'numeric', day: 'numeric', weekday: brief ? undefined : 'short'} : {year: 'numeric', month: 'numeric', day: 'numeric'});
}
function two(n) { return ('0' + n).slice(-2); }
function clock(d) { return two(d.getHours()) + ':' + two(d.getMinutes()); }
// brief: without the day of the week, where it shares a line.
function whenText(s, brief) { var d = new Date(s * 1000); return dayText(d, brief) + ' ' + clock(d); }

// Where it is: said by the robot for a clean of one room, else read off the map.
function roomOf(r) {
  var m = mapOf(r), g = grp(r);
  if (g !== 'work' && g !== 'paused' && g !== 'error') return 0;
  if (r.room) return r.room;
  var at = m && m.robot ? CM.roomAt(m, m.robot.x, m.robot.y) : -1;
  return at > 0 ? at : 0;
}
function roomName(r, id) {
  var l = (D[r.id] && D[r.id].rooms) || [];
  for (var i = 0; i < l.length; i++) if (l[i].id === id) return l[i].name;
  return t('roomN', {n: id});
}
// What the robot is doing, in one sentence, and what is worth knowing with it.
function sentence(r) {
  var s = stateText(r), in_ = roomOf(r);
  return in_ ? t('stIn', {state: s, room: roomName(r, in_)}) : s;
}
function lastText(r) {
  var h = got(r, 'last');
  if (r.done_s != null) return t('lastClean', {when: whenText(S.now / 1000 - r.done_s - since(r.at), 1)});
  return h ? t('lastClean', {when: whenText(h.begin, 1)}) : h === false ? t('neverClean') : '';
}
function jobFacts(r) {
  var g = grp(r), s = seen(r);
  if (g === 'off') return s == null ? t('neverSeen') : ago('silent', s);
  if ((g === 'work' || g === 'paused' || g === 'home' || g === 'error') && r.time_s) return facts([durText(r.time_s), areaText(r.area_cm2)]);
  // The mop gets washed before a clean, and in between.
  if (r.phase === 'washing' && r.cleaning) return r.time_s ? t('washThen', {job: facts([durText(r.time_s), areaText(r.area_cm2)])}) : t('washFirst');
  return lastText(r);
}
// What is wrong, and what helps.
function errLines(r) { return (r.error ? te('err.', r.error, 'errOther') : stateText(r)).split('|'); }
function dockLines(r) { return te('dockErr.', r.dock_error, 'dockErrOther').split('|'); }

// ---- Maps ---------------------------------------------------------------------------
// MP[id]: {seq, map, st (X-Map-State), at (when the robot made it)}

function wantsMap() { return !S.sub || S.sub === 'rooms'; }
function loadMap(id) {
  var p = MP[id] || (MP[id] = {seq: 0, map: null, st: 'reading', at: 0});
  if (p.busy) { p.again = true; return p.busy; }
  p.busy = api('GET', '/api/vacs/' + enc(id) + '/map?after=' + p.seq, undefined, {blob: 1}).then(function (r) {
    if (!r.ok) return null;
    p.st = r.headers.get('X-Map-State') || p.st;
    var age = +r.headers.get('X-Map-Age') || 0, seq = +r.headers.get('X-Map-Seq') || 0;
    if (r.status === 204) { if (p.map) p.at = Date.now() - age * 1000; return null; }
    return new Response(r.data).arrayBuffer().then(function (b) {
      var m = null;
      try { m = readMap(b); } catch (e) { /* not a map after all */ }
      p.seq = seq;
      if (m) { p.map = m; p.at = Date.now() - age * 1000; }
    });
  }).then(function () {
    p.busy = null;
    R();
    if (p.again) { p.again = false; return loadMap(id); }
  });
  return p.busy;
}
// The map with the rooms' names, as they are now.
function mapOf(r) {
  var m = MP[r.id] && MP[r.id].map;
  if (m) m.rooms.forEach(function (rm) { rm.name = roomName(r, rm.id); });
  return m || null;
}
// The rooms to choose from: those on the map, or without one those the robot names.
function roomsOf(r) {
  var m = mapOf(r);
  return m && m.rooms.length ? m.rooms : m ? [] : (D[r.id] && D[r.id].rooms) || [];
}

// The page's own state, per robot: how the map is held and what is chosen on it.
var UI = {};
function ui(id) {
  if (!UI[id]) {
    UI[id] = {view: {k: 1, x: 0, y: 0, rot: 0}, mode: 'room', sel: [], zones: [], zsel: -1, target: null, reps: 1, floor: null};
    try { UI[id].view.rot = +localStorage.getItem('rot-' + id) & 3; } catch (e) { /* private window */ }
  }
  return UI[id];
}

// How far the clean under way has come: its rooms ([] for everywhere), and
// those done. Told from what the path has covered.
function jobOf(r) {
  var g = grp(r), m = mapOf(r);
  if (!m || (g !== 'work' && g !== 'paused' && g !== 'error') || r.phase === 'going') return null;
  var c = covered(m), here = roomOf(r), rooms = m.jobRooms.filter(function (id) { return id in c; }), u = ui(r.id);
  // In the order they were asked for, when it was here.
  if (u.asked) rooms.sort(function (a, b) { return (u.asked.indexOf(a) + 99) % 99 - (u.asked.indexOf(b) + 99) % 99; });
  return {rooms: rooms, zones: m.zones.length > 0, done: m.rooms.map(function (x) { return x.id; }).filter(function (id) { return c[id] > .6 && id !== here && (!rooms.length || rooms.indexOf(id) >= 0); })};
}

function mountMaps() {
  mountVideo();
  var els = app.querySelectorAll('[data-map]'), i;
  for (i = 0; i < els.length; i++) {
    var p = els[i].getAttribute('data-map').split('@'), r = vac(p[0]);
    if (!r) continue;
    if (p[1]) histMap(els[i], r, p[1]); else liveMap(els[i], r);
  }
}
function liveMap(el, r) {
  var u = ui(r.id), g = grp(r), pick = canPick(r);
  var o = {map: mapOf(r), view: u.view, mode: pick ? u.mode : 'view', sel: pick && u.mode === 'room' ? u.sel : [], zones: u.zones, zsel: u.zsel,
    target: u.target, job: jobOf(r), live: g === 'work', off: g === 'off'};
  // The module moves zones in the array it was given and says which one is
  // chosen on the options object; the page keeps both.
  o.on = {
    change: R,
    room: function (id) { A.room(id); R(); },
    zone: function () { u.zsel = o.zsel; guard(); R(); },
    target: function (p) { u.target = p; u.byRoom = null; guard(); R(); },
    bad: function (k) { toast(t(k)); }
  };
  CM.mount(el, o);
}

// ---- The list ---------------------------------------------------------------------------

// With one robot its page is the first tab's first level: no list in between.
function only(r) { if (S.scr === 'robots' && single()) go('robot', S.vacs[0].id); return r; }
ENTER.robots = function () { if (single()) only(); loadVacs().then(only).then(R); };
POLL.robots = [60000, 5000, function () { return loadVacs().then(only); }];

V.robots = function () {
  var h = '<div class="hdr"><h1 class="big">' + T('robotsTitle') + '</h1>';
  if (!S.vacs) return h + '</div>' + (S.vacsErr ? alertBox('', '', S.vacsErr) : hd(t('allHd')) + card(skel(t('loading'), 3)));
  if (!S.vacs.length) return h + '</div>' + acctAlert() + emptyBox('robot', t('noRobots'), t('noRobotsLead'), t('addRobots'), 'addRobots');
  h += '<button type="button" class="pill pri" data-a="addRobots">' + ic('plus', 16) + T('addShort') + '</button></div>' + pwAlert() + acctAlert();
  function byName(a, b) { return a.name.localeCompare(b.name, undefined, {numeric: true}); }
  var bad = S.vacs.filter(function (r) { var g = grp(r); return g === 'error' || g === 'off'; }).sort(byName);
  var rest = S.vacs.filter(function (r) { return bad.indexOf(r) < 0; }).sort(byName);
  if (bad.length) h += hd(t('attnHd')) + card(bad.map(robotRow).join(''));
  if (rest.length) h += hd(t(bad.length ? 'allHd' : 'robotsTitle'), liveMark()) + card(rest.map(robotRow).join(''));
  return h + usCard() + card(navRow('acct', t('acctRow'), acctState() === 'none' ? '#signin' : '#acct', account().email ? t('acctAs', {user: account().email}) : ''), 'm24');
};
function liveMark() {
  return '<span class="live"><span class="dot' + (S.wsUp ? ' on' : '') + '"></span>' + T(S.wsUp ? 'live' : 'notLive') + '</span>';
}
function pwAlert() { return adm() === 'declined' ? alertBox('w', '', t('noPwAlert'), t('setPw'), 'setPw') : ''; }
function acctAlert() { return acctState() === 'expired' ? alertBox('w', '', t('acctExpired'), t('acctAgain'), 'nav', '#signin') : ''; }
A.addRobots = function () { nav(acctState() === 'ok' ? '#pick' : '#signin'); };

function robotRow(r) {
  var g = grp(r), on = g === 'work' || g === 'home', act = '';
  // The one thing most likely wanted from the list. Nothing for a robot that can't take it.
  if (g === 'ready' || g === 'docked') act = ['start', 'rowStart', 'rowStartAria'];
  else if (on) act = ['pause', 'rowPause', 'rowPauseAria'];
  else if (g === 'paused') act = ['resume', 'rowResume', 'rowResumeAria'];
  var pend = S.pend && S.pend.id === r.id;
  var line = g === 'error' ? '<span class="t2 bad">' + esc(errLines(r)[0]) + '</span>' : g === 'off' ? '<span class="t2 bad">' + esc(facts([stateText(r), jobFacts(r)])) + '</span>' : '<span class="t2">' + esc(sentence(r)) + '</span>';
  var f = g === 'off' ? '' : '<span class="t2">' + esc(facts([r.battery == null ? '' : t('batV', {n: r.battery}), r.local ? '' : t('viaCloud')])) + '</span>';
  return '<div class="r" data-k="rb-' + esc(r.id) + '"><button type="button" class="rg" data-a="nav" data-v="' + esc(base(r)) + '"><span class="tile ut' + (on ? ' on' : '') + '">' + ic('robot', 24) + '</span>' +
    '<span class="tx"><span class="nm"><span class="t1 el"' + langAttr(r.name) + '>' + esc(r.name) + '</span></span>' + line + f + '</span></button>' +
    (act ? '<button type="button" class="pill" data-a="rowCmd" data-v="' + act[0] + ':' + esc(r.id) + '" aria-label="' + T(act[2], {name: r.name}) + '"' + dis(pend) + '>' + (pend ? spin(16) : T(act[1])) + '</button>' : '') + CHEV + '</div>';
}
A.rowCmd = function (v) { var i = v.indexOf(':'), r = vac(v.slice(i + 1)); if (r) run(r, v.slice(0, i)); };

// ---- One robot -----------------------------------------------------------------------------

function base(r) { return '#r/' + encodeURIComponent(r.id); }
function robotBack() {
  var b = '#r/' + encodeURIComponent(S.arg);
  if (S.sub2) return b + '/' + S.sub;
  return S.sub === 'cmd' ? b + '/rset' : S.sub ? b : single() ? '' : '#robots';
}

ENTER.robot = function () { if (S.vacs) enter(); else loadVacs().then(function () { enter(); R(); }); };
// With live updates the map says when there is a new one; asking now and
// then tells the bridge that somebody still looks.
POLL.robot = [20000, 5000, function () {
  var r = vac(S.arg), a = [];
  if (!S.wsUp || !r) a.push(loadVacs());
  if (r && wantsMap()) a.push(loadMap(r.id));
  return Promise.all(a);
}];
function enter() {
  var r = vac(S.arg);
  if (!r) return;
  S.cmdErr = null;
  if (wantsMap()) loadMap(r.id);
  (D[r.id] ? Promise.resolve() : loadDetail(r.id)).then(function () {
    if (S.scr !== 'robot' || S.arg !== r.id || !D[r.id]) return;
    if (S.sub) { if (LOAD[S.sub]) LOAD[S.sub](r); } else {
      if (!S.scenes && acctState() !== 'none') loadScenes().then(R);
      wantHist(r, 1, 300000);
      wantMaps(r, 600000);
      if (!got(r, 'sched')) wantSched(r);
    }
    R();
  });
}

V.robot = function () {
  var r = vac(S.arg);
  if (!S.vacs) return S.vacsErr ? alertBox('', '', S.vacsErr) : wait(t('loading'));
  if (!r) return emptyBox('robot', t('goneT'), t('goneL'), t('robotsTitle'), 'toRobots');
  if (S.sub && SUB[S.sub]) return SUB[S.sub](r);
  var g = grp(r), u = ui(r.id), m = mapOf(r), off = g === 'off', pick = canPick(r), h = '', e;
  if (u.floor !== r.map) { u.floor = r.map; u.sel = []; u.zones = []; u.zsel = -1; u.target = null; }
  h += '<div class="hdr"><h1' + (single() ? ' class="big"' : '') + langAttr(r.name) + '>' + esc(r.name) + '</h1>' +
    (can(r, 'camera') ? '<button type="button" class="pill" data-a="nav" data-v="' + esc(base(r)) + '/video"' + dis(off) + '>' + ic('cam', 18) + T('video') + '</button>' : '') + '</div>';
  h += (single() ? pwAlert() : '') + acctAlert();
  if (g === 'error') { e = errLines(r); h += alertBox('', e[0], e[1] || ''); }
  if (r.dock_error && !off) { e = dockLines(r); h += alertBox('w', e[0], e[1] || '', t('nav.dock'), 'nav', base(r) + '/dock'); }

  // The state, the map and what to do on it: one card.
  var pend = S.pend && S.pend.id === r.id, t2 = pend ? '<span class="t2">' + spin(14) + T('sending') + '</span>' :
    S.conf && S.conf.id === r.id && S.conf.until > S.now ? '<span class="t2 ok" role="status">' + T('confirmed') + '</span>' :
    '<span class="t2' + (off ? ' bad' : '') + '">' + esc(off ? t('offSince', {ago: jobFacts(r)}) : jobFacts(r)) + '</span>';
  var c = '<div class="cs now"><div class="ct' + (g === 'work' ? ' on' : '') + '">' + ic('bot', 32) + '</div><div class="tx"><span class="t1' + (g === 'error' ? ' bad' : '') + '">' +
    esc(sentence(r)) + '</span>' + t2 + '</div>' + (off || r.battery == null ? '' : battery(r.battery, g === 'docked' || g === 'base')) + '</div>';
  if (r.progress != null && (g === 'work' || g === 'paused')) c += '<div class="pg"><div class="prog" role="progressbar" aria-label="' + T('jobPct', {n: r.progress}) + '" aria-valuenow="' + r.progress + '" aria-valuemin="0" aria-valuemax="100"><i style="width:' + r.progress + '%"></i></div><span aria-hidden="true">' + r.progress + '%</span></div>';
  c += '<div class="mpw">' + (can(r, 'rooms') || !D[r.id] ? seg([['room', t('mm.room')], ['zone', t('mm.zone')], ['goto', t('mm.goto')]], u.mode, 'mapMode', t('mmAria'), !pick || !m) :
    seg([['room', t('mm.all')], ['zone', t('mm.zone')], ['goto', t('mm.goto')]], u.mode, 'mapMode', t('mmAria'), !pick || !m));
  h += card(c + mapBox(r, m, u, pick) + '</div>' + mapFoot(r, m, u));
  if (S.cmdErr && S.cmdErr.id === r.id) h += errLine(S.cmdErr.msg);
  if (off) h += '<p class="note">' + T('offCtl') + '</p>';
  else if (!r.local) h += '<p class="note">' + T('viaCloudNote') + '</p>';
  else if (!pick && m && g !== 'busy') h += '<p class="note">' + T(g === 'base' && !r.cleaning ? 'mapLockedB' : 'mapLocked') + '</p>';

  if (D[r.id]) h += card('<button type="button" class="r" data-a="sheet" data-v="mode"' + dis(off) + '><span class="tx">' + T('modeRow') + '<span class="t2">' + esc(modeSum(r)) + '</span></span>' + CHEV + '</button>');

  // The list that does what the map does.
  if (!off || m) h += m && u.mode === 'zone' && pick ? zoneList(r, m, u) : m && u.mode === 'goto' && pick ? gotoList(r, m, u) : roomList(r, u, pick);

  var mine = (S.scenes || []).filter(function (s) { return s.vacs.indexOf(r.id) >= 0; });
  if (mine.length) {
    h += hd(t('scenesHd')) + card(mine.map(function (s) {
      return '<div class="r" data-k="sn-' + esc(s.id) + '"><span class="tile">' + ic('star', 22) + '</span><span class="tx"' + langAttr(s.name) + '>' + esc(s.name) + '</span><button type="button" class="pill" data-a="scene" data-v="' + esc(s.id) +
        '" aria-label="' + T('sceneRunAria', {name: s.name}) + '"' + dis(!pick || S.busy.scene) + '>' + (S.busy.scene === String(s.id) ? spin(16) : T('sceneRun')) + '</button></div>';
    }).join('')) + '<p class="note">' + T('scenesNote') + '</p>';
  }
  h += moreCard(r) + card((can(r, 'camera') || !off ? link(t('findMe'), 'find', r.id, off ? 'dim' : '', t('findSub')) : '') + link(t('spot'), 'cmd', 'spot', !pick ? 'dim' : '', t('spotSub')));
  h += card(link(t('removeRobot'), 'removeAsk', r.id, 'bd'), 'm24');

  // The buttons: always three, always in the same places.
  var a = acts(r, u);
  return h + '<div class="dock"><div class="act">' + btn(t('aStop'), 'cmd', {cls: 'b2', v: 'stopAsk', off: !a.stop}) + btn(t('aDock'), 'cmd', {cls: 'b2', v: 'dock', off: !a.dock}) +
    btn(a.label, 'cmd', {v: a.cmd, off: !a.main, id: 'mainbtn'}) + '</div></div>';
};
A.toRobots = function () { nav('#robots'); };

// The robot's other pages, each with what is worth knowing before going there.
function moreCard(r) {
  var b = base(r) + '/', due = dueParts(r), h = '', l = got(r, 'last'), maps = got(r, 'maps') || [], sch = got(r, 'sched');
  if (hasDock(r)) h += navRow('dock', t('nav.dock'), b + 'dock', r.dock_error ? dockLines(r)[0] : t('dockOk'), r.dock_error ? 'warn' : '');
  h += navRow('brush', t('nav.parts'), b + 'parts', due.length === 1 ? t('partsDueOne', {name: t('part.' + PNAME[due[0]])}) : due.length ? tn('partsDue', due.length) : r.parts ? t('partsOk') : '', due.length ? 'warn' : '');
  h += navRow('sched', t('nav.sched'), b + 'sched', sch ? schedSum(sch) : '');
  h += navRow('hist', t('nav.hist'), b + 'hist', l ? t('histSum', {when: whenText(l.begin, 1), result: finText(l)}) : l === false ? t('histNone') : '');
  if (maps.length > 1) h += navRow('floors', t('nav.maps'), b + 'maps', t('mapsSum', {name: floorName(maps, r.map)}));
  if (can(r, 'remote')) h += navRow('joy', t('nav.rc'), b + 'rc');
  h += navRow('set', t('nav.rset'), b + 'rset');
  if (S.info.platform === 'matter') h += navRow('matter', t('nav.homeMt'), '#matter', matterVac() === r.id ? t('homeSumMt') : t('homeSumMtNo', {name: vacName(matterVac())}));
  else if (S.info.platform === 'homekit' && D[r.id]) h += navRow('home', t('nav.home'), b + 'home', tn('homeSum', shownCount(r, D[r.id].show)));
  return hd(t('moreHd')) + card(h + navRow('info', t('nav.info'), b + 'info'));
}

function mapBox(r, m, u, pick) {
  var p = MP[r.id] || {st: 'reading'}, off = grp(r) === 'off', over = null, in_ = roomOf(r), at = p.at ? clock(new Date(p.at)) : '';
  if (!m) {
    if (p.st === 'reading' || p.st === 'ok') return '<div class="mp sk" role="img" aria-label="' + T('mapLoading') + '"></div>';
    var k = p.st === 'offline' ? 'mapCloud' : 'mapNone';
    return '<div class="mp"><div class="mpe">' + ic('rooms', 40) + '<b>' + T(k + 'T') + '</b>' + T(k) + '</div></div>';
  }
  if (p.st === 'busy') over = ['mapBusyT', t('mapBusy', {at: at})];
  else if (p.st === 'offline') over = ['mapCloudT', t('mapCloud')];
  else if (mapStale(r)) over = ['', t('mapStale')];
  return '<div class="mp' + (u.view.k > 1 ? ' zm' : '') + (pick && u.mode === 'zone' ? ' dr' : '') + (off ? ' old' : '') + '"><div class="mpc" data-own data-map="' + esc(r.id) + '" tabindex="0" role="img" aria-label="' +
    T(in_ ? 'mapAria' : 'mapAria0', {name: r.name, n: m.rooms.length, room: in_ ? roomName(r, in_) : ''}) + '"></div></div>' +
    (over ? '<div class="mpn" role="status">' + ic('warn', 18) + '<div>' + (over[0] ? '<b>' + T(over[0]) + '</b>' : '') + '<span>' + esc(over[1]) + '</span></div></div>' : '');
}
// Old while the robot moves: something keeps new ones away.
function mapStale(r) { var g = grp(r), p = MP[r.id]; return (g === 'work' || g === 'home') && p && p.at && S.now - p.at > 60000; }
function mapFoot(r, m, u) {
  var p = MP[r.id] || {}, g = grp(r), s = p.at ? (S.now - p.at) / 1000 : 0, stale = p.st === 'busy' || p.st === 'offline' || mapStale(r), a = s < 10 ? t('mapJust') : ago('ago', s);
  var lost = S.wsLost && !S.wsUp && S.now - S.wsLost > 5000;
  return '<div class="mpt"><span class="live' + (stale || lost ? ' warn' : '') + '"><span class="dot' + (g === 'work' && !stale && !lost && m ? ' on' : '') + '"></span>' +
    esc(lost ? t('notLive') : !m ? t(p.st === 'reading' || !p.st ? 'mapLoading' : 'mapNoneCap') : g === 'off' ? t('mapOffT') : stale ? t('mapStaleT', {ago: a}) : t(g === 'work' ? 'mapLive' : 'mapIdle', {ago: a})) + '</span>' +
    '<button type="button" class="ib" data-a="mapRot" aria-label="' + T('mapRotate') + '"' + dis(!m) + '>' + ic('rot', 22) + '</button>' +
    '<button type="button" class="ib" data-a="mapFit" aria-label="' + T('mapFit') + '"' + dis(!m || u.view.k === 1) + '>' + ic('fit', 22) + '</button></div>';
}

function repsRow(u, off) {
  return '<div class="r"><span class="tx">' + T('repeat') + '</span>' + seg([1, 2, 3].map(function (n) { return [n, t('u.times', {n: n})]; }), u.reps, 'reps', t('repeat'), off) + '</div>';
}
function roomList(r, u, pick) {
  var rooms = roomsOf(r), job = jobOf(r), g = grp(r), here = roomOf(r);
  // An old robot knows no rooms: it cleans everything or a zone.
  if (D[r.id] && !can(r, 'rooms')) return '';
  var h = hd(t('roomsHd'), u.sel.length && pick ? '<button type="button" class="tl" data-a="roomsClear">' + T('roomsClear') + '</button>' : '');
  if (!rooms.length) return mapOf(r) ? h + card('<div class="r"><span class="tx t2">' + T('noRooms') + '</span></div>') : '';
  // During a clean the list says how far it has come, and takes no choices.
  if (job) {
    if (job.zones) return '';
    var show = job.rooms.length ? job.rooms.map(function (id) { return {id: id, name: roomName(r, id)}; }) : rooms;
    return h + card(show.map(function (rm) {
      var done = job.done.indexOf(rm.id) >= 0, now = here === rm.id;
      return '<div class="r"><span class="tx"' + langAttr(rm.name) + '>' + esc(rm.name) + '</span><span class="v">' + (now ? '<b>' + T(g === 'work' ? 'roomNow' : 'roomHere') + '</b>' : T(done ? 'roomDone' : 'roomNext')) + '</span></div>';
    }).join(''));
  }
  return h + card(rooms.map(function (rm) {
    var n = u.sel.indexOf(rm.id) + 1;
    return '<button type="button" class="r" role="checkbox" aria-checked="' + (n > 0) + '" data-a="room" data-v="' + rm.id + '" aria-label="' + T(n ? 'roomPicked' : 'roomPick', {name: rm.name, n: n}) + '"' + dis(!pick) +
      '><span class="tx"' + langAttr(rm.name) + '>' + esc(rm.name) + '</span><span class="tck">' + (n ? '<b>' + n + '</b>' : '') + '</span></button>';
  }).join('') + repsRow(u, !pick || !u.sel.length)) + (pick ? '<p class="note">' + T('roomsHint') + '</p>' : '') + '<button type="button" class="tl lgb" data-a="sheet" data-v="legend">' + T('lgHd') + '</button>';
}
SHEETS.legend = function () {
  return sheetHead(t('lgHd')) + card(['path', 'mop', 'nogo', 'nomop', 'wall', 'carpet', 'dock', 'robot'].map(function (k) {
    return '<div class="r"><span class="lgd l-' + k + '">' + (k === 'dock' ? ic('bolt', 16) : k === 'robot' ? '<i></i>' : '') + '</span><span class="tx">' + T('lg.' + k) + '</span></div>';
  }).join('')) + '<div class="row2">' + btn(t('closeBtn'), 'close', {cls: 'b2'}) + '</div>';
};
function zoneList(r, m, u) {
  var fine = window.matchMedia && window.matchMedia('(pointer: fine)').matches, turned = u.view.rot % 2;
  // The chosen zone opens in place: buttons that do what dragging does, with
  // the map still in sight above.
  function adj(k, name, val, a, b) {
    return '<div class="r adj sub"><span class="tx">' + T(name) + '</span><button type="button" class="rb" data-a="zoneNudge" data-v="' + k + ':-1" aria-label="' + T('zn.' + k + '0') + '">' + ic(a, 22) + '</button>' +
      (val == null ? '' : '<output>' + val + '</output>') + '<button type="button" class="rb" data-a="zoneNudge" data-v="' + k + ':1" aria-label="' + T('zn.' + k + '1') + '">' + ic(b, 22) + '</button></div>';
  }
  var rows = u.zones.map(function (q, i) {
    var ok = CM.zoneOk(m, q), on = u.zsel === i, a = num((q[2] - q[0]) / 1000), b = num((q[3] - q[1]) / 1000), w = turned ? b : a, h = turned ? a : b;
    return '<div class="r" data-k="z' + i + '"><button type="button" class="rg" data-a="zoneSel" data-v="' + i + '" aria-expanded="' + on + '"><span class="num">' + (i + 1) + '</span><span class="tx">' + T('zoneN', {n: i + 1}) +
      '<span class="t2' + (ok ? '' : ' bad') + '">' + (ok ? T('zoneSize', {w: w, h: h}) : T('zoneOut')) + '</span></span></button>' +
      '<button type="button" class="pill" data-a="zoneSel" data-v="' + i + '" aria-expanded="' + on + '" aria-label="' + T('zoneEditAria', {n: i + 1}) + '">' + T(on ? 'doneBtn' : 'zoneEdit') + '</button>' +
      '<button type="button" class="ib" data-a="zoneDel" data-v="' + i + '" aria-label="' + T('zoneDel', {n: i + 1}) + '">' + ic('x', 20) + '</button></div>' +
      (on ? adj('x', 'zoneX', null, 'left', 'right') + adj('y', 'zoneY', null, 'up', 'down') + adj('w', 'zoneW', w, 'minus', 'plus') + adj('h', 'zoneH', h, 'minus', 'plus') : '');
  }).join('');
  rows += u.zones.length >= CM.MAXZONES ? '<div class="r"><span class="tx t2">' + T('zoneMax') + '</span></div>' : link(t('zoneAdd'), 'zoneAdd');
  return hd(t('zonesHd')) + card(rows + repsRow(u)) + '<p class="note">' + T(fine ? 'zonesHintM' : 'zonesHint') + '</p>';
}
function gotoList(r, m, u) {
  var at = u.target ? CM.roomAt(m, u.target[0], u.target[1]) : -1, spot = u.target && !u.byRoom;
  var rows = (spot ? '<div class="r" role="radio" aria-checked="true"><span class="tx">' + T('gotoSpot') + (at > 0 ? '<span class="t2">' + esc(roomName(r, at)) + '</span>' : '') + '</span><span class="ring">' + ic('tick', 14) + '</span></div>' : '') +
    m.rooms.map(function (rm) {
      var on = u.byRoom === rm.id;
      return '<button type="button" class="r" role="radio" aria-checked="' + on + '" data-a="gotoRoom" data-v="' + rm.id + '"><span class="tx">' + T('gotoRoom', {name: rm.name}) + '</span><span class="ring">' + (on ? ic('tick', 14) : '') + '</span></button>';
    }).join('');
  return (rows ? hd(t('gotoHd')) + '<div class="card" role="radiogroup" aria-label="' + T('gotoHd') + '">' + rows + '</div>' : '') + '<p class="note">' + T('gotoHint') + '</p>';
}

A.mapMode = function (v) { var u = ui(S.arg); u.mode = v; u.zsel = -1; guard(); };
A.mapRot = function () {
  var v = ui(S.arg).view;
  v.rot = (v.rot + 1) % 4; v.x = v.y = 0;
  try { localStorage.setItem('rot-' + S.arg, v.rot); } catch (e) { /* only for now */ }
};
A.mapFit = function () { var v = ui(S.arg).view; v.k = 1; v.x = v.y = 0; };
A.room = function (v) { var u = ui(S.arg), id = +v, i = u.sel.indexOf(id); if (i >= 0) u.sel.splice(i, 1); else u.sel.push(id); guard(); };
A.roomsClear = function () { ui(S.arg).sel = []; guard(); };
A.reps = function (v) { ui(S.arg).reps = +v; };
A.zoneAdd = function () { var u = ui(S.arg); u.zones.push(CM.newZone({map: mapOf(vac(S.arg)), zones: u.zones})); u.zsel = u.zones.length - 1; guard(); };
A.zoneSel = function (v) { var u = ui(S.arg); u.zsel = u.zsel === +v ? -1 : +v; };
A.zoneDel = function (v) { var u = ui(S.arg); u.zones.splice(+v, 1); u.zsel = -1; guard(); };
// By the screen: a turned map turns what left and width mean.
A.zoneNudge = function (v) {
  var u = ui(S.arg), q = u.zones[u.zsel], p = v.split(':'), d = +p[1] * 100, r = u.view.rot, k = p[0];
  if (!q) return;
  if (k === 'x' || k === 'y') {
    var mv = CM.scr2map(r, k === 'x' ? d : 0, k === 'y' ? -d : 0);
    q[0] += mv[0]; q[2] += mv[0]; q[1] += mv[1]; q[3] += mv[1];
  } else if ((k === 'w') !== (r % 2 === 1)) q[2] = Math.max(q[0] + 500, q[2] + d);
  else q[3] = Math.max(q[1] + 500, q[3] + d);
  guard();
};
A.gotoRoom = function (v) { var u = ui(S.arg); u.byRoom = +v; u.target = CM.roomSpot(mapOf(vac(S.arg)), +v); guard(); };
// The main button changed its meaning: it takes no tap for 0.4 s.
function guard() { S.guard = Date.now() + 400; }

// Which buttons work in which group of states.
function acts(r, u) {
  var g = grp(r), m = mapOf(r), a = {stop: false, dock: false, main: true, cmd: 'start', label: t('aStart')};
  if (S.pend && S.pend.id === r.id) return {stop: false, dock: false, main: false, cmd: '', label: t(CMD[S.pend.v][0])};
  if (g === 'ready' || g === 'docked') {
    a.dock = g === 'ready';
    if (u.mode === 'zone' && m) { a.main = u.zones.length > 0; a.label = tn('aZones', u.zones.length); }
    else if (u.mode === 'goto' && m) { a.main = !!u.target; a.label = t(u.target ? 'aGoto' : 'aGoto0'); a.cmd = 'goto'; }
    else if (u.sel.length) a.label = tn('aRooms', u.sel.length);
  } else if (g === 'work') { a.stop = a.dock = true; a.cmd = 'pause'; a.label = t('aPause'); }
  else if (g === 'paused') { a.stop = a.dock = true; a.cmd = 'resume'; a.label = t('aResume'); }
  else if (g === 'home') { a.stop = true; a.cmd = 'pause'; a.label = t('aPause'); }
  else if (g === 'base') {
    // Washing in the middle of a clean: the clean can be ended.
    a.stop = r.cleaning > 0;
    a.cmd = 'stopBase'; a.label = t(r.phase === 'drying' ? 'aStopDry' : r.phase === 'emptying' ? 'aStopDust' : 'aStopWash');
  } else if (g === 'error') { a.stop = a.dock = true; a.cmd = 'resume'; a.label = t('aResumeFix'); }
  else if (g === 'rc') { a.dock = true; a.cmd = 'endRc'; a.label = t('aEndRc'); }
  else { a.main = false; a.label = t(g === 'off' ? 'aOffline' : 'aWait'); }
  return a;
}

// ---- Commands -------------------------------------------------------------------------
// Shown at once, confirmed by what the robot reports. Of each: what the
// button says meanwhile, what it is called, and the groups that say it worked.
var CMD = {
  start: ['aStarting', 'aStart', /work|busy|base/], pause: ['aPausing', 'aPause', /paused|ready|docked/], resume: ['aResuming', 'aResume', /work|home/],
  stop: ['aStopping', 'aStop', /ready|docked|home|base/], dock: ['aDocking', 'aDock', /home|docked|base/], stopBase: ['aStopping', 'aStop', /docked|ready|work|home/],
  goto: ['aStarting', 'aGoto', /work/], spot: ['aStarting', 'spot', /work/], endRc: ['aStopping', 'aEndRc', /ready|docked/]
};
A.cmd = function (v, el) {
  var r = vac(S.arg);
  if (!r || el && el.id === 'mainbtn' && S.guard > Date.now()) return;
  if (v === 'stopAsk') { ask(t('stopAskT'), t('stopAskL'), t('aStop'), 'cmd', false, 'stop'); return; }
  if (v === 'spot' && !canPick(r)) return;
  S.sheet = null;
  run(r, v);
};
function run(r, v) {
  if (S.pend || !CMD[v]) return;
  var u = ui(r.id), here = S.scr === 'robot', m = mapOf(r), p;
  if (v === 'start' && here && u.mode === 'zone' && m) p = rpc(r.id, 'app_zoned_clean', u.zones.map(function (q) { return q.concat(u.reps); }));
  else if (v === 'goto') p = rpc(r.id, 'app_goto_target', u.target);
  else if (v === 'endRc') p = rpc(r.id, 'app_rc_end');
  else p = api('POST', '/api/vacs/' + enc(r.id) + '/command', v === 'start' && here && u.sel.length ? {rooms: u.sel, repeat: u.reps} :
    {'do': v === 'stopBase' ? {emptying: 'dust_stop', drying: 'dry_stop'}[r.phase] || 'wash_stop' : v}, {timeout: 30000});
  if (v === 'start') u.asked = here && u.sel.length ? u.sel.slice() : null;
  S.cmdErr = null;
  S.pend = {id: r.id, v: v, phase: r.phase, until: Date.now() + 20000};
  p.then(function (x) {
    if (x.ok && S.pend && S.pend.id === r.id) S.pend.sent = true;
    if (!x.ok && S.pend && S.pend.id === r.id) refuse(x.error === 'refused' ? t('cmdRefused', {cmd: t(CMD[v][1]), why: whyText(x)}) : x.status && x.error !== 'timeout' ? errText(x) : t('cmdFail', {cmd: t(CMD[v][1])}));
  });
}
function refuse(msg) {
  S.cmdErr = {id: S.pend.id, msg: msg};
  if (S.scr !== 'robot' || S.sub) toast(msg);
  S.pend = null;
  R();
}
// A new state came: is it what was asked for?
function settle(r) {
  var p = S.pend, u;
  if (!p || p.id !== r.id || r.phase === p.phase || !CMD[p.v][2].test(grp(r))) return;
  S.pend = null;
  S.conf = {id: r.id, until: Date.now() + 3000};
  if (p.v === 'start' || p.v === 'goto') { u = ui(r.id); u.sel = []; u.zones = []; u.zsel = -1; u.target = u.byRoom = null; }
}

A.find = function (id) {
  var r = vac(id || S.arg);
  if (!r || grp(r) === 'off') return;
  api('POST', '/api/vacs/' + enc(r.id) + '/command', {'do': 'locate'}, {timeout: 30000}).then(function (x) { if (x.ok) toast(t('findDone')); else fail(x); });
};
A.scene = function (id) {
  var s = (S.scenes || []).filter(function (x) { return String(x.id) === id; })[0];
  if (!s || S.busy.scene) return;
  S.busy.scene = id;
  api('POST', '/api/scenes/' + enc(id) + '/run', {}, {timeout: 40000}).then(function (x) {
    S.busy.scene = '';
    if (x.ok) toast(t('sceneRan', {name: s.name})); else fail(x);
  });
};
A.removeAsk = function (id) { ask(t('removeT', {name: vacName(id)}), t(plat() ? 'removeL' : 'removeOff'), t('removeGo'), 'removeGo', true, id); };
A.removeGo = function (id) {
  var name = vacName(id);
  S.sheet = null;
  api('DELETE', '/api/vacs/' + enc(id)).then(function (x) {
    if (!x.ok) { fail(x); return; }
    S.vacs = S.vacs.filter(function (r) { return r.id !== id; });
    toast(t('removed', {name: name}));
    location.replace('#robots');
  });
};

// ---- Cleaning mode -----------------------------------------------------------------------

// The robots' codes in words. Those of a mode of their own (each room its
// own settings, the robot decides) aren't choices here.
var FANS = {101: 'quiet', 102: 'balanced', 103: 'turbo', 104: 'max', 105: 'gentle', 108: 'maxplus', 38: 'quiet', 60: 'balanced', 75: 'turbo', 77: 'turbo', 100: 'max'};
var WATERS = {200: 'off', 201: 'low', 202: 'medium', 203: 'high', 208: 'extreme'};
var ROUTES = {304: 'fast', 300: 'standard', 301: 'deep', 303: 'deepplus', 305: 'deepplus'};
var MODES = {vacuum_mop: 'both', vacuum: 'vac', mop: 'mop', custom: 'custom', smart: 'smart'};
function fansOf(r) {
  var l = D[r.id].fans.filter(function (c) { return FANS[c] && !(c === 105 && can(r, 'mop_only')); });
  if (l.indexOf(105) > 0) { l.splice(l.indexOf(105), 1); l.unshift(105); }
  return l;
}
function watersOf(r) { return D[r.id].waters.filter(function (c) { return WATERS[c] && c !== 200; }); }
function routesOf(r) { return Object.keys(ROUTES).map(Number).filter(function (c) { return D[r.id].routes.indexOf(c) >= 0; }).sort(function (a, b) { return (a === 304 ? 299 : a) - (b === 304 ? 299 : b); }); }
function fanText(c) { return FANS[c] ? t('fan.' + FANS[c]) : c == null || c < 0 ? '—' : c < 100 ? c + '%' : t('stateOther', {n: c}); }
function waterText(c) { return WATERS[c] ? t('water.' + WATERS[c]) : c > 220 && c <= 250 ? t('waterLv', {n: c - 220}) : '—'; }
function modeText(m) { return MODES[m] ? t('cm.' + MODES[m]) : ''; }
function modeSum(r) {
  var m = MODES[r.mode], v = {mode: modeText(r.mode), fan: fanText(r.fan), water: waterText(r.water)};
  if (!m) return '';
  if (m === 'custom' || m === 'smart') return v.mode;
  return m === 'mop' ? facts([v.mode, t('waterIs', {water: v.water})]) : t(m === 'vac' ? 'modeSum' : 'modeSumW', v);
}

A.sheet = function (k) { S.sheet = {k: k}; };
function level(o) { return Math.min(30, Math.max(1, (o.water || 0) - 220)); }
// o: the settings to show, {mode, fan, water, route}; acts: the actions' prefix
function modeForm(r, o, pre) {
  var d = D[r.id], own = o.mode === 'custom' || o.mode === 'smart', noMop = o.mode === 'vacuum', noVac = o.mode === 'mop', h = '', c = '', fans = fansOf(r), waters = watersOf(r), routes = routesOf(r);
  if (d.modes.length > 1) h += seg(d.modes.slice().sort(function (a, b) { var k = Object.keys(MODES); return k.indexOf(a) - k.indexOf(b); }).map(function (m) { return [m, modeText(m)]; }), o.mode, pre + 'Mode', t('cmAria'));
  if (own) h += '<p class="note">' + T(o.mode === 'custom' ? 'cmCustomNote' : 'cmSmartNote') + '</p>';
  function step(n, icon, name) {
    var v = level(o) + n;
    return '<button type="button" class="rb" data-a="' + pre + 'Step" data-v="' + v + '" aria-label="' + T(name) + '"' + dis(noMop || own || v < 1 || v > 30) + '>' + ic(icon, 22) + '</button>';
  }
  function top(icon, on, name, val) { return '<div class="fh"><span class="fi' + (on ? ' on' : '') + '">' + ic(icon, 22) + '</span><b>' + T(name) + '</b><span class="cap">' + esc(val) + '</span></div>'; }
  if (fans.length) c += '<div class="cs">' + top('fan', !noVac && !own, 'fanHd', noVac ? t('fan.off') : own ? '' : fanText(o.fan)) + stair(fans.length, noVac || own ? -1 : fans.indexOf(o.fan), pre + 'Fan', fans.map(fanText), noVac || own) + '</div>';
  if (can(r, 'mop') && (waters.length || can(r, 'slider'))) {
    c += '<div class="cs">' + top('drop', !noMop && !own, 'waterHd', noMop ? t('water.off') : own ? '' : waterText(o.water)) + (can(r, 'slider') ?
      '<div class="rgs">' + step(-1, 'minus', 'waterLess') + '<input type="range" class="rng" min="1" max="30" value="' + level(o) + '" data-i="' + pre + 'Level" aria-label="' + T('waterHd') + '" aria-valuetext="' + esc(waterText(o.water)) + '"' + dis(noMop || own) + '>' + step(1, 'plus', 'waterMore') + '</div>' :
      stair(waters.length, noMop || own ? -1 : waters.indexOf(o.water), pre + 'Water', waters.map(waterText), noMop || own)) + '</div>';
  }
  if (routes.length > 1) c += '<div class="cs"><div class="cap">' + T('routeHd') + '</div>' + seg(routes.map(function (x) { return [x, t('route.' + ROUTES[x])]; }), noMop || own ? 0 : o.route, pre + 'Route', t('routeHd'), noMop || own) + '</div>';
  return h + (c ? card(c) : '');
}
SHEETS.mode = function () {
  var r = vac(S.arg);
  if (!r || !D[r.id]) return sheetHead(t('modeT')) + wait(t('loading'));
  var h = sheetHead(t('modeT'), t('modeL')), o = S.sheet.o && S.sheet.o.until > S.now ? S.sheet.o : r;
  if (can(r, 'mop') && !r.mop_on && o.mode !== 'vacuum') h += alertBox('w', '', t('noMopAlert'));
  h += modeForm(r, o, 'set');
  if (o.mode === 'custom') h += card(navRow('rooms', t('roomSet'), base(r) + '/rooms'));
  return h + errLine(S.sheet.err) + '<div class="row2">' + btn(t('doneBtn'), 'close') + '</div>';
};
// What was chosen shows until the robot has reported it.
function setMode(change, body) {
  var r = vac(S.arg), sh = S.sheet, was = sh.o && sh.o.until > S.now ? sh.o : r, o = {mode: was.mode, fan: was.fan, water: was.water, route: was.route, until: Date.now() + 8000}, k;
  for (k in change) o[k] = change[k];
  sh.o = o;
  sh.err = '';
  api('POST', '/api/vacs/' + enc(r.id) + '/command', body || change, {timeout: 30000}).then(function (x) { if (!x.ok) { sh.o = null; sh.err = errText(x); } });
}
A.setMode = function (v) { setMode({mode: v}); };
A.setFan = function (i) { setMode({fan: fansOf(vac(S.arg))[i]}); };
A.setWater = function (i) { setMode({water: watersOf(vac(S.arg))[i]}); };
A.setRoute = function (v) { setMode({route: +v}); };
A.setStep = function (v) { I.setLevel(v); };
A.schStep = function (v) { I.schLevel(v); };
I.setLevel = function (v) {
  var sh = S.sheet, r = vac(S.arg), o = sh.o || r;
  sh.o = {mode: o.mode, fan: o.fan, water: 220 + +v, route: o.route, until: Date.now() + 8000};
  soon('water', function () { if (S.sheet === sh) { setMode({water: 220 + +v}); R(); } });
};

// ---- The robot's other pages ---------------------------------------------------------------
var SUB = {}, LOAD = {};

// What stands where an answer is missing: a skeleton, or why there is none.
function pending(r, key, n) {
  var a = state(r, key);
  if (a.err && !a.busy) return alertBox('w', '', a.res ? whyText(a.res) : a.err, t('vidRetry'), 'reload');
  return card(skel(t('loading'), n || 3)) + (S.now - S.lastGo > 8000 ? '<p class="note">' + T('stillWaiting') + '</p>' : '');
}
A.reload = function () { var r = vac(S.arg); if (r && LOAD[S.sub]) LOAD[S.sub](r); };
function selRow(name, act, opts, cur, off) {
  // A value this page has no name for shows as itself.
  if (!opts.some(function (o) { return o[0] === cur; }) && cur != null) opts = opts.concat([[cur, String(cur)]]);
  return '<div class="r"><span class="tx">' + esc(name) + '</span><select class="v" aria-label="' + esc(name) + '" data-i="' + act + '" data-k="' + act + cur + '"' + dis(off) + '>' + opts.map(function (o) {
    return '<option value="' + esc(o[0]) + '"' + (o[0] === cur ? ' selected' : '') + '>' + esc(o[1]) + '</option>'; }).join('') + '</select></div>';
}
function nowCard(r) {
  var g = grp(r);
  return card('<div class="cs now"><div class="tx"><span class="t1">' + esc(sentence(r)) + '</span>' + (jobFacts(r) ? '<span class="t2">' + esc(jobFacts(r)) + '</span>' : '') + '</div>' + (g === 'off' || r.battery == null ? '' : battery(r.battery, g === 'docked' || g === 'base')) + '</div>');
}

// ---- Dock ----
function hasDock(r) { return can(r, 'dust') || can(r, 'wash') || can(r, 'dry'); }
LOAD.dock = function (r) {
  if (can(r, 'dust')) {
    wantRpc(r, 'dustMode', 'get_dust_collection_mode', [], function (x) { return first(x).mode; });
    wantRpc(r, 'dustFreq', 'get_dust_collection_switch_status', [], function (x) { return first(x).status; });
  }
  if (can(r, 'wash')) {
    wantRpc(r, 'washMode', 'get_wash_towel_mode', [], function (x) { return first(x).wash_mode; });
    if (can(r, 'smart_wash')) wantRpc(r, 'washEvery', 'get_smart_wash_params', [], function (x) { return first(x); });
  }
  if (can(r, 'dry')) wantRpc(r, 'dryer', 'app_get_dryer_setting', [], function (x) { return first(x); });
};
SUB.dock = function (r) {
  var on = docked(r), h = head(t('dockT')), e, k = r.tanks || {}, c = '', x;
  if (r.dock_error) { e = dockLines(r); h += alertBox('w', e[0], e[1] || ''); }
  function now(cap, phase, start, stop) {
    if (!can(r, cap)) return '';
    var run = r.phase === phase, pend = S.busy.dock === cap;
    return link(t(run ? stop : start), 'dockDo', cap + (run ? '_stop' : ''), on && !S.busy.dock ? '' : 'dim', pend ? t('sending') : '');
  }
  h += hd(t('dockNowHd')) + card(now('dust', 'emptying', 'dustNow', 'dustStop') + now('wash', 'washing', 'washNow', 'washStop') + now('dry', 'drying', 'dryNow', 'dryStop')) + (on ? '' : '<p class="note">' + T('dockNeed') + '</p>');
  // What is empty or full is said by the dock's error; else only that something is.
  function tank(name, key, bad) { return key in k ? row(t('dss.' + name), t(k[key] ? 'dss.ok' : bad), k[key] ? '' : 'warn') : ''; }
  c = tank('cleanOk', 'clean', 'dss.cleanEmpty') + tank('dirtyOk', 'dirty', 'dss.dirtyFull') + tank('bagOk', 'bag', 'dss.bagFull') + tank('fluidOk', 'fluid', 'dss.fluidEmpty');
  if (can(r, 'mop')) c += row(t('dss.mopOn'), t(r.mop_on ? 'dss.on' : 'dss.offMount'));
  if (c) h += hd(t('dockTanksHd')) + card(c);
  c = '';
  function opts(p, l) { return l.map(function (n) { return [n, t(p + '.' + n)]; }); }
  if ((x = got(r, 'dustMode')) != null) c += selRow(t('dustMode'), 'dustMode', opts('dustMode', [0, 1, 2, 4]), x);
  if ((x = got(r, 'dustFreq')) != null) c += selRow(t('dustFreq'), 'dustFreq', opts('dustFreq', [0, 1, 2]), x);
  if ((x = got(r, 'washMode')) != null) c += selRow(t('washMode'), 'washMode', opts('washMode', [0, 1, 2].concat(can(r, 'super_wash') ? [8] : [], x === 10 ? [10] : [])), x);
  if ((x = got(r, 'washEvery')) != null) {
    c += selRow(t('washEvery'), 'washEvery', [['room', t('washEvery.room')]].concat([10, 15, 20, 25, 30, 40, 50].map(function (n) { return [n, t('washEvery.min', {n: n})]; })), x.smart_wash ? 'room' : Math.round(x.wash_interval / 60));
  }
  if ((x = got(r, 'dryer')) != null) c += swRow(t('autoDry'), x.on && x.on.dry_time ? t('autoDrySub', {t: durText(x.on.dry_time)}) : '', x.status === 1, 'autoDry');
  if (c) h += hd(t('dockSetHd')) + card(c);
  else if (['dustMode', 'dustFreq', 'washMode', 'washEvery', 'dryer'].some(function (n) { return state(r, n).busy; })) h += hd(t('dockSetHd')) + pending(r, 'dustMode', 2);
  return h;
};
I.dustMode = function (v) { var r = vac(S.arg); change(r, 'dustMode', +v, 'set_dust_collection_mode', {mode: +v}); };
I.dustFreq = function (v) { var r = vac(S.arg); change(r, 'dustFreq', +v, 'set_dust_collection_switch_status', {status: +v}); };
I.washMode = function (v) { var r = vac(S.arg); change(r, 'washMode', +v, 'set_wash_towel_mode', {wash_mode: +v}); };
I.washEvery = function (v) {
  var r = vac(S.arg), was = got(r, 'washEvery'), x = {smart_wash: v === 'room' ? 1 : 0, wash_interval: v === 'room' ? was.wash_interval : v * 60};
  change(r, 'washEvery', x, 'set_smart_wash_params', x);
};
A.autoDry = function () {
  var r = vac(S.arg), was = got(r, 'dryer'), x = {}, k;
  for (k in was) x[k] = was[k];
  x.status = was.status === 1 ? 0 : 1;
  change(r, 'dryer', x, 'app_set_dryer_setting', {status: x.status});
};
A.dockDo = function (v) {
  var r = vac(S.arg);
  if (!r || S.busy.dock || !docked(r)) return;
  S.busy.dock = v.split('_')[0];
  api('POST', '/api/vacs/' + enc(r.id) + '/command', {'do': v}, {timeout: 30000}).then(function (x) {
    if (!x.ok) fail(x);
    // The state that follows shows whether it began.
    setTimeout(function () { S.busy.dock = ''; R(); }, x.ok ? 4000 : 0);
  });
};

// ---- Maintenance ----
var PARTS = {main_brush: 'brush', side_brush: 'side', filter: 'filter', sensors: 'sensor', roller: 'mop', strainer: 'filter', dock_brush: 'brush'};
// Hours a part lasts, and which are the dock's, counted in times used.
var LIFE = {main_brush: 300, side_brush: 200, filter: 150, sensors: 30, roller: 300};
// Their names among the strings.
var PNAME = {main_brush: 'main', side_brush: 'side', filter: 'filter', sensors: 'sensor', roller: 'mop', strainer: 'dfilter', dock_brush: 'dbrush', dust_bag: 'bag'};
var RESET = {main_brush: 'main_brush_work_time', side_brush: 'side_brush_work_time', filter: 'filter_work_time', sensors: 'sensor_dirty_time', roller: 'moproller_work_time',
  strainer: 'strainer_work_times', dock_brush: 'cleaning_brush_work_times'};
// Nothing counts how full the dust bag is. The dock tells once it wants a new one.
function bagDue(r) { return !!r.tanks && r.tanks.bag === false; }
function dueParts(r) { return Object.keys(r.parts || {}).filter(function (k) { return PARTS[k] && r.parts[k] <= 5; }).concat(bagDue(r) ? 'dust_bag' : []); }
SUB.parts = function (r) {
  function one(k) {
    var n = r.parts[k], due = n <= 5, name = t('part.' + PNAME[k]), left = LIFE[k] ? T('partLeft', {t: t('u.h', {n: Math.round(LIFE[k] * n / 100)})}) : '';
    return '<div class="r" data-k="p-' + k + '"><span class="tile">' + ic(PARTS[k], 22) + '</span><span class="tx"><span class="nm"><span class="t1">' + esc(name) + '</span><span class="pr">' + n + '%</span></span>' +
      (due || left ? '<span class="t2' + (due ? ' warn' : '') + '">' + (due ? T(k === 'sensors' || k === 'strainer' || k === 'dock_brush' ? 'partClean' : 'partDue') : left) + '</span>' : '') +
      '<span class="gau' + (due ? ' bad' : n <= 20 ? ' warn' : '') + '"><i style="width:' + Math.max(2, n) + '%"></i></span></span>' +
      '<button type="button" class="pill" data-a="partAsk" data-v="' + k + '" aria-label="' + T('partResetAria', {name: name}) + '"' + dis(grp(r) === 'off') + '>' + T('partReset') + '</button></div>';
  }
  function bag() {
    return '<div class="r" data-k="p-dust_bag"><span class="tile">' + ic('bag', 22) + '</span><span class="tx"><span class="nm"><span class="t1">' + T('part.bag') + '</span></span><span class="t2' +
      (bagDue(r) ? ' warn' : '') + '">' + T(bagDue(r) ? 'partDue' : 'partBag') + '</span></span></div>';
  }
  var l = Object.keys(PARTS).filter(function (k) { return r.parts && k in r.parts; }), a = l.filter(function (k) { return LIFE[k]; }), d = l.filter(function (k) { return !LIFE[k]; });
  return head(t('partsT'), t('partsL')) + (l.length ? '' : '<p class="note">' + T('partsNone') + '</p>') + (a.length ? hd(t('partsRobotHd')) + card(a.map(one).join('')) : '') + (d.length || can(r, 'dust') ? hd(t('partsDockHd')) + card(d.map(one).join('') + (can(r, 'dust') ? bag() : '')) : '');
};
A.partAsk = function (k) { ask(t('partAskT', {name: t('part.' + PNAME[k])}), t('partAskL'), t('partReset'), 'partGo', false, k); };
A.partGo = function (k) {
  var r = vac(S.arg);
  S.sheet = null;
  rpc(r.id, 'reset_consumable', [RESET[k]]).then(function (x) {
    if (!x.ok) { toast(whyText(x)); return; }
    if (r.parts) r.parts[k] = 100;
    toast(t('partDone', {name: t('part.' + PNAME[k])}));
  });
};

// ---- Cleaning history ----
var FIN = {21: 'manual_interrupt', 24: 'cleanup_interrupted', 29: 'manual_interrupt', 32: 'breakpoint', 33: 'breakpoint', 34: 'cleanup_interrupted', 45: 'locate_fail', 61: 'area_unreachable', 62: 'area_unreachable',
  64: 'cleanup_interrupted', 65: 'locate_fail', 67: 'washing_error', 68: 'back_to_wash_failure', 51: 'cleanup_interrupted', 102: 'breakpoint', 112: 'finished_cleaning', 114: 'patrol_success', 115: 'patrol_fail', 116: 'pet_patrol_success', 117: 'pet_patrol_fail'};
[35, 36, 37, 43, 48, 49, 50, 60, 103].forEach(function (c) { FIN[c] = 'manual_interrupt'; });
[52, 54, 55, 56, 57].forEach(function (c) { FIN[c] = 'finished_cleaning'; });
[101, 104, 105, 106].forEach(function (c) { FIN[c] = 'cleanup_interrupted'; });
function finOf(e) { return FIN[e.fin] || (e.fin == null || e.fin <= 0 ? e.complete ? 'finished_cleaning' : 'cleanup_interrupted' : 'unknown'); }
function finText(e) { return t('fin.' + finOf(e)); }
// Old robots answer with a list where later ones name things.
function readRecord(x) {
  if (Array.isArray(x) && x[0] && typeof x[0] === 'object') x = x[0];
  return Array.isArray(x) ? {begin: x[0], end: x[1], secs: x[2], area: x[3] / 100, error: x[4], complete: x[5]} :
    {begin: x.begin, end: x.end, secs: x.duration, area: x.area / 100, error: x.error, complete: x.complete, by: x.start_type, scope: x.clean_type, fin: x.finish_reason};
}
// The totals, then the last n records one by one.
function wantHist(r, n, fresh) {
  var a = state(r, 'sum');
  wantRpc(r, 'sum', 'get_clean_summary', [], function (x) {
    if (Array.isArray(x) && x[0] && typeof x[0] === 'object') x = x[0];
    var s = Array.isArray(x) ? {secs: x[0], area: x[1], count: x[2], ids: x[3] || []} : {secs: x.clean_time, area: x.clean_area, count: x.clean_count, ids: x.records || []};
    if (!s.ids.length) RD[r.id].last = {v: false, t: Date.now()};
    records(r, s.ids.slice(0, n));
    return s;
  }, fresh);
  if (a.v && !state(r, 'sum').busy) records(r, a.v.ids.slice(0, n));
}
function records(r, ids) {
  ids.forEach(function (id, i) {
    wantRpc(r, 'rec' + id, 'get_clean_record', [id], function (x) {
      var e = readRecord(x);
      e.id = id;
      if (!i) RD[r.id].last = {v: e, t: Date.now()};
      return e;
    }, 86400000);
    if (!i && got(r, 'rec' + id)) RD[r.id].last = {v: got(r, 'rec' + id), t: Date.now()};
  });
}
LOAD.hist = function (r) { if (S.sub2) loadHistMap(r, S.sub2); wantHist(r, 20, 60000); };
function okFin(e) { return /finished|success|manual/.test(finOf(e)); }
SUB.hist = function (r) {
  if (S.sub2) return histOne(r, S.sub2);
  var h = head(t('histT')), s = got(r, 'sum');
  if (!s) return h + pending(r, 'sum', 4);
  if (!s.ids.length) return h + emptyBox('hist', t('histNone'), t('histNoneLead'));
  h += card('<div class="aq n3"><span><b>' + esc(s.count) + '</b><span>' + T('histCount') + '</span></span><span><b>' + esc(Math.round(s.area / 1e6).toLocaleString(LANGS[S.lang].html)) + '</b><span>' + T('histArea') + '</span></span><span><b>' +
    Math.round(s.secs / 3600) + '</b><span>' + T('histTime') + '</span></span></div>');
  return h + hd(t('histRecent')) + card(s.ids.slice(0, 20).map(function (id) {
    var e = got(r, 'rec' + id), who = e && e.by ? t('factSep') + te('by.', e.by, 'byOther') : '';
    return '<button type="button" class="r" data-k="h' + id + '" data-a="nav" data-v="' + esc(base(r)) + '/hist/' + id + '"><span class="tx"><span class="t1">' + esc(whenText(id)) + '</span>' +
      (e ? '<span class="t2">' + esc(t('histRow', {a: areaText(e.area), t: durText(e.secs)}) + who) + '</span>' : '') + '</span>' + (e ? '<span class="v' + (okFin(e) ? '' : ' warn') + '">' + esc(finText(e)) + '</span>' : '') + CHEV + '</button>';
  }).join(''));
};
function loadHistMap(r, id) {
  records(r, [+id]);
  want(r, 'hmap' + id, function () { return api('GET', '/api/vacs/' + enc(r.id) + '/records/' + enc(id) + '/map', undefined, {blob: 1, timeout: 40000}).then(function (x) {
    if (!x.ok) return x;
    return new Response(x.data).arrayBuffer().then(function (b) { x.data = b; return x; });
  }); }, function (b) { return b.byteLength ? readMap(b) : null; }, 86400000);
}
function histOne(r, id) {
  var e = got(r, 'rec' + id), m = got(r, 'hmap' + id), a = state(r, 'hmap' + id), h = head(t('histOneT', {when: whenText(+id, 1)}));
  var box = m ? '<div class="mp"><div class="mpc" data-own data-map="' + esc(r.id) + '@' + esc(id) + '" tabindex="0" role="img" aria-label="' + T('mapAria0', {name: r.name}) + '"></div></div>' :
    a.busy || !('v' in a || a.err) ? '<div class="mp sk" role="img" aria-label="' + T('mapLoading') + '"></div>' : '<div class="mp"><div class="mpe">' + ic('rooms', 40) + T('histMapNone') + '</div></div>';
  h += card('<div class="mpw pad8">' + box + '</div>');
  if (!e) return h + pending(r, 'rec' + id, 3);
  return h + card(row(t('hk.result'), finText(e), okFin(e) ? '' : 'warn') + (e.scope ? row(t('hk.scope'), te('scope.', e.scope, 'stateOther')) : '') + row(t('hk.area'), areaText(e.area)) + row(t('hk.dur'), durText(e.secs)) +
    row(t('hk.start'), whenText(e.begin)) + row(t('hk.end'), whenText(e.end)) + (e.by ? row(t('hk.by'), te('by.', e.by, 'byOther')) : ''));
}
var HV = {};
function histMap(el, r, id) {
  var m = got(r, 'hmap' + id), nop = function () {};
  if (!m) return;
  m.rooms.forEach(function (rm) { rm.name = roomName(r, rm.id); });
  CM.mount(el, {map: m, view: HV[id] || (HV[id] = {k: 1, x: 0, y: 0, rot: ui(r.id).view.rot}), mode: 'view', sel: [], zones: [], zsel: -1, target: null,
    job: m.jobRooms.length ? {rooms: m.jobRooms, done: []} : null, live: false, off: false, on: {change: R, room: nop, zone: nop, target: nop, bad: nop}});
}

// ---- Schedules ----
function schedUrl(r, s) { return '/api/vacs/' + enc(r.id) + '/schedules' + (s ? '/' + enc(s) : ''); }
function wantSched(r) { want(r, 'sched', function () { return api('GET', schedUrl(r), undefined, {timeout: 60000}); }, function (d) { return d.schedules; }); }
LOAD.sched = wantSched;
function daysText(s) {
  if (s.once) return facts([t('once'), dayText(onceDay(s))]);
  var k = s.days.slice().sort().join('');
  if (k === '0123456') return t('everyday');
  if (k === '12345') return t('weekdays');
  if (k === '06') return t('weekend');
  return list([1, 2, 3, 4, 5, 6, 0].filter(function (x) { return s.days.indexOf(x) >= 0; }).map(function (x) { return t('wdPrefix') + t('wd.' + x); }));
}
function onceDay(s) { return new Date(new Date(S.now).getFullYear(), s.once.month - 1, s.once.day, s.h, s.m); }
// When it starts next, as people say it.
function schedSum(l) {
  var on = l.filter(function (s) { return s.on; }), next = 0;
  on.forEach(function (s) {
    var d = s.once ? onceDay(s) : new Date(S.now), i;
    if (!s.once) { d.setHours(s.h, s.m, 0, 0); for (i = 0; i < 8 && (d.getTime() <= S.now || s.days.indexOf(d.getDay()) < 0); i++) d.setDate(d.getDate() + 1); }
    if (d.getTime() > S.now && (!next || d < next)) next = d;
  });
  return !on.length || !next ? t('schedSum0') : t('schedSum', {n: on.length, when: whenText(next / 1000, 1)});
}
function hm(s) { return two(s.h) + ':' + two(s.m); }
SUB.sched = function (r) {
  var l = got(r, 'sched'), a = state(r, 'sched'), off = grp(r) === 'off';
  var h = '<div class="hdr"><h1>' + T('schedT') + '</h1>' + (l && l.length ? '<button type="button" class="pill pri" data-a="schedNew"' + dis(off) + '>' + ic('plus', 16) + T('addShort') + '</button>' : '') + '</div><p class="lead">' + T('schedL') + '</p>';
  if (!l) return h + (a.err === 'account_expired' || a.err === 'no_account' ? alertBox('w', '', errText(a.res), t('acctAgain'), 'nav', '#signin') : pending(r, 'sched'));
  if (!l.length) return h + emptyBox('sched', t('schedNone'), t('schedNoneLead'), t('schedAdd'), 'schedNew');
  return h + card(l.slice().sort(function (x, y) { return x.h * 60 + x.m - y.h * 60 - y.m; }).map(function (s) {
    var scope = s.rooms.length ? list(s.rooms.map(function (id) { return roomName(r, id); })) : t('schedAll');
    return '<div class="r" data-k="sc' + esc(s.id) + '"><button type="button" class="rg" data-a="schedEdit" data-v="' + esc(s.id) + '"><span class="tx"><span class="t1">' + hm(s) + '</span><span class="t2">' +
      esc(facts([daysText(s), scope, modeText(s.mode)])) + '</span></span></button>' + CHEV + sw(s.on, 'schedSw', s.id, t('schedSw', {when: hm(s)}), off || S.busy.sched === s.id) + '</div>';
  }).join(''), 'm24');
};
A.schedSw = function (id) {
  var r = vac(S.arg), s = got(r, 'sched').filter(function (x) { return x.id === id; })[0];
  s.on = !s.on;
  S.busy.sched = id;
  api('PUT', schedUrl(r, id), {on: s.on}, {timeout: 60000}).then(function (x) { S.busy.sched = ''; if (!x.ok) { s.on = !s.on; toast(whyText(x)); } });
};
A.schedNew = function () {
  var r = vac(S.arg), m = r.mode === 'mop' || r.mode === 'custom' ? r.mode : D[r.id].modes.indexOf('vacuum_mop') >= 0 ? 'vacuum_mop' : 'vacuum';
  S.sheet = {k: 'sched', s: {id: '', on: true, h: 9, m: 0, days: [1, 2, 3, 4, 5], rooms: [], mode: m, fan: r.fan, water: r.water, route: r.route, repeat: 1}};
};
A.schedEdit = function (id) { got(vac(S.arg), 'sched').forEach(function (s) { if (s.id === id) S.sheet = {k: 'sched', s: JSON.parse(JSON.stringify(s))}; }); };
SHEETS.sched = function (sh) {
  var s = sh.s, r = vac(S.arg), other = s.fixed || s.once, h = sheetHead(t(s.id ? 'schedEditT' : 'schedNewT'), s.fixed ? t('schedOther') : s.once ? daysText(s) : '');
  if (!other) {
    h += '<label class="lbl" for="sc-t">' + T('schedTime') + '</label><input class="in" id="sc-t" type="time" data-i="schedT" value="' + hm(s) + '">';
    h += '<span class="lbl" id="sc-d">' + T('schedDays') + '</span><div class="chips" role="group" aria-labelledby="sc-d">' + [1, 2, 3, 4, 5, 6, 0].map(function (d) {
      return '<button type="button" class="pill" aria-pressed="' + (s.days.indexOf(d) >= 0) + '" data-a="schedDay" data-v="' + d + '">' + T('wd.' + d) + '</button>'; }).join('') + '</div>';
    var rooms = can(r, 'rooms') ? (D[r.id].rooms || []) : [];
    if (rooms.length) {
      h += card('<div class="r"><span class="tx">' + T('schedScope') + '</span>' + seg([['all', t('schedAll')], ['rooms', t('scope.3')]], sh.pick || s.rooms.length ? 'rooms' : 'all', 'schedScope', t('schedScope')) + '</div>' + (sh.pick || s.rooms.length ? rooms.map(function (rm) {
        var n = s.rooms.indexOf(rm.id) + 1;
        return '<button type="button" class="r" role="checkbox" aria-checked="' + (n > 0) + '" data-a="schedRoom" data-v="' + rm.id + '"><span class="tx"' + langAttr(rm.name) + '>' + esc(rm.name) + '</span><span class="tck">' + (n ? '<b>' + n + '</b>' : '') + '</span></button>';
      }).join('') : ''));
    }
    h += '<span class="lbl">' + T('schedMode') + '</span>' + modeForm(r, s, 'sch');
    if (s.mode !== 'custom') h += card('<div class="r"><span class="tx">' + T('repeat') + '</span>' + seg([1, 2, 3].map(function (n) { return [n, t('u.times', {n: n})]; }), s.repeat || 1, 'schReps', t('repeat')) + '</div>');
  }
  h += errLine(sh.err);
  if (s.id) h += card(link(t('schedDel'), 'schedDelAsk', s.id, 'bd'));
  var ready = s.days.length && !(sh.pick && !s.rooms.length);
  return h + (other ? '<div class="row2">' + btn(t('closeBtn'), 'close', {cls: 'b2'}) + '</div>' : sheetBtns(sh.busy ? t('saving') : s.days.length ? t(ready ? 'schedSave' : 'schedPickRoom') : t('schedPickDay'), 'schedSave', {off: !ready || sh.busy}));
};
I.schedT = function (v) { var p = v.split(':'); if (p.length === 2) { S.sheet.s.h = +p[0]; S.sheet.s.m = +p[1]; } };
A.schedDay = function (d) { var a = S.sheet.s.days, i = a.indexOf(+d); if (i >= 0) a.splice(i, 1); else a.push(+d); };
A.schedScope = function (v) { S.sheet.pick = v === 'rooms'; if (v === 'all') S.sheet.s.rooms = []; };
A.schedRoom = function (v) { var a = S.sheet.s.rooms, i = a.indexOf(+v); if (i >= 0) a.splice(i, 1); else a.push(+v); S.sheet.pick = true; };
A.schMode = function (v) { S.sheet.s.mode = v; };
A.schFan = function (i) { S.sheet.s.fan = fansOf(vac(S.arg))[i]; };
A.schWater = function (i) { S.sheet.s.water = watersOf(vac(S.arg))[i]; };
A.schRoute = function (v) { S.sheet.s.route = +v; };
A.schReps = function (v) { S.sheet.s.repeat = +v; };
I.schLevel = function (v) { S.sheet.s.water = 220 + +v; };
A.schedSave = function () {
  var sh = S.sheet, s = sh.s, r = vac(S.arg), b = {h: s.h, m: s.m, days: s.days, rooms: s.rooms, repeat: s.repeat || 1};
  if (s.mode) b.mode = s.mode;
  ['fan', 'water', 'route'].forEach(function (k) { if (s[k] > 0) b[k] = s[k]; });
  if (s.id) b.on = s.on;
  sh.busy = true;
  sh.err = '';
  api(s.id ? 'PUT' : 'POST', schedUrl(r, s.id), b, {timeout: 90000}).then(function (x) {
    sh.busy = false;
    if (!x.ok) { sh.err = whyText(x); R(); return; }
    if (S.sheet === sh) S.sheet = null;
    toast(t('schedSaved'));
    wantSched(r);
  });
};
A.schedDelAsk = function (id) { ask(t('schedDelT'), t('schedDelL', {when: hm(S.sheet.s)}), t('schedDelGo'), 'schedDel', true, id); };
A.schedDel = function (id) {
  var r = vac(S.arg);
  S.sheet = null;
  api('DELETE', schedUrl(r, id), undefined, {timeout: 60000}).then(function (x) {
    if (!x.ok) { toast(whyText(x)); return; }
    var a = RD[r.id].sched;
    a.v = a.v.filter(function (s) { return s.id !== id; });
    toast(t('schedDeleted'));
  });
};

// ---- Floor maps ----
function wantMaps(r, fresh) {
  wantRpc(r, 'maps', 'get_multi_maps_list', [], function (x) { return (first(x).map_info || []).map(function (m) { return {flag: m.mapFlag, name: m.name || ''}; }); }, fresh);
}
LOAD.maps = function (r) { wantMaps(r, 0); };
function floorName(l, flag) {
  for (var i = 0; i < l.length; i++) if (l[i].flag === flag) return l[i].name || t('floorN', {n: i + 1});
  return '—';
}
SUB.maps = function (r) {
  var l = got(r, 'maps'), on = docked(r), h = head(t('mapsT'), t('mapsL'));
  if (!l) return h + pending(r, 'maps', 2);
  return h + '<div class="card m24" role="radiogroup" aria-label="' + T('mapsT') + '">' + l.map(function (m) {
    var now = m.flag === r.map;
    return '<button type="button" class="r" role="radio" aria-checked="' + now + '" data-a="mapsAsk" data-v="' + m.flag + '"' + (now ? '' : ' aria-label="' + T('mapsUse', {name: floorName(l, m.flag)}) + '"') + dis(!on && !now || S.busy.maps) + '><span class="tile">' + ic('floors', 22) + '</span><span class="tx"><span class="t1"' + langAttr(m.name) + '>' + esc(floorName(l, m.flag)) + '</span>' +
      (now ? '<span class="t2">' + T('mapsNow') + '</span>' : S.busy.maps === m.flag ? '<span class="t2">' + T('sending') + '</span>' : '') + '</span><span class="ring">' + (now ? ic('tick', 14) : '') + '</span></button>'; }).join('') + '</div>' +
    (on ? '' : '<p class="note">' + T('mapsNeedDock') + '</p>') + '<p class="note">' + T('mapsNote') + '</p>';
};
A.mapsAsk = function (f) { var r = vac(S.arg); if (+f !== r.map) ask(t('mapsAskT', {name: floorName(got(r, 'maps'), +f)}), t('mapsAskL'), t('mapsGo'), 'mapsGo', false, f); };
A.mapsGo = function (f) {
  var r = vac(S.arg), name = floorName(got(r, 'maps'), +f);
  S.sheet = null;
  S.busy.maps = +f;
  rpc(r.id, 'load_multi_map', [+f], {timeout: 60000}).then(function (x) {
    S.busy.maps = null;
    if (!x.ok) { toast(whyText(x)); return; }
    delete MP[r.id];
    toast(t('mapsDone', {name: name}));
    loadVacs().then(R);
  });
};

// ---- Each room its own settings ----
LOAD.rooms = function (r) { wantRpc(r, 'custom', 'get_customize_clean_mode', [], function (x) { return x || []; }); };
function roomMode(r, e) { return e.water_box_mode === 200 || !can(r, 'mop') ? 'vacuum' : e.fan_power === 105 && can(r, 'mop_only') ? 'mop' : 'vacuum_mop'; }
SUB.rooms = function (r) {
  var l = got(r, 'custom'), h = head(t('roomSetT'), t('roomSetL'));
  if (!l) return h + pending(r, 'custom', 4);
  if (!l.length) return h + '<p class="note">' + T('noRooms') + '</p>';
  return h + card(l.map(function (e) {
    var m = roomMode(r, e), v = [modeText(m), m === 'mop' ? '' : fanText(e.fan_power), m === 'vacuum' ? '' : t('waterIs', {water: waterText(e.water_box_mode)}), m !== 'vacuum' && ROUTES[e.mop_mode] && e.mop_mode !== 300 ? t('route.' + ROUTES[e.mop_mode]) : '', t('u.times', {n: e.repeat || 1})];
    return '<button type="button" class="r" data-a="roomEdit" data-v="' + e.segment + '"><span class="tx"><span class="t1">' + esc(roomName(r, e.segment)) + '</span><span class="t2">' + esc(facts(v)) + '</span></span>' + CHEV + '</button>';
  }).join(''), 'm24') + (r.mode === 'custom' ? '' : '<p class="note">' + T('roomSetOff') + '</p>');
};
A.roomEdit = function (id) {
  var r = vac(S.arg);
  got(r, 'custom').forEach(function (e) {
    if (e.segment === +id) S.sheet = {k: 'room', id: +id, s: {mode: roomMode(r, e), fan: e.fan_power, water: e.water_box_mode, route: e.mop_mode, repeat: e.repeat || 1, seq: e.seq_type || 0}};
  });
};
SHEETS.room = function (sh) {
  var r = vac(S.arg), s = sh.s, d = D[r.id], modes = d.modes, h = sheetHead(roomName(r, sh.id));
  // The same choices as for the whole home, but for the two that this is one of.
  d.modes = modes.filter(function (m) { return m !== 'custom' && m !== 'smart'; });
  h += modeForm(r, s, 'sch');
  d.modes = modes;
  h += card((can(r, 'sequence') && s.mode === 'vacuum_mop' ? swRow(t('vacFirst'), t('vacFirstSub'), s.seq === 1, 'roomSeq') : '') +
    '<div class="r"><span class="tx">' + T('repeat') + '</span>' + seg([1, 2, 3].map(function (n) { return [n, t('u.times', {n: n})]; }), s.repeat, 'schReps', t('repeat')) + '</div>');
  return h + errLine(sh.err) + sheetBtns(t(sh.busy ? 'saving' : 'save'), 'roomSave', {off: sh.busy});
};
A.roomSeq = function () { S.sheet.s.seq = S.sheet.s.seq ? 0 : 1; };
A.roomSave = function () {
  var sh = S.sheet, s = sh.s, r = vac(S.arg), fans = fansOf(r), waters = watersOf(r), wet = can(r, 'slider') ? s.water > 220 && s.water <= 250 : waters.indexOf(s.water) >= 0;
  // The table goes back whole: with fields this page doesn't know as they were.
  var all = got(r, 'custom').map(function (e) {
    var x = {}, k;
    for (k in e) x[k] = e[k];
    if (e.segment !== sh.id) return x;
    x.fan_power = s.mode === 'mop' ? 105 : fans.indexOf(s.fan) >= 0 ? s.fan : 102;
    if (can(r, 'mop')) x.water_box_mode = s.mode === 'vacuum' ? 200 : wet ? s.water : can(r, 'slider') ? 235 : 202;
    x.mop_mode = s.mode === 'vacuum' || !ROUTES[s.route] ? 300 : s.route;
    x.repeat = s.repeat;
    if (can(r, 'sequence')) x.seq_type = s.seq;
    return x;
  });
  sh.busy = true;
  rpc(r.id, 'set_customize_clean_mode', all).then(function (x) {
    sh.busy = false;
    if (!x.ok) { sh.err = whyText(x); R(); return; }
    RD[r.id].custom.v = all;
    if (S.sheet === sh) S.sheet = null;
    toast(t('saved'));
  });
};

// ---- The robot's settings ----
function readSpan(x) { x = first(x) || {}; return {on: x.enabled === 1, h: x.start_hour || 0, m: x.start_minute || 0, h2: x.end_hour || 0, m2: x.end_minute || 0}; }
LOAD.rset = function (r) {
  S.v.rname = r.name;
  wantRpc(r, 'vol', 'get_sound_volume', [], function (x) { x = parseInt(first(x), 10); return x >= 0 && x <= 100 ? x : null; });
  wantRpc(r, 'dnd', 'get_dnd_timer', [], readSpan);
  if (can(r, 'child_lock')) wantRpc(r, 'lock', 'get_child_lock_status', [], function (x) { return first(x).lock_status; });
  if (can(r, 'flow_led')) wantRpc(r, 'led', 'get_flow_led_status', [], function (x) { return first(x).status; });
  else if (can(r, 'led')) wantRpc(r, 'led', 'get_led_status', [], function (x) { return +first(x); });
  if (can(r, 'carpet')) {
    wantRpc(r, 'boost', 'get_carpet_mode', [], first);
    wantRpc(r, 'carpet', 'get_carpet_clean_mode', [], function (x) { return first(x).carpet_clean_mode; });
  }
  if (can(r, 'collision')) wantRpc(r, 'bump', 'get_collision_avoid_status', [], function (x) { return first(x).status; });
  if (can(r, 'valley')) wantRpc(r, 'valley', 'get_valley_electricity_timer', [], readSpan);
};
function spanRows(k, x) {
  function one(name, n, h, m) { return '<div class="r"><span class="tx">' + T(name) + '</span><input class="tm" type="time" data-i="span" id="' + k + n + '" aria-label="' + T(name) + '" value="' + two(h) + ':' + two(m) + '"></div>'; }
  return x.on ? one('rsFrom', 1, x.h, x.m) + one('rsTo', 2, x.h2, x.m2) : '';
}
var SPAN = {dnd: ['set_dnd_timer', 'close_dnd_timer'], valley: ['set_valley_electricity_timer', 'close_valley_electricity_timer']};
SUB.rset = function (r) {
  var h = head(t('rsetT')), x, c = '', off = grp(r) === 'off', name = String(S.v.rname || '').trim();
  h += '<form data-f="rename">' + card('<div class="f"><label for="rname">' + T('rsName') + '</label>' + inp('rname', {max: 32}) + '</div>') + (name && name !== r.name ? btn(t(S.busy.rename ? 'saving' : 'save'), 'rename', {type: 'submit', off: S.busy.rename, cls: 'mt'}) : '') + '</form><p class="note">' + T(plat() ? 'rsNameSub' : 'rsNameOff') + '</p>';
  if (off) return h + '<p class="note">' + T('offCtl') + '</p>';
  if ((x = got(r, 'vol')) != null) c += '<div class="r col2"><span class="tx">' + T('rsVol') + '</span><span class="v">' + x + '%</span><button type="button" class="pill" data-a="volTest">' + T('rsVolTest') + '</button>' +
    '<input type="range" class="rng" min="0" max="100" step="5" value="' + x + '" data-i="vol" aria-label="' + T('rsVol') + '"></div>';
  if ((x = got(r, 'dnd'))) c += swRow(t('rsDnd'), t('rsDndSub'), x.on, 'spanSw', 'dnd') + spanRows('dnd', x);
  if (c) h += hd(t('rsSoundHd')) + card(c);
  c = '';
  if ((x = got(r, 'lock')) != null) c += swRow(t('rsLock'), t('rsLockSub'), x === 1, 'rsLock');
  if ((x = got(r, 'led')) != null) c += swRow(t('rsLed'), '', x === 1, 'rsLed');
  if (c) h += hd(t('rsSafeHd')) + card(c);
  c = '';
  if ((x = got(r, 'boost'))) c += swRow(t('rsBoost'), t('rsBoostSub'), x.enable === 1, 'rsBoost');
  if ((x = got(r, 'carpet')) != null) c += selRow(t('rsCarpet'), 'carpet', [[0, t('carpet.avoid')], [1, t('carpet.rise')], [2, t('carpet.ignore')]].concat(x === 3 ? [[3, t('carpet.cross')]] : []), x);
  if (c) h += hd(t('rsCarpetHd')) + card(c);
  if ((x = got(r, 'bump')) != null) h += hd(t('rsMoveHd')) + card(swRow(t('rsBump'), t('rsBumpSub'), x === 1, 'rsBump'));
  if ((x = got(r, 'valley'))) h += hd(t('rsPowerHd')) + card(swRow(t('rsOffPeak'), t('rsOffPeakSub'), x.on, 'spanSw', 'valley') + spanRows('valley', x));
  if (['vol', 'dnd', 'lock', 'led', 'boost', 'carpet', 'bump', 'valley'].some(function (k) { return state(r, k).busy && got(r, k) == null; })) h += '<div class="live ctr">' + spin(16) + '<span>' + T('loading') + '</span></div>';
  return h + hd(t('rsAdvHd')) + card(navRow('term', t('rsCmd'), base(r) + '/cmd'));
};
A.rename = function () {
  var r = vac(S.arg), name = String(S.v.rname || '').trim();
  if (!name || S.busy.rename) return;
  S.busy.rename = true;
  api('PATCH', '/api/vacs/' + enc(r.id), {name: name}).then(function (x) {
    S.busy.rename = false;
    if (!x.ok) { fail(x); return; }
    var v = vac(r.id);
    if (v) v.name = name;
    toast(t('saved'));
  });
};
I.vol = function (v) {
  var r = vac(S.arg), a = RD[r.id].vol, was = a.sent == null ? a.v : a.sent;
  a.sent = was;
  a.v = +v;
  soon('vol', function () { a.sent = null; a.v = was; change(r, 'vol', +v, 'change_sound_volume', [+v]); });
};
A.volTest = function () { var r = vac(S.arg); rpc(r.id, 'test_sound_volume').then(function (x) { toast(x.ok ? t('findDone') : whyText(x)); }); };
A.rsLock = function () { var r = vac(S.arg), n = got(r, 'lock') ? 0 : 1; change(r, 'lock', n, 'set_child_lock_status', {lock_status: n}); };
A.rsLed = function () { var r = vac(S.arg), n = got(r, 'led') ? 0 : 1; if (can(r, 'flow_led')) change(r, 'led', n, 'set_flow_led_status', {status: n}); else change(r, 'led', n, 'set_led_status', [n]); };
A.rsBoost = function () {
  var r = vac(S.arg), was = got(r, 'boost'), x = {}, k;
  for (k in was) x[k] = was[k];
  x.enable = was.enable ? 0 : 1;
  change(r, 'boost', x, 'set_carpet_mode', [x]);
};
I.carpet = function (v) { change(vac(S.arg), 'carpet', +v, 'set_carpet_clean_mode', {carpet_clean_mode: +v}); };
A.rsBump = function () { var r = vac(S.arg), n = got(r, 'bump') ? 0 : 1; change(r, 'bump', n, 'set_collision_avoid_status', {status: n}); };
function setSpan(r, k, x) { change(r, k, x, SPAN[k][x.on ? 0 : 1], x.on ? [x.h, x.m, x.h2, x.m2] : []); }
A.spanSw = function (k) { var r = vac(S.arg), x = JSON.parse(JSON.stringify(got(r, k))); x.on = !x.on; setSpan(r, k, x); };
I.span = function (v, el) {
  var r = vac(S.arg), k = el.id.slice(0, -1), p = v.split(':'), a = RD[r.id][k], x = JSON.parse(JSON.stringify(a.v)), end = el.id.slice(-1) === '2';
  if (p.length < 2) return;
  if (end) { x.h2 = +p[0]; x.m2 = +p[1]; } else { x.h = +p[0]; x.m = +p[1]; }
  a.v = x;
  soon(k, function () { setSpan(r, k, x); });
};

// ---- Information ----
LOAD.info = function (r) {
  loadDetail(r.id).then(R);
  wantRpc(r, 'net', 'get_network_info', [], first, 60000);
};
SUB.info = function (r) {
  var d = D[r.id] || {}, n = got(r, 'net') || {};
  return head(t('infoT')) + card(row(t('ik.model'), r.product || r.model) + (r.product ? row(t('ik.id'), r.model) : '') + row(t('ik.sn'), d.serial) + row(t('ik.fw'), d.firmware) + row(t('ik.proto'), '1.0') + row(t('ik.owner'), t(r.shared ? 'ownShared' : 'ownMine')), 'm24') +
    card(row(t('ik.via'), t(r.local ? 'viaLan' : 'viaCloud')) + row(t('ik.ip'), n.ip || d.ip) + (n.mac ? macRow(t('ik.mac'), n.mac) : '') + (n.ssid ? row(t('ik.ssid'), n.ssid) : '') + (n.rssi ? row(t('ik.rssi'), n.rssi + ' dBm') : '')) +
    (d.mqtt_topic ? card(row(t('ik.topic'), d.mqtt_topic)) : '');
};

// ---- Any request, for development ----
function cmdv() { return S.cmdv || (S.cmdv = {m: 'get_status', p: '[]', out: '', err: ''}); }
SUB.cmd = function () {
  var c = cmdv();
  return head(t('cmdT'), t('cmdL')) + '<form data-f="cmdSend"><label class="lbl" for="cm-m">' + T('cmdMethod') + '</label><input class="in mono" id="cm-m" data-i="cmdM" value="' + esc(c.m) + '" autocapitalize="off" autocorrect="off" autocomplete="off" spellcheck="false">' +
    '<label class="lbl" for="cm-p">' + T('cmdParams') + '</label><textarea class="in cmdp" id="cm-p" data-i="cmdP" spellcheck="false">' + esc(c.p) + '</textarea>' +
    errLine(c.err) + btn(t(c.busy ? 'cmdSending' : 'cmdSend'), 'cmdSend', {cls: 'mt', type: 'submit', off: c.busy || !c.m}) + '</form>' +
    (c.out ? hd(t('cmdResp')) + '<div class="logs short">' + esc(c.out) + '</div>' : '') + '<p class="note">' + T('cmdNote') + '</p>';
};
I.cmdM = function (v) { cmdv().m = v.trim(); cmdv().err = ''; };
I.cmdP = function (v) { cmdv().p = v; cmdv().err = ''; };
A.cmdSend = function () {
  var c = cmdv(), p;
  if (c.busy) return;
  c.out = c.err = '';
  try { p = JSON.parse(c.p.trim() || '[]'); } catch (e) { c.err = t('cmdBadJson'); return; }
  c.busy = true;
  rpc(S.arg, c.m, p).then(function (x) {
    c.busy = false;
    if (x.ok) c.out = JSON.stringify(x.data.result, null, 1);
    else if (x.error === 'blocked') c.err = t('cmdBlocked');
    else { c.err = whyText(x); if (x.data && x.data.detail) c.out = JSON.stringify(x.data.detail, null, 1); }
    R();
  });
};

// ---- In Apple Home ----
// SHOW's keys in the page's order: switches, then sensors.
var SHOWN = {rooms: 'rooms', scenes: 'scenes', dock: 'dock', dust: 'dust', wash: 'wash', dry: 'dry', locate: 'find', is_cleaning: 'cleaning', is_stuck: 'error', is_done: 'done', is_docked: 'docked', care: 'parts'};
var SHOW1 = ['rooms', 'scenes', 'dock', 'dust', 'wash', 'dry', 'locate'], SHOW2 = ['is_cleaning', 'is_stuck', 'is_done', 'is_docked', 'care'];
function shownCount(r, s) {
  var n = 1, k;
  for (k in s) if (s[k]) n += k === 'rooms' ? D[r.id].rooms.length : k === 'scenes' ? myScenes(r).length : 1;
  return n;
}
function showChanged() { var d = D[S.arg], s = S.showEdit; return !!(d && s) && Object.keys(s).some(function (k) { return s[k] !== d.show[k]; }); }
DRAFTS.robot = function () { return S.sub === 'home' && showChanged(); };
function myScenes(r) { return (S.scenes || []).filter(function (s) { return s.vacs.indexOf(r.id) >= 0; }); }
LOAD.home = function (r) { S.showEdit = null; if (!S.scenes) loadScenes().then(R); };
SUB.home = function (r) {
  var d = D[r.id], h = head(t('homeT'), t('homeL'));
  if (!d) return h + card(skel(t('loading'), 4));
  var s = S.showEdit || d.show, n = shownCount(r, s), lost = Object.keys(s).some(function (k) { return d.show[k] && !s[k]; }), changed = showChanged();
  function one(k) {
    if (!(k in d.show)) return '';
    var sub = k === 'rooms' ? t('show.roomsSub') + (s.rooms ? ' ' + t('show.roomsN', {n: d.rooms.length}) : '') : k === 'scenes' && s.scenes ? list(myScenes(r).map(function (x) { return x.name; })) : '';
    return swRow(t('show.' + SHOWN[k]), sub, s[k], 'show', k);
  }
  h += hd(t('homeMainHd')) + card('<div class="r"><span class="tile">' + ic('fan', 22) + '</span><span class="tx"><span class="t1">' + T('homeFan') + '</span><span class="t2">' + T('homeFanSub') + '</span></span></div>');
  h += hd(t('homeSwHd')) + card(SHOW1.map(one).join('')) + hd(t('homeSenHd')) + card(SHOW2.map(one).join('')) + '<p class="note">' + T('homeSenNote') + '</p>';
  h += '<p class="note" role="status">' + esc(n > 12 ? say(t('homeCount', {n: n}), t('homeMany')) : t('homeCount', {n: n})) + '</p>' + (lost ? '<p class="note warn">' + T('homeLose') + '</p>' : '');
  return h + '<div class="dock">' + btn(t(S.busy.show ? 'saving' : 'homeSave'), 'showSave', {off: !changed || S.busy.show}) + '</div>';
};
A.show = function (k) {
  var x = {}, s = S.showEdit || D[S.arg].show, i;
  for (i in s) x[i] = s[i];
  x[k] = !x[k];
  S.showEdit = x;
};
A.showSave = function () {
  var id = S.arg, s = S.showEdit;
  S.busy.show = true;
  api('PATCH', '/api/vacs/' + enc(id), {show: s}).then(function (x) {
    S.busy.show = false;
    if (!x.ok) { fail(x); return; }
    if (D[id]) D[id].show = s;
    S.showEdit = null;
    toast(t('homeSaved'));
  });
};

// ---- Remote control -------------------------------------------------------------------------
// The robot moves while a button or an arrow key is held: told anew before
// each stretch ends, so that it stops by itself when the page goes away.
var RC = {fw: [.28, 0], bk: [-.2, 0], lt: [0, .9], rt: [0, -.9]}, RC_MS = 1000;
var rc = {on: '', seq: 0, dir: '', timer: 0, busy: false, last: 0};

function rcOk(r) { var g = r && grp(r); return !!r && (g === 'ready' || g === 'docked' || g === 'paused' || g === 'rc' || g === 'error'); }
function padHtml(off) {
  function b(k, icon, name) { return '<button type="button" class="pb ' + k + (rc.dir === k ? ' dn' : '') + '" data-rc="' + k + '" aria-label="' + T('rc.' + name) + '"' + dis(off) + '>' + ic(icon, 28) + '</button>'; }
  return '<div class="pad" role="group" aria-label="' + T('rcT') + '">' + b('fw', 'up', 'fwd') + b('lt', 'left', 'left') + '<i></i>' + b('rt', 'right', 'right') + b('bk', 'down', 'back') + '</div>';
}
function rcNote(r) { return grp(r) === 'off' ? t('offCtl') : rcOk(r) ? '' : t('rcBusy', {state: stateText(r)}); }
SUB.rc = function (r) {
  return head(t('rcT'), t('rcLead')) + nowCard(r) + padHtml(!rcOk(r)) + '<p class="note ctr">' + esc(rcNote(r) || t('rcHint')) + '</p>' + errLine(rc.err) +
    (rc.on ? '<div class="dock">' + btn(t('rcEnd'), 'rcEnd', {cls: 'b2'}) + '</div>' : '');
};
A.rcEnd = function () { rcEnd(); up(robotBack()); };
// One stretch after the other; a new direction doesn't wait for the old one's end.
function rcGo(dir) {
  var r = vac(S.arg);
  if (rc.dir === dir) return;
  rc.dir = dir;
  clearTimeout(rc.timer);
  if (!dir) { if (rc.on) rcSend(0, 0, 100); R(); return; }
  if (!rcOk(r)) { rc.dir = ''; return; }
  rc.err = '';
  if (rc.on === r.id) { rcStep(); R(); return; }
  rc.on = r.id;
  rc.seq = 0;
  rpc(r.id, 'app_rc_start').then(function (x) {
    if (!x.ok) { rc.on = rc.dir = ''; rc.err = whyText(x); R(); return; }
    // It takes a moment to come off the dock's hold before it listens.
    setTimeout(function () { if (rc.dir) rcStep(); }, 300);
  });
  R();
}
function rcStep() {
  var v = RC[rc.dir];
  clearTimeout(rc.timer);
  if (!v || !rc.on) return;
  rcSend(v[0], v[1], RC_MS);
  rc.timer = setTimeout(rcStep, RC_MS * .7);
}
function rcSend(velocity, omega, ms) {
  rc.last = Date.now();
  // A tap is one short step: what follows it waits until that has gone out.
  rc.line = (rc.line || Promise.resolve()).then(function () {
    if (!rc.on) return null;
    return rpc(rc.on, 'app_rc_move', [{omega: omega, velocity: velocity, seqnum: ++rc.seq, duration: ms}], {timeout: 5000}).then(function (x) {
      if (!x.ok && x.status && x.error !== 'timeout') { rc.err = whyText(x); rc.dir = ''; clearTimeout(rc.timer); R(); }
    });
  });
}
function rcEnd() {
  if (!rc.on) return;
  var id = rc.on;
  clearTimeout(rc.timer);
  rc.on = rc.dir = '';
  rpc(id, 'app_rc_end');
}

function robotPointer(type, e) {
  var el = e.target.closest ? e.target.closest('[data-rc]') : null;
  if (type === 'pointerdown' && el && !el.disabled && !e.button) {
    e.preventDefault();
    try { el.setPointerCapture(e.pointerId); } catch (x) { /* not every browser */ }
    rc.ptr = e.pointerId;
    rcGo(el.getAttribute('data-rc'));
  } else if ((type === 'pointerup' || type === 'pointercancel') && rc.ptr === e.pointerId) { rc.ptr = null; rcGo(''); }
  patPointer(type, e);
}
var KEYS = {ArrowUp: 'fw', ArrowDown: 'bk', ArrowLeft: 'lt', ArrowRight: 'rt'};
function robotKey(type, e) {
  var k = KEYS[e.key], on = document.activeElement, r = vac(S.arg);
  var pad = S.scr === 'robot' && !S.sheet && (S.sub === 'rc' || vidLive());
  // Enter and Space on one of its buttons hold it too.
  if (!k && on && on.getAttribute && on.getAttribute('data-rc') && (e.key === ' ' || e.key === 'Enter')) k = on.getAttribute('data-rc');
  if (!pad || !k || !r || (on && /INPUT|SELECT|TEXTAREA/.test(on.nodeName))) return false;
  if (type === 'keydown') { if (!e.repeat) rcGo(k); } else if (rc.dir === k) rcGo('');
  return true;
}
function robotTick() {
  var p = S.pend, v = S.vid;
  if (p && Date.now() > p.until) refuse(p.sent ? t('notConfirmed') : t('cmdFail', {cmd: t(CMD[p.v][1])}));
  // Left alone for a minute, the robot is let go.
  if (rc.on && !rc.dir && Date.now() - rc.last > 60000) rcEnd();
  if (v && v.st === 'live' && v.pc && v.q === 'HD' && !v.lag && Date.now() - v.t > 8000) vidLag(v);
  if (v && v.st === 'live' && Date.now() - v.alive > 25000) {
    v.alive = Date.now();
    api('POST', '/api/vacs/' + enc(v.id) + '/camera/alive', {}, {timeout: 20000});
  }
}
// e: the event that says the page is going for good, if there is one. A page
// that is only hidden keeps its video for half a minute.
function robotLeave(e) {
  var v = S.vid;
  rcEnd();
  if (!v || v.st !== 'live' && v.st !== 'conn') return;
  if (document.hidden && !e) {
    clearTimeout(v.away);
    v.away = setTimeout(function () { if (document.hidden && v.pc) { vidStop(); toast(t('vidLeft')); } }, 30000);
    return;
  }
  vidStop();
  toast(t('vidLeft'));
}

// ---- Live video ------------------------------------------------------------------------------
// The robot sends it to this browser over WebRTC; the bridge unlocks the
// camera and hands on the few messages that connect the two. Nothing
// connects before the button is pressed.

function vid() { return S.vid || (S.vid = {st: 'pin', pat: [], digits: false, keep: false, q: 'HD', snd: false, step: 0, err: null, t: 0}); }
function vidLive() { return !S.wait && S.scr === 'robot' && S.sub === 'video' && vid().st === 'live'; }
function b64(o) { return btoa(unescape(encodeURIComponent(JSON.stringify(o)))); }
function unb64(s) { return JSON.parse(decodeURIComponent(escape(atob(s)))); }
function later(ms) { return new Promise(function (res) { setTimeout(res, ms); }); }

// A browser offers all it can decode. A robot takes that, and then never
// answers: it wants an offer like the maker's app makes. So Opus, one kind
// of H.264 and what repairs lost pictures stay in, and the candidates, which
// follow by themselves, stay out. The browser still knows its whole offer,
// and the answer to a part of it fits.
function vidOffer(sdp) {
  var parts = [[]];
  sdp.split(/\r?\n/).forEach(function (l) {
    if (!l || /^a=(extmap-allow-mixed|candidate:|end-of-candidates)/.test(l)) return;
    if (/^m=/.test(l)) parts.push([]);
    parts[parts.length - 1].push(l);
  });
  return parts.map(function (p, n) {
    var name = {}, how = {}, keep = {}, best = 0, video = /^m=video/.test(p[0]), head = p[0].split(' '), all = head.slice(3);
    if (!n) return p;
    p.forEach(function (l) { var m = /^a=(rtpmap|fmtp):(\d+) (.*)/.exec(l); if (m) (m[1] === 'fmtp' ? how : name)[m[2]] = m[3].toLowerCase(); });
    // The baseline profile in whole packets, which every robot sends.
    all.forEach(function (k) {
      var h = how[k] || '', good = !/^h264/.test(name[k]) ? 0 : 1 + 2 * /packetization-mode=1/.test(h) + /profile-level-id=42e0/.test(h);
      if (video && good > best) { best = good; keep = {}; keep[k] = 1; }
    });
    if (video && !best) return p;
    all.forEach(function (k) { if ((video ? /^(red|ulpfec)\// : /^(opus|telephone-event)\//).test(name[k])) keep[k] = 1; });
    all.forEach(function (k) { var of = /^apt=(\d+)/.exec(how[k] || ''); if (of && keep[of[1]]) keep[k] = 1; });
    p[0] = head.slice(0, 3).concat(all.filter(function (k) { return keep[k]; })).join(' ');
    return p.filter(function (l) { var m = /^a=(?:rtpmap|fmtp|rtcp-fb):(\d+)/.exec(l); return !m || keep[m[1]]; });
  }).map(function (p) { return p.join('\r\n') + '\r\n'; }).join('');
}

LOAD.video = function () { var v = vid(); if (v.st !== 'live' && v.st !== 'conn') { v.st = 'pin'; v.pat = []; } };
SUB.video = function (r) {
  var v = vid(), h = '', i;
  if (v.st === 'live') {
    var s = Math.max(0, Math.floor((S.now - v.t) / 1000)), note = rcNote(r);
    h += '<h1 id="vidh">' + T('vidT') + '</h1><div class="vw"><div class="vl"><div class="vid"><video id="vidv" data-own playsinline autoplay muted aria-label="' + T('vidLiveAria', {name: r.name}) + '"></video>' +
      '<span class="vb"><span class="dot"></span>' + T('live') + ' ' + Math.floor(s / 60) + ':' + two(s % 60) + '</span>' + (v.path ? '<span class="vb rt">' + T(v.path) + '</span>' : '') +
      (v.lag ? '<span class="vb lg" role="status">' + T('vidLag') + '</span>' : '') + '</div>';
    h += '<div class="vbar">' + seg([['HD', t('vidQ.hd')], ['SD', t('vidQ.sd')]], v.q, 'vidQ', t('vidQ')) +
      '<button type="button" class="pill" data-a="vidSnd" aria-pressed="' + v.snd + '" aria-label="' + T(v.snd ? 'vidSoundOn' : 'vidSoundOff') + '">' + ic(v.snd ? 'vol' : 'mute', 18) + '<span>' + T('vidSound') + '</span></button>' +
      '<button type="button" class="ib" data-a="vidFull" aria-label="' + T(fullEl() ? 'vidFullEnd' : 'vidFull') + '">' + ic(fullEl() ? 'unfull' : 'full', 22) + '</button></div></div>';
    // One line under the pad, whatever it says: the pad must not move under a finger.
    h += '<div class="vr">' + nowCard(r) + padHtml(!rcOk(r)) + (rc.err && !note ? errLine(rc.err) : '<p class="note ctr">' + (note ? esc(note) : T('rcLead') + '<span class="kb">' + T('rcHint') + '</span>') + '</p>');
    h += '<div class="row2">' + btn(t('aDock'), 'vidCmd', {cls: 'b2', v: 'dock', off: docked(r)}) + btn(t('findShort'), 'find', {cls: 'b2'}) + '</div>';
    return h + btn(t('vidEnd'), 'vidEnd', {cls: 'b2'}) + '<p class="note">' + T('vidNoTalk') + '</p></div></div>';
  }
  if (v.st === 'conn') {
    h += '<div class="hero">' + spin(40) + '</div><h1>' + T('vidConnT') + '</h1><p class="lead">' + T('vidConnNote') + '</p>';
    return h + card(['vidStep1', 'vidStep2', 'vidStep3'].map(function (k, n) {
      return '<div class="r"><span class="mk">' + mark(n < v.step ? 'done' : n === v.step ? 'active' : 'todo') + '</span><span class="tx">' + T(k) + (n === 2 ? '<span class="t2">' + T('vidStep3Sub') + '</span>' : '') + '</span></div>';
    }).join(''), 'm24') + '<div class="grow"></div>' + btn(t('vidCancel'), 'vidEnd', {cls: 'b2'});
  }
  if (v.st === 'err') {
    h += '<div class="hero badc">' + ic('bang', 36) + '</div><h1>' + T('vidErr' + v.err + 'T') + '</h1><p class="lead">' + esc(v.why || t('vidErr' + v.err)) + '</p>';
    if (v.err === 'Time') h += card('<div class="tips"><div class="h">' + T('tryThis') + '</div>' + [1, 2, 3].map(function (n) { return '<div>' + T('vidErrTry' + n) + '</div>'; }).join('') + '</div>', 'm24');
    return h + '<div class="grow"></div>' + (v.err === 'Pin' ? btn(t('vidRedraw'), 'vidAgain') : btn(t('vidRetry'), 'vidStart')) + btn(t('back'), 'back', {cls: 'b3'});
  }
  // Before anything connects: where it will connect, then the pattern.
  var kept = D[r.id] && D[r.id].camera_pin && !v.redo;
  h += head(t('vidT'), t('vidLead')) + hd(t('vidWhereHd')) + card('<div class="tips"><div>' + T('vidWhere1') + '</div><div>' + T('vidWhere2') + '</div><div>' + T('vidWhere3') + '</div></div>');
  if (acctState() !== 'ok') h += acctAlert();
  if (!window.RTCPeerConnection) return h + alertBox('w', '', t('vidNoRtc'));
  if (kept) return h + btn(t('vidStart'), 'vidStart', {cls: 'mt'}) + '<p class="note">' + T('vidNeed') + '</p>' + card('<div class="r"><span class="tx">' + T('vidSaved') + '</span></div>' + link(t('vidForget'), 'vidForgetAsk'));
  h += hd(t('vidPatHd'));
  if (v.digits) {
    h += '<div class="pw"><label for="vpin">' + T('vidDigits') + '</label><input id="vpin" data-i="vpin" type="password" inputmode="numeric" autocomplete="off" maxlength="9" placeholder="' + T('vidDigitsPh') + '" value="' + v.pat.join('') + '"></div>' +
      '<p class="note">' + T('vidDigitsHint') + '</p>';
  } else {
    h += '<div class="card"><div class="pat" id="pat" role="group" aria-label="' + T('vidPatAria') + '"><svg viewBox="0 0 228 228" aria-hidden="true"><path' + (v.faded ? ' class="fd"' : '') + ' d="' + v.pat.map(function (d, n) { return (n ? 'L' : 'M') + (38 + (d - 1) % 3 * 76) + ' ' + (38 + Math.floor((d - 1) / 3) * 76); }).join('') + '"/></svg>';
    for (i = 1; i <= 9; i++) h += '<button type="button" data-pat="' + i + '" data-a="vidDot" data-v="' + i + '" aria-pressed="' + (v.pat.indexOf(i) >= 0) + '" aria-label="' + T('vidDot', {n: i}) + '"><i></i></button>';
    h += '</div><div class="again"><span role="status">' + (v.pat.length ? T('vidPatN', {n: v.pat.length}) : T('vidPatHint')) + '</span>' + (v.pat.length ? '<button type="button" class="tl" data-a="vidClear">' + T('vidPatClear') + '</button>' : '') + '</div></div>';
  }
  h += card(swRow(t('vidKeep'), t('vidKeepSub'), v.keep, 'vidKeep'));
  return h + btn(t(v.pat.length >= 4 ? 'vidStart' : 'vidStart0'), 'vidStart', {off: v.pat.length < 4, cls: 'mt'}) + btn(t(v.digits ? 'vidUsePat' : 'vidUseDigits'), 'vidDigits', {cls: 'b3'}) + '<p class="note">' + T('vidNeed') + '</p>';
};
I.vpin = function (x, el) { var y = x.replace(/[^1-9]/g, ''); if (y !== x) el.value = y; vid().pat = y.split('').map(Number); };
A.vidClear = function () { vid().pat = []; };
A.vidDigits = function () { var v = vid(); v.digits = !v.digits; };
A.vidKeep = function () { var v = vid(); v.keep = !v.keep; };
// The dots by keyboard; by finger they are drawn (patPointer), whose last click comes here too.
A.vidDot = function (n) { var v = vid(); if (patDrawn) { patDrawn = false; return; } if (v.pat.indexOf(+n) < 0) v.pat.push(+n); };
var patOn = false, patDrawn = false;
function patPointer(type, e) {
  var box = document.getElementById('pat'), v = S.vid;
  if (!box || !v || v.st !== 'pin') { patOn = false; return; }
  if (type === 'pointerdown' && box.contains(e.target)) { patOn = true; patDrawn = v.faded = false; clearTimeout(soons.pat); v.pat = []; }
  if (patOn && type !== 'pointercancel') {
    var b = box.getBoundingClientRect(), x = (e.clientX - b.left) / b.width * 3, y = (e.clientY - b.top) / b.height * 3, cx = Math.floor(x), cy = Math.floor(y);
    if (cx >= 0 && cx < 3 && cy >= 0 && cy < 3 && Math.hypot(x - cx - .5, y - cy - .5) < .34) patAdd(v.pat, cy * 3 + cx + 1);
    e.preventDefault();
    R();
  }
  if (type === 'pointerup' || type === 'pointercancel') { if (patOn) soon('pat', function () { v.faded = true; R(); }); patDrawn = patOn; patOn = false; }
}
// A line across a dot takes it along.
function patAdd(p, n) {
  if (p.indexOf(n) >= 0) return;
  var l = p[p.length - 1];
  if (l) {
    var a = l - 1, b = n - 1, dx = b % 3 - a % 3, dy = Math.floor(b / 3) - Math.floor(a / 3), mid = (a + b) / 2 + 1;
    if (dx % 2 === 0 && dy % 2 === 0 && p.indexOf(mid) < 0) p.push(mid);
  }
  p.push(n);
}
A.vidAgain = function () { var v = vid(); v.st = 'pin'; v.pat = []; v.redo = true; };
A.vidForgetAsk = function () { ask(t('vidForgetT'), t('vidForgetL'), t('vidForget'), 'vidForget'); };
A.vidForget = function () {
  var id = S.arg;
  S.sheet = null;
  api('DELETE', '/api/vacs/' + enc(id) + '/camera/pin').then(function (x) { if (!x.ok) { fail(x); return; } if (D[id]) D[id].camera_pin = false; toast(t('vidForgot')); });
};
A.vidCmd = function (c) { rcEnd(); run(vac(S.arg), c); };
A.vidEnd = function () { var was = vid().st; vidStop(); if (was === 'live') toast(t('vidEnded')); up('#r/' + encodeURIComponent(S.arg)); };
A.vidQ = function (q) {
  var v = vid(), was = v.q;
  v.q = q;
  rpc(v.id, 'switch_video_quality', {quality: q}).then(function (x) { if (!x.ok) { v.q = was; toast(whyText(x)); } });
};
A.vidSnd = function () {
  var v = vid(), el = document.getElementById('vidv');
  v.snd = !v.snd;
  if (el) el.muted = !v.snd;
  // The robot sends sound only once it is asked to.
  if (v.snd && !v.asked) { v.asked = true; rpc(v.id, 'start_voice_chat', {record: true, play: false}).then(function (x) { if (!x.ok) { v.snd = v.asked = false; toast(whyText(x)); } }); }
};
// The whole page, so that the pad stays. An iPhone does that for a picture only.
A.vidFull = function () {
  var el = document.getElementById('vidv');
  if (fullEl()) fullEnd();
  else if (document.fullscreenEnabled || document.webkitFullscreenEnabled) {
    var p = (app.requestFullscreen || app.webkitRequestFullscreen).call(app);
    if (p) p.catch(function () { /* then not */ });
  } else if (el.webkitEnterFullscreen) el.webkitEnterFullscreen();
};
function fullEl() { return document.fullscreenElement || document.webkitFullscreenElement; }
function fullEnd() {
  var el = document.getElementById('vidv');
  if (fullEl()) (document.exitFullscreen || document.webkitExitFullscreen).call(document);
  else if (el && el.webkitDisplayingFullscreen) el.webkitExitFullscreen();
}
// The screen stays on while it plays, where the browser can do that.
function vidAwake(v) { if (navigator.wakeLock) navigator.wakeLock.request('screen').then(function (w) { if (v.pc) v.lock = w; else w.release(); }, function () { /* then not */ }); }
// Hands the picture to the element that shows it, once that is drawn. Muted,
// or the browser wouldn't let it start by itself.
function mountVideo() {
  var el = document.getElementById('vidv'), v = S.vid;
  if (!el || !v || !v.stream || el.srcObject === v.stream) return;
  el.srcObject = v.stream;
  el.muted = !v.snd;
  var p = el.play();
  if (p) p.then(null, function () { /* its next picture starts it */ });
}
function vidStop(why) {
  var v = vid(), id = v.id;
  v.run = 0;
  fullEnd();
  clearTimeout(v.away);
  if (v.lock) { v.lock.release(); v.lock = null; }
  if (v.pc) { v.pc.onconnectionstatechange = v.pc.ontrack = v.pc.onicecandidate = null; v.pc.close(); v.pc = null; }
  if (id && (v.st === 'live' || v.st === 'conn')) api('POST', '/api/vacs/' + enc(id) + '/camera/stop', why ? {why: why} : {}, {timeout: 20000, quiet: 1});
  v.st = 'pin';
  v.pat = [];
  v.id = '';
}
// The bridge's log says how far it came: nobody else can.
function vidFail(err, why) {
  var v = vid(), p = v.pc;
  vidStop(err + ', step ' + (v.step + 1) + (p ? ', ' + p.iceConnectionState + ', asked ' + v.tries + ', candidates ' + v.out + ' out ' + v.in_ + ' in, relay ' + (v.relay ? 'yes' : 'no') : ''));
  v.st = 'err'; v.err = err; v.why = why || ''; R();
}
A.vidStart = function () {
  var v = vid(), r = vac(S.arg), my = v.run = Date.now(), pc, sent = [], up_ = false, b = {quality: v.q}, seen = {};
  if (!r) return;
  if (v.pat.length) { b.pin = v.pat.join(''); b.remember = v.keep; }
  v.id = r.id; v.st = 'conn'; v.step = 0; v.snd = v.asked = false; v.path = ''; v.redo = v.lag = false; v.bad = v.out = v.in_ = v.tries = 0; v.relay = false; v.frz = v.stream = null;
  function gone() { return v.run !== my; }
  // A browser's own errors have a number for a code.
  function stop(e) { if (!gone()) vidFail(e && typeof e.code === 'string' ? e.code : 'Time', e && e.why); }
  function bad(code, why) { return {code: code, why: why}; }
  // Asks again and again until it has something other than "retry".
  function poll(method, key, ms) {
    if (gone()) return Promise.reject(bad('Time'));
    v.tries++;
    return rpc(r.id, method).then(function (x) {
      var a = x.ok && first(x.data.result);
      if (a && a[key] && a[key] !== 'retry') return a[key];
      return later(ms).then(function () { return poll(method, key, ms); });
    });
  }
  function ice(c) { v.out++; rpc(r.id, 'send_ice_to_robot', {app_ice: b64({candidate: c.candidate, sdpMLineIndex: c.sdpMLineIndex || 0, sdpMid: c.sdpMid || '0'})}); }
  // The robot's own candidates come in parts.
  function robotIce() {
    if (gone() || v.st === 'live' && Date.now() - v.t > 10000) return;
    rpc(r.id, 'get_device_ice').then(function (x) {
      var a = x.ok && first(x.data.result);
      if (gone()) return;
      if (a && Array.isArray(a.dev_ice)) a.dev_ice.forEach(function (s) { if (seen[s]) return; seen[s] = 1; v.in_++; try { var c = unb64(s); pc.addIceCandidate({candidate: c.candidate, sdpMLineIndex: c.sdpMLineIndex || 0, sdpMid: c.sdpMid || '0'}).catch(function () {}); } catch (e) { /* the others may do */ } });
      later(2000).then(robotIce);
    });
  }
  api('POST', '/api/vacs/' + enc(r.id) + '/camera/start', b, {timeout: 40000}).then(function (x) {
    if (gone()) { if (x.ok) api('POST', '/api/vacs/' + enc(r.id) + '/camera/stop', {}, {quiet: 1}); return null; }
    if (!x.ok) {
      var why = x.data && x.data.detail;
      throw bad(x.error === 'pin_wrong' || x.error === 'pin_needed' ? 'Pin' : x.error === 'camera_in_use' ? 'Busy' : x.error === 'refused' || x.error === 'unknown' ? 'Off' : 'Time', why || x.error === 'timeout' || !x.status ? '' : x.error === 'pin_wrong' || x.error === 'pin_needed' || x.error === 'camera_in_use' ? '' : errText(x));
    }
    if (b.remember && D[r.id]) D[r.id].camera_pin = true;
    v.step = 1; v.alive = Date.now();
    R();
    // From here on; what came before has a limit of its own.
    later(30000).then(function () { if (!gone() && v.st === 'conn') vidFail('Time'); });
    var turn = x.data.turn;
    v.relay = !!turn && /^turns?:/.test(turn.url);
    pc = v.pc = new RTCPeerConnection({iceServers: v.relay ? [{urls: turn.url, username: turn.user, credential: turn.pwd}] : []});
    // Sound first and both ways, as the app does, though no sound is sent.
    pc.addTransceiver('audio', {direction: 'sendrecv'});
    pc.addTransceiver('video', {direction: 'recvonly'});
    pc.onicecandidate = function (e) { if (e.candidate && e.candidate.candidate) { if (up_) ice(e.candidate); else sent.push(e.candidate); } };
    pc.ontrack = function (e) { v.stream = v.stream || new MediaStream(); v.stream.addTrack(e.track); };
    pc.onconnectionstatechange = function () {
      if (gone()) return;
      if (pc.connectionState === 'connected' && v.st === 'conn') { v.st = 'live'; v.t = v.alive = Date.now(); v.step = 3; vidPath(pc, v); vidAwake(v); if (b.remember) toast(t('vidSaved')); S.focusId = 'vidh'; R(); }
      else if (pc.connectionState === 'failed') vidFail(v.st === 'live' ? 'Lost' : 'Time');
      else if (pc.connectionState === 'disconnected') later(6000).then(function () { if (!gone() && pc.connectionState !== 'connected') vidFail('Lost'); });
    };
    return pc.createOffer().then(function (o) { return pc.setLocalDescription(o); }).then(function () {
      return rpc(r.id, 'send_sdp_to_robot', {app_sdp: b64({type: pc.localDescription.type, sdp: vidOffer(pc.localDescription.sdp)})});
    }).then(function (y) {
      if (!y.ok) throw bad('Time', whyText(y));
      up_ = true;
      sent.forEach(ice);
      return poll('get_device_sdp', 'dev_sdp', 500);
    }).then(function (s) {
      if (gone()) return null;
      v.step = 2;
      R();
      return pc.setRemoteDescription(unb64(s));
    }).then(function () {
      if (!gone()) robotIce();
    });
  }).then(null, stop);
};
// Pictures that keep freezing: worth saying that the other quality helps.
function vidLag(v) {
  v.pc.getStats().then(function (all) {
    all.forEach(function (x) {
      if (x.type !== 'inbound-rtp' || x.kind !== 'video') return;
      var n = x.freezeCount || 0, lost = x.packetsLost || 0;
      if (v.frz != null && (n > v.frz || lost - v.lost > 40)) v.bad = (v.bad || 0) + 1;
      v.frz = n; v.lost = lost;
      if (v.bad > 4) { v.lag = true; R(); }
    });
  }, function () { /* not told */ });
}
// Whether the robot is reached straight or through the maker's server.
function vidPath(pc, v) {
  if (!pc.getStats) return;
  pc.getStats().then(function (all) {
    var by = {}, pair = null;
    all.forEach(function (x) { by[x.id] = x; });
    all.forEach(function (x) { if (x.type === 'transport' && x.selectedCandidatePairId) pair = by[x.selectedCandidatePairId]; });
    if (!pair) all.forEach(function (x) { if (x.type === 'candidate-pair' && x.nominated && x.state === 'succeeded') pair = x; });
    if (!pair) return;
    var a = by[pair.localCandidateId], b = by[pair.remoteCandidateId];
    v.path = a && a.candidateType === 'relay' || b && b.candidateType === 'relay' ? 'vidRelay' : 'vidDirect';
    api('POST', '/api/vacs/' + enc(v.id) + '/camera/alive', {path: v.path === 'vidRelay' ? 'relay' : 'direct'}, {timeout: 20000, quiet: 1});
    R();
  }, function () { /* not told */ });
}
