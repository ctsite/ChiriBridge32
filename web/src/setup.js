// SPDX-License-Identifier: GPL-3.0-or-later
//
// First-time setup: welcome to joined on the hotspot, then on the home
// network the password (settings.js), the Roborock account, its robots, the
// home app, pairing and done. After setup the same screens are pages: Change
// Network, the account (#signin, #code, #pick, #acct), the robot Matter shows
// (#matter) and the pairing code (#pairing).

// ---- welcome -------------------------------------------------------------

V.welcome = function () {
  var h = '<div class="hero app">' + ic('hero', 50) + '</div><h1 class="big">' + T('welcomeTitle') + '</h1><p class="lead">' + T('welcomeLead') + '</p><div class="card m24">';
  for (var i = 1; i <= 5; i++) {
    h += '<div class="r"><span class="num">' + i + '</span><span class="tx"><span class="t1">' + T('intro.' + i) +
      '</span><span class="t2">' + T('introSub.' + i) + '</span></span></div>';
  }
  return h + '</div><div class="grow"></div>' + btn(t('start'), 'start', {cls: 'mt'}) +
    '<p class="note ctr">' + T('hotspotLine', {ap: S.info.hotspot || ''}) + '</p>';
};
A.start = function () { go('wifi'); };

// ---- wifi ----------------------------------------------------------------

ENTER.wifi = function () { scan(); };
function scan() {
  S.scanning = true;
  api('POST', '/api/wifi/scan').then(function (r) {
    if (!r.ok && r.status) { S.scanning = false; fail(r); }
  });
}
A.scan = scan;
POLL.wifi = [1000, 1000, function () {
  if (!S.scanning) return Promise.resolve();
  return api('GET', '/api/wifi/scan').then(function (r) {
    if (r.ok) { S.nets = r.data.networks || []; S.scanning = !!r.data.scanning; }
  });
}];

function bars(level) {
  var o = function (n) { return level >= n ? '1' : '.22'; };
  return '<svg width="20" height="16" viewBox="0 0 20 16" role="img" aria-label="' + T('sig' + level) + '" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round">' +
    '<path d="M1.5 5.5a12 12 0 0 1 17 0" opacity="' + o(3) + '"/><path d="M4.5 8.6a7.6 7.6 0 0 1 11 0" opacity="' + o(2) + '"/>' +
    '<path d="M7.5 11.6a3.4 3.4 0 0 1 5 0"/><circle cx="10" cy="14.2" r="1.3" fill="currentColor" stroke="none"/></svg>';
}
var LOCK = '<svg width="13" height="17" viewBox="0 0 13 17" role="img" aria-label="%"><rect x="1" y="7" width="11" height="9" rx="2" fill="var(--sub)"/>' +
  '<path d="M3.5 7V5a3 3 0 0 1 6 0v2" fill="none" stroke="var(--sub)" stroke-width="1.8"/></svg>';

// Change Network (S.chg) says first that the bridge leaves its network.
function chgLead() { return t('chgLead', {net: S.info.wifi_ssid || ''}); }
V.wifi = function () {
  var h = head(t('wifiTitle'), S.chg ? chgLead() : t(S.info.mode === 'setup' ? 'wifiLead' : 'wifiLost')) + '<div class="lh"><span>' + T('nearby') + '</span><button type="button" class="tl" data-a="scan"' +
    dis(S.scanning) + '>' + T('rescan') + '</button></div><div class="card t0">';
  var nets = S.nets || [];
  if (S.scanning) h += wait(t('scanning'));
  else if (!nets.length) h += '<div class="wait">' + T('noNets') + '</div>';
  else nets.forEach(function (n, i) {
    var lvl = Math.max(1, Math.min(3, n.level || 1));
    h += '<button type="button" class="r net" data-a="net" data-v="' + i + '"><span class="tx el"' +
      langAttr(n.ssid) + '>' + esc(n.ssid) + '</span>' + (n.secure ? LOCK.replace('%', T('secured')) : '') + bars(lvl) + CHEV + '</button>';
  });
  // A hidden network, or one the scan missed.
  return h + link(t('otherWifi'), 'net', -1) + '</div><div class="box">' + T('wifiTip') + '</div>';
};
A.net = function (i) {
  var n = (S.nets || [])[+i] || {secure: 1};
  S.other = i < 0;
  S.ssid = n.ssid;
  S.secure = !!n.secure;
  S.v.pw = '';
  if (n.secure) { go('pw'); S.focusId = S.other ? 'ssid' : 'pw'; } else go('connecting');
};

// ---- pw ------------------------------------------------------------------

// Other Network asks for the name too, 1 to 32 bytes; its password may
// stay empty for an open network.
V.pw = function () {
  var o = S.other, n = encodeURIComponent(S.v.ssid || '').replace(/%../g, '.').length, p = (S.v.pw || '').length;
  return head(o ? t('otherTitle') : t('pwTitle', {net: S.ssid}), t('pwLead')) + '<form class="col" data-f="join">' +
    (o ? field('ssid', t('ssidLbl'), {max: 32}) : '') +
    field('pw', t('pwLabel'), {pw: 1, ac: 'current-password', ph: t(o ? 'pwOpen' : 'pwPh'), max: 64}) +
    btn(t('connect'), null, {type: 'submit', cls: 'm16', off: p < 8 && !(o && !p) || o && (!n || n > 32)}) + '</form>';
};
A.join = function () {
  if (S.other) { S.ssid = S.v.ssid; S.secure = !!S.v.pw; }
  go('connecting');
};

// ---- connecting ------------------------------------------------------------

