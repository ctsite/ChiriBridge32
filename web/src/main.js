// SPDX-License-Identifier: GPL-3.0-or-later
//
// Start-up: where the page begins, the URL hash for the pages after setup,
// and the DOM event wiring.

// Pages reachable through the hash. A robot's are #r/<id>[/<page>[/<n>]].
var SET = {robots: 1, signin: 1, code: 1, pick: 1, acct: 1, plat: 1, matter: 1, mqtt: 1, settings: 1, fw: 1, net: 1, info: 1, pairing: 1, logs: 1};

V.boot = function () { return wait(t('loading')); };
V.offline = function () {
  return '<div class="hero badc">' + ic('bang', 36) + '</div><h1>' + T('offTitle') + '</h1><p class="lead">' + T('offLead') + '</p>' +
    '<div class="live ctr">' + spin(16) + '<span>' + T('retrying') + '</span></div>';
};
POLL.offline = [3000, 3000, function () { return boot(); }];

function setInfo(d) {
  // Another version answers after an update: it has its own page.
  if (S.info.version && d && d.version && d.version !== S.info.version) location.reload();
  S.info = d || {};
  if (S.info.account) S.account = S.info.account;
  applyLang(S.picked || S.info.lang || detectLang());
  setTitle();
}

function boot() {
  return api('GET', '/api/info', undefined, {quiet: 1, timeout: 6000}).then(function (r) {
    if (!r.ok) { if (S.scr !== 'offline') go('offline'); return; }
    setInfo(r.data);
    route();
  });
}

// Where the page starts, from /api/info:
//
//   mode    via      start
//   setup   hotspot  welcome, or connecting/joined when a join is running or done
//   setup   home     protect (no password decided yet), login, then the setup
//                    screen last reached, the account by default
//   normal  hotspot  create or login, then joined when the bridge is on the
//                    home network, else Wi-Fi to join it again
//   normal  home     create password, login, or the page in the hash
// Without a password (declined), the home network counts as signed in and
// the hotspot doesn't: its visitor creates one.
function route() {
  var i = S.info;
  if (i.mode === 'setup' && i.via === 'hotspot') {
    wsStart();
    syncBridge();
    wifiRoute('welcome');
    return;
  }
  if (i.mode === 'setup') syncBridge();
  if (adm() !== 'set' && !i.logged_in) { wsStop(); go(i.mode === 'setup' ? 'protect' : 'create'); return; }
  if (!i.logged_in) { wsStop(); go('login'); return; }
  wsStart();
  syncBridge();
  if (i.mode === 'setup') go(setupAt(i.setup_screen));
  else if (i.via === 'hotspot') wifiRoute('wifi');
  // The robots first: whether there is one or several decides what the
  // first tab shows.
  else loadVacs().then(function () { if (S.info.logged_in) hashRoute(); });
}
// The setup screen to go on at: the one last reached, or an earlier one that
// has to come first.
function setupAt(s) {
  if ((s === 'pair' || s === 'done') && !S.info.platform) s = 'choose';
  if (s === 'pair' && !plat()) s = 'done';
  if (s === 'pick' && acctState() !== 'ok') s = 'account';
  return s === 'pick' || s === 'choose' || s === 'pair' || s === 'done' ? s : 'signin';
}
// On the hotspot: follow a join that is running or done, else start at
// first.
function wifiRoute(first) {
  api('GET', '/api/wifi/status').then(function (r) {
    var w = r.ok ? r.data || {} : {};
    S.wifi = w;
    if (w.phase === 'joined' && w.ip) { S.ssid = w.ssid || ''; go('joined'); }
    else if (w.phase === 'joining' || w.phase === 'dhcp') { S.ssid = w.ssid || ''; S.secure = true; go('connecting', 1); }
    else go(first);
  });
}

// Once the API is open to this page: give the bridge the browser's clock
// and time zone (for log times before SNTP), and store a language picked
// on the login screen, where saving it wasn't allowed yet. Both are open
// during setup, so the password screens already use them.
function syncBridge() {
  if (!S.timeSent) {
    S.timeSent = true;
    sendTime();
  }
  if (S.picked && S.picked !== S.info.lang) {
    S.info.lang = S.picked;
    api('PUT', '/api/lang', {lang: S.picked}, {quiet: 1});
  }
}

// The clock, the UTC offset and, for a bridge whose time zone is automatic,
// this browser's zone and its rule.
function sendTime() {
  var b = {tz_offset_min: -new Date().getTimezoneOffset(), now: Math.floor(Date.now() / 1000)}, z = tzHere();
  try { if (z) { b.tz_rule = tzRule(z); b.tz_name = z; } } catch (e) { /* no zone data */ }
  return api('PUT', '/api/time', b, {quiet: 1});
}

