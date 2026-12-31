// SPDX-License-Identifier: GPL-3.0-or-later
//
// Settings pages: the admin password, Settings with Name & Network, Bridge
// Information and Firmware under it, Logs, MQTT, and backup, restore and
// erasing.

// ---- admin password ------------------------------------------------------------

// The admin password: created first on the home network during setup
// (protect), after a button hold cleared it (create), or later from Robots
// or Name & Network on a bridge that went without one (setpw). Going
// without one is offered only from the home network, before anything was
// decided; Name & Network can remove a password later.
V.create = V.protect = V.setpw = function () {
  return '<div class="hero">' + ic('lock', 34) + '</div><h1>' + T('createTitle') + '</h1><p class="lead">' + T('createLead') + '</p>' +
    '<form class="col" data-f="create">' + userField() + field('apw', t('adminPw'), {pw: 1, ac: 'new-password', ph: t('pwPh')}) + errLine(S.err) +
    btn(t('createBtn'), null, {type: 'submit', cls: 'm16', off: (S.v.apw || '').length < 8 || S.busy.login}) +
    (adm() === 'unset' && S.info.via === 'home' ? btn(t('skip'), 'skip', {cls: 'b3'}) : '') +
    '<p class="note">' + T('resetNote') + '</p></form>';
};
A.skip = function () { ask(t('noPwTitle'), t('noPwLead'), t('noPwBtn'), 'decline', true); };
A.decline = function () {
  S.busy.ask = true;
  api('POST', '/api/admin/decline', undefined, {quiet: 1}).then(function (r) {
    S.busy.ask = false;
    if (r.ok) { S.sheet = null; boot(); } else fail(r);
    R();
  });
};
A.setPw = function () { S.v.apw = ''; go('setpw'); };
V.login = function () {
  var wait = S.retryAt && S.retryAt > S.now ? Math.ceil((S.retryAt - S.now) / 1000) : 0;
  return '<div class="hero">' + ic('lock', 34) + '</div><h1>' + T('loginTitle') + '</h1><p class="lead">' + T('loginLead', {name: bridgeName()}) + '</p>' +
    '<form class="col" data-f="login">' + userField() + field('apw', t('adminPw'), {pw: 1, ac: 'current-password'}) +
    // The seconds count down for the eye; they are read out once.
    (wait ? '<p class="fe" aria-hidden="true">' + T('e.too_many_attempts', {n: wait}) + '</p><p class="vh" role="alert">' + T('e.too_many_attempts', {n: S.retryS}) + '</p>' : errLine(S.err)) +
    btn(t('loginBtn'), null, {type: 'submit', cls: 'm16', off: !(S.v.apw || '').length || S.busy.login || wait}) +
    '<p class="note">' + T('resetNote') + '</p></form>';
};
// Lets password managers file the password under this bridge.
function userField() {
  return '<input type="text" name="username" autocomplete="username" value="' + esc(S.info.hostname || bridgeName()) + '" hidden>';
}
A.create = function () { signIn('/api/admin/password'); };
A.login = function () { signIn('/api/login'); };
function signIn(path) {
  S.busy.login = true;
  S.err = null;
  api('POST', path, {password: S.v.apw || ''}, {quiet: 1}).then(function (r) {
    S.busy.login = false;
    if (r.ok) {
      S.v.apw = '';
      S.info.admin_set = true;
      S.info.logged_in = true;
      // Sessions end with a restart, after which the log numbers start over.
      S.logsLoaded = false;
      // /api/info says more to a signed-in page (the account's address).
      boot();
    } else if (r.error === 'password_set') go('login');
    else if (r.error === 'too_many_attempts') S.retryAt = Date.now() + (S.retryS = r.data && r.data.retry_s || 60) * 1000;
    else S.err = errText(r);
    R();
  });
}
A.logout = function () {
  api('POST', '/api/logout', undefined, {quiet: 1}).then(function () {
    S.info.logged_in = false;
    wsStop();
    go('login');
  });
};

// ---- What the bridge tells of itself ------------------------------------------

// The log lives in RAM, so after a restart its numbers start over.
EV.hello = function (m) {
  foundUpdate(m.update);
  if (!S.logsLoaded) return;
  if (m.seq < S.logSeq) S.logsLoaded = false;
  if (!S.logsLoaded || m.seq > S.logSeq) loadLogs();
};

EV.bridge = function (m) {
  var b = S.bridge, bi = S.bi;
  if (b) { b.heap_free = m.heap_free; b.heap_min = m.heap_min; b.rssi = m.rssi; b.uptime_s = m.uptime_s; b.rx = Date.now(); }
  if (bi && bi.memory) {
    bi.memory.heap_free = m.heap_free;
    bi.memory.heap_min = m.heap_min;
    bi.running.uptime_s = m.uptime_s;
    bi.network.rssi = m.rssi;
    bi.rx = Date.now();
  }
};
EV.mqtt = function (m) {
  if (S.bridge) S.bridge.mqtt = m.state;
  if (S.mq) { S.mq.state = m.state; S.mq.error = m.error; }
  if (m.state !== 'connecting') S.mqSaving = false;
};

// ---- Settings ----------------------------------------------------------------

// The number of controllers, the account and the robot Matter shows, and the
// name and network, which the pages under it change.
ENTER.settings = function () { S.rsrBad = false; refreshInfo(); loadVacs().then(R); };
POLL.settings = [30000, 4000, function () { return loadVacs(); }];
// What is set once: rows that lead to a page or ask first, never a form.
V.settings = function () {
  var i = S.info, p = plat(), b = S.bridge, pw = adm() === 'set', mt = p === 'matter', a = account(), st = acctState();
  var h = head(t('settingsTitle'), '', 1) + (single() ? usCard() : '') + hd(t('bridgeHd')) +
    card(navRow('fw', t('fwLink'), '#fw', i.update ? t('fwNew', {v: i.update}) : '', 'ok', i.version) +
      navRow('wifi', t('netTitle'), '#net', pw ? facts([i.hostname, i.wifi_ssid]) : t('noPwRow'), pw ? '' : 'warn') + navRow('info', t('infoLink'), '#info'));
  h += hd(t('homeHd')) + card(navRow(p ? mt ? 'matter' : 'home' : 'page', t('platT'), '#plat', p ? t('pn.' + p) : platText(i.platform)) +
    (p ? navRow('lock', t('pairCode'), '#pairing', b ? tn(mt ? 'pairSumMt' : 'pairSumHk', b.controllers) : '') : '') +
    (mt ? navRow('robot', t('mtT'), '#matter', vacName(matterVac()) || t('none')) : ''));
  h += hd(t('acctHd')) + card(st === 'none' ? navRow('acct', t('siT'), '#signin', t('acctGo')) :
    navRow('acct', t('acctT'), '#acct', st === 'expired' ? t('acctOld') : a.email ? t('acctAs', {user: a.email}) : t('signedIn'), st === 'expired' ? 'warn' : ''));
  h += hd(t('backupHd')) + card(link(t('bkSave'), 'bkAsk') + link(t('bkLoad'), 'rsrPick')) + '<p class="note">' + T('bkNote') + '</p>';
  if (S.rsrBad) h += alertBox('', '', t('rsrBad'));
  return h + card(link(t('restart'), 'restartAsk') + (pw ? link(t('signOut'), 'logout') : ''), 'm24') + card(link(t('erase'), 'erAsk', null, 'bd'));
};

