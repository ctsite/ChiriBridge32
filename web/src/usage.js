// SPDX-License-Identifier: GPL-3.0-or-later
//
// Usage statistics (docs/usage-statistics.md): the question on the first
// visit, the sheet behind it with what a report holds, the card that keeps
// the question and the switch on Bridge information. The bridge sends the
// reports; this page only asks it.

// The choice, when this page may show anything about it: an image with the
// feature, after setup, from the home network.
function usInfo() {
  var i = S.info, u = i.usage;
  return u && u.ready !== false && i.mode === 'normal' && i.via === 'home' ? u : null;
}

var SITE = 'https://chiribridge32.ctsite.cc/';

// Where the question may open by itself: on the list of robots, in Settings,
// or on a robot's first page, which is where a home with one robot begins.
// Never in the middle of signing in, over a robot's video or its remote
// control, nor while it needs somebody.
function usHere() {
  var r = S.scr === 'robot' && !S.sub ? vac(S.arg) : null;
  return r ? grp(r) !== 'error' : S.scr === 'robots' || S.scr === 'settings' || S.scr === 'info';
}
// Asks once, on the first visit, and once more when a report comes to tell
// more than it did, whatever the answer was: then the bridge has no answer
// again. Right after a start, such as the one that ends an update, the bridge
// is still finding out whose version it runs, so the page looks again a few
// times.
var usTries = 0, usTimer = 0;
function usAuto() {
  var u = S.info.usage;
  if (u && u.ready === false && !usTimer && usTries < 6) {
    usTries++;
    usTimer = setTimeout(function () {
      api('GET', '/api/info', undefined, {quiet: 1}).then(function (r) {
        usTimer = 0;
        if (r.ok) S.info.usage = r.data.usage;
        usAuto();
        R();
      });
    }, 10000);
  }
  u = usInfo();
  // Never over something the person opened, nor during an update.
  if (!u || u.share !== null || u.seen || S.sheet || S.wait || S.menu || !usHere() || fwBusy()) return;
  A.usAsk();
  u.seen = true;
  api('PUT', '/api/usage', {seen: true}, {quiet: 1});
  R();
}

function usPrivacy() {
  var u = SITE + ((LANGS[S.lang] || {}).site || '') + 'privacy/#statistics';
  return '<a class="r lnk" href="' + u + '" target="_blank" rel="noopener"><span class="tx">' + T('usPriv') + '</span></a>';
}

// The question says in a few lines what the statistics are for and what
// nobody should learn only after agreeing. It needs nothing from the bridge,
// so it can be answered at once; the numbers are behind Details.
A.usAsk = function () { S.sheet = usHold({k: 'usAsk'}); };
SHEETS.usAsk = function (sh) {
  var off = S.busy.us;
  return sheetHead(t('usTitle'), t('usLead')) + usTips(tl('usPoints')) +
    card('<button type="button" class="r" id="us-more" data-a="usWhat"><span class="tx">' + T('usMore') + '</span>' + CHEV + '</button>') +
    errLine(sh.err) +
    '<div class="row2 sbar">' + btn(t('usNo'), 'usNo', {cls: 'b2', off: off}) + btn(t('usYes'), 'usYes', {off: off}) + '</div>';
};
function usTips(l) {
  return '<div class="tips">' + l.map(function (x) { return '<div>' + esc(x) + '</div>'; }).join('') + '</div>';
}
// The answers come up where something else was just tapped, such as Back: the
// second tap of a double tap is no answer.
function usHold(sh) {
  sh.hold = Date.now() + 400;
  return sh;
}
// Only these two answer. Closing the sheet leaves the question open: nothing
// is sent, and a card keeps it.
function usAnswer(on) {
  var sh = S.sheet;
  if (Date.now() < sh.hold) return;
  sh.err = null;
  usPut(on).then(function (r) {
    if (r.ok) {
      if (S.sheet === sh) S.sheet = null;
      toast(t(on ? 'usOnToast' : 'usOffToast'));
    } else sh.err = errText(r);
    R();
  });
}
A.usYes = function () { usAnswer(true); };
A.usNo = function () { usAnswer(false); };
function usPut(on) {
  S.busy.us = true;
  return api('PUT', '/api/usage', {share: on}).then(function (r) {
    S.busy.us = false;
    if (r.ok) S.info.usage = {share: on, seen: true};
    return r;
  });
}

