#!/usr/bin/env node
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The website as visitors get it, before the first release, with a beta only
// and with a release; its demo has a test of its own (test_demo.mjs).
//
//     node test/web/test_site.mjs [--shots folder]

import {execFileSync} from 'node:child_process';
import {existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync} from 'node:fs';
import {createServer} from 'node:http';
import {tmpdir} from 'node:os';
import {dirname, extname, join, normalize} from 'node:path';
import {fileURLToPath} from 'node:url';
import {browser, sleep} from './browser.mjs';

const ROOT = join(dirname(fileURLToPath(import.meta.url)), '../..'), SITE = 'https://chiribridge32.ctsite.cc/', REPO = 'https://github.com/ctsite/ChiriBridge32';
const at = process.argv.indexOf('--shots'), SHOTS = at > 0 && process.argv[at + 1];
if (SHOTS) mkdirSync(SHOTS, {recursive: true});
const tmp = mkdtempSync(join(tmpdir(), 'chiri-site-'));
process.on('exit', () => rmSync(tmp, {recursive: true, force: true}));
for (const s of ['SIGINT', 'SIGTERM', 'SIGHUP']) process.on(s, () => process.exit(1));
let checks = 0, failed = 0;
const ok = (c, what, more) => { checks++; if (!c) { failed++; console.log('FAILED: ' + what + (more === undefined ? '' : ': ' + JSON.stringify(more).slice(0, 700))); } };

// Only what the pages read of a release; the files in it are empty.
const STATES = {none: null, beta: '1.0.0-beta.3', stable: '1.0.0'}, GA = {beta: 'G-0000000000'};
for (const [state, version] of Object.entries(STATES)) {
  const dir = join(tmp, state), firmware = join(dir, 'firmware');
  if (version) {
    mkdirSync(join(firmware, version), {recursive: true});
    const parts = [['-bootloader', 0], ['-partition-table', 32768], ['-ota-data-initial', 65536], ['', 131072]].map(([x, offset]) => ({path: `${version}/chiribridge32-${version}-esp32s3${x}.bin`, offset}));
    for (const f of [...parts.map(p => p.path), `${version}/chiribridge32-${version}-esp32s3-factory.bin`]) writeFileSync(join(firmware, f), '');
    writeFileSync(join(firmware, 'manifest-esp32s3.json'), JSON.stringify({name: 'ChiriBridge32', version, builds: [{chipFamily: 'ESP32-S3', parts}]}));
  }
  execFileSync('python3', ['-B', join(ROOT, 'tools/build_site.py'), '--out', dir, '--ga', GA[state] || ''], {stdio: ['ignore', 'pipe', 'pipe']});
}

const TYPES = {'.html': 'text/html', '.css': 'text/css', '.js': 'text/javascript', '.svg': 'image/svg+xml', '.webp': 'image/webp', '.png': 'image/png', '.woff2': 'font/woff2', '.json': 'application/json'};
const server = createServer((q, r) => {
  const path = new URL(q.url, 'http://x').pathname, f = join(tmp, normalize(path), path.endsWith('/') ? 'index.html' : '');
  if (!existsSync(f)) { r.writeHead(404); return r.end(); }
  r.writeHead(200, {'Content-Type': TYPES[extname(f)] || 'application/octet-stream'});
  r.end(readFileSync(f));
});
await new Promise(r => server.listen(0, '127.0.0.1', r));
const HOST = `http://127.0.0.1:${server.address().port}`, T = JSON.parse(readFileSync(join(ROOT, 'i18n/site.json'), 'utf8'));
const LANGS = {'': ['en', 'en-US', 'en'], 'zh-TW/': ['zh-Hant', 'zh-TW', 'zh-Hant-TW']}, PAGES = ['', 'install/', 'privacy/'], KEY = {'': '', 'install/': 'inst_', 'privacy/': 'pv_'};
const PAY = [...readFileSync(join(ROOT, '.github/FUNDING.yml'), 'utf8').matchAll(/https:\S+/g)].map(m => m[0]);   // the same as GitHub's button