// The home app's platform, one of them or none.
ENTER.plat = function () { loadVacs().then(R); };
V.plat = function () { return head(t('platT'), t('platL')) + platRadio(S.info.platform, 'platAsk'); };
A.platAsk = function (to) {
  var from = plat(), o = {name: homeName()};
  if (to === S.info.platform) return;
  if (from) { o.from = t('pn.' + from); o.app = t('pa.' + from); }
  // Nothing was chosen yet, so there is nothing to turn off.
  if (to === 'off') return from ? ask(t('platOffT', o), t('platOffL', o), t('platOffGo'), 'platGo', false, to) : A.platGo(to);
  o.to = t('pn.' + to);
  ask(t(from ? 'switchTitle' : 'platOnT', o), say(t(from ? 'switchLead' : 'platOnL', o), t(to === 'matter' ? 'switchOne' : 'switchAll')), t(from ? 'switchBtn' : 'platOnGo'), 'platGo', false, to);
};
A.platGo = function (to) {
  S.busy.ask = true;
  api('PUT', '/api/platform', {platform: to}).then(function (r) {
    S.busy.ask = false;
    if (!r.ok) fail(r);
    // Nothing ran that a restart has to end.
    else if (r.status !== 202) { S.sheet = null; S.info.platform = to; refreshInfo(); }
    else if (to === 'off') { waitRestart(t('waitRestart'), '#settings'); S.wait.done = t('platOffDone'); }
    else waitRestart(t('waitPlat', {to: t('pn.' + to)}), '#pairing');
    R();
  });
};

// ---- Name & Network --------------------------------------------------------------

// The bridge's name is its hostname: letters, digits and hyphens, without one
// at either end. Capitals stay as typed; the address works with and without.
function hostOk(v) { return /^[a-z0-9]([a-z0-9-]{0,30}[a-z0-9])?$/i.test(v || ''); }
function hostField() {
  var v = S.v.hn || '', bad = /[^a-z0-9-]/i.test(v) || S.hnErr;
  return '<div class="pw t0"><label for="hn" class="vh">' + T('nameLabel') + '</label>' +
    inp('hn', {max: 32, bad: bad, desc: 'hn-e'}) + '<span class="sfx">.local</span></div>' +
    (bad ? '<p class="fe" id="hn-e" role="alert">' + T('hostBad') + '</p>' : '');
}
// Saves the name. A page open at the old .local name follows it there,
// where a bridge with a password asks to sign in again. With only its
// capitals changed the address is the same, and the page stays.
function saveHost(v, then, done) {
  var old = String(S.info.hostname || '').toLowerCase(), now = v + '.local';
  saveCard('hn', '/api/network', {hostname: v}, function (d) {
    S.info.hostname = now;
    setTitle();
    if (now.toLowerCase() === old || !followTo(old, 'http://' + now, then)) done(d);
  });
}

function loadBi() {
  return api('GET', '/api/bridge').then(function (r) {
    if (!r.ok) return;
    S.bi = r.data;
    S.bi.rx = Date.now();
    R();
    return 1;
  });
}
// The settings, read once when the page opens, so the live updates of the
// Wi-Fi signal never touch what is being typed. The address fields are
// named as in the API.
var IPF = [['ip', 'ck.ip'], ['netmask', 'bi.mask'], ['gateway', 'bi.gw'], ['dns', 'bi.dns']];
function loadNet() {
  return api('GET', '/api/network').then(function (r) {
    var n = S.net = r.ok && r.data, v = S.v, c;
    if (n) {
      c = n.ipv4.mode === 'static' ? n.ipv4 : n.current || {};
      v.hn = n.hostname;
      v.ipm = n.ipv4.mode;
      IPF.forEach(function (f) { v[f[0]] = c[f[0]]; });
    }
    return api('GET', '/api/timezone');
  }).then(function (r) {
    if ((S.tz = r.ok && r.data)) { S.v.tza = S.tz.auto; S.v.tzz = S.tz.name || tzHere(); }
  });
}
ENTER.net = function () {
  S.bi = null;
  S.hnErr = S.ipErr = null;
  loadNet().then(loadBi).then(R);
};
DRAFTS.net = function () {
  var n = S.net, z = S.tz, v = S.v, c = n && (n.ipv4.mode === 'static' ? n.ipv4 : n.current || {});
  return n && (v.hn !== n.hostname || v.ipm !== n.ipv4.mode || v.ipm === 'static' && IPF.some(function (f) { return (v[f[0]] || '') !== (c[f[0]] || ''); })) ||
    z && (!v.tza !== !z.auto || !v.tza && v.tzz !== z.name);
};
// The settings again only if they failed when the page opened.
POLL.net = [30000, 5000, function () { return S.bi && !S.net ? loadNet() : loadBi(); }];

// Saves a settings card (k: hn, ip or tz), then(data) on success.
function saveCard(k, path, body, then) {
  S.busy[k] = true;
  api('PUT', path, body).then(function (r) {
    S.busy[k] = false;
    S.sheet = null;
    if (r.ok) then(r.data);
    else if (r.error === 'bad_hostname') S.hnErr = 1;
    else if (r.error === 'bad_address') S.ipErr = 1;
    else fail(r);
    R();
  });
}
// A page open at the bridge's old address (in lower case, as browsers give
// it) follows it to url.
function followTo(old, url, then) {
  if (old && location.hostname === old) return waitRestart(t('waitMove'), then, url) || 1;
}
function saved(d) { S.net = d; toast(t('mqPwSaved')); }

