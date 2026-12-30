// SPDX-License-Identifier: GPL-3.0-or-later
//
// The website's pictures:
//
//     node tools/site_pictures.mjs [--links] [folder]
//
// writes site/assets/{map,more}-<language>-{light,dark}.webp, the bridge's
// page from tools/mock_server.py, 390 x 760 at twice the size, and
// og-<language>.png, which a link to the website shows elsewhere: its floor
// plan and headline, 1200 x 630. --links writes the latter only. Every name
// in them is made up. Run it when a robot's page or the floor plan looks
// different. Needs Chrome and Node 22.

import {execFileSync, spawn} from 'node:child_process';
import {mkdtempSync, readFileSync, rmSync, writeFileSync} from 'node:fs';
import {tmpdir} from 'node:os';
import {dirname, join} from 'node:path';
import {fileURLToPath} from 'node:url';
import {browser, sleep} from '../test/web/browser.mjs';

const ROOT = join(dirname(fileURLToPath(import.meta.url)), '..'), args = process.argv.slice(2), LINKS = args[0] === '--links' && !!args.shift(), OUT = args[0] || join(ROOT, 'site/assets');
const ROBOT = '#r/mockSaros10aaaaaaaaaa1', LANGS = JSON.parse(readFileSync(join(ROOT, 'i18n/languages.json'))).languages;
const b = await browser();
if (!LINKS) await Promise.all(LANGS.map(async ({code, html}, i) => {
  const port = 8061 + i, base = 'http://127.0.0.1:' + port;
  const m = spawn('python3', [join(ROOT, 'tools/mock_server.py'), '--port', port, '--names', code, '--scenario', 'mode=normal,admin=declined,vac=cleaning,speed=0'], {stdio: 'ignore'});
  process.on('exit', () => m.kill());
  for (let n = 0; ; n++) { try { if ((await fetch(base + '/')).ok) break; } catch (e) { if (n > 200) throw e; } await sleep(80); }
  for (const dark of [false, true]) {
    const p = await b.page({width: 390, height: 760, dark, lang: html, calm: true});
    await p.open(base + '/' + ROBOT);
    await p.until(`document.querySelectorAll('[data-a=nav][data-v$="/hist"] .t2').length===1&&document.querySelectorAll('[data-a=nav][data-v$="/sched"] .t2').length===1`, 'every row');
    await sleep(600);
    const shot = async name => {
      const {data} = await p.call('Page.captureScreenshot', {format: 'webp', quality: 82});
      writeFileSync(join(OUT, `${name}-${code}-${dark ? 'dark' : 'light'}.webp`), Buffer.from(data, 'base64'));
    };
    await shot('map');
    await p.run(`scrollTo(0,document.querySelector('[data-a=nav][data-v$="/dock"]').closest('.card').getBoundingClientRect().top+scrollY-64)`);
    await sleep(400);
    await shot('more');
    if (p.errors.length) throw new Error(p.errors[0]);
  }
  m.kill();
}));

const tmp = mkdtempSync(join(tmpdir(), 'chiri-pictures-'));
process.on('exit', () => rmSync(tmp, {recursive: true, force: true}));
execFileSync('python3', ['-B', join(ROOT, 'tools/build_site.py'), '--out', tmp], {stdio: ['ignore', 'pipe', 'pipe']});
const NAMED = `body{overflow:hidden}.skip,main>:not(.home),footer,.top>:not(.mark),.act,.say .sub,.tell{display:none}.top{position:absolute;left:0;top:0;min-height:0}.top .mark{font-size:25px}.top .mark img{width:46px;height:46px}
.wrap{width:1070px}.home{margin:0}.top{left:65px;top:24px}.plan{position:absolute;top:-6px}.say{top:112px;width:480px;z-index:1}.say h1{font-size:50px}.say p{font-size:19px}`;
await Promise.all(LANGS.map(async ({code, html, site}) => {
  const p = await b.page({width: 1200, height: 630, lang: html, calm: true}), motion = value => p.call('Emulation.setEmulatedMedia', {features: [{name: 'prefers-color-scheme', value: 'light'}, {name: 'prefers-reduced-motion', value}]});
  await p.call('Page.navigate', {url: 'file://' + join(tmp, site.dir, 'index.html')});
  await p.until(`document.readyState==='complete'&&!!document.getElementById('bot')`, 'the website');
  await p.run(`localStorage.setItem('lang','en');(s=>{s.textContent=${JSON.stringify(NAMED)};document.head.append(s)})(document.createElement('style'));document.fonts.ready.then(()=>true)`);
  // Two rooms are done, and the robot is halfway through the next.
  const tap = room => p.run(`document.querySelector('[data-room="${room}"]').dispatchEvent(new MouseEvent('click'))`);
  await tap(4);
  await sleep(1500);
  await motion('no-preference');
  await tap(0);
  await sleep(7000);
  await p.call('Emulation.setDeviceMetricsOverride', {width: 1200, height: 630, deviceScaleFactor: 1, mobile: false});
  const {data} = await p.call('Page.captureScreenshot', {format: 'png'});
  writeFileSync(join(OUT, `og-${code}.png`), Buffer.from(data, 'base64'));
  if (p.errors.length) throw new Error(p.errors[0]);
}));
await b.end();
process.exit(0);
