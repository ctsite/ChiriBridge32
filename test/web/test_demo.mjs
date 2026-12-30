#!/usr/bin/env node
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The website's demo: the bridge's page with the bridge of site/assets/demo.js.
//
//     node test/web/test_demo.mjs [--shots folder] [walk clean drive off site]
//
// The site is built for it, and served like a website: it answers nothing
// under /api/.

import {execFileSync} from 'node:child_process';
import {existsSync, mkdirSync, mkdtempSync, readFileSync, readdirSync, rmSync} from 'node:fs';
import {createServer} from 'node:http';
import {tmpdir} from 'node:os';
import {dirname, extname, join, normalize} from 'node:path';
import {fileURLToPath} from 'node:url';
import {browser, sleep} from './browser.mjs';

const ROOT = join(dirname(fileURLToPath(import.meta.url)), '../..'), read = f => readFileSync(join(ROOT, f), 'utf8');
const at = process.argv.indexOf('--shots'), SHOTS = at > 0 && process.argv[at + 1];
if (SHOTS) mkdirSync(SHOTS, {recursive: true});
const tmp = mkdtempSync(join(tmpdir(), 'chiri-demo-'));
process.on('exit', () => rmSync(tmp, {recursive: true, force: true}));
for (const s of ['SIGINT', 'SIGTERM', 'SIGHUP']) process.on(s, () => process.exit(1));
execFileSync('python3', ['-B', join(ROOT, 'tools/build_site.py'), '--out', tmp], {stdio: ['ignore', 'pipe', 'pipe']});
let checks = 0, failed = 0;
const ok = (c, what, more) => { checks++; if (!c) { failed++; console.log('FAILED: ' + what + (more === undefined ? '' : ': ' + JSON.stringify(more).slice(0, 700))); } };

const TYPES = {'.html': 'text/html', '.css': 'text/css', '.js': 'text/javascript', '.svg': 'image/svg+xml', '.webp': 'image/webp', '.woff2': 'font/woff2'}, asked = [];
const server = createServer((q, r) => {
  const path = new URL(q.url, 'http://x').pathname, f = join(tmp, normalize(path), path.endsWith('/') ? 'index.html' : '');
  asked.push(path);
  if (!existsSync(f)) { r.writeHead(404); return r.end(); }
  r.writeHead(200, {'Content-Type': TYPES[extname(f)] || 'application/octet-stream'});
  r.end(readFileSync(f));
});
await new Promise(r => server.listen(0, '127.0.0.1', r));
const HOST = `http://127.0.0.1:${server.address().port}`;

// What the page asks a bridge for, and what it asks of robots, from its source.
const source = readdirSync(join(ROOT, 'web/src')).filter(f => f.endsWith('.js')).map(f => read('web/src/' + f)).join('\n');
const requests = id => [...source.matchAll(/(?:api|open)\('([A-Z]+)', ('[^']*'(?: \+ (?:enc\([\w.]+\)|\w+)(?: \+ '[^']*')?)*)/g)].map(([, method, path]) =>
  [method, path.split(' + ').map((x, i, l) => x[0] === "'" ? x.slice(1, -1) : l[i - 1].endsWith("/vacs/'") ? id : '1').join('').split('?')[0]]);

const dirs = {en: '', 'zh-Hant': 'zh-TW/'};