const LOOK = `(()=>{const W=document.documentElement.clientWidth,seen=e=>e.getClientRects().length&&e.checkVisibility({visibilityProperty:true}),box=e=>{const r=e.getBoundingClientRect();return [r.left,r.top,r.right,r.bottom].map(Math.round)},all=s=>[...document.querySelectorAll(s)].filter(seen);
  const top=all('.top>a'),meta=n=>(document.querySelector('meta[property="'+n+'"],meta[name="'+n+'"]')||{}).content;
  return {lang:document.documentElement.lang,title:document.title,wide:document.documentElement.scrollWidth-W,
    out:all('main *,footer *,header *').filter(e=>!e.closest('svg,pre,.scroll,esp-web-install-button')&&(box(e)[2]>W+1||box(e)[0]<-1)).map(e=>e.tagName+'.'+e.className),
    heads:all('h1,h2,h3').map(h=>+h.tagName[1]),ids:[...document.querySelectorAll('[id]')].map(e=>e.id),
    links:all('a').map(a=>({href:a.href,name:(a.getAttribute('aria-label')||a.textContent).trim(),big:a.matches('.top a,.go,.quiet,.to a,footer p:nth-of-type(2) a'),h:a.getBoundingClientRect().height,w:a.getBoundingClientRect().width})),
    top:top.map(box),last:top.at(-1).href,end:document.querySelector('.wrap').getBoundingClientRect().right,ver:(document.querySelector('.repo small')||{}).textContent,pay:all('#support a').map(a=>a.href),
    order:[...document.querySelectorAll('main>section[id]')].map(s=>s.id).join(),low:document.querySelector('main').lastElementChild.id,
    kin:all('.next li').map(l=>[l.querySelector('h3').textContent,l.querySelector('a').href,l.querySelector('img').naturalWidth]),line:all('.line a').map(a=>a.href),
    imgs:all('img').filter(i=>!i.naturalWidth||i.getAttribute('alt')===null).map(i=>i.src),foreign:performance.getEntriesByType('resource').map(e=>e.name).filter(u=>!u.startsWith(location.origin)),
    font:document.fonts.check('800 20px "Chiri Title"'),canon:document.querySelector('link[rel=canonical]').href,alts:[...document.querySelectorAll('link[hreflang]')].map(l=>l.hreflang+' '+l.href),og:['og:title','og:url','og:image','twitter:card'].map(meta),
    install:!!document.querySelector('esp-web-install-button'),vers:all('.ver').map(e=>e.textContent),notes:(document.querySelector('.ver a')||{}).href,files:[...document.querySelectorAll('.files a')].map(a=>a.href)}})()`;
// Words with too little contrast against what is behind them, by their colours.
const FAINT = `(()=>{const L=c=>{c=c.map(v=>(v/=255)<=.03928?v/12.92:((v+.055)/1.055)**2.4);return .2126*c[0]+.7152*c[1]+.0722*c[2]},rgb=s=>(s.match(/[\\d.]+/g)||[]).map(Number);
  return [...document.querySelectorAll('header *,main *,footer *')].filter(e=>!e.closest('svg,.skip,.shot')&&e.checkVisibility({visibilityProperty:true})&&[...e.childNodes].some(n=>n.nodeType===3&&n.textContent.trim())).map(e=>{
    let b=[255,255,255],stack=[];for(let p=e;p;p=p.parentElement){const c=rgb(getComputedStyle(p).backgroundColor);if(c.length<4||c[3]>0)stack.push(c);if(c.length===3||c[3]===1)break}
    stack.reverse().forEach(c=>{const a=c.length<4?1:c[3];b=b.map((v,i)=>v*(1-a)+c[i]*a)});const s=getComputedStyle(e),f=L(rgb(s.color).slice(0,3)),g=L(b),r=(Math.max(f,g)+.05)/(Math.min(f,g)+.05);
    return [e.textContent.trim().slice(0,30),+r.toFixed(2),parseFloat(s.fontSize)>=24||parseFloat(s.fontSize)>=18.6&&s.fontWeight>=700?3:4.5]}).filter(x=>x[1]<x[2])})()`;