function utc(o) { var a = Math.abs(o); return 'UTC' + (o < 0 ? '−' : '+') + pad2(a / 60 | 0) + ':' + pad2(a % 60); }
// Time zones to pick from, the saved one and this browser's first, each
// with its UTC offset now: built once, as the page redraws every second.
function zones() {
  if (!S.zl) {
    var l = [S.v.tzz, tzHere()], ms = Date.now();
    try { l = l.concat(Intl.supportedValuesOf('timeZone')); } catch (e) { /* only this browser's own */ }
    S.zl = l.filter(function (z, i) { return z && l.indexOf(z) === i; }).map(function (z) {
      var o = '';
      try { o = utc(tzOff(z, ms)) + ' '; } catch (e) { /* a zone this browser doesn't know */ }
      return '<option value="' + esc(z) + '">' + o + esc(z.replace(/_/g, ' ')) + '</option>';
    }).join('');
  }
  return S.zl.replace('"' + esc(S.v.tzz) + '"', '$& selected');
}
// A card's heading, its rows and the buttons right under it.
function setCard(title, rows, btns) { return hd(title) + rows + '<div class="row2">' + btns + '</div>'; }
// What is set about the bridge itself.
V.net = function () {
  var h = head(t('netTitle'));
  if (!S.bi) return h + card(skel(t('loading'), 4), 'm24');
  var n = S.net, z = S.tz, v = S.v, st = v.ipm === 'static', bad = S.ipErr, w = S.bi.network || {};
  if (n) {
    h += setCard(t('nameLabel'), hostField(), btn(t('hostDef'), 'hnDef', {cls: 'b2 sm', off: v.hn === n.default_hostname}) +
      btn(t('save'), 'hnSave', {cls: 'sm', off: !hostOk(v.hn) || v.hn === n.hostname || S.busy.hn}));
    h += setCard(t('ck.ip'), card('<div role="radiogroup" aria-label="' + T('ck.ip') + '">' + ['dhcp', 'static'].map(function (m, i) {
      var on = v.ipm === m;
      return '<button type="button" class="r" role="radio" aria-checked="' + on + '" data-a="ipm" data-v="' + m + '"><span class="tx">' +
        T(i ? 'ipStatic' : 'ipDhcp') + '</span><span class="ring">' + (on ? ic('tick', 14) : '') + '</span></button>';
    }).join('') + '</div>' + (st ? '<div class="grp"></div>' + IPF.map(function (f) {
      return mqField(f[0], t(f[1]), {mode: 'decimal', max: 15, bad: bad === f[0], ph: f[0] === 'dns' ? v.gateway : ''});
    }).join('') : '')) + (bad ? errLine(t('ipBad')) : ''), btn(t('save'), 'ipSave', {cls: 'sm', off: S.busy.ip || !st && n.ipv4.mode === 'dhcp'}));
  }
  h += hd(t('sumWifi')) + card(row(w.ssid, rssiText(w.rssi, lvlOf(w.rssi))) + link(t('chgNet'), 'chgNet'));
  var pw = adm() === 'set';
  h += hd(t('pwHd')) + card(row(t('adminPw'), t(pw ? 'onV' : 'offV')) + (pw ? link(t('pwRm'), 'pwRmAsk', null, 'bd') : link(t('setPw'), 'setPw')));
  if (z) {
    h += setCard(t('tzHd'), card(swRow(t('tzAuto'), facts([z.name ? z.name.replace(/_/g, ' ') : '', utc(z.offset_min || 0)]), v.tza, 'tzA') + (v.tza ? '' : '<div class="f"><label class="vh" for="tzz">' +
      T('tzHd') + '</label><select id="tzz" data-i="v">' + zones() + '</select></div>')),
      btn(t('save'), 'tzSave', {cls: 'sm', off: S.busy.tz || (v.tza ? z.auto : !z.auto && v.tzz === z.name)}));
  }
  return h;
};
A.hnDef = function () { S.v.hn = S.net.default_hostname; };
A.hnSave = function () { saveHost(S.v.hn, '#net', saved); };
A.ipm = function (m) { S.v.ipm = m; S.ipErr = null; };
// The static address field that is wrong, if any: dotted IPv4 addresses, a
// contiguous mask, an address that is neither the subnet's network nor its
// broadcast address, a gateway on the subnet, and nothing on the setup
// hotspot's 192.168.4.0/24.
function ip4(x) {
  var m = /^(\d{1,3})\.(\d{1,3})\.(\d{1,3})\.(\d{1,3})$/.exec(x || ''), n = 0;
  for (var i = 1; m && i < 5; i++) { if (m[i] > 255) return null; n = n * 256 + +m[i]; }
  return m ? n : null;
}
function ipCheck() {
  var v = S.v, a = ip4(v.ip), m = ip4(v.netmask), g = ip4(v.gateway), inv = ~m >>> 0, host = (a & inv) >>> 0;
  return a == null ? 'ip' : !m || (inv + 1) & inv ? 'netmask' : !host || host === inv || !(((a ^ 0xC0A80400) & m & 0xFFFFFF00) >>> 0) ? 'ip' :
    g == null || ((g ^ a) & m) >>> 0 ? 'gateway' : v.dns && ip4(v.dns) == null ? 'dns' : '';
}
A.ipSave = function () {
  var ip = S.v.ip;
  if (S.v.ipm !== 'static') A.ipGo();
  else if (!(S.ipErr = ipCheck())) ask(t('ck.ip'), t('ipAsk', {ip: ip}), t('save'), 'ipGo');
};
// The bridge answers, then changes its address a second later.
A.ipGo = function () {
  var v = S.v, b = {mode: v.ipm}, old = (S.net.current || {}).ip;
  if (b.mode === 'static') IPF.forEach(function (f) { b[f[0]] = v[f[0]] || ''; });
  saveCard('ip', '/api/network', {ipv4: b}, function (d) {
    if (!followTo(old, 'http://' + (b.ip || S.info.hostname), '#net')) saved(d);
  });
};
A.chgNet = function () { S.chg = true; go('wifi'); };
// Removing the admin password asks for it once more; the bridge then goes
// without one, as when it was skipped in setup.
A.pwRmAsk = function () { S.v.rmpw = ''; S.show.rmpw = false; S.sheet = {k: 'pwRm'}; S.focusId = 'rmpw'; };
SHEETS.pwRm = function (sh) {
  return sheetHead(t('pwRmTitle'), t('noPwLead')) + '<form data-f="pwRm" class="col">' + userField() + '<label class="lbl" for="rmpw">' + T('adminPw') + '</label>' +
    inp('rmpw', {cls: 'in', pw: 1, ac: 'current-password', bad: !!sh.err}) + errLine(sh.err) +
    sheetBtns(t('remove'), null, {type: 'submit', cls: 'bred', off: !S.v.rmpw || sh.busy}) + '</form>';
};
A.pwRm = function () {
  var sh = S.sheet;
  sh.busy = true;
  sh.err = null;
  api('DELETE', '/api/admin/password', {password: S.v.rmpw || ''}, {quiet: 1}).then(function (r) {
    sh.busy = false;
    if (r.ok) { S.sheet = null; S.v.rmpw = ''; toast(t('pwRmDone')); boot(); } else if (r.status === 401) needLogin();
    else if (S.sheet === sh) sh.err = errText(r);
    R();
  });
};
A.tzA = function () { S.v.tza = !S.v.tza; };
// Automatic takes this browser's zone at once.
A.tzSave = function () {
  var z = S.v.tzz, b = {auto: S.v.tza};
  if (!b.auto) { b.name = z; b.rule = tzRule(z); }
  saveCard('tz', '/api/timezone', b, function () {
    toast(t('mqPwSaved'));
    (b.auto ? sendTime() : Promise.resolve()).then(function () { return api('GET', '/api/timezone'); }).then(function (r) { if (r.ok) S.tz = r.data; R(); });
  });
};

// ---- Bridge information ----------------------------------------------------------

function loadInfo() {
  return loadBi().then(function (ok) {
    return ok && api('GET', '/api/bridge/debug').then(function (d) { if (d.ok) S.bdbg = String(d.data); });
  });
}
ENTER.info = function () {
  S.bi = null;
  S.bdbg = '';
  loadInfo().then(R);
};
POLL.info = [30000, 5000, loadInfo];