// Every page there is, in both languages.
async function walk(b, code, lang) {
  const T = JSON.parse(read('i18n/site.json'))[code], url = `${HOST}/demo/?l=${code}`;
  const p = await b.page({lang, dark: code !== 'en'});
  await p.open(url);
  await p.until(`document.querySelectorAll('.tabs a,.tabs button').length>3`, 'the demo starts');
  const api = (path, method = 'GET', body) => p.run(`fetch('/api/${path}',{method:'${method}',body:${JSON.stringify(body ? JSON.stringify(body) : undefined)}}).then(r=>r.json())`);
  const {vacs} = await api('status'), [a, c] = vacs;
  ok(vacs.length === 2 && c.phase === 'cleaning', `${code}: two robots, and one is at work`, vacs.map(v => v.phase));

  const all = requests(a.id), unknown = await p.run(`${JSON.stringify(all)}.filter(([m,p])=>!CHB_DEMO.knows(m,p)).map(x=>x.join(' '))`);
  ok(all.length > 55 && !unknown.length, `${all.length} requests from the source, the demo doesn't know`, unknown);

  // It says what it is, in the visitor's language, and leads back.
  const bar = await p.run(`(()=>{const b=document.getElementById('demo-bar');return {text:b.innerText,href:b.querySelector('a').href,h:b.offsetHeight,small:[...b.querySelectorAll('a,button')].filter(e=>e.offsetHeight<44).length}})()`);
  ok(bar.text.includes(T.demo_bar) && bar.href === `${HOST}/${dirs[code]}#demo` && !bar.small && bar.h < 100, `${code}: the bar`, bar);
  ok(await p.run(`document.querySelector('meta[name=robots]').content`) === 'noindex', 'not for search engines');

  const rec = (await api(`vacs/${a.id}/rpc`, 'POST', {method: 'get_clean_summary'})).result.records[0];
  const subs = ['dock', 'parts', 'hist', 'sched', 'maps', 'rooms', 'rset', 'info', 'cmd', 'home', 'rc', 'video'];
  const pages = ['#robots', '#settings', '#net', '#info', '#fw', '#mqtt', '#logs', '#acct', '#pick', '#plat', '#pairing', ...vacs.flatMap(v => ['#r/' + v.id, ...subs.map(s => `#r/${v.id}/${s}`)]), `#r/${a.id}/hist/${rec}`];
  for (const h of pages) {
    await p.run(`location.hash=${JSON.stringify(h)}`);
    await sleep(150);
    await p.until(`!document.querySelector('.sk,.skel')`, `${code}: ${h} is loaded`);
    await sleep(120);
    const r = await p.run(`({text:document.querySelector('.scr').innerText,wide:document.documentElement.scrollWidth-innerWidth,toast:(document.querySelector('.toast')||{innerText:''}).innerText})`);
    ok(r.text.trim().length > 10 && r.wide <= 0 && !r.toast && !/undefined|NaN|\{\w+\}/.test(r.text) && !r.text.includes(T.demo_no), `${code}: ${h}`, r);
    if (SHOTS && ['#robots', '#r/' + c.id].includes(h)) await p.shot(join(SHOTS, `demo-${code}-${h.length > 9 ? 'robot' : 'robots'}.png`));
  }
  ok(!p.errors.length, `${code}: no script errors`, p.errors);
  await p.close();
}

// The demo with its first robot, and hands to use it.
async function start(b, code, lang) {
  const p = await b.page({lang, dark: code === 'en'});
  await p.open(`${HOST}/demo/?l=${code}`);
  await p.until(`document.querySelectorAll('.tabs a,.tabs button').length>3`, 'the demo starts');
  const api = (path, method = 'GET', body) => p.run(`fetch('/api/${path}',{method:'${method}',body:${JSON.stringify(body ? JSON.stringify(body) : undefined)}}).then(r=>r.json())`);
  const vac = async () => (await api('status')).vacs[0], id = (await vac()).id;
  return {p, api, vac, id, rpc: (method, params) => api(`vacs/${id}/rpc`, 'POST', {method, params}), speed: n => p.run('CHB_DEMO.speed=' + n),
    until: async (f, what, ms = 15000) => { const end = Date.now() + ms; let x; while (!await f(x = await vac())) { if (Date.now() > end) return ok(false, `${code}: ${what}`, x); await sleep(100); } ok(true, what); },
    click: async sel => { await p.until(`(e=>e&&!e.disabled)(document.querySelector(${JSON.stringify(sel)}))`, sel); await p.run(`document.querySelector(${JSON.stringify(sel)}).click()`); await sleep(100); },
    open: async h => { await p.run(`location.hash='${h}'`); await sleep(250); },
    async end() { ok(!p.errors.length, `${code}: no script errors`, p.errors); await p.close(); }};
}

async function clean(b, code, lang) {
  const {p, api, id, rpc, speed, until, click, open, end} = await start(b, code, lang), main = async () => { await sleep(500); await p.run(`document.getElementById('mainbtn').click()`); };
  // Two rooms, as the website suggests, to the end.
  await open('#r/' + id);
  await p.until(`!!document.querySelector('.mpc canvas,.mpc svg')&&document.querySelectorAll('[data-a=room]').length>3`, 'the map and the rooms');
  const rooms = (await api('vacs/' + id)).rooms, small = rooms.slice(-2).map(r => r.id);
  for (const r of small) await click(`[data-a=room][data-v="${r}"]`);
  await main();
  await until(v => v.cleaning === 3, 'the rooms are begun');
  await until(v => v.phase === 'cleaning' && v.progress > 5, 'and it gets on', 40000);
  if (SHOTS) await p.shot(join(SHOTS, `demo-${code}-rooms.png`));
  const seq = () => p.run(`fetch('/api/vacs/${id}/map').then(r=>+r.headers.get('X-Map-Seq'))`), was = await seq();
  await sleep(2500);
  ok(await seq() > was, `${code}: the map goes on`);
  await main();
  await until(v => v.phase === 'paused', 'it pauses');
  await main();
  await until(v => v.phase === 'cleaning', 'and goes on');
  await speed(60);  // no need to watch all of it
  await until(v => v.progress > 85, 'it is nearly done', 40000);
  await speed(10);
  await until(v => !v.cleaning && v.phase === 'returning', 'it is done', 40000);
  await until(v => v.phase === 'emptying', 'the dock empties it', 30000);
  await speed(30);
  await until(v => v.phase === 'washing', 'and washes the mop');
  await until(v => v.phase === 'drying', 'and dries it', 30000);
  ok(Date.now() / 1000 - (await rpc('get_clean_summary')).result.records[0] < 300, `${code}: the cleaning is in the history`);
  await end();
}