ENTER.connecting = function (resume) {
  S.wifi = {phase: 'joining', ssid: S.ssid};
  S.connFails = 0;
  S.connAt = Date.now();
  clearTimeout(S.connNext);
  S.connNext = 0;
  if (!resume) {
    api('POST', '/api/wifi/connect', {ssid: S.ssid, password: S.secure ? S.v.pw || '' : ''}).then(function (r) {
      if (!r.ok && r.status) { fail(r); go(S.secure ? 'pw' : 'wifi'); }
    });
  }
};
POLL.connecting = [1000, 1000, function () {
  return api('GET', '/api/wifi/status', undefined, {timeout: 4000}).then(function (r) {
    if (!r.ok) { S.connFails++; return; }
    S.connFails = 0;
    wifiState(r.data);
  });
}];
EV.wifi = function (m) { if (S.scr === 'connecting') wifiState(m); };

// The hotspot may hop channel while the bridge joins, so a failed request
// only means "keep asking". A result counts once the join had time to start.
function wifiState(d) {
  // Before a change of network starts, the bridge still reports the old one.
  if (!d || d.phase === 'idle' || S.connNext || d.ssid && d.ssid !== S.ssid) return;
  var end = d.phase === 'joined' || d.phase === 'failed';
  if (end && Date.now() - S.connAt < 1500) return;
  for (var k in d) if (d[k] != null || k === 'error') S.wifi[k] = d[k];
  if (d.phase === 'joined') S.connNext = setTimeout(function () { S.connNext = 0; go('joined'); }, 900);
  else if (d.phase === 'failed') S.connNext = setTimeout(function () { S.connNext = 0; go('error'); }, 1500);
}

V.connecting = function () {
  var w = S.wifi, ph = w.phase, e = w.error;
  var r1 = ph === 'failed' ? (e === 'no_ip' ? 'done' : 'fail') : ph === 'dhcp' || ph === 'joined' ? 'done' : 'active';
  var r2 = ph === 'joined' ? 'done' : ph === 'dhcp' ? 'active' : ph === 'failed' && e === 'no_ip' ? 'fail' : 'todo';
  var rows = [[r1, t('conn1', {net: S.ssid}), t('conn1Sub')], [r2, t('conn2'), t('conn2Sub')]];
  var h = '<div class="hero bare">' + spin(64) + '</div><h1>' + T('connTitle') + '</h1><p class="lead">' + esc(S.chg ? chgLead() : t('connLead')) + '</p><div class="card m24">';
  rows.forEach(function (r) {
    h += '<div class="r"><span class="mk">' + mark(r[0]) + '</span><span class="tx"><span class="t1' +
      (r[0] === 'fail' ? ' bad' : '') + '">' + esc(r[1]) + '</span><span class="t2">' + esc(r[2]) + '</span></span></div>';
  });
  h += '</div>';
  if (S.connFails > 4) h += '<p class="note ctr">' + (S.chg ? T('chgLost', {net: S.ssid, host: S.info.hostname || ''}) : T('connLost', {ap: S.info.hotspot || ''})) + '</p>';
  return h;
};

// ---- error -----------------------------------------------------------------

V.error = function () {
  var e = S.wifi.error;
  if (e !== 'not_found' && e !== 'no_ip') e = 'wrong_password';
  var x = tl('ew.' + e, {net: S.ssid});
  var h = '<div class="hero badc">' + ic('bang', 36) + '</div><h1>' + esc(x[0]) + '</h1><p class="lead">' + esc(x[1]) + '</p>' +
    '<div class="card tips m24"><div class="h">' + T('tryThis') + '</div>';
  for (var i = 3; i < x.length; i++) h += '<div>' + esc(x[i]) + '</div>';
  return h + '</div><div class="grow"></div>' + btn(x[2], 'retry', {v: e}) + btn(t('otherNet'), 'otherNet', {cls: 'b3'});
};
A.retry = function (e) {
  if (e === 'no_ip') go('connecting');
  else if (e === 'not_found') go('wifi');
  else { go(S.secure ? 'pw' : 'wifi'); S.focusId = 'pw'; }
};
A.otherNet = function () { go('wifi'); };

// ---- joined ----------------------------------------------------------------

ENTER.joined = function () {
  if (S.info.mode !== 'setup') return;
  api('GET', '/api/wifi/status').then(function (r) { if (r.ok) S.wifi = r.data; });
};
function joinedAt() {
  var w = S.wifi || {}, i = S.info;
  return {ip: w.ip || i.ip, host: w.hostname || i.hostname, net: w.ssid || i.wifi_ssid || S.ssid || ''};
}
// The page moves to the bridge's home address once the bridge says this
// phone reaches it from the home network, not through the hotspot. No
// custom header, so the cross-origin request needs no preflight.
POLL.joined = [2000, 2000, function () {
  var a = joinedAt();
  if (!a.ip) return Promise.resolve();
  return reach('http://' + a.ip).then(function (d) { if (d && d.via === 'home') location.href = 'http://' + a.ip + '/'; });
}];

V.joined = function () {
  var a = joinedAt(), set = S.info.mode !== 'setup' && !S.chg;
  var h = '<div class="hero okc">' + ic('check', 40) + '</div><h1>' + (set ? T('joinedSetTitle') : T('joinedTitle', {net: a.net})) + '</h1>' +
    '<p class="lead">' + T('joinedLead') + '</p>';
  if (a.ip) {
    h += '<a class="addr" href="http://' + esc(a.ip) + '/">http://' + esc(a.ip) + (a.host ? '<small>' + T('joinedAlt', {host: a.host}) + '</small>' : '') + '</a>';
  }
  h += steps([t('joinedStep1', {net: a.net}), t('joinedStep2')]) +
    '<div class="live">' + spin(16) + '<span>' + T('joinedWait', {net: a.net}) + '</span></div>' +
    (S.chg ? '' : '<p class="note">' + T('joinedKeep') + '</p>') + '<div class="grow"></div>';
  if (!set) h += btn(t('otherNet'), 'otherNet', {cls: 'b3'});
  return h;
};