const outside = new Set(), b = await browser();
async function look(state, dir, page, width, dark) {
  const [code, lang, html] = LANGS[dir], t = T[code], version = STATES[state], who = `${state} ${dir}${page || 'home'} ${width} ${dark ? 'dark' : 'light'}`;
  const p = await b.page({width, height: 844, dark, lang, calm: true});
  await p.call('Page.navigate', {url: `${HOST}/${state}/${dir}${page}`});
  await p.until(`document.readyState==='complete'&&!!document.querySelector('footer')`, who);
  await p.run(`document.querySelectorAll('img').forEach(i=>i.loading='eager')`);
  await p.until('[...document.images].every(i=>i.complete)', 'the pictures');
  await p.run('document.fonts.ready.then(()=>true)');
  const r = await p.run(LOOK), faint = await p.run(FAINT);
  ok(r.lang === html && r.title === t[KEY[page] + 'title'], `${who}: language and title`, [r.lang, r.title]);
  ok(r.wide <= 0 && !r.out.length, `${who}: fits`, [r.wide, r.out]);
  ok(r.heads[0] === 1 && r.heads.filter(h => h === 1).length === 1 && r.heads.every((h, i) => !i || h <= r.heads[i - 1] + 1), `${who}: headings`, r.heads);
  ok(new Set(r.ids).size === r.ids.length, `${who}: every id once`, r.ids);
  ok(!r.imgs.length && r.font, `${who}: pictures and the title font`, r.imgs);
  ok(!r.foreign.length, `${who}: asks nobody else`, r.foreign);
  ok(!faint.length, `${who}: easy to read`, faint.slice(0, 6));
  ok(r.links.every(l => l.name && (!l.big || l.h >= 43.5 && l.w >= 43.5)), `${who}: links have a name and are big enough`, r.links.filter(l => !l.name || l.big && (l.h < 43.5 || l.w < 43.5)));
  // The header: one line, nothing on top of something else, GitHub at the end.
  ok(r.top.every((x, i) => !i || x[0] >= r.top[i - 1][2] - 1 && Math.abs((x[1] + x[3]) - (r.top[0][1] + r.top[0][3])) < 4), `${who}: the header is one line`, r.top);
  ok(r.last === REPO && r.top.at(-1)[2] <= width && r.end - r.top.at(-1)[2] < 12, `${who}: the repository at the upper right`, [r.last, r.top.at(-1), r.end]);
  ok((r.ver || null) === version || width <= 520, `${who}: with the version`, r.ver);
  if (page !== 'privacy/') ok(r.low === 'support' && PAY.length === 2 && PAY.every((u, i) => r.pay[i].replace(/\/$/, '') === u), `${who}: ways to support it at the end`, r.pay);
  const kin = ['kazebridge32', 'namibridge32', 'zigrouter'].map(s => `https://${s}.ctsite.cc/${dir}`);
  if (page !== 'privacy/') ok((page ? r.line : r.kin.map(k => k[1])).join() === kin.join() && r.kin.every(k => k[2]), `${who}: the sister projects`, [r.kin, r.line]);
  ok(page || r.order.endsWith('demo,family,support'), `${who}: sister projects come after everything else`, r.order);
  if (page === 'privacy/') ok(['bridge', 'statistics', 'website', 'questions'].every(x => r.ids.includes(x)) && !r.pay.length, `${who}: its parts`, r.ids);
  // Without a stream nothing of analytics is left, and nobody is asked on another host.
  const code_ = readFileSync(join(tmp, state, dir, page, 'index.html'), 'utf8');
  ok(/analytics-|consent|gtag|G-0/.test(code_) === !!GA[state] && !await p.run(`!!document.querySelector('.consent')`), `${who}: analytics only where there is a stream`);
  if (page === 'install/') {
    ok(r.install === !!version && r.files.every(f => f.startsWith(`${HOST}/${state}/firmware/${version}/`)) && r.files.length === (version ? 5 : 0), `${who}: installs what is released`, r.files);
    ok(!version || r.vers[0].includes(version) && r.notes === `${REPO}/releases/tag/${version}` && (r.vers.length === 2) === (state === 'beta'), `${who}: names the version, and says when it is a beta`, [r.vers, r.notes]);
  }
  ok(r.canon === SITE + dir + page && r.alts.join() === [`en ${SITE}${page}`, `zh-TW ${SITE}zh-TW/${page}`, `x-default ${SITE}${page}`].join(), `${who}: its address, and the other language's`, [r.canon, r.alts]);
  ok(r.og[0] === r.title && r.og[1] === r.canon && existsSync(join(tmp, state, r.og[2].replace(SITE, ''))) && r.og[2].includes(`/og-${code}-`), `${who}: what a link shows elsewhere`, r.og);
  for (const {href} of r.links) {
    if (!href.startsWith(HOST)) { outside.add(href.split('#')[0]); continue; }
    const u = new URL(href), f = join(tmp, u.pathname, u.pathname.endsWith('/') ? 'index.html' : '');
    ok(existsSync(f), `${who}: leads nowhere`, href);
  }
  ok(!p.errors.length, `${who}: no script errors`, p.errors);
  if (SHOTS) await p.shot(join(SHOTS, `${who.replace(/\W+/g, '-')}.png`), true);
  await p.close();
}

