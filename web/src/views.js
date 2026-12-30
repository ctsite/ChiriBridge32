// SPDX-License-Identifier: GPL-3.0-or-later
//
// Shared view pieces: icons, rows, buttons, the header, the tab bar, sheets
// and the language menu. Helpers that take text escape it themselves;
// helpers that take html say so.

// [viewBox size, stroke width, inner SVG]
var ICONS = {
  back: [20, 2.4, '<path d="M13 3 6 10l7 7"/>'],
  globe: [20, 1.6, '<circle cx="10" cy="10" r="8"/><path d="M2 10h16M10 2c2.4 2.4 2.4 13.6 0 16M10 2c-2.4 2.4-2.4 13.6 0 16"/>'],
  chev: [14, 2, '<path d="m5 1.5 5 5.5-5 5.5"/>'],
  tick: [16, 2.2, '<path d="m3 8.5 3.2 3.2L13 4.8"/>'],
  check: [40, 4, '<path d="m10 21 7 7 14-15"/>'],
  bang: [36, 3.4, '<path d="M18 9v11M18 26.5h.01"/>'],
  copy: [24, 2, '<rect x="8.5" y="8.5" width="12" height="12" rx="2.5"/><path d="M15.5 5V4a1.5 1.5 0 0 0-1.5-1.5H5A1.5 1.5 0 0 0 3.5 4v9A1.5 1.5 0 0 0 5 14.5"/>'],
  eye: [22, 1.8, '<path d="M1 11s3.6-6.5 10-6.5S21 11 21 11s-3.6 6.5-10 6.5S1 11 1 11Z"/><circle cx="11" cy="11" r="3"/>'],
  eyeOff: [22, 1.8, '<path d="M1 11s3.6-6.5 10-6.5S21 11 21 11s-3.6 6.5-10 6.5S1 11 1 11Z"/><circle cx="11" cy="11" r="3"/><path d="M3 19 19 3"/>'],
  plus: [24, 2.2, '<path d="M12 5v14M5 12h14"/>'],
  minus: [24, 2.2, '<path d="M5 12h14"/>'],
  x: [24, 2.2, '<path d="m6.5 6.5 11 11M17.5 6.5l-11 11"/>'],
  lock: [24, 2, '<rect x="4.5" y="10.5" width="15" height="10" rx="2.5"/><path d="M8 10.5V7.5a4 4 0 0 1 8 0v3"/>'],
  home: [24, 2.2, '<path d="M3 10.5 12 3l9 7.5V20a1 1 0 0 1-1 1h-5v-6h-6v6H4a1 1 0 0 1-1-1Z"/>'],
  page: [24, 2.2, '<rect x="3" y="4" width="18" height="16" rx="3"/><path d="M3 9.5h18M6.5 6.8h.01"/>'],
  matter: [24, 2.2, '<circle cx="12" cy="5" r="2.5"/><circle cx="5" cy="18" r="2.5"/><circle cx="19" cy="18" r="2.5"/><path d="M10.8 7.2 6.2 15.8M13.2 7.2l4.6 8.6M7.5 18h9"/>'],
  mqtt: [24, 2, '<path d="M4 18a14 14 0 0 1 14-14M4 12a8 8 0 0 1 8-8M4 6a2 2 0 0 1 2-2M20 6a14 14 0 0 1-14 14M20 12a8 8 0 0 1-8 8M20 18a2 2 0 0 1-2 2"/>'],
  set: [24, 2, '<path d="M4 7h9M17 7h3M4 17h3M11 17h9"/><circle cx="15" cy="7" r="2.2"/><circle cx="9" cy="17" r="2.2"/>'],
  logs: [24, 2, '<path d="M8 6h12M8 12h12M8 18h12M4 6h.01M4 12h.01M4 18h.01"/>'],
  wifi: [24, 2.2, '<path d="M4 9.5a12 12 0 0 1 16 0M7 13a7.5 7.5 0 0 1 10 0M10 16.4a3 3 0 0 1 4 0M12 19.6h.01"/>'],
  fw: [24, 2, '<path d="M12 4v11M7.5 10.5 12 15l4.5-4.5M4 16v2.5A1.5 1.5 0 0 0 5.5 20h13a1.5 1.5 0 0 0 1.5-1.5V16"/>'],
  restart: [24, 2, '<path d="M20 12a8 8 0 1 1-2.3-5.7M20 4v4h-4"/>'],
  info: [24, 2, '<circle cx="12" cy="12" r="9"/><path d="M12 11v5.5M12 7.5h.01"/>'],
  warn: [24, 2, '<path d="M12 4 2.8 19.5h18.4Z"/><path d="M12 10v4.5M12 17.3h.01"/>'],
  // The robot from above: the body, the laser turret, the button.
  robot: [24, 2, '<circle cx="12" cy="12" r="9"/><circle cx="12" cy="10" r="2.8"/><path d="M12 16.6h.01"/>'],
  // The mark: the robot at the end of the back-and-forth path it has swept.
  hero: [48, 2.6, '<path class="trl" d="M9 40h25a4.5 4.5 0 0 0 0-9H15.5a6 6 0 0 1 0-12h5"/><circle cx="31" cy="17" r="10.5"/><circle cx="31" cy="15" r="3.2"/>'],
  bot: [48, 3, '<path class="trl" d="M9 40h25a4.5 4.5 0 0 0 0-9H15.5a6 6 0 0 1 0-12h5"/><circle cx="31" cy="17" r="10.5"/><circle cx="31" cy="15" r="3.2"/>'],
  dock: [24, 2, '<path d="M6.5 21V7.5a3 3 0 0 1 3-3h5a3 3 0 0 1 3 3V21"/><path d="M4 21h16M9.5 21v-3a2.5 2.5 0 0 1 5 0v3M10 9h4"/>'],
  pause: [24, 2.4, '<path d="M8.5 5.5v13M15.5 5.5v13"/>'],
  stop: [24, 2, '<rect x="6.5" y="6.5" width="11" height="11" rx="2.2"/>'],
  bolt: [24, 2, '<path d="M13 3 5.5 13.5H12l-1 7.5 7.5-10.5H12Z"/>'],
  spot: [24, 2, '<circle cx="12" cy="12" r="3.2"/><circle cx="12" cy="12" r="8.5" stroke-dasharray="3.4 3.3"/>'],
  pin: [24, 2, '<path d="M12 21s6.5-6 6.5-11a6.5 6.5 0 0 0-13 0c0 5 6.5 11 6.5 11Z"/><circle cx="12" cy="10" r="2.3"/>'],
  rooms: [24, 2, '<rect x="3.5" y="4" width="17" height="16" rx="2.5"/><path d="M12 4v6M3.5 13h6M12 14v6M15.5 13h5"/>'],
  zone: [24, 2, '<path d="M4 8V6a2 2 0 0 1 2-2h2M16 4h2a2 2 0 0 1 2 2v2M20 16v2a2 2 0 0 1-2 2h-2M8 20H6a2 2 0 0 1-2-2v-2M10 12h4M12 10v4"/>'],
  rot: [24, 2, '<path d="M4.5 11.5a7 7 0 0 1 7-7H15"/><path d="m12.5 1.5 3 3-3 3"/><rect x="8.5" y="11" width="11" height="9.5" rx="2"/>'],
  fit: [24, 2, '<path d="M4 9V6a2 2 0 0 1 2-2h3M15 4h3a2 2 0 0 1 2 2v3M20 15v3a2 2 0 0 1-2 2h-3M9 20H6a2 2 0 0 1-2-2v-3"/><rect x="9" y="9" width="6" height="6" rx="1.2"/>'],
  floors: [24, 2, '<path d="m12 3.5 8.5 4.5-8.5 4.5L3.5 8Z"/><path d="m3.5 12 8.5 4.5 8.5-4.5M3.5 16l8.5 4.5 8.5-4.5"/>'],
  cam: [24, 2, '<rect x="3" y="6.5" width="12.5" height="11" rx="2.5"/><path d="m15.5 10.5 5-3v9l-5-3"/>'],
  vol: [24, 2, '<path d="M4 9.5v5h3.5l4.5 4v-13l-4.5 4Z"/><path d="M15.5 9a4.2 4.2 0 0 1 0 6M18 6.5a8 8 0 0 1 0 11"/>'],
  mute: [24, 2, '<path d="M4 9.5v5h3.5l4.5 4v-13l-4.5 4Z"/><path d="m16 9.5 5 5M21 9.5l-5 5"/>'],
  full: [24, 2, '<path d="M4 9V4h5M15 4h5v5M20 15v5h-5M9 20H4v-5"/>'],
  unfull: [24, 2, '<path d="M9 4v5H4M20 9h-5V4M15 20v-5h5M4 15h5v5"/>'],
  up: [24, 2.4, '<path d="M12 19V5M6 11l6-6 6 6"/>'],
  down: [24, 2.4, '<path d="M12 5v14M6 13l6 6 6-6"/>'],
  left: [24, 2.4, '<path d="M19 17v-4a5 5 0 0 0-5-5H5"/><path d="m9 4-4 4 4 4"/>'],
  right: [24, 2.4, '<path d="M5 17v-4a5 5 0 0 1 5-5h9"/><path d="m15 4 4 4-4 4"/>'],
  fan: [24, 2, '<circle cx="12" cy="12" r="2"/><path d="M12 10c0-4 1-7 4-7s3 4-2 7M14 12c4 0 7 1 7 4s-4 3-7-2M12 14c0 4-1 7-4 7s-3-4 2-7M10 12c-4 0-7-1-7-4s4-3 7 2"/>'],
  drop: [24, 2, '<path d="M12 3s6 6.5 6 11a6 6 0 0 1-12 0c0-4.5 6-11 6-11Z"/>'],
  route: [24, 2, '<path d="M5 6h11a3 3 0 0 1 0 6H8a3 3 0 0 0 0 6h11"/>'],
  sched: [24, 2, '<rect x="3.5" y="5" width="17" height="15.5" rx="2.5"/><path d="M3.5 10h17M8 3v4M16 3v4"/>'],
  hist: [24, 2, '<circle cx="12" cy="12" r="9"/><path d="M12 7v5l3.5 2"/>'],
  brush: [24, 2, '<rect x="3" y="8.5" width="18" height="7" rx="3.5"/><path d="m8 8.5 3 7M13 8.5l3 7"/>'],
  side: [24, 2, '<circle cx="12" cy="12" r="2.2"/><path d="M12 9.8V3.5M13.9 13.1l5.5 3.2M10.1 13.1l-5.5 3.2"/>'],
  filter: [24, 2, '<rect x="4" y="5" width="16" height="14" rx="2.5"/><path d="M8 5v14M12 5v14M16 5v14"/>'],
  sensor: [24, 2, '<circle cx="12" cy="15" r="2.5"/><path d="M6.5 13a6 6 0 0 1 11 0M3.5 10.5a9.5 9.5 0 0 1 17 0"/>'],
  mop: [24, 2, '<path d="M12 3v9.5M6.5 12.5h11l1.5 8h-14Z"/><path d="M10 16.5v4M14 16.5v4"/>'],
  bag: [24, 2, '<path d="M7 8h10l1.5 11a1.5 1.5 0 0 1-1.5 1.7H7A1.5 1.5 0 0 1 5.5 19Z"/><path d="M9.5 8V6.5a2.5 2.5 0 0 1 5 0V8"/>'],
  star: [24, 2, '<path d="m12 3.5 2.4 5.3 5.8.6-4.3 3.9 1.2 5.7L12 16.1 6.9 19l1.2-5.7-4.3-3.9 5.8-.6Z"/>'],
  joy: [24, 2, '<circle cx="12" cy="12" r="9"/><path d="M12 6.5v2M12 15.5v2M6.5 12h2M15.5 12h2"/><circle cx="12" cy="12" r="1.4"/>'],
  term: [24, 2, '<rect x="3" y="4.5" width="18" height="15" rx="2.5"/><path d="m7.5 10 3 2.5-3 2.5M13 15h3.5"/>'],
  acct: [24, 2, '<circle cx="12" cy="8" r="4"/><path d="M4.5 20.5a7.5 7.5 0 0 1 15 0"/>'],
  cloud: [24, 2, '<path d="M7 18h10a4 4 0 0 0 .6-8A6 6 0 0 0 6 11.3 3.4 3.4 0 0 0 7 18Z"/>'],
  play: [24, 2, '<path d="M8 5.5v13l10.5-6.5Z"/>'],
  bell: [24, 2, '<path d="M6 16.5V11a6 6 0 0 1 12 0v5.5l1.5 2h-15Z"/><path d="M10 21.3h4"/>'],
  tank: [24, 2, '<path d="M7 4h10v15a2 2 0 0 1-2 2H9a2 2 0 0 1-2-2Z"/><path d="M7 11c1.7-1.2 3.3 1.2 5 0s3.3 1.2 5 0"/>'],
  trash: [24, 2, '<path d="M4.5 7h15M9.5 7V5a1 1 0 0 1 1-1h3a1 1 0 0 1 1 1v2M6.5 7l.8 12a1.5 1.5 0 0 0 1.5 1.4h6.4a1.5 1.5 0 0 0 1.5-1.4l.8-12"/>'],
  lan: [24, 2, '<rect x="9" y="3.5" width="6" height="5" rx="1.2"/><rect x="3" y="15.5" width="6" height="5" rx="1.2"/><rect x="15" y="15.5" width="6" height="5" rx="1.2"/><path d="M12 8.5V12M6 15.5V12h12v3.5"/>'],
  mail: [24, 2, '<rect x="3" y="5" width="18" height="14" rx="2.5"/><path d="m4 7.5 8 6 8-6"/>'],
  bak: [24, 2, '<path d="M12 15V4M7.5 8.5 12 4l4.5 4.5M4 16v2.5A1.5 1.5 0 0 0 5.5 20h13a1.5 1.5 0 0 0 1.5-1.5V16"/>'],
  // Adding the page to a home screen, and what the browsers' own marks
  // look like: Share, the entry to tap and the menus.
  phone: [24, 2, '<rect x="6" y="2.5" width="12" height="19" rx="3"/><path d="M12 8.5v6M9 11.5h6"/>'],
  share: [24, 2, '<path d="M8.5 9.5H7A1.5 1.5 0 0 0 5.5 11v8A1.5 1.5 0 0 0 7 20.5h10a1.5 1.5 0 0 0 1.5-1.5v-8A1.5 1.5 0 0 0 17 9.5h-1.5M12 14.5V3M8.5 6.5 12 3l3.5 3.5"/>'],
  add: [24, 2, '<rect x="4" y="4" width="16" height="16" rx="4"/><path d="M12 8.5v7M8.5 12h7"/>'],
  lines: [24, 2, '<path d="M4 7h16M4 12h16M4 17h9"/>'],
  more: [24, 3, '<path d="M5 12h.01M12 12h.01M19 12h.01"/>'],
  dots: [24, 3, '<path d="M12 5v.01M12 12v.01M12 19v.01"/>']
};