// ---- signing in to Roborock ------------------------------------------------

// The account's screens are steps of setup, and pages of Settings after it.
// instead: the next page takes this one's place in the browser's history.
function step(scr, instead) {
  if (S.info.mode === 'setup') go(scr);
  else if (instead) location.replace('#' + scr);
  else nav('#' + scr);
}
A.step = function (scr) { step(scr); };

// What the sign-in is about: pw (with the password, not a code), region
// (chosen) and ask (whether to ask for it), to and at (where the last code
// went, and when), busy and err. The fields are si-e, si-p and si-c.
function si() { return S.si || (S.si = {pw: false, region: '', ask: false, to: '', at: 0, busy: false, err: ''}); }
// The cloud's sign-in goes through several servers, one after the other.
var SIGN_WAIT = 70000, CODE_AGAIN = 45000;

function siWhy(r, code) {
  var e = r.error;
  return e === 'account_rejected' ? t(si().pw && !code ? 'siErrPw' : 'siErrEmail') : e === 'code_wrong' ? t('codeBad') : e === 'too_many_codes' ? t('siErrRate') :
    e === 'account_terms' ? t('siErrTerms') : e === 'unreachable' ? t('siErrNet') : e === 'account_failed' ? t('siErrFail', {why: r.data && r.data.detail || ''}) : errText(r);
}

ENTER.signin = function () {
  var s = si();
  putScreen('account');
  s.busy = false;
  s.err = '';
  S.v['si-p'] = '';
  if (!S.v['si-e']) S.v['si-e'] = account().email || '';
};
V.signin = function () {
  var s = si(), ok = /^\S+@\S+\.\S+$/.test((S.v['si-e'] || '').trim()) && (!s.pw || S.v['si-p']);
  var h = head(t('siT'), t('siL')) + '<form class="col" data-f="siGo">' +
    field('si-e', t('siEmail'), {type: 'email', mode: 'email', ac: 'username', ph: t('siEmailPh'), act: 'si'}) +
    (s.pw ? field('si-p', t('siPw'), {pw: 1, ac: 'current-password', ph: t('siPwPh'), act: 'si'}) : '') + errLine(s.err);
  // Accounts belong to a region, which the bridge finds by itself: only an
  // account it can't find makes it a question.
  if (s.ask) {
    h += '<p class="note">' + T('siRegionWhy') + '</p>' + card('<div class="r"><label class="k" for="si-r">' + T('siRegion') + '</label><select id="si-r" class="v" data-i="siRegion">' +
      ['', 'us', 'eu', 'cn', 'ru'].map(function (k) {
        return '<option value="' + k + '"' + (k === s.region ? ' selected' : '') + '>' + (k ? T('region.' + k) : T('siRegionPick')) + '</option>';
      }).join('') + '</select></div>');
  }
  h += btn(s.busy ? t(s.pw ? 'signingIn' : 'siSending') : t(s.pw ? 'signIn' : 'siSend'), null, {type: 'submit', cls: 'mt', off: !ok || s.busy}) +
    btn(t(s.pw ? 'siUseCode' : 'siUsePw'), 'siPwMode', {cls: 'b3', off: s.busy});
  if (S.info.mode === 'setup') h += btn(t(acctState() === 'ok' ? 'cont' : 'notNow'), 'siSkip', {cls: 'b3', off: s.busy});
  return h + '<div class="priv note">' + ic('lock', 16) + '<span>' + T('siPriv') + '</span></div><p class="note">' + T('siMiHome') + '</p></form>';
};
I.si = function (v, el) { S.v[el.id] = v; si().err = ''; };
I.siRegion = function (v) { si().region = v; si().err = ''; };
A.siPwMode = function () { var s = si(); s.pw = !s.pw; s.err = ''; S.focusId = s.pw ? 'si-p' : 'si-e'; };
// Robots can wait: the account is a row of Settings.
A.siSkip = function () { go(acctState() === 'ok' ? 'pick' : 'choose'); };
A.siGo = function () {
  var s = si(), b = {email: S.v['si-e'].trim()};
  if (s.region) b.region = s.region;
  if (!s.pw) return sendCode(b);
  b.password = S.v['si-p'];
  signInTo(b, 'signin');
};
// Has a code sent, first or again.
function sendCode(b, again) {
  var s = si();
  s.busy = true;
  s.err = '';
  api('POST', '/api/account/code', b, {timeout: SIGN_WAIT}).then(function (r) {
    s.busy = false;
    if (r.ok) {
      s.to = b.email;
      s.at = Date.now();
      if (again) toast(t('codeSent'));
      else if (S.scr === 'signin') { S.v['si-c'] = ''; step('code'); S.focusId = 'si-c'; }
    } else refusedBy(r);
    R();
  });
}
function refusedBy(r, code) {
  var s = si();
  s.err = siWhy(r, code);
  if (r.error === 'account_rejected') s.ask = true;
}
// b: what to sign in with; from: the screen it was typed on
function signInTo(b, from) {
  var s = si();
  s.busy = true;
  s.err = '';
  api('POST', '/api/account', b, {timeout: SIGN_WAIT}).then(function (r) {
    if (!r.ok) { s.busy = false; refusedBy(r, from === 'code'); R(); return; }
    S.v['si-p'] = S.v['si-c'] = '';
    refreshInfo().then(function () {
      s.busy = false;
      if (S.scr === from) step('pick', true);
      R();
    });
  });
}