// A zone, a spot, by hand, and home again.
async function drive(b, code, lang) {
  const {p, api, id, rpc, speed, until, open, end} = await start(b, code, lang), [dx, dy] = await p.run('CHB_DEMO.floors[0].dock');
  await api(`vacs/${id}/command`, 'POST', {mode: 'vacuum'});  // else it washes the mop first
  await rpc('app_zoned_clean', [[dx + 500, dy + 500, dx + 2000, dy + 2000, 1]]);
  await until(v => v.cleaning === 2, 'a zone');
  await api(`vacs/${id}/command`, 'POST', {do: 'stop'});
  await until(v => !v.cleaning, 'is stopped');
  await speed(1);
  await rpc('app_goto_target', [dx + 1500, dy + 1500]);
  await until(v => v.phase === 'going', 'it goes to a spot');
  await speed(10);
  await until(v => v.phase === 'idle', 'and stands there');
  await open(`#r/${id}/rc`);
  await rpc('app_rc_start');
  await until(v => v.phase === 'driven', 'by hand');
  await rpc('app_rc_end');
  await api(`vacs/${id}/command`, 'POST', {do: 'dock'});
  await until(v => ['charging', 'charged', 'drying'].includes(v.phase), 'home again', 40000);
  await end();
}

// Without HomeKit: a restart, and the page alone is enough. And what the demo leaves out.
async function off(b, code, lang) {
  const T = JSON.parse(read('i18n/site.json'))[code], {p, api, vac, id, until, click, open, end} = await start(b, code, lang);
  await open('#plat');
  await click('[data-a=platAsk][data-v=off]');
  await click('.sheet [data-a=platGo]');
  await p.until(`fetch('/api/info').then(()=>false,()=>true)`, 'the bridge is away');
  await p.until(`fetch('/api/info').then(r=>r.json()).then(i=>i.platform==='off')`, 'and back, with neither');
  await p.until(`!!document.querySelector('.tabs')&&location.hash==='#settings'`, `${code}: the page is back, too`);
  await sleep(400);
  if (SHOTS) await p.shot(join(SHOTS, `demo-${code}-off.png`), true);
  await api(`vacs/${id}/command`, 'POST', {do: 'start'});
  await until(v => v.cleaning === 1, 'robots work without');
  ok((await api('pairing')).error === 'no_platform', 'nothing to pair with');
  await open('#plat');
  await click('[data-a=platAsk][data-v=matter]');
  await click('.sheet [data-a=platGo]');
  await p.until(`fetch('/api/info').then(r=>r.json()).then(i=>i.platform==='matter'&&!!i.matter_vac)`, 'Matter');
  await p.until(`location.hash==='#pairing'&&document.querySelector('.scr').innerText.length>40`, 'has a code to show');

  // What it leaves out is said.
  ok((await api('backup', 'POST', {})).error === 'demo', 'no file is made');
  await open('#fw');
  await click('[data-a=fwCheck]');
  await p.until(`!document.querySelector('[data-a=fwCheck]').disabled`);
  await p.run(`(()=>{const d=new DataTransfer();d.items.add(new File([new Uint8Array(4096)],'chiribridge32.bin'));const f=document.getElementById('f-bin');f.files=d.files;f.dispatchEvent(new Event('change',{bubbles:true}))})()`);
  await sleep(400);
  if (await p.run(`!!document.querySelector('.sheet .pri,.sheet [data-a=fwUpGo]')`)) await p.run(`(document.querySelector('.sheet [data-a=fwUpGo]')||document.querySelector('.sheet .pri')).click()`);
  await p.until(`document.body.innerText.includes(${JSON.stringify(T.demo_no)})`, `${code}: a file is turned down`);

  // Everything again from the start.
  const e = p.errors.length;
  await p.run(`window.before_=1;document.querySelector('#demo-bar button').click()`);
  await p.until(`!window.before_&&!!document.querySelector('.tabs')`, 'it starts over');
  ok((await api('info')).platform === 'homekit' && (await vac()).phase !== 'cleaning', `${code}: as it was`);

  // Only what is for a bridge is caught, and nothing gets out.
  ok(await p.run(`(async()=>{const x=new XMLHttpRequest();x.open('GET','/');const s=await new Promise(r=>{x.onload=()=>r(x.status);x.send()});return s+(await fetch('/')).status})()`) === 400, 'other requests go their own way');
  ok(await p.run(`performance.getEntriesByType('resource').every(e=>e.name.startsWith(location.origin))`), 'nothing from elsewhere');
  ok(!e, `${code}: no script errors before`, e);
  await end();
}