// An icon. With a label it is announced; without, hidden from readers.
function ic(name, size, label) {
  var d = ICONS[name];
  return '<svg width="' + size + '" height="' + size + '" viewBox="0 0 ' + d[0] + ' ' + d[0] +
    '" fill="none" stroke="currentColor" stroke-width="' + d[1] + '" stroke-linecap="round" stroke-linejoin="round"' +
    (label ? ' role="img" aria-label="' + esc(label) + '"' : ' aria-hidden="true"') + '>' + d[2] + '</svg>';
}
function spin(n) {
  return '<svg class="spin" width="' + n + '" height="' + n + '" viewBox="0 0 26 26" aria-hidden="true">' +
    '<circle cx="13" cy="13" r="10" fill="none" stroke="var(--fill)" stroke-width="3"/>' +
    '<path d="M13 3a10 10 0 0 1 10 10" fill="none" stroke="var(--accent)" stroke-width="3" stroke-linecap="round"/></svg>';
}
// Progress row marks: done, failed, in progress, not started.
function mark(kind) {
  var lbl = ' role="img" aria-label="' + T('mk.' + kind) + '"';
  if (kind === 'active') return spin(22).replace('aria-hidden="true"', lbl.slice(1));
  if (kind === 'todo') return '<svg width="22" height="22" viewBox="0 0 22 22"' + lbl + '><circle cx="11" cy="11" r="9" fill="none" stroke="var(--sep)" stroke-width="2"/></svg>';
  var ok = kind === 'done';
  return '<svg width="26" height="26" viewBox="0 0 26 26"' + lbl + '><circle cx="13" cy="13" r="12" fill="var(--' + (ok ? 'ok' : 'bad') + ')"/>' +
    '<path d="' + (ok ? 'm8 13.5 3.4 3.4L18.5 9.5' : 'm9 9 8 8M17 9l-8 8') + '" fill="none" stroke="#fff" stroke-width="2.4" stroke-linecap="round" stroke-linejoin="round"/></svg>';
}
// The battery: its level as the fill, a bolt while charging.
function battery(n, charging) {
  var w = Math.max(1.5, Math.round(n / 100 * 17 * 2) / 2);
  return '<span class="bat' + (n <= 20 && !charging ? ' low' : '') + '" role="img" aria-label="' + T(charging ? 'batCharging' : 'batAria', {n: n}) + '">' +
    '<svg width="27" height="14" viewBox="0 0 27 14" aria-hidden="true"><rect x="1" y="1" width="21" height="12" rx="3.5" fill="none" stroke="currentColor" stroke-width="1.5" opacity=".55"/>' +
    '<path d="M24.5 4.8v4.4" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" opacity=".55"/>' +
    '<rect x="3" y="3" width="' + w + '" height="8" rx="1.8" fill="' + (n <= 20 && !charging ? 'currentColor' : 'var(--text)') + '"/>' +
    (charging ? '<path d="M12.6 1.8 8.8 7.6h3l-.9 4.6 3.9-6h-3Z" fill="var(--card)" stroke="var(--text)" stroke-width="1" stroke-linejoin="round"/>' : '') +
    '</svg>' + n + '%</span>';
}
var CHEV = '<span class="chev">' + ic('chev', 14) + '</span>';