ENTER.code = function () {
  var s = si();
  s.busy = false;
  s.err = '';
  if (!s.to) step('signin', true);
};
V.code = function () {
  var s = si(), left = Math.min(CODE_AGAIN / 1000, Math.ceil((s.at + CODE_AGAIN - S.now) / 1000)), c = S.v['si-c'] || '';
  return head(t('codeTitle'), t('codeLead', {user: s.to})) + '<form class="col" data-f="codeGo">' +
    field('si-c', t('codeLabel'), {mode: 'numeric', ac: 'one-time-code', max: 6, ph: '000000', cls: 'mono', act: 'siCode'}) + errLine(s.err) +
    btn(s.busy ? t('signingIn') : t('signIn'), null, {type: 'submit', cls: 'mt', off: c.length < 6 || s.busy}) +
    '<div class="again">' + (left > 0 ? '<span>' + T('codeAgainIn', {n: left}) + '</span>' :
      '<button type="button" class="tl" data-a="codeAgain"' + dis(s.busy) + '>' + T('codeAgain') + '</button>') + '</div>' +
    btn(t('codeHelp'), 'codeHelp', {cls: 'b3'}) + '</form>';
};
I.siCode = function (v, el) {
  var x = v.replace(/\D/g, '').slice(0, 6);
  if (x !== v) el.value = x;
  S.v['si-c'] = x;
  si().err = '';
};
A.codeAgain = function () {
  var s = si(), b = {email: s.to};
  if (s.region) b.region = s.region;
  sendCode(b, true);
};
A.codeGo = function () { signInTo({email: si().to, code: S.v['si-c']}, 'code'); };
A.codeHelp = function () { S.sheet = {k: 'codeHelp'}; };
SHEETS.codeHelp = function () {
  return sheetHead(t('codeHelpT')) + '<div class="tips"><div>' + T('codeHelp1') + '</div><div>' + T('codeHelp2', {user: si().to}) + '</div><div>' + T('codeHelp3') + '</div><div>' + T('codeHelp4') + '</div></div>' +
    '<div class="row2">' + btn(t('closeBtn'), 'close', {cls: 'b2'}) + btn(t('siUsePw'), 'codeToPw') + '</div>';
};
A.codeToPw = function () {
  S.sheet = null;
  si().pw = true;
  if (S.info.mode === 'setup') go('signin'); else up('#signin');
  S.focusId = 'si-p';
};

function refreshInfo() {
  return api('GET', '/api/info', undefined, {quiet: 1}).then(function (r) { if (r.ok) setInfo(r.data); R(); });
}
// Each change of the cloud's connection tells of the account too, so most of
// them say nothing new.
EV.account = function (m) {
  var was = acctState(), a = m.account;
  if (!a) return;
  S.account = S.info.account = a;
  if ((a.state || 'none') !== was) refreshInfo();
};

// ---- choosing robots ---------------------------------------------------------

// S.found: the account's devices, null while they load; S.foundErr: why there
// are none to show; S.pickSel: the robots switched on.
function loadFound(again) {
  S.found = S.foundErr = null;
  return api('GET', '/api/vacs/found' + (again ? '?refresh=1' : ''), undefined, {timeout: SIGN_WAIT}).then(function (r) {
    if (!r.ok) {
      if (r.error === 'no_account') { if (S.scr === 'pick') step('signin', true); }
      else S.foundErr = r;
      return;
    }
    S.found = r.data.found || [];
    S.pickMax = r.data.max || 6;
    S.pickSel = {};
    // What is this person's own is most likely what they came for.
    var room = pickRoom();
    S.found.forEach(function (d) { if (canAdd(d) && !d.shared && room > 0) { S.pickSel[d.id] = true; room--; } });
  });
}
function canAdd(d) { return d.fit === 'ok' && !d.added; }
// How many more robots the bridge has room for.
function pickRoom() { return S.pickMax - (S.vacs ? S.vacs.length : S.info.vacs || 0); }
function picked() { return (S.found || []).filter(function (d) { return canAdd(d) && S.pickSel[d.id]; }).map(function (d) { return d.id; }); }

