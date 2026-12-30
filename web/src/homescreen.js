// SPDX-License-Identifier: GPL-3.0-or-later
//
// Adding the page to a phone's home screen: which phones and browsers get
// the mark beside the language, and the steps in the words of each. A page
// can't add itself: over plain http no browser offers it a way to ask.

// Where the page is open: 'ios' (iPadOS too), 'android', or '' where there
// is nothing to add: a computer, the page started from the home screen, the
// browsers inside other apps, a frame of another site, and the website's
// demo, which leaves the icon's name out of its head.
function hsKind() {
  var n = navigator, ua = n.userAgent || '', mm = window.matchMedia;
  if (window.top !== window || n.standalone || (mm && mm('(display-mode: standalone)').matches) || !document.querySelector('.hsn')) return '';
  if (/\bLine\/|FBA[NV]|Instagram|MicroMessenger|GSA\/|; wv\)/.test(ua)) return '';
  if (isIOS()) return /Safari\//.test(ua) ? 'ios' : '';
  // A tablet's Chrome asks for desktop pages and says only Linux.
  return /Android/.test(ua) || (/Linux/.test(ua) && n.maxTouchPoints > 1 && mm && mm('(hover: none)').matches) ? 'android' : '';
}
// On the first tab's first level alone, so that the icon opens there: a
// phone keeps the address as it is when the page is added. With one robot,
// that is the robot's page.
function hsBtn(s) {
  return (s === 'robots' || s === 'robot' && !backTo()) && S.info.mode === 'normal' && S.info.via === 'home' && hsKind() ?
    '<button type="button" class="ib" id="hsbtn" data-a="hs" aria-haspopup="dialog" aria-label="' + T('hsTitle') + '">' + ic('phone', 22) + '</button>' : '';
}
// The bridge's name on the network when the page is open at its IP address,
// which the router may change.
function hsHost() {
  var h = String(S.info.hostname || '').toLowerCase();
  return h && h !== location.hostname ? h : '';
}
// The steps, as string keys and the browser's own mark for its menu.
function hsSteps() {
  var ua = navigator.userAgent || '', v = +(/Version\/(\d+)/.exec(ua) || [])[1], chrome = /Chrome\//.test(ua) && !/SamsungBrowser|EdgA|OPR\//.test(ua);
  if (hsKind() === 'android') return chrome ? [['hsAnd1', 'dots'], ['hsAnd2']] : [['hsAny1'], ['hsAny2']];
  // Safari on an iPhone keeps Share in a menu since version 26: three dots
  // at first, lines beside the address since 27.
  return [/iPhone|iPod/.test(ua) && v >= 26 ? ['hsMenu', v > 26 ? 'lines' : 'more'] : ['hsShare'], ['hsAdd'], ['hsOk']];
}
SHEETS.hs = function (sh) {
  var ios = hsKind() === 'ios', host = hsHost();
  return sheetHead(t('hsTitle'), t(ios ? 'hsLead' : 'hsLeadTab')) +
    (host ? card('<div class="r"><span class="tx t2">' + T('hsIp', {ip: location.hostname}) + '</span></div>' +
      '<button type="button" class="r lnk" id="hsuse" data-a="hsUse"' + dis(sh.busy) + '><span class="tx">' +
      (sh.busy ? T('hsBusy') : T('hsUse', {host: host})) + '</span></button>') + errLine(sh.err) : '') +
    '<ol class="steps">' + hsSteps().map(function (s, i) {
      // {share}, {add} and {menu}, the last as this browser draws it, with
      // the comma or full stop after it: Safari would begin a line with that.
      var mark = function (m, n, stop) { return '<span class="gl">' + ic(n === 'menu' ? s[1] : n, 20) + stop + '</span>'; };
      return '<li><span class="num">' + (i + 1) + '</span><span>' + T(s[0]).replace(/\{(\w+)\}([,.\u3002\uFF0C]?)/g, mark) + '</span></li>';
    }).join('') + '</ol><div class="row2 sbar">' + btn(t('closeBtn'), 'close', {cls: 'b2'}) + '</div>';
};
A.hs = function () { S.sheet = {k: 'hs'}; };
// Moves to the address that stays, if this phone finds it, and goes on
// with the steps there.
A.hsUse = function () {
  var sh = S.sheet, host = hsHost();
  sh.busy = true;
  sh.err = null;
  reach('http://' + host).then(function (d) {
    sh.busy = false;
    // Not once the sheet was closed.
    if (S.sheet !== sh) return;
    if (d) location.href = 'http://' + host + '/#robots/add';
    else sh.err = t('hsNoHost', {host: host});
    R();
  });
};