function dis(off) { return off ? ' disabled' : ''; }
function attrs(o) {
  var h = '';
  for (var k in o) if (o[k] != null && o[k] !== false) h += ' ' + k + '="' + esc(o[k]) + '"';
  return h;
}
// A button. o: {cls, v (data-v), off (disabled), type, id, html (label is html)}
function btn(label, act, o) {
  o = o || {};
  return '<button' + attrs({type: o.type || 'button', 'class': 'b' + (o.cls ? ' ' + o.cls : ''), 'data-a': act, 'data-v': o.v, id: o.id}) +
    dis(o.off) + '>' + (o.html ? label : '<span>' + esc(label) + '</span>') + '</button>';
}
// A page's title and lead; big for a page of the tab bar.
function head(title, lead, big) {
  return '<h1' + (big ? ' class="big"' : '') + '>' + esc(title) + '</h1>' + (lead ? '<p class="lead">' + esc(lead) + '</p>' : '');
}
// A group's heading. right: html at its end
function hd(text, right) { return '<div class="hd' + (right ? ' hl' : '') + '"><span>' + esc(text) + '</span>' + (right || '') + '</div>'; }
// html: the card's rows
function card(html, cls) { return '<div class="card' + (cls ? ' ' + cls : '') + '">' + html + '</div>'; }
// A key/value row. cls colours the value.
function row(k, v, cls) {
  return '<div class="r"><span class="k">' + esc(k) + '</span><span class="v' + (cls ? ' ' + cls : '') + '">' + esc(v == null || v === '' ? '—' : v) + '</span></div>';
}
// The same two ways to support the project as on the site: the text, the
// address and the picture, drawn here so that the page loads nothing. The
// boba is site/assets/boba.png as vectors; PayPal's is its own mark, on
// a pale tile because its navy is lost on a dark page.
var SUPPORT = [
  ['supBoba', 'https://tasict.bobaboba.me', '0 0 240 240', '<path fill="#F3E6D6" d="M0 0h240v240H0z"/><circle cx="120" cy="132" r="96" fill="#EBD6BF"/>' +
    '<g stroke="#4A2E22" stroke-width="5" stroke-linecap="round" stroke-linejoin="round"><path stroke-width="16" d="m137 66 8-37"/><path stroke="#2F8F83" stroke-width="8" d="m137 66 8-37"/>' +
    '<path fill="#FBF7FF" d="M78 79q42-31 84 0"/><path fill="#E7B98A" d="m75.5 93 11.5 115q1 8 9 8h48q8 0 9-8l11.5-115z"/><rect x="66" y="80" width="108" height="13" rx="6.5" fill="#FBF7FF"/>' +
    '<path stroke="#EFD0B2" d="m82.5 101 5 40"/><path fill="none" stroke-width="3" d="M114.5 120q5.5 5 11 0M109 199v-53m0 3 24 7v32l-24 7"/>' +
    '<path stroke-width="8.4" d="M104 114.3h0M136 114.3h0"/><path stroke="#EE9981" stroke-width="6.4" d="M92.5 122.7h5.5M142 122.7h5.5"/>' +
    '<path stroke="#3A2219" stroke-width="15" d="M109 146h0M109 172.3h0M109 199h0M133 161h0M133 184h0"/></g>'],
  ['supPaypal', 'https://paypal.me/tasict', '-7.3 -7.5 66 66', '<path fill="#E6F1FF" d="M-8-8h68v68H-8z"/>' +
    '<path fill="#002991" d="M38.914 13.35c0 5.574-5.144 12.15-12.927 12.15H18.49l-.368 2.322L16.373 39H7.056l5.605-36h15.095c5.083 0 9.082 2.833 10.555 6.77a9.687 9.687 0 0 1 .603 3.58z"/>' +
    '<path fill="#60CDFF" d="M44.284 23.7A12.894 12.894 0 0 1 31.53 34.5h-5.206L24.157 48H14.89l1.483-9 1.75-11.178.367-2.322h7.497c7.773 0 12.927-6.576 12.927-12.15 3.825 1.974 6.055 5.963 5.37 10.35z"/>' +
    '<path fill="#008CFF" d="M38.914 13.35C37.31 12.511 35.365 12 33.248 12h-12.64L18.49 25.5h7.497c7.773 0 12.927-6.576 12.927-12.15z"/>']
];
function support() {
  return hd(t('supHd')) + '<div class="sup">' + SUPPORT.map(function (s) {
    return '<a class="b" href="' + s[1] + '" target="_blank" rel="noopener"><svg viewBox="' + s[2] + '" fill="none" aria-hidden="true">' + s[3] + '</svg>' + T(s[0]) + '</a>';
  }).join('') + '</div><p class="note">' + T('supNote') + '</p>';
}
// A MAC address, with a button that copies the address alone; text is the
// line it is shown in. Too long for one line, it breaks before what follows
// the address, then in the address's middle.
function macRow(k, mac, text) {
  return '<div class="r"><span class="k">' + esc(k) + '</span><span class="v">' + esc(text || mac).replace(/^((?:[0-9a-f]{2}:){3})([0-9a-f:]+)(\s*)(.*)$/i, '$1<wbr>$2$3<span class="wh">$4</span>') + '</span>' +
    '<button type="button" class="ib cp" data-a="copyMac" data-v="' + esc(mac) + '" aria-label="' + T('copyMac') + '">' + ic('copy', 22) + '</button></div>';
}
A.copyMac = function (v) { if (copyText(v, 'mac')) toast(t('copied')); };
// A row that leads to a page: its mark, its name with what is worth knowing
// under it (sub, coloured by cls), and a short value at the right. to: the
// page's hash, or the action that goes there.
function navRow(icon, name, to, sub, cls, val) {
  return '<button type="button" class="r" data-a="' + (to.charAt(0) === '#' ? 'nav" data-v="' + to : to) + '"><span class="tile">' + ic(icon, 22) + '</span><span class="tx"><span class="t1">' + esc(name) + '</span>' +
    (sub ? '<span class="t2' + (cls ? ' ' + cls : '') + '">' + esc(sub) + '</span>' : '') + '</span>' + (val ? '<span class="v">' + esc(val) + '</span>' : '') + CHEV + '</button>';
}
// A row that does something, or asks first.
function link(label, act, v, cls, sub) {
  return '<button' + attrs({type: 'button', 'class': 'r lnk' + (cls ? ' ' + cls : ''), 'data-a': act, 'data-v': v, 'aria-disabled': cls === 'dim' ? 'true' : null}) + '><span class="tx">' + esc(label) +
    (sub ? '<span class="t2">' + esc(sub) + '</span>' : '') + '</span></button>';
}
function sw(on, act, v, label, off) {
  return '<button' + attrs({type: 'button', 'class': 'sw', role: 'switch', 'aria-checked': on ? 'true' : 'false', 'data-a': act, 'data-v': v, 'aria-label': label}) + dis(off) + '><i></i></button>';
}
function swRow(name, sub, on, act, v, off) {
  return '<div class="r"><span class="tx">' + esc(name) + (sub ? '<span class="t2">' + esc(sub) + '</span>' : '') + '</span>' + sw(on, act, v, name, off) + '</div>';
}
// 2 to 5 short choices. opts: [[value, label]…]
function seg(opts, cur, act, label, off) {
  return '<div class="seg" role="radiogroup" aria-label="' + esc(label) + '"' + (off ? ' aria-disabled="true"' : '') + '>' + opts.map(function (o) {
    return '<button type="button" role="radio" aria-checked="' + (o[0] === cur) + '" data-a="' + act + '" data-v="' + esc(o[0]) + '"' + dis(off) + '>' + esc(o[1]) + '</button>';
  }).join('') + '</div>';
}
// A stepped level drawn as rising bars.
function stair(n, cur, act, names, off) {
  var h = '<div class="sl" role="radiogroup"' + (off ? ' aria-disabled="true"' : '') + '>';
  for (var i = 0; i < n; i++) {
    h += '<button type="button" role="radio" aria-checked="' + (i === cur) + '" aria-label="' + esc(names[i]) + '" data-a="' + act + '" data-v="' + i + '"' + dis(off) +
      '><i' + (i <= cur ? ' class="on"' : '') + ' style="height:' + Math.round(12 + 30 * i / Math.max(1, n - 1)) + 'px"></i></button>';
  }
  return h + '</div>';
}
// Something to act on, with the button that settles it. kind: 'w' for a
// warning, else an error.
function alertBox(kind, title, text, pill, act, v) {
  return '<div class="alert wr' + (kind === 'w' ? ' w' : '') + '" role="' + (kind === 'w' ? 'status' : 'alert') + '">' + ic('warn', 22) +
    '<span class="tx">' + (title ? '<span class="t">' + esc(title) + '</span>' : '') + esc(text) + '</span>' +
    (pill ? '<button type="button" class="pill" data-a="' + act + '"' + (v ? ' data-v="' + esc(v) + '"' : '') + '>' + esc(pill) + '</button>' : '') + '</div>';
}
// What went well.
function okBox(text) { return '<div class="alert g">' + ic('tick', 20) + '<span>' + esc(text) + '</span></div>'; }
function steps(list) {
  var h = '<ol class="steps">';
  list.forEach(function (s, i) { h += '<li><span class="num">' + (i + 1) + '</span><span>' + esc(s) + '</span></li>'; });
  return h + '</ol>';
}
function emptyBox(icon, title, lead, label, act) {
  return card('<div class="empty"><div class="hero">' + ic(icon, 36) + '</div><h2>' + esc(title) + '</h2><p class="lead">' + esc(lead) + '</p>' +
    (label ? btn(label, act) : '') + '</div>');
}
function wait(text) { return '<div class="wait">' + spin(26) + '<span>' + esc(text) + '</span></div>'; }
// n skeleton rows (2 when not given) while a list loads.
function skel(label, n) {
  var r = '<div class="r sk" aria-hidden="true"><span class="tile"></span><span class="tx"><i></i><i></i></span></div>';
  return '<div role="status" aria-label="' + esc(label) + '">' + new Array((n || 2) + 1).join(r) + '</div>';
}
// A list string table entry with placeholders filled.
function tl(k, v) {
  var a = t(k);
  return (Array.isArray(a) ? a : [a]).map(function (s) {
    return s.replace(/\{(\w+)\}/g, function (m, n) { return v && v[n] != null ? v[n] : m; });
  });
}