ENTER.pick = function () {
  putScreen('pick');
  S.si = null;
  S.busy.pick = false;
  loadVacs().then(function () { return loadFound(); }).then(R);
};
V.pick = function () {
  var user = account().email || '', setup = S.info.mode === 'setup', skip = setup ? btn(t('notNow'), 'pickSkip', {cls: 'b3'}) : '', e = S.foundErr;
  if (e) {
    var old = e.error === 'account_expired';
    return head(t('acctT')) + alertBox(old ? 'w' : '', '', old ? t('acctExpired') : say(t('pickFail'), errText(e))) +
      '<div class="grow"></div>' + (old ? btn(t('acctAgain'), 'step', {v: 'signin', cls: 'mt'}) : btn(t('retry'), 'pickAgain', {cls: 'mt'})) + skip;
  }
  if (!S.found) return head(t('pickWait'), t('pickGetting', {user: user})) + card(skel(t('loading'), 2), 'm24');
  var fit = S.found.filter(function (d) { return d.fit === 'ok'; }), not = S.found.filter(function (d) { return d.fit !== 'ok'; });
  var cant = not.length ? hd(t('pickCantHd')) + card(not.map(function (d) { return pickRow(d, '<span class="t2">' + T(d.fit === 'not_a_vacuum' ? 'cant.not_a_vacuum' : 'cant.other_protocol') + '</span>', ''); }).join('')) : '';
  if (!fit.length) {
    return '<div class="hero">' + ic('robot', 36) + '</div><h1>' + T(not.length ? 'pickNoFit' : 'pickT0') + '</h1><p class="lead">' + T(not.length ? 'pickNoFitL' : 'pickNone', {user: user}) + '</p>' + cant +
      '<div class="grow"></div>' + btn(t('searchAgain'), 'pickAgain', {cls: 'mt'}) + btn(t('acctOutAsk'), 'acctOutAsk', {cls: 'b3'}) + skip;
  }
  var n = picked().length, room = pickRoom(), left = fit.some(canAdd), some = fit.some(function (d) { return d.added; });
  var h = head(tn('pickT', fit.length), left ? t('pickL', {user: user}) : t('pickAll', {user: user})) + '<div class="card m24">' + fit.map(function (d) {
    var on = !!S.pickSel[d.id];
    return pickRow(d, (d.shared || !d.online ? '<span class="t2">' + esc(facts([d.shared ? t('pickShared') : '', d.online ? '' : t('pickOffline')])) + '</span>' : ''),
      d.added ? '<span class="bdg bo t0">' + T('pickAdded') + '</span>' : sw(on, 'pickSw', d.id, t('pickAria', {name: d.name}), S.busy.pick || !on && n >= room));
  }).join('') + '</div>';
  if (left && n >= room) h += '<p class="note">' + T('pickMax', {n: S.pickMax}) + '</p>';
  h += cant;
  if (!left) return h + (setup ? '<div class="grow"></div>' + btn(t('cont'), 'pickSkip', {cls: 'mt'}) : '');
  // In setup, robots that are there already are enough to go on.
  var cont = setup && some && !n;
  return h + (setup && !some ? '<div class="grow"></div>' + btn(t('notNow'), 'pickSkip', {cls: 'b3', off: S.busy.pick}) : '<div class="grow"></div>') +
    '<div class="dock">' + btn(S.busy.pick ? t('pickBusy') : cont ? t('cont') : n ? tn('pickAdd', n) : t('pickOne'), cont ? 'pickSkip' : 'pickGo', {off: !n && !cont || S.busy.pick}) + '</div>';
};
// A device of the account. more: html under its name; end: html at the right
function pickRow(d, more, end) {
  return '<div class="r' + (d.fit === 'ok' ? '' : ' no') + '" data-k="pk-' + esc(d.id) + '"><span class="tile">' + ic('robot', 24) + '</span><span class="tx"><span class="t1"' + langAttr(d.name) + '>' + esc(d.name) +
    '</span><span class="t2">' + esc(d.product || d.model || '') + '</span>' + more + '</span>' + end + '</div>';
}
A.pickSw = function (id) { S.pickSel[id] = !S.pickSel[id]; };
A.pickAgain = function () { loadFound(true).then(R); };
A.pickSkip = function () { go('choose'); };
function addWhy(r) { return r.error === 'unsupported' ? t('cant.other_protocol') : errText(r); }
A.pickGo = function () {
  var ids = picked();
  S.busy.pick = true;
  api('PUT', '/api/vacs', {ids: ids}, {timeout: SIGN_WAIT}).then(function (r) {
    if (!r.ok) { S.busy.pick = false; if (r.status !== 401) toast(addWhy(r)); R(); return; }
    var n = r.data && r.data.added != null ? r.data.added : ids.length, why = r.data && r.data.error;
    return loadVacs().then(function () {
      S.busy.pick = false;
      // The bridge adds what it has room for and says why not all.
      if (why) {
        toast(t('addedSome', {added: tn('addedToast', n), why: addWhy({status: 200, error: why, data: r.data})}));
        S.toastUntil += 4000; // two sentences to read
        return S.scr === 'pick' ? loadFound() : null;
      }
      toast(tn('addedToast', n));
      if (S.scr !== 'pick') return null;
      if (S.info.mode === 'setup') go('choose'); else location.replace('#robots');
      return null;
    }).then(R);
  });
};

// ---- the account's page --------------------------------------------------------

ENTER.acct = function () {
  if (acctState() === 'none') { step('signin', true); return; }
  loadVacs().then(R);
};
V.acct = function () {
  var a = account(), old = a.state === 'expired';
  return head(t('acctT')) + (old ? alertBox('w', '', t('acctExpired')) : '') +
    '<div class="card m24"><div class="r"><span class="mg">' + ic('acct', 22) + '</span><span class="tx"><span class="t1 brk">' + esc(a.email || t('acctT')) + '</span><span class="t2' + (old ? ' warn' : '') + '">' +
    (old ? T('acctOld') : esc(facts([t('signedIn'), a.region ? te('region.', a.region) : '']))) + '</span></span></div></div>' +
    card((old ? '' : link(t('acctAdd'), 'nav', '#pick')) + link(t('acctAgain') + '…', 'nav', '#signin')) + card(link(t('acctOut') + '…', 'acctOutAsk', null, 'bd'));
};
A.acctOutAsk = function () {
  var p = plat();
  ask(t('acctOutTitle'), tn(p ? 'acctOutLead' : 'acctOutOff', (S.vacs || []).length, {app: p ? t('pa.' + p) : ''}), t('acctOutGo'), 'acctOutGo', true);
};
// The robots leave with their account.
A.acctOutGo = function () {
  S.busy.ask = true;
  api('DELETE', '/api/account', {forget: true}, {timeout: 30000}).then(function (r) {
    S.busy.ask = false;
    if (r.ok) {
      S.sheet = S.si = null;
      S.v['si-e'] = '';
      S.info.account = {state: 'none'};
      toast(t('acctOutDone'));
      loadVacs().then(refreshInfo);
      if (S.info.mode === 'setup') go('signin'); else if (S.scr === 'acct') up('#settings'); else if (S.scr === 'pick') location.replace('#signin');
    } else fail(r);
    R();
  });
};

// ---- choose, and the robot Matter shows ------------------------------------------