// What the bridge is and how it does.
V.info = function () {
  var b = S.bi, h = head(t('infoTitle'));
  if (!b) return h + card(skel(t('loading'), 4), 'm24');
  var f = b.firmware || {}, ru = b.running || {}, hw = b.hardware || {}, me = b.memory || {}, n = b.network || {}, sv = b.services || {}, mq = sv.mqtt || {};
  var grp = function (title, rows) { return hd(title) + card(rows); };
  h += grp(t('ig.fw'), row(t('bi.ver'), t('fwRun', {v: f.version, s: f.slot})) + row(t('bi.built'), f.built) + row('ESP-IDF', f.idf) +
    row('esp-matter', f.matter) + row('esp-homekit-sdk', f.homekit) +
    row(t('bi.img'), f.image_size && f.slot_size ? t('imgV', {a: kb(f.image_size), b: kb(f.slot_size), p: Math.round(f.image_size * 100 / f.slot_size)}) : null));
  h += grp(t('ig.run'), row(t('bk.up'), dur(ru.uptime_s + since(b.rx))) + row(t('bi.started'), ru.clock_synced === false ? t('notSynced') : when(ru.started_at)) +
    row(t('bi.reason'), te('rr.', ru.restart_reason || 'unknown')) + row(t('bi.boots'), ru.boot_count) +
    (ru.brownouts ? row(t('bi.bo'), ru.brownout_at ? t('boLast', {n: tn('boCount', ru.brownouts), t: when(ru.brownout_at)}) : tn('boCount', ru.brownouts), 'warn') : '') +
    row(t('bi.clock'), t(ru.clock_synced ? 'synced' : 'unsynced')));
  // Low voltage restarts the bridge and can corrupt its memory, so the
  // crashes it causes look like the firmware's: say what to check.
  if (ru.brownouts) h += alertBox('w', '', t('boTip'));
  h += grp(t('ig.hw'), row(t('bi.chip'), t('chipV', {chip: hw.chip, rev: hw.revision, cores: hw.cores, mhz: hw.mhz})) + row(t('bi.flash'), mb(hw.flash)) +
    row('PSRAM', hw.psram ? mb(hw.psram) : t('none'), hw.psram ? '' : 'bad') + (hw.mac ? macRow(t('bi.mac'), hw.mac, t('macV', {mac: hw.mac, id: hw.bridge_id})) : row(t('bi.mac'), null)));
  h += grp(t('ig.mem'), row(t('bi.heap'), kbOf(me.heap_free, me.heap_total)) + row(t('bi.low'), kbOf(me.heap_min, me.heap_total)) + row(t('bi.big'), kb(me.heap_largest)) +
    (me.psram_free != null ? row(t('bi.psram'), kbOf(me.psram_free, hw.psram)) : ''));
  h += grp(t('ig.net'), row(t('sumWifi'), n.ssid) + row(t('bk.rssi'), rssiText(n.rssi, lvlOf(n.rssi))) + row(t('bi.chan'), n.channel) + row('BSSID', n.bssid) +
    row(t('bi.host'), n.hostname) + row(t('ck.ip'), n.ip) + row(t('bi.mask'), n.netmask) + row(t('bi.gw'), n.gateway) + row(t('bi.dns'), n.dns) +
    row(t('sumHotspot'), t(n.hotspot ? 'onV' : 'offV')));
  // The robots' own network link is on their pages; this is the bridge's way
  // to the cloud, which maps and video go through.
  var ac = sv.account || {}, cloud = ac.state === 'ok' ? t(ac.cloud ? 'cloudUp' : 'cloudDown') : ac.state === 'expired' ? t('acctOld') : t('acctNoneV');
  h += grp(t('ig.svc'), row(t('bk.plat'), platText(sv.platform, sv.controllers)) + row(t('tab.mqtt'), te('mq.', mq.state || 'off')) +
    (mq.broker ? row(t('bi.broker'), mq.broker) + row('TLS', t(mq.tls ? 'onV' : 'offV')) + row(t('bi.client'), mq.client_id) : '') + row(t('acctT'), cloud, ac.state === 'expired' || ac.state === 'ok' && !ac.cloud ? 'warn' : ''));
  return h + usSettings() + '<div class="ac">' + btn(copyLabel('info', T('copyInfo')), 'copyInfo', {cls: 'b2 sm', html: 1}) + '</div>';
};
A.copyInfo = function () {
  if (S.bdbg) return copyText(S.bdbg, 'info');
  api('GET', '/api/bridge/debug').then(function (r) {
    if (r.ok) { S.bdbg = String(r.data); S.sheet = {k: 'text', text: S.bdbg}; } else fail(r);
    R();
  });
};
A.restartAsk = function () { ask(t('restartTitle'), t('restartLead'), t('restartGo'), 'restartGo'); };
A.restartGo = function () {
  S.busy.ask = true;
  api('POST', '/api/restart').then(function (r) {
    S.busy.ask = false;
    // From setup's pair, setup continues where it was.
    if (r.ok) waitRestart(t('waitRestart'), S.scr === 'pair' ? '' : S.scr === 'pairing' ? '#pairing' : '#settings'); else fail(r);
    R();
  });
};

// ---- Time zones --------------------------------------------------------------

// The bridge gets a zone as a POSIX TZ rule, made here from the browser's
// own zone data, so it needs no table of zones.
// Zone z's UTC offset at time ms, in minutes east. The calendar and digits
// are pinned, so the phone's language can't change the numbers.
function tzOff(z, ms) {
  var p = {}, n = 'numeric';
  new Intl.DateTimeFormat(undefined, {timeZone: z, hourCycle: 'h23', calendar: 'gregory', numberingSystem: 'latn',
    year: n, month: n, day: n, hour: n, minute: n}).formatToParts(ms).forEach(function (x) { p[x.type] = +x.value; });
  return Math.round((Date.UTC(p.year, p.month - 1, p.day, p.hour % 24, p.minute) - Math.floor(ms / 6e4) * 6e4) / 6e4);
}
function pad2(n) { return (n < 10 ? '0' : '') + n; }
// <+01>, <-0330>; and the POSIX offset, west positive: -1, 3:30.
function tzAbbr(o) { var a = Math.abs(o); return '<' + (o < 0 ? '-' : '+') + pad2(a / 60 | 0) + (a % 60 ? pad2(a % 60) : '') + '>'; }
function tzP(o) { var a = Math.abs(o); return (o > 0 ? '-' : '') + (a / 60 | 0) + (a % 60 ? ':' + pad2(a % 60) : ''); }
// A change at time t, as Mm.w.d/time on the wall clock just before it
// (offset o). Week 5 is the month's last; /2 is the default time.
function tzM(t, o) {
  var d = new Date(t + o * 6e4), dd = d.getUTCDate(), m = d.getUTCMonth(), h = d.getUTCHours() * 60 + d.getUTCMinutes();
  return 'M' + (m + 1) + '.' + (dd + 7 > new Date(Date.UTC(d.getUTCFullYear(), m + 1, 0)).getUTCDate() ? 5 : Math.ceil(dd / 7)) + '.' +
    d.getUTCDay() + (h === 120 ? '' : '/' + (h / 60 | 0) + (h % 60 ? ':' + pad2(h % 60) : ''));
}
// The rule for zone z: this year's offsets, sampled weekly, each change
// found to the minute. A year without exactly two changes keeps the
// current offset all year.
function tzRule(z) {
  var y = new Date().getFullYear(), t = Date.UTC(y, 0, 1), e = Date.UTC(y + 1, 0, 1), o = tzOff(z, t), ch = [], n, u, lo, hi, mid;
  for (; t < e; t = u) {
    u = Math.min(t + 6048e5, e);
    if ((n = tzOff(z, u)) === o) continue;
    for (lo = t, hi = u; hi - lo > 6e4;) {
      mid = lo + Math.floor((hi - lo) / 12e4) * 6e4;
      if (tzOff(z, mid) === o) lo = mid; else hi = mid;
    }
    ch.push([hi, o, n]);
    o = n;
  }
  if (ch.length !== 2) return tzAbbr(o = tzOff(z, Date.now())) + tzP(o);
  // Daylight saving is the larger offset, whichever change comes first.
  var on = ch[0][2] > ch[0][1] ? ch[0] : ch[1], off = on === ch[0] ? ch[1] : ch[0], s = on[1], d = on[2];
  return tzAbbr(s) + tzP(s) + tzAbbr(d) + (d - s === 60 ? '' : tzP(d)) + ',' + tzM(on[0], s) + ',' + tzM(off[0], d);
}
// The browser's zone, or '' where Intl lacks time zones.
function tzHere() { try { return Intl.DateTimeFormat().resolvedOptions().timeZone || ''; } catch (e) { return ''; } }

// ---- Logs ------------------------------------------------------------------

var LOG_MAX = 500;
// The whole log at first, then only the lines after the last one here.
function loadLogs() {
  var after = S.logsLoaded ? S.logSeq : 0;
  return api('GET', '/api/logs' + (after ? '?after=' + after : '')).then(function (r) {
    if (!r.ok) return;
    var lines = r.data.lines || [];
    if (r.data.seq < after) S.logsLoaded = false; // restarted since: these are all its lines
    if (!S.logsLoaded) {
      S.logHold = [];
      S.logs = lines.slice(0, LOG_MAX);
      S.logSeq = lines.length ? lines[0].seq : 0;
      S.logsLoaded = true;
    } else {
      lines.slice().reverse().forEach(addLog);
    }
  });
}
// New lines go on top, or into the held list while paused.
function addLog(l) {
  if (l.seq != null && l.seq <= S.logSeq) return;
  S.logSeq = l.seq;
  var into = S.paused ? S.logHold : S.logs;
  into.unshift(l);
  if (into.length > LOG_MAX) into.length = LOG_MAX;
}
EV.log = function (m) { if (S.logsLoaded) addLog(m); };
ENTER.logs = function () { loadLogs().then(R); };
POLL.logs = [function () { return S.logsLoaded ? 0 : 4000; }, 4000, loadLogs];