// A text input bound to S.v[id]. o: {type, ac (autocomplete), flt (filter),
// mode (inputmode), ph (placeholder), max, cls, bad, desc, act (its input
// handler, v when not given), pw}. pw: a password, with a button that shows
// it.
function inp(id, o) {
  o = o || {};
  if (o.pw) {
    var shown = !!S.show[id];
    var c = {};
    for (var k in o) c[k] = o[k];
    c.pw = 0;
    c.type = shown ? 'text' : 'password';
    return '<span class="pwi">' + inp(id, c) + eyeBtn(id, shown) + '</span>';
  }
  return '<input' + attrs({id: id, 'data-i': o.act || 'v', type: o.type || 'text', value: S.v[id] || '', autocomplete: o.ac || 'off',
    autocapitalize: 'off', autocorrect: 'off', spellcheck: 'false', 'data-flt': o.flt, inputmode: o.mode,
    placeholder: o.ph, maxlength: o.max, 'class': (o.cls || '') + (o.bad ? ' badb' : '') || null,
    'aria-invalid': o.bad ? 'true' : null, 'aria-describedby': o.desc}) + '>';
}
function eyeBtn(id, shown) {
  return '<button type="button" class="ib" data-a="eye" data-v="' + id + '" aria-pressed="' + shown + '" aria-label="' +
    T(shown ? 'hidePw' : 'showPw') + '">' + ic(shown ? 'eyeOff' : 'eye', 22) + '</button>';
}
// The one thing a page asks for: its label at the left of a large field.
// o as in inp(); with pw, a button shows the password.
function field(id, label, o) {
  var c = {};
  for (var k in o) c[k] = o[k];
  if (o.pw) { c.pw = 0; c.type = S.show[id] ? 'text' : 'password'; }
  return '<div class="pw"><label for="' + id + '">' + esc(label) + '</label>' + inp(id, c) + (o.pw ? eyeBtn(id, !!S.show[id]) : '') + '</div>';
}
function errLine(msg) { return msg ? '<p class="fe" role="alert">' + esc(msg) + '</p>' : ''; }