ENTER.choose = function () {
  putScreen('choose');
  S.busy.plat = false;
  S.plat = S.info.platform || null; // an image with one platform has it chosen from the start
  loadVacs().then(function () { S.mtVac = matterVac(); R(); });
};
V.choose = function () {
  var l = S.vacs || [], h = head(t('chooseTitle'), t('chooseLead')) + platRadio(S.plat, 'plat');
  // A row more, not a page more: it is part of the same question.
  if (S.plat === 'matter' && l.length > 1) h += hd(t('mtT')) + vacRadio(S.mtVac, 'mtPick') + '<p class="note">' + T('mtOthers') + '</p>';
  else if (S.plat === 'matter' && !l.length) h += '<p class="note">' + T('mtFirst') + '</p>';
  return h + '<div class="grow"></div>' + btn(S.busy.plat ? t('saving') : S.plat ? t('cont') : t('chooseOne'), 'platCont', {off: !S.plat || S.busy.plat, cls: 'mt'});
};
// The platforms of this image, and none of them. cur: the chosen one; act:
// called with another
function platRadio(cur, act) {
  return '<div class="radio" role="radiogroup" aria-label="' + T('platformsAria') + '">' + (S.info.platforms || []).concat('off').map(function (p) { return platOpt(p, p === cur, act); }).join('') + '</div>';
}
function platOpt(p, on, act) {
  var mt = p === 'matter', off = p === 'off';
  var good = function (x) { return '<span><b class="ok">✓</b>' + esc(x) + '</span>'; }, mind = function (x) { return '<span><b class="warn">!</b>' + esc(x) + '</span>'; };
  return '<button type="button" class="opt" role="radio" aria-checked="' + on + '" data-a="' + act + '" data-v="' + p + '">' +
    '<span class="tile">' + ic(off ? 'page' : mt ? 'matter' : 'home', 22) + '</span><span class="tx"><span class="t1">' + T(off ? 'optOff' : mt ? 'optMatter' : 'optHome') +
    '</span><span class="t2">' + T(off ? 'chooseOffSub' : mt ? 'chooseMtSub' : 'chooseHkSub') + '</span><span class="fx">' +
    (off ? good(t('chooseOff1')) + good(t('chooseOff2')) + mind(t('chooseOff3')) :
      mt ? good(t('chooseMt1')) + good(t('chooseMt3')) + mind(t('chooseMt2')) + mind(t('chooseMt4')) :
      good(t('chooseHk1')) + good(t('chooseHk2')) + good(t('chooseHk3')) + mind(t('chooseHk4'))) +
    '</span></span><span class="ring">' + (on ? ic('tick', 12) : '') + '</span></button>';
}
A.plat = function (p) { S.plat = p; };
A.mtPick = function (id) { S.mtVac = id; };
// One of the bridge's robots. cur: the chosen one; act: called with another
function vacRadio(cur, act) {
  return '<div class="card" role="radiogroup" aria-label="' + T('mtT') + '">' + (S.vacs || []).map(function (r) {
    var on = r.id === cur;
    return '<button type="button" class="r" role="radio" aria-checked="' + on + '" data-a="' + act + '" data-v="' + esc(r.id) + '"><span class="tile">' + ic('robot', 24) +
      '</span><span class="tx"><span class="t1"' + langAttr(r.name) + '>' + esc(r.name) + '</span><span class="t2">' + esc(r.product || r.model || '') + '</span></span><span class="ring">' + (on ? ic('tick', 14) : '') + '</span></button>';
  }).join('') + '</div>';
}
// The choice is only stored; the platform starts at pair.
A.platCont = function () {
  var p = S.plat, b = {platform: p}, next = p === 'off' ? 'done' : 'pair';
  if (p === 'matter' && S.mtVac) b.vac = S.mtVac;
  if (S.info.platform === p && (!b.vac || b.vac === S.info.matter_vac)) return go(next);
  S.busy.plat = true;
  api('PUT', '/api/platform', b).then(function (r) {
    S.busy.plat = false;
    if (!r.ok) fail(r);
    else {
      S.info.platform = p;
      S.info.matter_vac = b.vac || S.info.matter_vac;
      // 202: a platform was already running, so the bridge restarts into
      // this one, and setup goes on afterwards.
      if (r.status === 202) { putScreen(next); waitRestart(p === 'off' ? t('waitRestart') : t('waitPlat', {to: t('pn.' + p)})); } else go(next);
    }
    R();
  });
};

ENTER.matter = function () {
  if (S.info.platform !== 'matter') { location.replace('#settings'); return; }
  loadVacs().then(R);
};
V.matter = function () {
  var h = head(t('mtT'), t('mtL'));
  if (!S.vacs) return h + card(skel(t('loading'), 2), 'm24');
  if (!S.vacs.length) return h + '<p class="note">' + T('mtFirst') + '</p>';
  return h + vacRadio(matterVac(), 'mtAsk') + card('<div class="tips"><div>' + T('mtGets') + '</div><div>' + T('mtOthers') + '</div><div>' + T('mtAll') + '</div></div>');
};
A.mtAsk = function (id) {
  var n = vacName(id);
  if (id !== matterVac()) ask(t('mtSwitchT', {name: n}), t('mtSwitchL', {name: n}), t('mtSwitchGo'), 'mtGo', false, id);
};
A.mtGo = function (id) {
  var done = t('mtSwitched', {name: vacName(id)});
  S.busy.ask = true;
  api('PUT', '/api/platform', {platform: 'matter', vac: id}).then(function (r) {
    S.busy.ask = false;
    if (!r.ok) fail(r);
    else if (r.status === 202) { waitRestart(t('waitRestart'), '#matter'); S.wait.done = done; }
    else { S.sheet = null; toast(done); refreshInfo(); }
    R();
  });
};