// On the first screen, while the question has no answer: the list of robots,
// or with a single robot, whose page has other work, Settings.
function usCard() {
  var u = usInfo();
  if (!u || u.share !== null || !u.seen) return '';
  return card('<div class="r wr"><span class="tile">' + ic('info', 24) + '</span><span class="tx"><span class="t1">' + T('usTitle') + '</span><span class="t2">' +
    T('usCardSub') + '</span></span><button type="button" class="pill" data-a="usAsk">' + T('usChoose') + '</button></div>', 'm16');
}

// On Bridge information: at once, like every switch outside a form. Without
// an answer it opens the question, which says what a yes is to.
function usSettings() {
  var u = usInfo();
  if (!u) return '';
  return hd(t('usHd')) + card(swRow(t('usSw'), t(u.share ? 'usOn' : 'usOff'), u.share === true, 'usSw', null, S.busy.us) + link(t('usWhat'), 'usWhat'));
}
A.usSw = function () {
  var u = S.info.usage, was = u.share;
  if (u.share === null) return A.usAsk();
  u.share = !was;
  usPut(u.share).then(function (r) {
    if (!r.ok) { u.share = was; fail(r); }
    R();
  });
};

// What a report holds, from the question and from Bridge information: this
// bridge's numbers, where they go, and the report as the bridge would send it
// now. Read each time, so going back and in again tries once more.
A.usWhat = function () {
  var from = S.sheet, sh = S.sheet = {k: 'usWhat', back: from};
  api('GET', '/api/usage').then(function (r) {
    if (r.ok) sh.d = r.data; else sh.err = errText(r);
    R();
  });
};
A.usBack = function () {
  S.sheet = usHold(S.sheet.back);
  S.focusId = 'us-more';
};
function usRows(d) {
  var r = d.report;
  // Counted from the yes on.
  function count(n) { return d.share ? n : t('usRstNow'); }
  return row(t('robotsTitle'), r.robots) +
    (r.models.length ? row(t('usModels'), list(r.models.map(function (m) { return (m.model || t('usNoModel')) + (m.robots > 1 ? ' ×' + m.robots : ''); }))) : '') +
    row(t('usFw'), list([r.firmware, S.info.chip])) + row(t('bk.plat'), t({none: 'platNone', off: 'platOff'}[r.platform] || 'pn.' + r.platform)) +
    row(t('tab.mqtt'), t(r.mqtt ? 'onV' : 'offV')) + row(t('bk.up'), t('u.h', {n: r.uptime_h})) +
    row(t('usRst'), count(Object.keys(r.restarts).reduce(function (n, k) { return n + r.restarts[k]; }, 0))) +
    row(t('usCrash'), count(r.restarts.crash + r.restarts.watchdog)) + row(t('usId'), r.id || t('usIdNone'));
}
SHEETS.usWhat = function (sh) {
  var d = sh.d, r = d && d.report;
  return sheetHead(t('usWhat'), t('usWhatLead')) +
    (sh.err ? errLine(sh.err) : hd(t('usSends')) + card(d ? usRows(d) : skel(t('loading'), 3), 't0')) +
    usTips([t('usTipVia'), t('usTipIp'), t('usTipId')]) +
    (d ? hd(t('usRaw')) + '<textarea class="in" readonly id="us-rep" aria-label="' + T('usRaw') + '">' +
      esc(JSON.stringify(r, function (k, v) { return k === 'id' && v === null ? t('usIdNone') : v; }, 1)) + '</textarea>' +
      (r.crash_at ? '<p class="note">' + T('usTipAt') + '</p>' : '') : '') +
    card((d ? row(t('usLast'), d.last_sent ? when(d.last_sent) : t('usNotYet')) : '') + usPrivacy()) +
    '<div class="row2 sbar">' + (sh.back ? btn(t('back'), 'usBack', {cls: 'b2'}) : btn(t('closeBtn'), 'close', {cls: 'b2'})) + '</div>';
};