function hashRoute() {
  var p = location.hash.replace(/^#\/?/, '').split('/').map(function (x) { try { return decodeURIComponent(x); } catch (e) { return x; } });
  var l = S.vacs || [];
  // From the bridge's other address, to go on adding it to a home screen.
  var hs = p[0] === 'robots' && p[1] === 'add';
  if (hs) { history.replaceState(history.state, '', '#robots'); HS.at = '#robots'; }
  S.chg = false;
  if (p[0] === 'r' && l.some(function (r) { return r.id === p[1]; })) {
    var sub = typeof SUB === 'object' && SUB[p[2]] && (p[2] !== 'home' || S.info.platform === 'homekit') ? p[2] : null; // what the Home app shows
    go('robot', p[1], sub, sub && p[3]);
  } else {
    var s = SET[p[0]] ? p[0] : 'robots';
    // With one robot, its page is the first tab's first level: no list in
    // between.
    if (s === 'robots' && l.length === 1) go('robot', l[0].id); else go(s);
  }
  if (hs && hsKind()) A.hs();
  usAuto();
}

// ---- One history for the page's Back and the browser's ---------------------
//
// Every entry of the browser's history knows its place (n) and the page it
// was opened from. HS.n is the entry shown, HS.at its page, HS.undo that a
// step of the browser is being taken back, HS.free that a draft may be lost.
var HS = {n: 0, at: '', undo: false, free: false}, SPOT = {};
// The page nav() was called on, until the browser has moved to the next.
var navFrom = '';
function nav(h) {
  if (location.hash === h) { hashRoute(); return; }
  if (leaving(function () { nav(h); })) return;
  navFrom = location.hash || '#robots';
  location.hash = h;
}
// Back to a page: through the browser's own history when that page came
// right before, so that the browser's Back doesn't lead into the one just
// left. Else it takes this one's place.
function up(h) {
  var st = history.state;
  if (location.hash === h) { hashRoute(); return; }
  if (leaving(function () { up(h); })) return;
  S.sheet = null; // left behind, not closed by the step back
  if (st && st.from === h) history.back();
  else location.replace(h);
}
function inUse() { return S.info.mode === 'normal' && S.info.logged_in && !S.wait && S.scr !== 'erased'; }
window.addEventListener('hashchange', function () {
  var st = history.state, to = navFrom || !st || st.n == null ? null : st.n, by = to == null ? 0 : HS.n - to;
  if (HS.undo && to === HS.n) { HS.undo = false; return; }
  if (by && inUse()) {
    // The browser's own Back closes what lies on top first, unless something
    // was typed there, and asks before a draft is lost.
    var stay = !!S.sheet;
    if (stay && !S.sheet.typed && !S.busy.ask) S.sheet = null;
    if (stay || leaving(function () { history.go(-by); })) { HS.undo = true; history.go(by); R(); return; }
  }
  // A new entry, or one that took the place of another.
  if (to == null) history.replaceState({n: to = HS.n + (navFrom ? 1 : 0), from: navFrom || undefined}, '');
  navFrom = '';
  HS.n = to;
  HS.free = false;
  SPOT[HS.at] = window.pageYOffset;
  HS.at = location.hash;
  if (!inUse()) return;
  hashRoute();
  S.spot = by > 0 ? SPOT[HS.at] || 0 : 0;
});
function unsaved() { return !S.wait && !!DRAFTS[S.scr] && !!DRAFTS[S.scr](); }
// Whether what isn't saved keeps the page here: then a sheet asks, and then()
// goes on.
function leaving(then) {
  if (HS.free || !unsaved()) return false;
  ask(t('discardT'), '', t('discardGo'), 'discard', true);
  S.sheet.no = t('discardStay');
  S.sheet.then = then;
  R();
  return true;
}
A.discard = function () { var f = S.sheet.then; S.sheet = null; HS.free = true; f(); };
window.addEventListener('beforeunload', function (e) { if (unsaved()) { e.preventDefault(); e.returnValue = ''; } });

// ---- Actions shared by every screen ----------------------------------------

A.back = function () {
  var b = backTo();
  if (!b) return;
  if (b.charAt(0) === '#') up(b);
  else if (b === 'pw' && !S.secure) go('wifi');
  else go(b);
};
A.nav = function (h) { nav(h); };
A.close = function () { S.sheet = null; };
A.eye = function (id) { S.show[id] = !S.show[id]; };
A.menu = function () {
  S.menu = !S.menu;
  if (S.menu) S.focusId = 'lm-' + S.lang;
};
A.menuClose = function () { S.menu = false; };
// A manual choice is saved on the bridge for every visitor. Before login
// after setup the bridge refuses it; the page still switches.
A.lang = function (code) {
  S.menu = false;
  S.picked = code;
  applyLang(code);
  S.focusId = 'langbtn';
  api('PUT', '/api/lang', {lang: code}, {quiet: 1}).then(function (r) { if (r.ok) S.info.lang = code; });
};

// Generic text input: the value lives in S.v[id]. data-flt="d13" keeps
// up to 13 digits, "pfx" keeps the characters of an MQTT topic level (and
// notes in S.dropped that it took some out).
I.v = function (v, el) {
  var f = el.getAttribute('data-flt'), x = v;
  if (f && f.charAt(0) === 'd') x = v.replace(/\D/g, '').slice(0, +f.slice(1) || 99);
  else if (f === 'pfx') { x = v.replace(/[^A-Za-z0-9_-]/g, ''); S.dropped = x !== v; }
  if (x !== v) el.value = x;
  S.v[el.id] = x;
  S.err = S.mqErr = S.hnErr = S.ipErr = null;
  if (S.sheet) S.sheet.err = null;
};

// ---- Wiring ----------------------------------------------------------------

function start() {
  app = document.getElementById('app');
  S.nets = [];
  S.wifi = {};
  S.logs = [];
  S.logHold = [];
  applyLang(detectLang());

  if (history.state && history.state.n != null) HS.n = history.state.n;
  else history.replaceState({n: 0}, '');
  HS.at = location.hash;
  if ('scrollRestoration' in history) history.scrollRestoration = 'manual';

  var down = null;
  document.addEventListener('click', function (e) {
    var el = e.target.closest ? e.target.closest('[data-a]') : null, from = down;
    down = null;
    if (!el || el.disabled || el.getAttribute('aria-disabled') === 'true') return;
    var a = el.getAttribute('data-a');
    if (a === 'stay' || !A[a]) return;
    // A press that began in the sheet, such as selecting text, ends there.
    if (el.className === 'scrim' && from && from !== el) return;
    if (el.tagName === 'A') e.preventDefault();
    tapped(el);
    A[a](el.getAttribute('data-v'), el);
    R();
  });
  document.addEventListener('input', function (e) {
    var el = e.target, k = el.getAttribute && el.getAttribute('data-i');
    // Drawn at once, not on the next frame: Enter right after typing (or
    // autofill) must find the submit button already enabled.
    if (S.sheet) S.sheet.typed = true;
    if (k && I[k]) { I[k](el.value, el); draw(); }
  });
  document.addEventListener('submit', function (e) {
    var f = e.target, a = f.getAttribute('data-f'), b = f.querySelector('[type=submit]');
    e.preventDefault();
    if (a && A[a] && !(b && b.disabled)) { A[a](null, f); R(); }
  });
  // What is held down or drawn on a robot's page is robots.js's: steering
  // and the camera's pattern.
  ['pointerdown', 'pointermove', 'pointerup', 'pointercancel'].forEach(function (type) {
    document.addEventListener(type, function (e) {
      if (type === 'pointerdown') down = e.target;
      if (typeof robotPointer === 'function') robotPointer(type, e);
    });
  });
  document.addEventListener('keydown', function (e) {
    if (e.key === 'Escape' || e.key === 'Esc') {
      if (S.menu) { S.menu = false; S.focusId = 'langbtn'; R(); return; }
      if (S.sheet) { S.sheet = null; R(); return; }
    }
    if (typeof robotKey === 'function' && !S.sheet && !S.menu && robotKey('keydown', e)) e.preventDefault();
  });
  document.addEventListener('keyup', function (e) {
    if (typeof robotKey === 'function' && robotKey('keyup', e)) e.preventDefault();
  });
  document.getElementById('f-bin').addEventListener('change', function () {
    var f = this.files && this.files[0];
    this.value = '';
    if (f) fwUpload(f);
  });
  document.getElementById('f-bak').addEventListener('change', function () {
    var f = this.files && this.files[0];
    this.value = '';
    if (f) restoreCheck(f);
  });

  document.addEventListener('fullscreenchange', R);
  document.addEventListener('webkitfullscreenchange', R);
  document.addEventListener('visibilitychange', function () {
    if (document.hidden) leave();
    onVisible();
  });
  window.addEventListener('pagehide', leave);
  if (document.hidden) onVisible(); // opened in the background

  R();
  boot();
  setInterval(tick, 1000);
}
start();