// ---- pair (and the settings pages' Pairing Code) -------------------------------

// Setup's pair starts the chosen platform, once the robots are on the
// bridge; a stack that failed halfway only starts again after a restart.
ENTER.pair = ENTER.pairing = function () {
  S.pairing = S.pfail = null;
  if (!plat()) { if (S.scr === 'pair') go('choose'); else location.replace('#settings'); return; }
  if (!S.vacs) loadVacs().then(R);
  if (S.scr !== 'pair') return loadPairing();
  putScreen('pair');
  S.pstart = 1;
  api('POST', '/api/platform/start', undefined, {timeout: 60000}).then(function (r) {
    S.pstart = 0;
    // No answer: the stack may still be starting, which pairing shows.
    if (r.ok || r.error === 'no_platform' || !r.status) loadPairing(); else S.pfail = r;
    R();
  });
};
function loadPairing() {
  return api('GET', '/api/pairing').then(function (r) {
    if (r.ok) {
      S.pairing = r.data;
      // During setup, a controller pairing moves on by itself, after the
      // "paired" line had a moment on screen.
      if (S.scr === 'pair' && r.data.paired && !S.pairNext) {
        S.pairNext = setTimeout(function () { S.pairNext = 0; if (S.scr === 'pair') go('done'); }, 1800);
      }
    }
    else if (r.error === 'no_platform') { if (S.scr === 'pair') go('choose'); }
    else if (r.status && r.error !== 'not_ready') fail(r);
  });
}
// not_ready: the platform stack is still starting; ask again soon.
function pairEvery() { return S.pstart || S.pfail ? 0 : S.pairing ? 5000 : 1500; }
POLL.pair = POLL.pairing = [pairEvery, pairEvery, loadPairing];

// QR module matrix: base64, row by row, one bit per module, MSB first,
// rows padded to whole bytes.
function qrBit(q) {
  var bin = '';
  try { bin = atob(q.modules); } catch (e) { /* bad matrix: draws blank */ }
  var rb = Math.ceil(q.size / 8);
  return function (x, y) { return (bin.charCodeAt(y * rb + (x >> 3)) >> (7 - (x & 7))) & 1; };
}
function qrSvg(q) {
  var n = q.size, bit = qrBit(q), d = '', w = n + 8;
  for (var y = 0; y < n; y++) {
    for (var x = 0; x < n;) {
      if (!bit(x, y)) { x++; continue; }
      var s = x;
      while (x < n && bit(x, y)) x++;
      d += 'M' + s + ' ' + y + 'h' + (x - s) + 'v1h' + (s - x) + 'z';
    }
  }
  return '<svg class="qr" viewBox="-4 -4 ' + w + ' ' + w + '" role="img" aria-label="' + T('qrAria') + '" shape-rendering="crispEdges">' +
    '<rect x="-4" y="-4" width="' + w + '" height="' + w + '" fill="#fff"/><path d="' + d + '" fill="#000"/></svg>';
}