V.logs = function () {
  var f = S.logF || 'all', hold = S.logHold.length;
  var h = '<div class="hdr"><h1 class="big">' + T('logsTitle') + '</h1><button type="button" class="pill" data-a="logHold" aria-pressed="' + !!S.paused + '">' +
    (S.paused ? T('resume') + (hold ? t('factSep') + Tn('newLines', hold) : '') : T('pause')) + '</button></div><div class="seg" role="group" aria-label="' + T('logFilter') + '">';
  ['all', 'warn', 'err'].forEach(function (k) {
    h += '<button type="button" data-a="logF" data-v="' + k + '" aria-pressed="' + (f === k) + '">' + T('lf.' + k) + '</button>';
  });
  h += '</div><div class="logs" lang="en" translate="no">';
  if (!S.logsLoaded) h += wait(t('loading'));
  S.logs.forEach(function (l) {
    if (f === 'warn' ? l.lv === 'I' : f === 'err' ? l.lv !== 'E' : false) return;
    h += '<div class="ll"><span class="q">' + esc(l.t) + '</span> <b class="lv-' + esc(l.lv) + '">' + esc(l.lv) + '</b> <span class="g">' + esc(l.tag) +
      '</span> <span>' + esc(l.msg) + '</span></div>';
  });
  return h + '</div><p class="note">' + T('logsNote') + '</p>';
};
A.logHold = function () {
  S.paused = !S.paused;
  if (!S.paused) { S.logs = S.logHold.concat(S.logs).slice(0, LOG_MAX); S.logHold = []; }
};
A.logF = function (v) { S.logF = v; };

// ---- MQTT ------------------------------------------------------------------

var MQF = ['host', 'port', 'user', 'pass', 'topic', 'tele'];
function mqForm(d) {
  S.v['mq-host'] = d.host || '';
  S.v['mq-port'] = String(d.port || (d.tls ? 8883 : 1883));
  S.v['mq-user'] = d.user || '';
  S.v['mq-pass'] = '';
  S.v['mq-topic'] = d.topic || '';
  S.v['mq-tele'] = String(d.telemetry_s || 60);
  S.mqOn = {en: !!d.enabled, tls: !!d.tls, ha: d.ha_discovery !== false};
  S.mqClear = false;
  S.mqErr = null;
  S.dropped = false;
  S.mqWas = mqNow();
}
function mqNow() { return JSON.stringify([MQF.map(function (k) { return S.v['mq-' + k]; }), S.mqOn, S.mqClear]); }
DRAFTS.mqtt = function () { return S.mq && !S.mqSaving && mqNow() !== S.mqWas; };
ENTER.mqtt = function () {
  S.mq = null;
  return api('GET', '/api/mqtt').then(function (r) {
    if (r.ok) { S.mq = r.data; mqForm(r.data); }
    R();
    return S.vacs && S.vacs.length ? null : loadVacs();
  }).then(function () {
    // The topics are shown as the first robot's.
    var v = (S.vacs || [])[0];
    S.mqVac = null;
    if (!v) return;
    return api('GET', '/api/vacs/' + enc(v.id)).then(function (r) { if (r.ok) S.mqVac = {name: r.data.name, topic: r.data.mqtt_topic || ''}; });
  }).then(R);
};
POLL.mqtt = [function () { return S.mqSaving ? 2000 : S.mq ? 0 : 4000; }, function () { return S.mqSaving ? 1500 : S.mq ? 10000 : 4000; }, function () {
  if (!S.mq) return ENTER.mqtt();
  if (S.mqSaving && Date.now() > S.mqSaveUntil) S.mqSaving = false;
  return api('GET', '/api/mqtt').then(function (r) {
    if (!r.ok || !S.mq) return;
    S.mq.state = r.data.state;
    S.mq.error = r.data.error;
    if (r.data.state !== 'connecting') S.mqSaving = false;
  });
}];

function mqField(id, label, o) {
  // A field to fix shows it in its label too: an empty input has no text to colour.
  return '<div class="f' + (o && o.bad ? ' bad' : '') + '"><label for="' + id + '">' + esc(label) + '</label>' + inp(id, o || {}) + '</div>';
}
function mqSw(k, label) {
  return '<div class="f"><span class="tx">' + esc(label) + '</span>' + sw(S.mqOn[k], 'mqSw', k, label) + '</div>';
}