// ---- Page frame ----------------------------------------------------------

// Setup's five steps (Wi-Fi, Password, Account, Robots, Home App), shown as
// a bar captioned with the step's name. Only in setup mode.
var STEP = {wifi: 1, pw: 1, connecting: 1, error: 1, joined: 1, protect: 2, login: 2, signin: 3, code: 3, pick: 4, choose: 5, pair: 5};
var TABS = [['robots', 'robot'], ['mqtt', 'mqtt'], ['settings', 'set'], ['logs', 'logs']];
var TAB_OF = {robots: 'robots', robot: 'robots', mqtt: 'mqtt', settings: 'settings', signin: 'settings', code: 'settings', pick: 'settings',
  acct: 'settings', plat: 'settings', matter: 'settings', fw: 'settings', net: 'settings', info: 'settings', pairing: 'settings', logs: 'logs'};
// The page above each: a hash, or a screen of the Wi-Fi and setup steps.
var UP = {wifi: 'welcome', pw: 'wifi', error: 'pw', code: '#signin', signin: '#acct', pick: '#acct', acct: '#settings', plat: '#settings', matter: '#settings',
  fw: '#settings', net: '#settings', info: '#settings', pairing: '#settings'};
var UP_SETUP = {code: 'signin', pick: 'signin', choose: 'pick', pair: 'choose'};