V.pair = V.pairing = function () {
  var p = S.pairing, setup = S.scr === 'pair', f = S.pfail, pl = S.info.platform;
  // The title comes first, so focus lands on it while the code loads.
  if (!p) {
    return head(t(!setup ? 'pairCode' : pl === 'matter' ? 'pairTitleMt' : 'pairTitleHk')) + (f ?
      alertBox('', '', f.error === 'platform_failed' ? t('platFail', {p: t('pn.' + pl)}) : errText(f)) + btn(t('restartGo'), 'restartGo', {cls: 'mt', off: S.busy.ask}) :
      '<div class="card mid sk" role="status" aria-label="' + T('loading') + '"><i></i><i></i></div>');
  }
  var hk = p.platform !== 'matter', name = homeName();
  var h = head(t(!setup ? 'pairCode' : hk ? 'pairTitleHk' : 'pairTitleMt'), setup ? '' : t('pairLead'));
  if (p.paired) h += okBox(tn(hk ? 'pairedHk' : 'pairedMt', p.controllers || 0));
  h += '<div class="card mid"><span class="note">' + T(hk ? 'codeHk' : 'codeMt') + '</span><span class="code" translate="no">' + esc(p.code) +
    '</span><button type="button" class="tl" data-a="copyCode">' + copyLabel('code', T('copyCode')) + '</button></div>';
  if (hk && p.setup_uri && isIOS()) {
    h += '<a class="b mt" href="' + esc(p.setup_uri) + '">' + ic('home', 22) + T('openHome') + '</a><p class="note ctr">' + T('openHomeNote') + '</p>';
  }
  h += steps(tl(hk ? 'stepsHk' : 'stepsMt', {name: name}));
  if (p.qr && p.qr.size) {
    h += '<div class="card mid">' + qrSvg(p.qr) + '<button type="button" class="tl" data-a="saveQr">' + T('saveQR') + '</button>' +
      (p.factory ? '<span class="note">' + T('qrPrinted') + '</span>' : '') + '</div>';
  }
  if (setup) h += '<div class="grow"></div>' + btn(t('addedIt'), 'added', {cls: 'mt'}) + btn(t('pairLater'), 'pairLater', {cls: 'b3'});
  else if (p.paired) h += pairingRows(p) + card(link(t('unpairBtn'), 'unpairAsk', null, 'bd'));
  return h;
};
// Matter lists its pairings, one per fabric, each removable on its own.
// HomeKit lists none.
function vidName(v) { return ('vid.' + v) in BASE ? t('vid.' + v) : t('vidOther', {id: ('000' + Number(v).toString(16).toUpperCase()).slice(-4)}); }
function pairingRows(p) {
  var list = p.pairings || [], apple2 = false, h = '';
  list.forEach(function (f) {
    var app = vidName(f.vendor_id);
    apple2 = apple2 || f.vendor_id === 4996;
    h += '<div class="r"><span class="tx"><span class="t1">' + esc(app) + '</span>' +
      (f.label && f.label !== app ? '<span class="t2">' + esc(f.label) + '</span>' : '') + '</span>' +
      '<button type="button" class="tl bd" data-a="unpairOneAsk" data-v="' + f.id + '">' + T('remove') + '</button></div>';
  });
  return h ? hd(t('pairingsHd')) + card(h) + (apple2 ? '<p class="note">' + T('pairingsApple') + '</p>' : '') : '';
}
A.unpairOneAsk = function (id) {
  var f = (S.pairing.pairings || []).filter(function (x) { return String(x.id) === String(id); })[0];
  if (!f) return;
  var app = vidName(f.vendor_id);
  ask(t('unpairOneTitle', {app: app}), t('unpairOneLead', {app: app, name: homeName()}), t('remove'), 'unpairOneGo', true, f.id);
};
A.unpairOneGo = function (id) {
  S.busy.ask = true;
  api('DELETE', '/api/pairing/' + id).then(function (r) {
    S.busy.ask = false;
    if (r.ok) { S.sheet = null; toast(t('unpaired1')); loadPairing().then(R); } else fail(r);
    R();
  });
};
// Remove every pairing from the bridge's side, for a home app that lost the bridge but left its pairing behind.
A.unpairAsk = function () {
  var hk = S.pairing.platform !== 'matter';
  var lead = t('unpairLead', {app: t('pa.' + S.pairing.platform), name: homeName()});
  ask(t('unpairTitle'), hk ? say(lead, t('unpairRestart')) : lead,
    t('unpairGo'), 'unpairGo', true);
};
A.unpairGo = function () {
  S.busy.ask = true;
  api('DELETE', '/api/pairing').then(function (r) {
    S.busy.ask = false;
    if (!r.ok) fail(r);
    else if (r.data.restart) waitRestart(t('waitRestart'), '#pairing');
    else { S.sheet = null; toast(t('unpaired')); loadPairing().then(R); }
    R();
  });
};
A.copyCode = function () { if (S.pairing) copyText(S.pairing.code, 'code'); };
A.saveQr = function () {
  var p = S.pairing, q = p.qr, n = q.size, sc = 10, w = (n + 8) * sc, bit = qrBit(q);
  var cv = document.createElement('canvas');
  cv.width = w;
  cv.height = w + 50;
  var g = cv.getContext('2d');
  g.fillStyle = '#fff';
  g.fillRect(0, 0, w, w + 50);
  g.fillStyle = '#000';
  for (var y = 0; y < n; y++) for (var x = 0; x < n; x++) if (bit(x, y)) g.fillRect((x + 4) * sc, (y + 4) * sc, sc, sc);
  g.font = 'bold 28px ui-monospace, Menlo, Consolas, monospace';
  g.textAlign = 'center';
  g.fillText(p.code, w / 2, w + 16);
  var file = 'chiribridge32-' + String(S.info.bridge_id || '').toLowerCase() + '-' + p.platform + '.png';
  if (cv.toBlob) cv.toBlob(function (b) { saveBlob(b, file); });
};
A.added = function () { S.later = false; go('done'); };
A.pairLater = function () { S.later = true; go('done'); };

// ---- done ------------------------------------------------------------------

// Reaching done ends setup: the settings pages take over, and the hotspot
// turns off five minutes later. The bridge also ends it by itself once a
// controller pairs.
ENTER.done = function () {
  putScreen('done');
  loadVacs().then(R);
  finishSetup().then(refreshInfo);
};
V.done = function () {
  var i = S.info, p = plat(), l = S.vacs || [];
  // "Pair Later" leads here before any controller paired.
  var later = p && S.later && !(S.pairing && S.pairing.paired), app = {app: t(p === 'matter' ? 'appMt' : 'appHk')};
  // Matter shows one robot, however many there are.
  var h = '<div class="hero okc">' + ic('check', 40) + '</div><h1 class="big">' + T('doneTitle') + '</h1><p class="lead">' +
    (later ? T('doneLater', app) : Tn(p ? 'done' : 'doneOff', p === 'matter' ? Math.min(1, l.length) : l.length, app)) + '</p>';
  h += '<div class="card m24">' + row(t('sumWifi'), i.wifi_ssid) + row(t('tab.robots'), l.length ? list(l.map(function (r) { return r.name; })) : t('none')) +
    row(t('sumPlat'), p ? t('pn.' + p) : t('platOff')) +
    '<div class="r"><span class="k">' + T('sumPage') + '</span><span class="v">' + esc(i.hostname || '') + '<br>' + esc(i.ip || '') + '</span></div>' +
    row(t('sumHotspot'), t('hotspotOff')) + '</div>';
  h += '<p class="note">' + T('mgmtNote', {host: i.hostname || '', ip: i.ip || ''}) + '</p><p class="note">' + T('haNote') + '</p><div class="grow"></div>';
  return h + btn(t('openRobots'), 'openRobots', {cls: 'mt', off: S.busy.fin});
};
function finishSetup() {
  if (S.info.mode !== 'setup') return Promise.resolve(true);
  S.busy.fin = true;
  return api('POST', '/api/setup/finish').then(function (r) {
    S.busy.fin = false;
    R();
    if (r.ok || r.error === 'setup_finished') { S.info.mode = 'normal'; return true; }
    fail(r);
    return false;
  });
}
A.openRobots = function () {
  finishSetup().then(function (ok) { if (ok) { location.hash = '#robots'; boot(); } });
};