var MQ_ST = {connected: 'ms.connected', connecting: 'ms.connecting', error: 'ms.error'};
V.mqtt = function () {
  var m = S.mq;
  var h = head(t('tab.mqtt'), t('mqLead'), 1);
  if (!m) return h + wait(t('loading'));
  var st = m.state || 'off', hp = {h: m.host || '', p: m.port || ''};
  var cls = st === 'connected' ? 'ok' : st === 'connecting' ? 'warn' : st === 'error' ? 'bad' : '';
  h += '<div class="st ' + cls + '" role="status"><span class="dot"></span><span>' + T(MQ_ST[st] || 'ms.off', hp) + (st === 'error' && m.error ? t('factSep') + esc(te('mqErr.', m.error)) : '') + '</span></div>';
  // An empty device name means the default.
  var tp = S.v['mq-topic'] || '', badTp = !/^[A-Za-z0-9_-]{0,32}$/.test(tp), e = S.mqErr;
  var pwSet = m.password && m.password.set && !S.mqClear;
  h += '<div class="card">' + mqSw('en', t('mf.en')) +
    mqField('mq-host', t('mf.host'), {bad: e === 'host', max: 63}) + mqField('mq-port', t('mf.port'), {mode: 'numeric', flt: 'd5', bad: e === 'port'}) +
    mqSw('tls', t('mf.tls')) + mqField('mq-user', t('mf.user'), {ac: 'off', max: 63}) +
    mqField('mq-pass', t('mf.pass'), {pw: 1, ac: 'new-password', max: 63, ph: pwSet ? t('mqPwSaved') : S.mqClear ? t('mqPwCleared') : ''}) +
    mqField('mq-topic', t('mf.topic'), {flt: 'pfx', max: 32, ac: 'off', ph: m.topic_default || '', bad: badTp || e === 'topic'}) +
    mqField('mq-tele', t('mf.tele'), {mode: 'numeric', flt: 'd4'}) + mqSw('ha', t('mf.ha')) + '</div>';
  // Characters the field took out say why, though what is left is valid.
  var bad = badTp || (S.dropped && !e) ? 'topic' : e;
  if (bad) h += errLine(t(mqWhy(bad)));
  if (pwSet) h += '<button type="button" class="tl lft" data-a="mqClear">' + T('mqPwClear') + '</button>';
  // Topics preview, with the device name as typed: each robot is a level
  // below it (docs/mqtt.md).
  var v = S.mqVac, bt = tp || m.topic_default || m.topic || '', lines = [];
  if (v && v.topic && bt) {
    var vt = bt + '/' + v.topic.slice(v.topic.lastIndexOf('/') + 1);
    lines = [['cmnd/' + vt + '/Action', 'start | pause | dock'], ['cmnd/' + vt + '/Mode', 'vacuum | mop …'], ['stat/' + vt + '/RESULT', 'JSON'],
      ['tele/' + vt + '/STATE', t('mqEvery', {n: S.v['mq-tele'] || '60'})], ['tele/' + vt + '/LWT', 'Online | Offline']];
    if (S.mqOn.ha) lines.push(['homeassistant/vacuum/' + vt + '/config', 'retain']);
  }
  if (bt) lines.push(['tele/' + bt + '/LWT', 'Online | Offline']);
  if (lines.length) {
    h += hd(v ? t('mqPreview', {name: v.name}) : t('mqPreviewBridge')) + '<div class="topics" lang="en" translate="no">' + lines.map(function (l) {
      // Long topics wrap after a "/", never inside a level.
      return '<div><span class="el tp">' + esc(l[0]).replace(/\//g, '/<wbr>') + '</span><span>' + esc(l[1]) + '</span></div>';
    }).join('') + '</div>';
  }
  return h + btn(S.mqSaving ? t('saving') : t('save'), 'mqSave', {off: S.mqSaving || badTp, cls: 'mt'});
};
A.mqSw = function (k) {
  var o = S.mqOn, p = S.v['mq-port'];
  o[k] = !o[k];
  if (k === 'tls') {
    if (o.tls && p === '1883') S.v['mq-port'] = '8883';
    else if (!o.tls && p === '8883') S.v['mq-port'] = '1883';
  }
};
function mqWhy(e) { return e === 'topic' ? 'mqBadTopic' : e === 'host' ? 'mqNeedHost' : 'mqBadPort'; }
// A save that fails says so where it is seen, whatever the scroll, and
// puts the cursor in the field to fix; the line under the form stays.
function mqFail() {
  toast(t('mqNotSaved', {why: t(mqWhy(S.mqErr))}));
  S.focusId = 'mq-' + S.mqErr;
}
A.mqClear = function () { S.mqClear = true; S.v['mq-pass'] = ''; };
A.mqSave = function () {
  var v = S.v, o = S.mqOn, port = +v['mq-port'];
  S.mqErr = o.en && !v['mq-host'].trim() ? 'host' : !(port >= 1 && port <= 65535) ? 'port' : null;
  if (S.mqErr) { mqFail(); return; }
  // The bridge takes 10 to 3600 s.
  var tele = Math.min(3600, Math.max(10, +v['mq-tele'] || 60));
  v['mq-tele'] = String(tele);
  var body = {enabled: o.en, host: v['mq-host'].trim(), port: port, tls: o.tls, user: v['mq-user'], topic: v['mq-topic'] || null,
    telemetry_s: tele, ha_discovery: o.ha};
  if (v['mq-pass']) body.password = v['mq-pass']; else if (S.mqClear) body.password = null;
  S.mqSaving = true;
  S.mqSaveUntil = Date.now() + 15000;
  api('PUT', '/api/mqtt', body).then(function (r) {
    if (r.ok) {
      for (var k in body) if (k !== 'password') S.mq[k] = body[k];
      S.mq.password = {set: body.password === undefined ? !!(S.mq.password && S.mq.password.set) : body.password !== null};
      S.mq.state = o.en ? 'connecting' : 'off';
      if (!o.en) S.mqSaving = false;
      v['mq-pass'] = '';
      v['mq-topic'] = S.mq.topic = body.topic || S.mq.topic_default;
      S.mqClear = false;
      S.mqWas = mqNow();
    } else {
      S.mqSaving = false;
      S.mqErr = {bad_topic: 'topic', bad_host: 'host', bad_port: 'port'}[r.error] || null;
      if (S.mqErr) mqFail(); else fail(r);
    }
    R();
  });
};

// ---- Firmware --------------------------------------------------------------

function loadFw() {
  return api('GET', '/api/firmware', undefined, {timeout: 5000}).then(function (r) {
    var hold = S.fwHold;
    if (hold) {
      // A restart is expected: ignore answers until the bridge went away
      // and came back, or 40 s passed.
      if (!r.ok) { if (!r.status) hold.down = true; return; }
      if (!hold.down && Date.now() - hold.at < 40000) return;
      S.fwHold = null;
    }
    if (!r.ok) return;
    // Without a password no sign-in follows an update, which reads this again.
    if (S.fw && S.fw.version !== r.data.version) api('GET', '/api/info', undefined, {quiet: 1}).then(function (i) { if (i.ok) setInfo(i.data); });
    S.fw = r.data;
  });
}
// The page shows what the chosen channel offers, its notes included, so it
// asks the channel on arrival unless it asked a little while ago: each ask
// costs the bridge a TLS connection.
// After an install or upload too, once the bridge is idle again.
function autoChk() {
  var c = S.fwChk, f = S.fw;
  if (f && !fwBusy() && S.scr === 'fw' && (!c || c.ch !== f.channel || Date.now() - c.at > 600000)) fwAsk();
}
ENTER.fw = function () { loadFw().then(function () { autoChk(); R(); }); };
function fwPhase() { return S.up ? S.up.phase : S.fwHold ? 'restart' : S.fw && S.fw.ota && S.fw.ota.phase || 'idle'; }
function fwBusy() { return /^(download|upload|verify|restart|confirm)$/.test(fwPhase()); }
POLL.fw = [function () { return fwBusy() ? 2000 : S.fw ? 0 : 4000; }, function () { return fwBusy() ? 2000 : 10000; }, function () { return loadFw().then(autoChk); }];
EV.ota = function (m) {
  if (S.fw && !S.fwHold) { S.fw.ota = m; autoChk(); }
  foundUpdate(m.update);
};
// What the bridge has found, now or while this page was away (hello).
function foundUpdate(v) {
  if (v === undefined || v === S.info.update) return;
  S.info.update = v;
  if (S.busy.chk) return;
  S.fwChk = null; // older than that
  autoChk();
}

function rejText(e) {
  var x = e.error, k = 'rej.' + x;
  if (x === 'wrong_chip') return t(k, {img: e.image_chip || '?', chip: e.chip || S.fw.chip || '?'});
  if (x === 'wrong_build') return t(k, {img: e.image_flash || '?', have: e.flash || '?'});
  return k in BASE ? t(k) : t('e.generic', {code: x});
}

// A source or a topic breaks only after a "/", never inside a word.
function urlRow(k, v) {
  return v ? '<div class="r"><span class="k">' + esc(k) + '</span><span class="v url">' + esc(v).replace(/\//g, '/<wbr>') + '</span></div>' : '';
}
// What the chosen channel offers: its latest version with that version's
// notes, whether or not it is newer, and Update only when it is. A bridge
// that runs somebody's own build is offered it even then: the way back.
function relCard(f, chk) {
  var run = S.busy.chk, h = '<div class="lh"><span>' + T('fwRelHd', {ch: te('ch.', f.channel)}) + '</span>' +
    '<button type="button" class="tl" data-a="fwCheck"' + dis(run) + '>' + (run ? spin(16) + ' ' : '') + T('fwCheckAgain') + '</button></div>';
  if (run || !chk) {
    return h + card('<div role="status" aria-label="' + T('fwChecking') + '" class="rel"><i class="skl w40"></i><i class="skl"></i><i class="skl w70"></i></div>', 't0');
  }
  if (chk.err) return h + card('<div class="rel"><p class="bad" role="alert">' + esc(chk.err) + '</p></div>', 't0');
  var same = chk.latest === f.version, tag = chk.available ? (chk.back ? 'back' : 'new') : same ? 'run' : chk.newer ? 'nofile' : 'old';
  var b = '<div class="rel"><div class="rv"><span class="t1">' + esc(chk.latest) + '</span><span class="bdg ' + (chk.available ? 'bo' : 'bn') + '">' +
    T('fwTag.' + tag) + '</span></div>';
  var notes = chk.notes || [];
  b += notes.length ? '<div class="tips">' + notes.map(function (n) { return '<div>' + esc(n) + '</div>'; }).join('') + '</div>' :
    '<p class="note">' + T('fwNoNotes') + '</p>';
  if (tag !== 'new') b += '<p class="note">' + T('fwNote.' + tag) + '</p>';
  if (chk.available) b += btn(t(tag === 'back' ? 'fwBack' : 'fwUpdate', {v: chk.latest}), 'fwInstall', {cls: 'mt'});
  return h + card(b + '</div>', 't0');
}
// Whether only the project's own firmware is taken: at once, like every
// switch outside a form.
function fwOnly(f, busy) {
  var on = f.signed_only !== false;
  return card(swRow(t('fwOnly'), t(on ? 'fwOnlyOn' : 'fwOnlyOff'), on, 'fwOnly', null, busy), 'm24');
}
A.fwOnly = function () {
  var on = S.fw.signed_only === false, was = S.fwRej;
  S.fw.signed_only = on;
  S.fwRej = null; // refused by the rule there was
  api('PUT', '/api/firmware', {signed_only: on}).then(function (r) {
    if (r.ok) S.fw = r.data;
    else { S.fw.signed_only = !on; S.fwRej = was; fail(r); }
    R();
  });
};
V.fw = function () {
  var f = S.fw, h = head(t('fwTitle'));
  if (!f) return h + wait(t('loading'));
  var ph = fwPhase(), busy = fwBusy(), o = f.ota || {}, chk = S.fwChk;
  // The channels are the bridge's ids; their names come from the tables.
  var chs = f.channels || [], ch = chs.length ? '<div class="r"><label class="k" for="fwch">' + T('fk.ch') + '</label><select id="fwch" class="v" data-i="fwCh"' +
    (busy || S.busy.ch ? ' disabled' : '') + '>' + chs.map(function (c) {
      return '<option value="' + esc(c) + '"' + (c === f.channel ? ' selected' : '') + '>' + esc(te('ch.', c)) + '</option>';
    }).join('') + '</select></div>' : '';
  h += card(row(t('fk.run'), t('fwRun', {v: f.version, s: f.slot})) + row(t('fk.prev'), f.previous || t('none')) + urlRow(t('fk.src'), f.source) + ch, 'm24');
  if (f.source) h += '<p class="note">' + T('privDaily', {site: f.source.split('/')[0]}) + '</p>';
  if (busy) {
    // A download from a server that names no size has no percentage: the
    // bar then moves without one.
    var dl = ph === 'download' || ph === 'upload', done = dl ? (S.up ? S.up.pct : o.pct) : null;
    if (done === undefined) done = null;
    var label = t('ph.' + ph, {f: S.up ? S.up.file : ''});
    h += '<div class="pc"><div class="hdr"><span>' + esc(label) + '</span><span>' + (done != null ? t('u.pct', {n: done}) : '') + '</span></div>' +
      '<div class="prog' + (dl && done == null ? ' ind' : '') + '" role="progressbar" aria-valuemin="0" aria-valuemax="100"' + (done != null ? ' aria-valuenow="' + done + '"' : '') + ' aria-label="' + esc(label) + '">' +
      '<i' + (dl && done == null ? '' : ' style="width:' + (done != null ? done : 100) + '%"') + '></i></div><p class="note">' + T('fwKeepPower', {v: ph === 'confirm' && f.previous || f.version}) + '</p></div>';
  } else {
    // The bridge keeps reporting "done" until the next install; hide it once
    // the person moves on to another check or upload.
    // Its place stays when it goes, so what follows is not drawn anew and
    // the switch that clears a refusal keeps the focus.
    h += '<div>';
    if (ph === 'done' && S.fwAck !== f.version) {
      h += okBox(t('fwDone', {v: o.version || f.version}));
    }
    var rej = S.fwRej || (ph === 'rejected' ? o : null);
    if (rej && rej.error) {
      h += alertBox('', t('fwRejTitle'), say(rejText(rej), t('fwStill', {v: f.version})));
    }
    h += '</div>' + relCard(f, chk);
    h += '<div class="ac"><div class="upl">' + btn(t('fwUpload'), 'fwPick', {cls: 'b2 sm'}) +
      '<button type="button" class="ib" data-a="fwHelp" aria-label="' + T('fwHelpTitle') + '">' + ic('info', 24) + '</button></div></div>';
  }
  // Not on the hotspot, where the phone has no internet.
  return h + fwOnly(f, busy) + (S.info.via === 'home' ? support() : '');
};
// Which file to upload: the one of this bridge's build, named as every
// release names it, and what else is safe to know.
A.fwHelp = function () { S.sheet = {k: 'fwHelp'}; };
SHEETS.fwHelp = function () {
  var f = S.fw || {}, h = sheetHead(t('fwHelpTitle'), t('fwHelpLead'));
  if (f.build) {
    h += card('<div class="r"><span class="tx mono">chiribridge32-' + esc(f.version) + '-' + esc(f.build) + '.bin</span></div>', 't0') +
      '<p class="note">' + T('fwHelpVer', {v: f.version}) + '</p>';
  }
  h += '<div class="tips"><div>' + T('fwHelpNot') + '</div><div>' + T('fwHelpSafe') + '</div><div>' + T('fwHelpOld') + '</div></div>';
  return h + '<div class="row2">' + btn(t('closeBtn'), 'close', {cls: 'b2'}) + '</div>';
};

// Another channel: the bridge answers with its source, and the last check
// (the other channel's) no longer applies.
I.fwCh = function (v, el) {
  if (!S.fw || v === S.fw.channel) return;
  var was = S.fwChk;
  S.busy.ch = true;
  S.fwChk = null;
  api('PUT', '/api/firmware/channel', {channel: v}).then(function (r) {
    S.busy.ch = false;
    if (r.ok) { S.fw = r.data; fwAsk(); } else { S.fwChk = was; el.value = S.fw.channel; fail(r); }
    R();
  });
};
// Asked by hand (Check Again), the outcome of the last install or upload
// goes; asked by the page, after an update too, it stays.
A.fwCheck = function () { fwAsk(true); };
function fwAsk(hand) {
  if (S.busy.chk || !S.fw) return;
  var ch = S.fw.channel;
  S.busy.chk = true;
  if (hand) { S.fwAck = S.fw.version; S.fwRej = null; }
  api('POST', '/api/firmware/check', undefined, {timeout: 30000}).then(function (r) {
    S.busy.chk = false;
    S.fwChk = r.ok ? r.data : {available: false, err: r.error === 'check_failed' ? t('e.check_failed') : errText(r)};
    S.fwChk.ch = ch;
    S.fwChk.at = Date.now();
    if (r.ok) S.info.update = r.data.available && r.data.newer ? r.data.latest : null;
    R();
  });
}
// The notes are on the page already, so Update only asks once more. It
// names the version whose notes were
// shown, and the bridge installs only that one.
A.fwInstall = function () {
  var c = S.fwChk;
  if (!c || !c.available) return;
  ask(t(c.back ? 'fwBackTitle' : 'fwConfTitle', {v: c.latest}), t('fwConfLead'), t(c.back ? 'fwBackGo' : 'fwGo'), 'fwGo', false, c.latest);
};
A.fwGo = function () {
  var sh = S.sheet;
  if (!sh || !sh.v || S.busy.ask) return;
  S.busy.ask = true;
  R();
  // Another channel or a newer release since the check changes the
  // latest version: then read the firmware state again (the channel may
  // have changed elsewhere, which no event reports) and check again, so
  // the page shows the notes of what would be installed.
  api('POST', '/api/firmware/install', {version: sh.v}).then(function (r) {
    S.busy.ask = false;
    if (S.sheet === sh) S.sheet = null;
    if (r.ok) {
      S.fwChk = null;
      S.fwAck = S.fw && S.fw.version;
      S.fw.ota = {phase: 'download', pct: 0, version: sh.v};
    } else if (r.error === 'changed') {
      S.fwChk = null;
      toast(t('fwChanged'));
      loadFw().then(function () { fwAsk(); R(); });
    } else fail(r);
    R();
  });
};
A.fwPick = function () { document.getElementById('f-bin').click(); };
// Streams the file to the bridge. XMLHttpRequest, because fetch can't
// report upload progress.
function fwUpload(file) {
  // A factory image (-factory.bin) is for a first install over USB: it
  // holds the bootloader and partition table too, and the bridge would
  // only call it not firmware.
  if (/-factory\.bin$/i.test(file.name)) { S.fwRej = {error: 'factory'}; R(); return; }
  S.fwAck = S.fw && S.fw.version;
  S.fwRej = null;
  S.fwChk = null;
  S.up = {phase: 'upload', pct: 0, file: file.name};
  var x = new XMLHttpRequest();
  x.open('POST', '/api/firmware/upload');
  x.setRequestHeader('X-ChiriBridge', '1');
  x.setRequestHeader('Content-Type', 'application/octet-stream');
  x.upload.onprogress = function (e) {
    if (e.lengthComputable && S.up) { S.up.pct = Math.min(100, Math.floor(e.loaded * 100 / e.total)); R(); }
  };
  x.upload.onload = function () { if (S.up) { S.up.phase = 'verify'; R(); } };
  x.onload = function () {
    var d = null;
    try { d = JSON.parse(x.responseText); } catch (e) { d = null; }
    S.up = null;
    if (x.status >= 200 && x.status < 300) S.fwHold = {at: Date.now(), down: false};
    else if (x.status === 401) needLogin();
    else S.fwRej = d && d.error ? d : {error: 'http_' + x.status};
    R();
  };
  // No answer after the whole file went up: most likely the bridge is
  // already restarting into it. The firmware status will tell.
  x.onerror = function () {
    var sent = S.up && S.up.phase === 'verify';
    S.up = null;
    if (sent) S.fwHold = {at: Date.now(), down: true}; else toast(t('e.network'));
    R();
  };
  x.send(file);
  R();
}

// ---- Backup, restore, erase ----------------------------------------------------

// Settings backup: the admin password again, then a JSON download. A
// bridge without a password sends it at once.
A.bkAsk = function () {
  S.v.bkp = '';
  S.show.bkp = false;
  S.sheet = null;
  if (adm() !== 'set') return A.backup();
  S.sheet = {k: 'backup'};
  S.focusId = 'bkp';
};
SHEETS.backup = function (sh) {
  return sheetHead(t('bkTitle'), t('bkLead')) + '<form data-f="backup" class="col">' + userField() + '<label class="lbl" for="bkp">' + T('adminPw') + '</label>' +
    inp('bkp', {cls: 'in', pw: 1, ac: 'current-password', bad: !!sh.err}) + errLine(sh.err) +
    alertBox('w', '', t('bkWarn')) +
    sheetBtns(sh.busy ? t('bkBusy') : t('bkGo'), null, {type: 'submit', off: !S.v.bkp || sh.busy}) + '</form>';
};
A.backup = function () {
  var sh = S.sheet || {};
  sh.busy = true;
  api('POST', '/api/backup', {password: S.v.bkp}, {blob: 1, quiet: 1, timeout: 30000}).then(function (r) {
    sh.busy = false;
    if (r.ok) {
      var cd = r.headers.get('Content-Disposition') || '', m = /filename="?([^";]+)"?/.exec(cd);
      saveBlob(r.data, m ? m[1] : 'chiribridge32-' + String(S.info.bridge_id || '').toLowerCase() + '.json');
      S.sheet = null;
      S.v.bkp = '';
    } else if (r.status === 401) needLogin();
    else if (S.sheet) sh.err = errText(r);
    else fail(r);
    R();
  });
};
// Erase all settings, asked three times: what goes, the bridge ID and password typed, then 5 s to
// cancel before the request leaves. Closing the sheet stops the count.
A.erAsk = function () { S.v.erid = S.v.erpw = ''; S.sheet = {k: 'erase', n: 0}; };
A.erNext = function () { S.sheet.n = 1; S.focusId = 'erid'; };
function erAp() { return 'ChiriBridge32-' + (S.info.bridge_id || ''); }
SHEETS.erase = function (sh) {
  var id = S.info.bridge_id || '', pw = adm() === 'set';
  if (sh.n === 2) {
    return sheetHead(t('erTitle')) + '<div class="hero badc">' + (sh.left > 0 ? '<b>' + sh.left + '</b>' : spin(40)) +
      '</div><p class="lead ctr" role="status">' + (sh.left > 0 ? T('erCount', {n: sh.left}) : T('waitTitle')) + '</p>' + (sh.left > 0 ? btn(t('cancel'), 'close', {cls: 'b2 mt'}) : '');
  }
  if (!sh.n) {
    return sheetHead(t('erTitle'), t('erLead', {ap: erAp()})) + '<div class="tips"><div>' + T('eraseForget') + '</div></div><p class="note">' + T('eraseKeep') + '</p><p class="note">' + T('erAfter') + '</p><button type="button" class="tl lft" data-a="bkAsk">' + T('bkSave') + '</button>' +
      sheetBtns(t('cont'), 'erNext', {cls: 'bred'});
  }
  return sheetHead(t('erTitle'), t('erType', {id: id})) + '<form data-f="erGo" class="col">' + userField() +
    '<label class="lbl" for="erid">' + T('rsr.id') + '</label>' + inp('erid', {cls: 'in', max: 8}) +
    (pw ? '<label class="lbl" for="erpw">' + T('adminPw') + '</label>' + inp('erpw', {cls: 'in', pw: 1, ac: 'current-password', bad: !!sh.err}) : '') + errLine(sh.err) +
    sheetBtns(t('erGo'), null, {type: 'submit', cls: 'bred', off: (S.v.erid || '').toUpperCase() !== id.toUpperCase() || pw && !S.v.erpw}) + '</form>';
};
A.erGo = function () {
  var sh = S.sheet;
  sh.n = 2;
  sh.left = 5;
  sh.err = null;
  var tm = setInterval(function () {
    if (S.sheet !== sh) return clearInterval(tm);
    if (--sh.left > 0) return R();
    clearInterval(tm);
    R();
    api('POST', '/api/factory-reset', {bridge_id: S.v.erid, password: S.v.erpw || ''}, {quiet: 1}).then(function (r) {
      if (r.ok) { wsStop(); go('erased'); } else if (S.sheet === sh) { sh.n = 1; sh.err = errText(r); }
      R();
    });
  }, 1000);
};
// Nothing more to do here: the bridge has left the network.
V.erased = function () {
  return '<div class="hero okc">' + ic('check', 40) + '</div><h1>' + T('erDone') + '</h1><p class="lead">' + T('erDoneLead', {ap: erAp()}) + '</p>';
};