// Where the header's back button leads, or '' for none.
function backTo() {
  var s = S.scr;
  if (S.wait) return '';
  if (s === 'robot') return typeof robotBack === 'function' ? robotBack() : '#robots';
  // Set Password opens from the robots or from Name & Network, and the hash
  // still names the page it came from.
  if (s === 'setpw') return location.hash || '#robots';
  if (S.info.mode === 'setup') return UP_SETUP[s] || (S.info.via === 'hotspot' && UP[s]) || '';
  // After setup, Wi-Fi is chosen again after the network was lost, with
  // nothing to go back to, or from Change Network, back to its page.
  if (s === 'wifi') return S.chg ? '#net' : '';
  if ((s === 'signin' || s === 'pick') && acctState() === 'none') return '#settings';
  return UP[s] || '';
}

function view() {
  var s = S.wait ? 'wait' : S.scr, tab = !S.wait && S.info.mode === 'normal' && !(s === 'robot' && S.sub === 'video') && TAB_OF[s];
  var body = S.wait ? waitView() : (NEEDS_PSRAM[s] ? noPsram() : '') + (V[s] ? V[s]() : '');
  return header(s) + '<main class="main' + (tab ? ' tabbed' : '') + '"><div class="scr" data-k="' + esc(S.wait ? 'wait' : screenKey()) + '">' +
    body + '</div></main>' + (tab ? tabs(tab) : '') + sheetView() + menuView() +
    '<div class="toast" role="status" aria-live="polite">' + esc(S.toast) + '</div>';
}
// A board without PSRAM has no room for the robots' maps and connections:
// every page about them says so first.
var NEEDS_PSRAM = {welcome: 1, signin: 1, pick: 1, robots: 1, settings: 1};
function noPsram() { return S.info.psram === false ? alertBox('', t('noPsramT'), t('noPsramL')) : ''; }