async function site(b, code, lang) {
  const url = `${HOST}/${dirs[code]}`, frame = `document.querySelector('.try iframe')`;
  const loaded = p => p.run(`performance.getEntriesByType('resource').some(e=>e.name.includes('/demo/'))`);
  const q = await b.page({width: 1280, height: 900, lang, dark: code !== 'en'}), inside = js => `(d=>d&&(${js}))(${frame}.contentDocument)`;
  await q.call('Page.navigate', {url});
  await q.until(`document.readyState==='complete'&&!!document.querySelector('#demo')`, 'the website');
  await sleep(500);
  ok(!await loaded(q), 'the demo is loaded only when somebody comes near');
  await q.run(`document.querySelector('a[href="#demo"]').click()`);
  await q.until(inside(`!!d.querySelector('.tabs')`), 'the demo in its frame');
  ok(await q.run(inside(`!d.getElementById('demo-bar')&&d.documentElement.lang.startsWith('${lang.slice(0, 2)}')`)), `${code}: without the bar, in the same language`);
  await sleep(600);
  if (SHOTS) await q.shot(join(SHOTS, `site-${code}-demo.png`));
  await q.run(inside(`d.location.hash='#settings'`));
  await q.run(`document.querySelector('[data-reset]').click()`);
  await sleep(300);
  await q.until(inside(`!!d.querySelector('.tabs')&&d.location.hash!=='#settings'`), 'it starts over');
  ok(!q.errors.length, `${code}: no script errors on the website`, q.errors);
  await q.close();
  // On a phone it has the screen to itself.
  const m = await b.page({lang, touch: 5, ua: 'Mozilla/5.0 (iPhone; CPU iPhone OS 18_7 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/27.3 Mobile/15E148 Safari/604.1'});
  await m.call('Page.navigate', {url});
  await m.until(`document.readyState==='complete'&&!!document.querySelector('#demo')`, 'the website');
  ok(await m.run(`!${frame}.offsetHeight&&!document.querySelector('[data-reset]').offsetHeight&&document.documentElement.scrollWidth<=innerWidth`), `${code}: no phone in a phone`);
  await m.run(`document.querySelector('#demo').scrollIntoView()`);
  await sleep(300);
  if (SHOTS) await m.shot(join(SHOTS, `site-${code}-phone.png`));
  ok(!await loaded(m), `${code}: and nothing is loaded for one`);
  await m.run(`document.querySelector('#demo .go').click()`);
  await m.until(`location.pathname==='/demo/'&&!!document.querySelector('.tabs')`, 'the demo by itself');
  await sleep(300);
  ok(await m.run(`location.hash===''||location.hash==='#robots'`) && !await m.run(`!!document.querySelector('#hsbtn,link[rel=apple-touch-icon],[name*=web-app]')`), `${code}: nothing about the home screen, which is for a bridge's page`);
  await m.close();
}

const b = await browser();
try {
  const parts = {walk, clean, drive, off, site}, only = process.argv.slice(2).filter(x => parts[x]);
  await Promise.all([['en', 'en-US'], ['zh-Hant', 'zh-TW']].flatMap(l => (only.length ? only : Object.keys(parts)).map(async n => {
    const from = Date.now();
    await parts[n](b, ...l).catch(e => ok(false, `${n} ${l[0]}`, e.message));
    console.log(`${n} ${l[0]} (${((Date.now() - from) / 1000).toFixed(0)} s)`);
  })));
  ok(!asked.some(x => x.startsWith('/api')), 'no request gets out', asked.filter(x => x.startsWith('/api')));
} finally { await b.end(); server.close(); }
console.log(`${checks} checks, ${failed} failed`);
process.exit(failed ? 1 : 0);