A.rsrPick = function () { S.rsrBad = false; document.getElementById('f-bak').click(); };
// Shows what a backup holds before anything changes.
function restoreCheck(file) {
  S.rsrBad = false;
  api('POST', '/api/restore/check', file, {type: 'application/json', timeout: 30000}).then(function (r) {
    if (r.ok) S.sheet = {k: 'restore', d: r.data, file: file};
    else if (r.error === 'not_a_backup' || r.error === 'bad_request') S.rsrBad = true;
    else fail(r);
    R();
  });
}
SHEETS.restore = function (sh) {
  var d = sh.d, n = Array.isArray(d.vacs) ? d.vacs.length : d.vacs;
  var h = sheetHead(t('rsrTitle'), t('rsrLead')) + card(row(t('rsr.id'), d.bridge_id) + row(t('rsr.fw'), d.firmware) + row(t('rsr.made'), when(d.created_at)) +
    row(t('sumWifi'), d.network) + row(t('tab.robots'), n != null ? String(n) : null));
  if (!d.same_bridge) h += '<p class="note">' + T('rsrOther', {id: d.bridge_id, self: S.info.bridge_id}) + '</p>';
  if (d.newer) h += '<p class="note">' + T('rsrNewer') + '</p>';
  // The account's access isn't in a backup, so another bridge has to get its own.
  if (!d.same_bridge) h += '<p class="note">' + T('rsrAcct') + '</p>';
  return h + '<p class="note">' + T('rsrPw') + '</p>' + sheetBtns(t('rsrGo'), 'rsrGo', {cls: 'bred', off: sh.busy});
};
A.rsrGo = function () {
  var sh = S.sheet;
  sh.busy = true;
  api('POST', '/api/restore', sh.file, {type: 'application/json', timeout: 30000}).then(function (r) {
    sh.busy = false;
    if (r.ok) waitRestart(t('waitRestore'), '#robots');
    else if (r.error === 'not_a_backup') { S.sheet = null; S.rsrBad = true; } else fail(r);
    R();
  });
};