function header(s) {
  var step = S.info.mode === 'setup' && !S.wait ? STEP[s] : null, h = '<header class="top">';
  h += backTo() ? '<button type="button" class="ib" data-a="back" aria-label="' + T('back') + '">' + ic('back', 20) + '</button>' : '<div class="sp"></div>';
  h += '<div class="stp">';
  if (step) {
    var names = t('stepNames').split('|');
    h += '<div class="bar" aria-hidden="true">' + names.map(function (x, i) { return '<i' + (i < step ? ' class="on"' : '') + '></i>'; }).join('') +
      '</div><span>' + T('stepOf', {n: step, name: names[step - 1]}) + '</span>';
  } else if (!S.wait && s !== 'robots' && s !== 'robot' && TAB_OF[s] && S.wsLost && S.now - S.wsLost > 5000) {
    // The robots say it beside their state; the other pages say it here.
    h += '<div class="live"><span class="dot"></span>' + T('notLive') + '</div>';
  }
  h += '</div>';
  var hs = hsBtn(s);
  h += hs;
  // An image built with one language has nothing to choose.
  if (Object.keys(LANGS).length < 2) return h + (hs ? '' : '<div class="sp"></div>') + '</header>';
  return h + '<button type="button" class="ib" id="langbtn" data-a="menu" aria-haspopup="true" aria-expanded="' + S.menu +
    '" aria-label="' + T('langTitle') + ': ' + esc(LANGS[S.lang].name) + '">' + ic('globe', 20) + '<span>' + esc(LANGS[S.lang].label) + '</span></button></header>';
}

function tabs(cur) {
  return '<nav class="tabs" aria-label="' + T('settingsNav') + '">' + TABS.map(function (b) {
    // Every page has the tabs, so the mark for a new version is on the one
    // that leads to it.
    var nw = b[0] === 'settings' && S.info.update;
    return '<button type="button" data-a="nav" data-v="#' + b[0] + '"' + (cur === b[0] ? ' aria-current="page"' : '') +
      (nw ? ' aria-label="' + T('tabNew', {tab: t('tab.' + b[0])}) + '"' : '') + '><b class="ni">' + ic(b[1], 24) +
      (nw ? '<i class="nd"></i>' : '') + '</b><span>' + T('tab.' + b[0]) + '</span></button>';
  }).join('') + '</nav>';
}