try {
  const jobs = [];
  for (const dir of Object.keys(LANGS)) for (const page of PAGES) {
    for (const [i, width] of [320, 390, 820, 1024, 1280].entries()) for (const dark of [false, true]) jobs.push(['stable', dir, page, width, dark]);
    for (const state of ['none', 'beta']) jobs.push([state, dir, page, 390, false], [state, dir, page, 1280, true]);
  }
  await Promise.all(Array.from({length: 6}, async () => { for (let j; (j = jobs.shift());) await look(...j); }));
  // The repository's own documents are there.
  for (const u of outside) {
    const m = u.match(/^https:\/\/github\.com\/ctsite\/ChiriBridge32\/(?:blob|tree)\/main\/(.+)$/);
    if (m) ok(existsSync(join(ROOT, m[1])), 'a link into the repository', u);
    ok(u.startsWith('https://'), 'an address without https', u);
  }
  const map = readFileSync(join(tmp, 'none/sitemap.xml'), 'utf8'), places = [...map.matchAll(/<loc>([^<]+)</g)].map(m => m[1].replace(SITE, ''));
  ok(places.length === 6 && places.every(x => existsSync(join(tmp, 'none', x, 'index.html'))) && readFileSync(join(tmp, 'none/robots.txt'), 'utf8').includes(SITE + 'sitemap.xml'), 'the site map', places);
  // The question about analytics, at the site's own address: nothing of
  // Google's before a yes, and nothing after it was taken back.
  for (const [width, dark, lang] of [[320, false, 'en'], [390, true, 'zh-Hant'], [1280, false, 'en']]) {
    const p = await b.page({width, height: 844, dark, lang, calm: true}), t = T[lang], dir = lang === 'en' ? '' : 'zh-TW/', asked = [], who = `analytics ${width}`;
    await p.serve('https://', url => {
      asked.push(url);
      if (!url.startsWith(SITE)) return {body: ''};
      const f = join(tmp, 'beta', new URL(url).pathname, url.split(/[?#]/)[0].endsWith('/') ? 'index.html' : '');
      return existsSync(f) ? {body: readFileSync(f), type: TYPES[extname(f)]} : {status: 404, body: ''};
    });
    const google = () => asked.filter(u => !u.startsWith(SITE)), bar = `document.querySelector('.consent')`, go = async x => { await p.call('Page.navigate', {url: SITE + dir + x}); await p.until(`document.readyState==='complete'&&!!document.querySelector('footer')`, who); };
    const sent = () => p.run(`(window.dataLayer||[]).map(x=>[...x]).filter(x=>x[0]==='event').map(x=>x[1])`);
    await go('');
    await p.until(`!!${bar}`, 'the question');
    const r = await p.run(`(()=>{const [a,b]=[...${bar}.querySelectorAll('button')].map(e=>[e.getBoundingClientRect(),getComputedStyle(e)]);return {same:Math.abs(a[0].width-b[0].width)<1&&a[1].backgroundColor===b[1].backgroundColor&&a[1].color===b[1].color,h:a[0].height,wide:document.documentElement.scrollWidth-document.documentElement.clientWidth,text:${bar}.innerText}})()`);
    ok(r.same && r.h >= 44 && r.wide <= 0 && r.text.includes(t.ga_text), `${who}: both answers look the same`, r);
    ok(!(await p.run(FAINT)).length, `${who}: easy to read`, await p.run(FAINT));
    if (SHOTS) await p.shot(join(SHOTS, `consent-${width}.png`));
    await p.run(`window.scrollTo(0,1e6)`);
    await sleep(200);
    ok(await p.run(`[...document.querySelectorAll('footer a,footer button')].every(e=>!e.offsetParent||e.getBoundingClientRect().bottom<=${bar}.getBoundingClientRect().top+1||${width}>=760)`), `${who}: the page's end can be reached`);
    ok(!google().length && !await p.run('document.cookie'), `${who}: nothing before an answer`, google());
    await p.run(`${bar}.querySelector('[data-consent=denied]').click()`);
    await go('privacy/');
    await sleep(200);
    ok(!await p.run(`!!${bar}`) && !google().length, `${who}: no is kept`);
    await p.run(`document.querySelector('#website [data-consent-reset]').click()`);
    await p.until(`!!${bar}`, 'asked again');
    await p.run(`${bar}.querySelector('[data-consent=granted]').click()`);
    await p.until(`!!window.chbTrack`, 'allowed');
    await sleep(200);
    ok(google().length === 1 && google()[0] === 'https://www.googletagmanager.com/gtag/js?id=G-0000000000' && (await sent()).join() === 'page_view', `${who}: yes loads it once`, [google(), await sent()]);
    await p.run(`document.addEventListener('click',e=>e.preventDefault());document.querySelector('.repo').click()`);
    ok((await sent()).join() === 'page_view,link_click', `${who}: a link outside`, await sent());
    await p.run(`document.cookie='_ga=1;path=/;domain=chiribridge32.ctsite.cc';document.querySelector('footer [data-consent-reset]').click()`);
    ok(await p.run(`!window.chbTrack&&window['ga-disable-G-0000000000']===true&&!/_ga/.test(document.cookie)`), `${who}: taken back`);
    ok(!p.errors.length, `${who}: no script errors`, p.errors);
    await p.close();
  }
  // A first visit goes to the browser's language, one picked stays.
  const p = await b.page({lang: 'zh-TW', width: 1100});
  await p.call('Page.navigate', {url: `${HOST}/none/`});
  await p.until(`location.pathname==='/none/zh-TW/'&&document.readyState==='complete'`, 'the browser\'s language');
  await p.run(`document.querySelector('[data-lang=en]').click()`);
  await p.until(`location.pathname==='/none/'&&document.readyState==='complete'`, 'English');
  await sleep(400);
  ok(await p.run(`location.pathname==='/none/'`), 'the picked language stays');
} catch (e) { failed++; console.log('FAILED: ' + (e.stack || e)); }
await b.end();
server.close();
console.log(`${checks} checks, ${failed} failed`);
process.exit(failed ? 1 : 0);