// Each sheet's HTML, by S.sheet.k; called with S.sheet.
var SHEETS = {};
// By screen: whether something on it was changed and isn't saved.
var DRAFTS = {};
function sheetView() {
  var sh = S.sheet;
  if (!sh || !SHEETS[sh.k]) return '';
  return '<div class="scrim" data-a="close" data-k="sh-' + sh.k + '"><div class="sheet" role="dialog" aria-modal="true" aria-labelledby="sh-t" data-a="stay">' +
    SHEETS[sh.k](sh) + '</div></div>';
}
// Title and lead of a sheet.
function sheetHead(title, lead) {
  return '<h2 id="sh-t">' + esc(title) + '</h2>' + (lead ? '<p class="lead">' + esc(lead) + '</p>' : '');
}
// Cancel plus a primary button. o as in btn().
function sheetBtns(label, act, o, no) {
  return '<div class="row2">' + btn(no || t('cancel'), 'close', {cls: 'b2'}) + btn(label, act, o) + '</div>';
}

// Text that couldn't be copied automatically, to copy by hand.
SHEETS.text = function (sh) {
  return sheetHead(t('copyTitle'), t('copyLead')) + '<textarea class="in" readonly id="cptext" aria-labelledby="sh-t">' + esc(sh.text) + '</textarea>' +
    '<div class="row2">' + btn(t('closeBtn'), 'close', {cls: 'b2'}) + '</div>';
};

// A yes/no question: sh = {k: 'ask', title, lead, label, act, red, v}. The
// button calls act with v, and rests while S.busy.ask is set.
SHEETS.ask = function (sh) {
  return sheetHead(sh.title, sh.lead) + sheetBtns(sh.label, sh.act, {cls: sh.red ? 'bred' : '', v: sh.v, off: S.busy.ask}, sh.no);
};
function ask(title, lead, label, act, red, v) {
  S.sheet = {k: 'ask', title: title, lead: lead, label: label, act: act, red: red, v: v};
}

function menuView() {
  if (!S.menu) return '';
  return '<div class="menu-bg" data-a="menuClose"></div><div class="menu" role="menu" aria-label="' + T('langTitle') + '"><div class="h">' + T('langTitle') + '</div>' +
    Object.keys(LANGS).map(function (c) {
      var on = S.lang === c;
      return '<button type="button" role="menuitemradio" id="lm-' + c + '" aria-checked="' + on + '" lang="' + LANGS[c].html + '" data-a="lang" data-v="' + c + '"><span>' +
        esc(LANGS[c].name) + '</span>' + (on ? '<span class="tk">' + ic('tick', 16) + '</span>' : '') + '</button>';
    }).join('') + '</div>';
}

// A restart, or a move to another address (url), named as the title.
function waitView() {
  var w = S.wait;
  return '<div class="hero">' + spin(40) + '</div><h1>' + (w.url ? esc(w.url.slice(7)) : T('waitTitle')) + '</h1><p class="lead">' + esc(w.msg) + '</p>' +
    (S.now - w.from > 60000 ? '<p class="note">' + T('offLead') + '</p>' : '');
}

// ---- Shared bits ---------------------------------------------------------

function isIOS() {
  var ua = navigator.userAgent || '';
  return /iPhone|iPad|iPod/.test(ua) || (/Macintosh/.test(ua) && navigator.maxTouchPoints > 1);
}
function lvlOf(r) { return r == null ? null : r >= -50 ? 'excellent' : r >= -60 ? 'good' : r >= -70 ? 'fair' : 'weak'; }

// Remembers the setup screen reached, so reopening the page continues there.
function putScreen(s) {
  if (S.info.mode === 'setup' && S.info.setup_screen !== s) {
    S.info.setup_screen = s;
    return api('PUT', '/api/setup/screen', {screen: s}, {quiet: 1});
  }
  return Promise.resolve();
}
// The admin password: unset, set or declined.
function adm() { return S.info.admin || 'unset'; }
// The home app's platform: 'homekit' or 'matter'; '' while it is off, or
// nothing was chosen yet.
function plat() { var p = S.info.platform; return p && p !== 'off' ? p : ''; }
// The Roborock account: none, ok or expired.
function account() { return S.info.account || {}; }
function acctState() { return account().state || 'none'; }
// What a robot is called on this page, by its ID.
function vacName(id) {
  var l = S.vacs || [];
  for (var i = 0; i < l.length; i++) if (l[i].id === id) return l[i].name;
  return '';
}
// What the home app lists the bridge as: with Matter, it is the robot.
function homeName() { return S.info.platform === 'matter' && vacName(matterVac()) || bridgeName(); }
// The robot Matter shows: the chosen one, else the first.
function matterVac() { return S.info.matter_vac || (S.vacs && S.vacs[0] ? S.vacs[0].id : ''); }
