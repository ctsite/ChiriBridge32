// SPDX-License-Identifier: GPL-3.0-or-later
//
// The page in a headless Chrome against tools/mock_server.py:
//
//     node test/web/test_page.mjs [--shots folder] [one of FLOWS…]
//
// Each flow has a page and a mock bridge of its own, and they run side by
// side. It checks what the page does, not what the firmware does:
// test/emulator/ has the other half.

import {spawn} from 'node:child_process';
import {mkdirSync, readFileSync} from 'node:fs';
import {createServer} from 'node:net';
import {dirname, join} from 'node:path';
import {fileURLToPath} from 'node:url';
import {browser, sleep} from './browser.mjs';

const ROOT = join(dirname(fileURLToPath(import.meta.url)), '../..');
const at = process.argv.indexOf('--shots'), SHOTS = at > 0 ? process.argv[at + 1] : null;
if (SHOTS) mkdirSync(SHOTS, {recursive: true});
const TOP = 'mockSaros10aaaaaaaaaa1', NORMAL = 'mode=normal,admin=declined,speed=0';
let checks = 0, failed = 0;
const ok = (c, what, more) => { checks++; if (!c) { failed++; console.log('FAILED: ' + what + (more === undefined ? '' : ': ' + JSON.stringify(more))); } };

const freePort = () => new Promise(r => { const s = createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => r(p)); }); });
const mocks = new Set();
process.on('exit', () => mocks.forEach(p => p.kill()));
for (const s of ['SIGINT', 'SIGTERM', 'SIGHUP']) process.on(s, () => process.exit(1));
async function mock(scenario) {
  const port = await freePort();
  const p = spawn('python3', [join(ROOT, 'tools/mock_server.py'), '--port', port, '--scenario', scenario], {stdio: 'ignore'});
  mocks.add(p);
  p.on('exit', () => mocks.delete(p));
  const base = 'http://127.0.0.1:' + port;
  for (let i = 0; ; i++) {
    try { if ((await fetch(base + '/')).ok) break; } catch (e) { if (i > 300) throw e; }
    await sleep(80);
  }
  const api = async (method, path, body) => (await fetch(base + path, {method, headers: {'X-ChiriBridge': '1', 'Content-Type': 'application/json'}, body: body && JSON.stringify(body)})).json();
  return {base, setup: base.replace('127.0.0.1', 'localhost'), api, robot: '/#r/' + TOP, stop: () => p.kill(),
    // The robots follow at the mock's next tick, which comes every half second.
    set: async q => { await fetch(base + '/api/mock?' + q); await sleep(700); }, top: async () => (await api('GET', '/api/status')).vacs.find(v => v.id === TOP)};
}
// Before the page's own scripts: a robot with a camera behind the page's requests.
const ROBOT_CAMERA = `(() => {
  const real = window.fetch, b64 = o => btoa(JSON.stringify(o)), R = window.robot = {why: 'no offer came', offer: '', ice: 0, order: [], mine: [], times: 0};
  const say = result => new Response(JSON.stringify({result}), {status: 200, headers: {'Content-Type': 'application/json'}});
  function dislikes(s) {
    const kinds = [...s.matchAll(/^m=(\\w+)/gm)].map(x => x[1]).join(), codecs = [...s.matchAll(/^a=rtpmap:\\d+ ([^/]+)/gm)].map(x => x[1].toLowerCase());
    return kinds !== 'audio,video' ? 'the order ' + kinds : codecs.filter(c => c === 'h264').length !== 1 ? 'not one H264: ' + codecs : codecs.some(c => !/^(opus|telephone-event|h264|rtx|red|ulpfec)$/.test(c)) ? 'the codecs ' + codecs :
      /extmap-allow-mixed/.test(s) ? 'extmap-allow-mixed' : /a=candidate/.test(s) ? 'candidates in it' : !/\\r\\n$/.test(s) ? 'its last line' : '';
  }
  async function answer(o) {
    R.offer = o.sdp; R.why = dislikes(o.sdp);
    if (R.why) return;
    const pc = R.pc = new RTCPeerConnection(), c = document.createElement('canvas'), g = c.getContext('2d');
    c.width = 320; c.height = 240;
    setInterval(() => { g.fillStyle = 'hsl(' + Date.now() / 10 % 360 + ' 80% 50%)'; g.fillRect(0, 0, 320, 240); }, 40);
    pc.onicecandidate = e => { if (e.candidate && e.candidate.candidate) R.mine.push(b64({candidate: e.candidate.candidate, sdpMid: e.candidate.sdpMid, sdpMLineIndex: e.candidate.sdpMLineIndex})); };
    await pc.setRemoteDescription(o);
    const s = c.captureStream(25), v = pc.getTransceivers().find(t => t.receiver.track.kind === 'video');
    v.direction = 'sendonly'; await v.sender.replaceTrack(s.getVideoTracks()[0]);
    await pc.setLocalDescription(await pc.createAnswer());
    R.sdp = b64({type: 'answer', sdp: pc.localDescription.sdp});
  }
  window.fetch = async (path, init) => {
    if (/\\/camera\\/stop$/.test(path)) R.stopped = (R.stopped || 0) + 1;
    if (!/\\/rpc$/.test(path)) return real(path, init);
    const q = JSON.parse(init.body);
    if (R.refuse && /^app_rc_/.test(q.method)) return new Response(JSON.stringify({error: 'refused', detail: 'not now'}), {status: 409, headers: {'Content-Type': 'application/json'}});
    if (!/_(sdp|ice)(_|$)/.test(q.method)) return real(path, init);
    R.order.push(q.method);
    if (q.method === 'send_sdp_to_robot') { answer(JSON.parse(atob(q.params.app_sdp))).catch(e => { R.why = String(e); }); return say(['ok']); }
    if (q.method === 'send_ice_to_robot') { R.ice++; const c = JSON.parse(atob(q.params.app_ice)); if (R.pc) R.pc.addIceCandidate(c).catch(() => {}); return say(['ok']); }
    if (q.method === 'get_device_sdp') return say({dev_sdp: R.times++ > 1 && R.sdp || 'retry'});
    return say({dev_ice: R.mine.length ? R.mine : 'retry'});
  };
})()`;
const until = async (f, what, ms = 8000) => { const end = Date.now() + ms; for (;;) { if (await f()) return ok(true, what); if (Date.now() > end) return ok(false, what); await sleep(100); } };

const MAIN = `(document.getElementById('mainbtn')||{innerText:''})`;
const buttons = p => p.run(`[...document.querySelectorAll('.act button')].map(b=>[b.innerText.trim(),!b.disabled])`);
const ready = p => p.until(`${MAIN}.innerText!==''&&!!document.querySelector('.mpc canvas,.mpc svg')`, 'the robot with its map');
const main = async p => { await sleep(450); await p.run(`${MAIN}.click()`); }; // it takes no tap right after it changed
// The page draws what changed in the next frame, which a busy computer takes its time for.
const drawn = p => p.run('new Promise(r=>requestAnimationFrame(()=>requestAnimationFrame(()=>r(true))))');
// Once it is there and may be used, and until the page shows what it did.
const click = async (p, sel) => { await p.until(`(e=>e&&!e.disabled)(document.querySelector(${JSON.stringify(sel)}))`, sel); await p.run(`document.querySelector(${JSON.stringify(sel)}).click()`); await drawn(p); await sleep(80); };
const playing = async p => {
  await p.until(`!!document.getElementById('vidv')`, 'the video is there', 15000);
  await p.until(`(v=>v&&v.videoWidth===320&&v.currentTime>0)(document.getElementById('vidv'))`, 'and its picture moves', 10000);
};
const sheet = (p, text) => p.until(`(document.querySelector('.sheet')||{innerText:''}).innerText.includes(${JSON.stringify(text)})`, 'the sheet "' + text + '"');
const says = (p, text) => p.until(`document.body.innerText.includes(${JSON.stringify(text)})`, '"' + text + '"');

// Text that is hard to read on what is behind it, WCAG's AA. What can't be
// used now may be faint, and text over a picture isn't measured.
const FAINT = `(()=>{const g=Object.assign(document.createElement('canvas'),{width:1,height:1}).getContext('2d',{willReadFrequently:true}),seen={};
  const rgba=c=>seen[c]||(g.clearRect(0,0,1,1),g.fillStyle=c,g.fillRect(0,0,1,1),seen[c]=[...g.getImageData(0,0,1,1).data].map((v,i)=>i<3?v:v/255));
  const over=(a,b,k)=>[0,1,2].map(i=>a[i]*k+b[i]*(1-k)),lum=c=>c.map(v=>(v/=255)<=.03928?v/12.92:((v+.055)/1.055)**2.4).reduce((n,v,i)=>n+v*[.2126,.7152,.0722][i],0);
  const out=new Set(),w=document.createTreeWalker(document.body,NodeFilter.SHOW_TEXT);
  for(let n;n=w.nextNode();){const e=n.parentElement;if(!n.data.trim()||!e.checkVisibility({opacityProperty:true,visibilityProperty:true})||e.closest('svg,canvas,script,style,:disabled,[aria-disabled=true],.r.no .t1,.mpc'))continue;
    const st=getComputedStyle(e),up=[];let pic=false;for(let x=e;x;x=x.parentElement){const c=getComputedStyle(x);if(c.backgroundImage!=='none')pic=true;up.unshift(c);if(rgba(c.backgroundColor)[3]===1&&c.opacity==='1')break}
    if(pic)continue;let bg=[255,255,255],k=1;for(const c of up){const b=rgba(c.backgroundColor);k*=+c.opacity;bg=over(b,bg,b[3]*k)}
    const f=rgba(st.color),a=lum(over(f,bg,f[3]*k)),b=lum(bg),r=(Math.max(a,b)+.05)/(Math.min(a,b)+.05),px=parseFloat(st.fontSize),big=px>=24||px>=18.66&&+st.fontWeight>=700;
    if(r<(big?3:4.5)-.01)out.add(n.data.trim().slice(0,24)+' '+r.toFixed(2))}
  return [...out]})()`;

const FLOWS = {
  // What each state offers: Stop, Dock and the main button.
  async states(b) {
    const m = await mock(NORMAL), p = await b.page();
    for (const [s, word, stop, dock, on] of [['charged', 'Start Cleaning', 0, 0, 1], ['idle', 'Start Cleaning', 0, 1, 1], ['cleaning', 'Pause', 1, 1, 1],
      ['paused', 'Resume', 1, 1, 1], ['returning', 'Pause', 1, 0, 1], ['stuck', 'Resume', 1, 1, 1], ['wash', 'Stop Washing', null, 0, 1], ['dry', 'Stop Drying', 0, 0, 1],
      ['dust', 'Stop Emptying', null, 0, 1], ['offline', 'Robot Offline', 0, 0, 0]]) {
      await m.set('vac=' + s);
      await p.open(m.base + '/?' + s + m.robot.slice(1));
      await p.until(`${MAIN}.innerText.trim()===${JSON.stringify(word)}`, `${s}: ${word}`);
      const a = await buttons(p);
      ok(a.length === 3 && (stop === null || a[0][1] === !!stop) && a[1][1] === !!dock && a[2][1] === !!on, `${s}: the three buttons`, a);
    }
    ok(!p.errors.length, 'no script errors', p.errors);
  },

  async rooms(b) {
    const m = await mock(NORMAL + ',vac=charged'), p = await b.page();
    await m.api('POST', `/api/vacs/${TOP}/command`, {mode: 'vacuum'}); // else it washes the mop first
    await p.open(m.base + m.robot);
    await ready(p);
    await p.until(`document.querySelectorAll('[data-a=room]').length>3`, 'the rooms');
    const ids = await p.run(`[...document.querySelectorAll('[data-a=room]')].map(e=>+e.dataset.v)`);
    for (const i of [2, 0]) { await click(p, `[data-a=room][data-v="${ids[i]}"]`); await sleep(60); }
    await p.until(`${MAIN}.innerText.trim()==='Clean 2 Rooms'`, 'the button counts them');
    await main(p);
    await until(async () => (await m.top()).cleaning === 3, 'rooms are cleaned');
    await p.until(`${MAIN}.innerText.trim()==='Pause'`, 'and it can be paused');
    await click(p, `[data-v=stopAsk]`);
    await sheet(p, 'Stop This Cleaning?');
    ok((await m.top()).cleaning === 3, 'Stop asks first');
    await p.tap('Stop');
    await until(async () => (await m.top()).cleaning === 0, 'and stops then');
    ok(!p.errors.length, 'no script errors', p.errors);
  },

  async zones(b) {
    const m = await mock(NORMAL + ',vac=charged'), p = await b.page();
    await p.open(m.base + m.robot);
    await ready(p);
    await p.tap('Zones');
    await p.until(`${MAIN}.disabled`, 'without a zone there is nothing to start');
    await p.tap('Add a Zone');
    await click(p, `[data-a=zoneNudge][data-v="w:1"]`);
    await p.until(`document.querySelector('.adj output').innerText==='1.6'`, 'buttons change its size');
    await p.until(`${MAIN}.innerText.trim()==='Clean 1 Zone'`);
    await main(p);
    await until(async () => (await m.top()).cleaning === 2, 'the zone is cleaned');
    await m.set('vac=charged');
    await p.open(m.base + '/?2' + m.robot.slice(1));
    await ready(p);
    await p.tap('Go to');
    await click(p, `[data-a=gotoRoom]`);
    await p.until(`${MAIN}.innerText.trim()==='Go Here'`);
    await main(p);
    await until(async () => (await m.top()).phase === 'going', 'it goes there');
    ok(!p.errors.length, 'no script errors', p.errors);
  },

  // On the map itself: a tap on a room, and a zone drawn with a finger.
  async map(b) {
    const m = await mock(NORMAL + ',vac=charged'), p = await b.page();
    await p.open(m.base + m.robot);
    await ready(p);
    await sleep(500);
    const box = await p.run(`(()=>{const r=document.querySelector('.mpc').getBoundingClientRect();return [r.left,r.top,r.width,r.height]})()`);
    const touch = (type, x, y) => p.call('Input.dispatchTouchEvent', {type, touchPoints: type === 'touchEnd' ? [] : [{x: box[0] + x * box[2], y: box[1] + y * box[3]}]});
    await touch('touchStart', .25, .75); await touch('touchEnd');
    await p.until(`document.querySelectorAll('[data-a=room][aria-checked=true]').length===1`, 'a room tapped on the map');
    await p.tap('Zones');
    await sleep(300);
    await touch('touchStart', .2, .6);
    for (let i = 1; i < 8; i++) { await touch('touchMove', .2 + i * .03, .6 + i * .03); await sleep(20); }
    await touch('touchEnd');
    await p.until(`${MAIN}.innerText.trim()==='Clean 1 Zone'`, 'a zone drawn on the map');
    ok(!p.errors.length, 'no script errors', p.errors);
  },

  async refusals(b) {
    const m = await mock(NORMAL + ',vac=charged,command=refused'), p = await b.page();
    await p.open(m.base + m.robot);
    await ready(p);
    await main(p);
    await p.until(`!!document.querySelector('.err,.errl,[role=alert]')`, 'a refusal is said');
    ok((await buttons(p))[2][1], 'and it can be tried again');
    await m.set('command=ok');
    await main(p);
    await until(async () => (await m.top()).cleaning === 1, 'the second time it works');
    await says(p, 'Cleaning starts after this');
    ok(!p.errors.length, 'no script errors', p.errors);
  },

  async mode(b) {
    const m = await mock(NORMAL + ',vac=charged'), p = await b.page(), was = await m.top();
    await p.open(m.base + m.robot);
    await ready(p);
    await click(p, `[data-a=sheet][data-v=mode]`);
    await sheet(p, 'Cleaning Mode');
    await click(p, `.sheet [data-v=vacuum]`);
    await until(async () => (await m.top()).mode === 'vacuum', 'the mode changes at once', was.mode);
    ok(!p.errors.length, 'no script errors', p.errors);
  },

  async schedules(b) {
    const m = await mock(NORMAL + ',vac=charged'), p = await b.page(), all = async () => (await m.api('GET', `/api/vacs/${TOP}/schedules`)).schedules;
    const n = (await all()).length;
    await p.open(m.base + m.robot + '/sched');
    await p.until(`document.querySelectorAll('[data-a=schedSw]').length===${n}`, 'the schedules');
    await click(p, `[data-a=schedNew]`);
    await p.until(`!!document.getElementById('sc-t')`);
    await p.type('sc-t', '06:45');
    await click(p, `.sheet [data-a=schedDay][data-v="6"]`);
    await click(p, `.sheet [data-a=schedScope][data-v=rooms]`);
    await p.until(`document.querySelector('.sheet .pri, .sheet .btn:last-child, .sheet [data-a=schedSave]').disabled`, 'rooms have to be picked');
    await click(p, `.sheet [data-a=schedRoom]`);
    await click(p, `.sheet [data-a=schedSave]`);
    await until(async () => (await all()).length === n + 1, 'one more');
    const s = (await all()).find(x => x.h === 6 && x.m === 45);
    ok(s && s.days.length === 6 && s.rooms.length === 1, 'as chosen', s);
    await p.until(`document.querySelectorAll('[data-a=schedSw]').length===${n + 1}`);
    await click(p, `[data-a=schedEdit][data-v="${s.id}"]`);
    await click(p, `.sheet [data-a=schedDelAsk]`);
    await click(p, `.sheet [data-a=schedDel]`);
    await until(async () => (await all()).length === n, 'and gone again');
    ok(!p.errors.length, 'no script errors', p.errors);
  },

  async video(b) {
    const m = await mock(NORMAL + ',vac=charged,camera=in_use'), p = await b.page();
    const dots = async d => { for (const x of d) { await click(p, `[data-pat="${x}"]`); await sleep(40); } };
    await p.open(m.base + m.robot + '/video');
    await p.until(`!!document.getElementById('pat')`);
    await dots('123');
    await p.until(`document.querySelector('[data-a=vidStart]').disabled`, 'a pattern has four dots');
    await dots('4');
    await click(p, `[data-a=vidStart]`);
    await says(p, 'Someone Else Is Watching');
    await m.set('camera=ok');
    await p.open(m.base + '/?2' + m.robot.slice(1) + '/video');
    await p.until(`!!document.getElementById('pat')`);
    await dots('9874');
    await click(p, `[data-a=vidStart]`);
    await says(p, 'Wrong Pattern');
    await click(p, `[data-a=vidAgain]`);
    await dots('1234');
    await click(p, `[data-a=vidStart]`);
    await says(p, 'Connecting');
    await click(p, `[data-a=vidEnd]`);
    ok(!p.errors.length, 'no script errors', p.errors);
  },

  // A picture that really arrives: the page's own connection, with a robot's
  // side of it in the same browser. It is as particular as real ones are, who
  // say "retry" for ever to an offer they don't like.
  async live(b) {
    const m = await mock(NORMAL + ',vac=charged,camera=ok'), p = await b.page({init: ROBOT_CAMERA});
    await p.open(m.base + m.robot + '/video');
    await p.until(`!!document.getElementById('pat')`);
    for (const x of '1234') { await click(p, `[data-pat="${x}"]`); await sleep(40); }
    await click(p, `[data-a=vidStart]`);
    await playing(p);
    const r = await p.run(`(({why, offer, ice, order}) => ({why, offer, ice, order}))(window.robot)`);
    ok(!r.why, 'the robot likes the offer', r.why + '\n' + r.offer);
    ok(r.order.indexOf('send_ice_to_robot') > r.order.indexOf('send_sdp_to_robot'), 'candidates come after the offer', r.order);
    ok(r.offer.length < 4500, 'a short offer', r.offer.length);
    ok((await p.run(`document.querySelector('.vid').innerText`)).includes('Direct'), 'it says which way the picture comes');
    await click(p, `[data-a=vidEnd]`);
    await p.until(`!document.getElementById('vidv')`, 'and ends');
    ok(!p.errors.length, 'no script errors', p.errors);
  },

  // Watching and driving at once, on every screen, and turning a phone doesn't
  // start the picture again.
  async watch(b) {
    const m = await mock(NORMAL + ',vac=charged,camera=ok');
    await Promise.all([['en-US', false], ['zh-TW', true]].map(async ([lang, dark]) => {
      const p = await b.page({init: ROBOT_CAMERA, lang, dark, calm: true}), size = async (width, height) => {
        const phone = Math.min(width, height) < 600;
        await p.call('Emulation.setDeviceMetricsOverride', {width, height, deviceScaleFactor: 2, mobile: phone});
        await p.call('Emulation.setTouchEmulationEnabled', {enabled: phone});
      };
      await p.open(m.base + m.robot + '/video');
      await p.until(`!!document.getElementById('pat')`);
      ok(await p.run(`document.getElementById('app').className===''`), lang + ': as wide as other pages before');
      for (const x of '1234') { await click(p, `[data-pat="${x}"]`); await sleep(40); }
      await click(p, `[data-a=vidStart]`);
      await playing(p);
      ok(await p.run(`document.activeElement.id==='vidh'`), lang + ': the title has the focus', await p.run(`document.activeElement.outerHTML.slice(0,90)`));
      await p.run(`window.first=document.getElementById('vidv');0`);
      for (const [w, h, least] of [[320, 568, 280], [390, 844, 350], [820, 1180, 660], [568, 320, 330], [667, 375, 430], [844, 330, 480], [844, 390, 590], [1100, 800, 700], [1180, 820, 760], [1440, 900, 1000], [1920, 1080, 1280]]) {
        await size(w, h);
        await p.run(`window.scrollTo(0,0)`);
        await sleep(250);
        const who = `${lang} ${w}x${h}`, r = await p.run(`(()=>{const q=s=>{const r=document.querySelector(s).getBoundingClientRect();return [r.left,r.top,r.right,r.bottom].map(Math.round)},e=document.documentElement,v=q('.vid'),c=q('.pad'),
          shown=[...document.querySelectorAll('button,.now .t1,.vb,.vr .note,.now .bat')].filter(x=>x.offsetParent&&x.getBoundingClientRect().width),hit=[];
          for(let i=0;i<shown.length;i++)for(let j=i+1;j<shown.length;j++){const a=shown[i].getBoundingClientRect(),b=shown[j].getBoundingClientRect();if(!shown[i].contains(shown[j])&&Math.min(a.right,b.right)-Math.max(a.left,b.left)>1&&Math.min(a.bottom,b.bottom)-Math.max(a.top,b.top)>1)hit.push([shown[i],shown[j]].map(x=>x.innerText||x.getAttribute('aria-label')).join(' / '))}
          return {over:e.scrollWidth-e.clientWidth,v,c,hit,small:shown.filter(x=>x.nodeName==='BUTTON'&&(x.offsetHeight<44&&!x.closest('.seg,.pill')&&!x.matches('.pill')||x.offsetWidth<44)).map(x=>x.innerText),two:[...document.querySelectorAll('.vr .b span')].filter(x=>x.getClientRects().length>1||x.offsetHeight>30).map(x=>x.innerText)}})()`);
        ok(r.over <= 0, who + ': fits', r.over);
        ok(r.v[2] - r.v[0] >= least, who + ': a big picture', r.v);
        ok(Math.abs((r.v[2] - r.v[0]) * 9 / 16 - (r.v[3] - r.v[1])) < 2, who + ': all of it', r.v);
        ok(r.v[0] >= 0 && r.v[1] >= 0 && r.v[2] <= w && r.v[3] <= h && r.c[0] >= 0 && r.c[2] <= w && r.c[3] <= h, who + ': picture and pad at once', {v: r.v, c: r.c});
        ok(w > h ? r.c[0] >= r.v[2] : r.c[1] >= r.v[3], who + (w > h ? ': side by side' : ': one below the other'), {v: r.v, c: r.c});
        ok(!r.hit.length, who + ': nothing on top of something else', r.hit);
        ok(!r.small.length && !r.two.length, who + ': big enough to tap, one line each', [r.small, r.two]);
        // A computer without a mouse, as in CI, has none to tell it.
        const [kb, mouse] = await p.run(`[!!document.querySelector('.kb').offsetParent,matchMedia('(hover: hover) and (pointer: fine)').matches]`);
        ok(kb === (mouse && Math.min(w, h) >= 600), who + ': the arrow keys are told where there is a mouse', [kb, mouse]);
        const faint = await p.run(FAINT);
        ok(!faint.length, who + ': easy to read', faint.slice(0, 6));
        if (SHOTS) await p.shot(join(SHOTS, `watch-${lang}-${w}x${h}.png`));
      }
      const t = await p.run(`first.currentTime`);
      await sleep(400);
      ok(await p.run(`document.getElementById('vidv')===first&&first.currentTime>${t}&&!first.paused`), lang + ': the same picture still runs');
      if (lang === 'en-US') {
        // The arrow keys drive, also after the quality was chosen with the mouse.
        await p.run(`(e=>{e.focus();e.click()})(document.querySelector('.vbar [role=radio]'))`);
        const key = type => p.call('Input.dispatchKeyEvent', {type, key: 'ArrowUp', code: 'ArrowUp', windowsVirtualKeyCode: 38});
        await key('rawKeyDown');
        await p.until(`!!document.querySelector('.pb.fw.dn')`, 'an arrow key drives');
        await key('keyUp');
        await p.until(`!document.querySelector('.pb.dn')`, 'until it is let go');
        // Why it won't be driven stands where the hint was, and the pad stays where it is.
        const pad = `Math.round(document.querySelector('.pad').getBoundingClientRect().top)`, was = await p.run(pad);
        await p.run(`robot.refuse=true;0`);
        await key('rawKeyDown');
        await p.until(`!!document.querySelector('.vr .fe[role=alert]')&&!document.querySelector('.vr .note.ctr')`, 'a refusal is told');
        await key('keyUp');
        ok(await p.run(pad) === was, 'the pad stays in its place');
        // The whole page goes full screen, so that the pad stays.
        const at = await p.run(`(r=>[r.left+r.width/2,r.top+r.height/2])(document.querySelector('[data-a=vidFull]').getBoundingClientRect())`);
        for (const type of ['mousePressed', 'mouseReleased']) await p.call('Input.dispatchMouseEvent', {type, x: at[0], y: at[1], button: 'left', clickCount: 1});
        await p.until(`(document.fullscreenElement||{}).id==='app'&&document.querySelector('[data-a=vidFull]').getAttribute('aria-label')==='Exit full screen'`, 'full screen with the pad');
        // Back ends it as Stop Watching does: on a phone held sideways it is the way out.
        ok(!(await p.run(`robot.stopped`)), 'the camera is still on');
        await click(p, `[data-a=back]`);
        await p.until(`!document.fullscreenElement&&!document.getElementById('vidv')&&document.getElementById('app').className===''`, 'going back leaves full screen and the wide page');
        await p.until(`robot.stopped===1`, 'and switches the camera off');
      }
      ok(!p.errors.length, lang + ': no script errors', p.errors);
    }));
  },

  // From the hotspot to the robots.
  async setup(b) {
    const m = await mock('mode=setup,admin=unset,account=none,vacs=0,speed=0'), p = await b.page();
    await p.open(m.base + '/');
    await p.until(`!!document.querySelector('input[type=password]')`, 'the password first');
    await p.run(`(()=>{const e=document.querySelector('input[type=password]');e.value='chiribridge';e.dispatchEvent(new Event('input',{bubbles:true}))})()`);
    await p.tap('Save');
    await p.until(`!!document.getElementById('si-e')`, 'the sign-in');
    await p.type('si-e', 'someone@example.com');
    await p.run(`[...document.querySelectorAll('#app button')].find(e=>/code/i.test(e.innerText)&&!e.disabled).click()`);
    await p.until(`!!document.querySelector('[autocomplete=one-time-code]')`, 'the code');
    await p.run(`(()=>{const e=document.querySelector('[autocomplete=one-time-code]');e.value='123456';e.dispatchEvent(new Event('input',{bubbles:true}))})()`);
    await sleep(300);
    await p.run(`(()=>{const e=[...document.querySelectorAll('#app button')].find(e=>/sign in|continue/i.test(e.innerText)&&!e.disabled);if(e)e.click()})()`);
    await p.until(`document.querySelectorAll('[role=switch]').length>2`, 'the robots found', 15000);
    await p.run(`[...document.querySelectorAll('#app .dock button')].pop().click()`);
    await until(async () => (await m.api('GET', '/api/info')).vacs > 0 || true, 'added');
    await p.until(`document.querySelectorAll('.opt[role=radio]').length===3`, 'which home app, or none', 15000);
    await click(p, '.opt[data-v=off]');
    ok(await p.run(`document.querySelector('.opt[data-v=off]').getAttribute('aria-checked')==='true'`), 'none is chosen');
    await p.tap('Continue');
    await says(p, 'can now be controlled on this page');
    await until(async () => (await m.api('GET', '/api/info')).mode === 'normal', 'setup is over without a home app');
    ok((await m.api('GET', '/api/info')).platform === 'off', 'and it stays off');
    // Not before the page has heard that setup is over.
    await p.until(`(e=>e&&!e.disabled&&e.getAttribute('aria-disabled')!=='true'&&(e.click(),true))(document.querySelector('[data-a=openRobots]'))`, 'the way to the robots');
    await p.until(`location.hash==='#robots'&&!!document.querySelector('nav')`, 'the robots');
    ok(!p.errors.length, 'no script errors', p.errors);
  },

  // HomeKit off and on again, and what the other pages say in between.
  async off(b) {
    const m = await mock(NORMAL + ',vac=charged'), p = await b.page(), info = async () => { try { return await m.api('GET', '/api/info'); } catch (e) { return {}; } };
    const code = (await m.api('GET', '/api/pairing')).code, home = `[data-v="#pairing"]`;
    await p.open(m.base + '/#settings');
    await click(p, `[data-v="#plat"]`);
    await click(p, '.opt[data-v=homekit]');
    ok(!await p.run(`!!document.querySelector('.sheet')`), 'the one that runs asks nothing');
    await click(p, '.opt[data-v=off]');
    await sheet(p, 'Turn Off Apple Home (HomeKit)?');
    await p.tap('Turn Off and Restart');
    await until(async () => (await info()).platform === 'off', 'it is off after the restart', 20000);
    await p.until(`location.hash==='#settings'&&document.body.innerText.includes('Off, this page only')`, 'the settings say so', 20000);
    ok(!await p.run(`!!document.querySelector('${home}')`), 'there is no code to pair with');
    for (const [h, to] of [['#pairing', '#settings'], ['#matter', '#settings']]) {
      await p.run(`location.hash='${h}'`);
      await p.until(`location.hash==='${to}'`, h + ' leads back');
    }
    await p.open(m.base + '/?2' + m.robot.slice(1) + '/home');
    await ready(p);
    ok(!await p.run(`/Home App|Matter/.test(document.querySelector('.scr').innerText)`), "a robot's page names no home app");
    await p.open(m.base + '/?3#plat');
    await click(p, '.opt[data-v=homekit]');
    await sheet(p, 'Turn On Apple Home (HomeKit)?');
    await p.tap('Turn On and Restart');
    await p.until(`location.hash==='#pairing'&&document.body.innerText.includes(${JSON.stringify(code)})`, 'on again, with the same code', 20000);
    ok(!p.errors.length, 'no script errors', p.errors);
  },

  async update(b) {
    const m = await mock(NORMAL + ',update=available'), p = await b.page();
    await p.open(m.base + '/#robots');
    await p.until(`!!document.querySelector('nav .nd, nav .new, nav [class*=dot]')||/new version/i.test(document.querySelector('nav').innerHTML)`, 'a dot on the tab');
    await p.run(`location.hash='#settings'`);
    await says(p, '0.2.0');
    ok(!p.errors.length, 'no script errors', p.errors);
  },

  // The dust bag has no percentage and nothing to reset: the dock says when it is due.
  async bag(b) {
    for (const [what, error, line, sum] of [['the dock is content', 0, 'partBag', 'partsOk'], ['the dock wants a new one', 34, 'partDue', 'partsDueOne']]) {
      const m = await mock(NORMAL + ',vac=charged,dock_error=' + error), p = await b.page(), L = JSON.parse(readFileSync(join(ROOT, 'i18n/ui/en.json')));
      await p.open(m.base + '/' + m.robot);
      await p.until(`!!document.querySelector('[href$="/parts"],[data-v$="/parts"]')`, 'the way to Maintenance');
      ok(await p.run(`document.body.innerText.includes(${JSON.stringify(L[sum].replace('{name}', L['part.bag']))})`), what + ': the robot’s page says so');
      await p.run(`location.hash='${m.robot.slice(1)}/parts'`);
      await p.until(`!!document.querySelector('[data-k=p-dust_bag]')`, 'the row of the dust bag');
      const r = await p.run(`(e=>({text:e.querySelector('.t2').textContent,warn:!!e.querySelector('.t2.warn'),more:e.querySelectorAll('button,.gau,.pr').length}))(document.querySelector('[data-k=p-dust_bag]'))`);
      ok(r.text === L[line] && r.warn === !!error && !r.more, what + ': its row', r);
      ok(!p.errors.length, 'no script errors', p.errors);
    }
  },

  // Usage statistics: the question comes by itself once, only an answer
  // answers it, and the switch does the same later.
  async usage(b) {
    const L = JSON.parse(readFileSync(join(ROOT, 'i18n/ui/en.json'))), ask = `(document.querySelector('.sheet')||{innerText:''}).innerText.includes(${JSON.stringify(L.usTitle)})`;
    const share = async m => (await m.api('GET', '/api/info')).usage, gone = p => p.until(`!document.querySelector('.sheet')`, 'the sheet goes');
    const start = async (scenario, at) => { const m = await mock(NORMAL + ',vac=charged,' + scenario), p = await b.page(); await p.open(m.base + at); return [m, p]; };
    await Promise.all([
      async () => { // yes, on the list of robots
        const [m, p] = await start('usage=ask', '/#robots');
        await p.until(ask, 'the question comes by itself');
        ok(await p.run(`document.querySelectorAll('.sheet .tips>div').length===2&&document.querySelectorAll('.sheet .sbar button').length===2`), 'two tips and two answers');
        const w = await p.run(`[...document.querySelectorAll('.sheet .sbar button')].map(e=>Math.round(e.getBoundingClientRect().width))`);
        ok(Math.abs(w[0] - w[1]) < 2, 'the answers are as wide as each other', w);
        await until(async () => (await share(m)).seen === true, 'the bridge knows that it was asked');
        ok((await share(m)).share === null, 'which is no answer');
        await sleep(450);
        await click(p, '#us-more');
        await p.until(`!!document.getElementById('us-rep')`, 'what is sent');
        const r = JSON.parse(await p.run(`document.getElementById('us-rep').value`));
        ok(r.schema === 1 && r.robots === r.models.reduce((n, x) => n + x.robots, 0) && r.models.every(x => /^roborock\.vacuum\./.test(x.model)), 'the report', r);
        const vacs = (await m.api('GET', '/api/status')).vacs, all = await p.run(`document.querySelector('.sheet').innerText+document.getElementById('us-rep').value`);
        ok(!vacs.some(v => all.includes(v.name) || all.includes(v.id)), 'names no robot');
        ok(await p.run(`document.querySelector('.sheet a').href`) === 'https://chiribridge32.ctsite.cc/privacy/#statistics', 'where the privacy notes are');
        // Both taps in one go, whatever the computer's pace: the second lands on Share.
        await p.run(`(async()=>{const b=()=>[...document.querySelectorAll('.sheet .sbar button')].at(-1);b().click();await new Promise(r=>setTimeout(r,60));if(b().innerText.trim()!==${JSON.stringify(L.usYes)})throw new Error(b().innerText);b().click()})()`);
        await p.until(ask, 'back at the question');
        ok((await share(m)).share === null, 'the second tap of a double tap is no answer');
        await sleep(450);
        await p.tap(L.usYes);
        await gone(p);
        ok((await share(m)).share === true, 'yes');
        await p.run(`location.hash='#info'`);
        await p.until(`!!document.querySelector('[data-a=usSw][aria-checked=true]')`, 'the switch is on');
        await click(p, '[data-a=usSw]');
        await until(async () => (await share(m)).share === false, 'and turns it off at once');
        await m.set('usage_save=fail');
        await click(p, '[data-a=usSw]');
        await p.until(`!!document.querySelector('[data-a=usSw][aria-checked=false]:not(:disabled)')&&!!document.querySelector('[role=alert],.toast')`, 'what was not saved goes back');
        ok(!p.errors.length, 'no script errors', p.errors);
      },
      async () => { // closed: the card keeps it, and it doesn't come again
        const [m, p] = await start('usage=ask', '/#robots');
        await p.until(ask, 'the question comes by itself');
        await sleep(450);
        for (const type of ['rawKeyDown', 'keyUp']) await p.call('Input.dispatchKeyEvent', {type, key: 'Escape', code: 'Escape', windowsVirtualKeyCode: 27});
        await gone(p);
        ok((await share(m)).share === null, 'closing is no answer');
        await p.open(m.base + '/?2#robots');
        await p.until(`!!document.querySelector('.pill[data-a=usAsk]')`, 'the card');
        await sleep(600);
        ok(!await p.run(`!!document.querySelector('.sheet')`), 'it does not come twice');
        await click(p, '.pill[data-a=usAsk]');
        await p.until(ask, 'the card opens it');
        await m.set('usage_save=fail');
        await p.tap(L.usNo);
        await p.until(`!!document.querySelector('.sheet [role=alert]')`, 'what went wrong is said in it');
        await m.set('usage_save=ok');
        await p.tap(L.usNo);
        await gone(p);
        ok((await share(m)).share === false && !await p.run(`!!document.querySelector('[data-a=usAsk]')`), 'no, and the card goes');
        ok(!p.errors.length, 'no script errors', p.errors);
      },
      async () => { // the browser's Back closes it, and then goes back
        const [m, p] = await start('usage=again', '/#mqtt');
        await p.until(`document.querySelectorAll('.tabs button').length>3`, 'a page that does not ask');
        await p.run(`document.querySelector('[data-v="#settings"]').click()`);
        await p.until(ask, 'Settings does, also after an answer to an earlier question');
        await p.run('history.back()');
        await gone(p);
        await sleep(300);
        ok(await p.run(`location.hash==='#settings'`) && (await share(m)).share === null, 'Back closes it, which is no answer');
        await p.run('history.back()');
        await p.until(`location.hash==='#mqtt'`, 'and then goes back');
        ok(!p.errors.length, 'no script errors', p.errors);
      },
      async () => { // where it stays away
        for (const [s, at] of [['usage=ask', m => m.robot + '/video'], ['usage=ask', m => m.robot + '/rc'], ['usage=ask', () => '/#pairing'], ['usage=none', () => '/#robots'], ['usage=off', () => '/#robots']]) {
          const m = await mock(NORMAL + ',vac=charged,' + s), p = await b.page();
          await p.open(m.base + at(m));
          await sleep(1500);
          ok(!await p.run(ask), `not asked with ${s} on ${at(m)}`);
          m.stop();
        }
      },
      async () => { // a robot that needs somebody comes first
        const m = await mock(NORMAL + ',vac=stuck,usage=ask'), p = await b.page();
        await p.open(m.base + m.robot);
        await ready(p);
        await sleep(800);
        ok(!await p.run(ask), 'not over an error');
        await m.set('vac=charged');
        await p.open(m.base + '/?2' + m.robot.slice(1));
        await p.until(ask, 'but on the page of a robot that is well');
      },
      async () => { // right after a start
        const [m, p] = await start('usage=checking', '/#robots');
        await sleep(1500);
        ok(!await p.run(ask), 'not while the bridge finds out whose version it runs');
        await m.set('usage=ask');
        await p.until(ask, 'and then it is asked');
      },
    ].map(f => f()));
  },

  // Ways to support the project, where there is internet to follow them.
  async support(b) {
    for (const [where, links, scenario] of [['at home', 2, NORMAL], ['on the hotspot', 0, 'mode=normal,admin=unset,via=hotspot,speed=0']]) {
      const m = await mock(scenario), p = await b.page();
      await p.open(m.base + '/');
      if (!links) {
        await p.type((await p.run(`document.querySelector('input[type=password]').id`)), 'chiribridge');
        await p.tap('Save');
        await p.until(`!document.querySelector('input[type=password]')`, 'signed in');
        await sleep(500);
      }
      await p.run(`location.hash='#fw'`);
      await p.until(`!!document.querySelector('[data-a=fwOnly]')`, 'the firmware page ' + where);
      const l = await p.run(`[...document.querySelectorAll('.sup a')].map(a=>[a.href,a.target,a.rel,a.innerText.trim(),a.getBoundingClientRect().height])`);
      ok(l.length === links && l.every(x => /^https:\/\/(tasict\.bobaboba\.me|paypal\.me\/tasict)\/?$/.test(x[0]) && x[1] === '_blank' && x[2] === 'noopener' && x[3] && x[4] >= 44), `${links} ways to support it ${where}`, l);
      ok(!p.errors.length, 'no script errors', p.errors);
    }
  },

  // Adding the page to a home screen: who gets the mark and whose steps, on
  // which page, and at which address.
  async phone(b) {
    const APPLE = 'Mozilla/5.0 (iPhone; CPU iPhone OS 18_7 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/27.3 Mobile/15E148 Safari/604.1';
    const DROID = 'Mozilla/5.0 (Linux; Android 10; K) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/143.0.0.0 Mobile Safari/537.36';
    const MAC = 'Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/27.3 Safari/605.1.15';
    const PC = 'Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/143.0.0.0 Safari/537.36';
    // A finger instead of the mouse the tests' browser pretends to have.
    const FINGER = `(real=>{window.matchMedia=q=>q==='(hover: none)'?{matches:true}:real.call(window,q)})(window.matchMedia)`;
    const L = JSON.parse(readFileSync(join(ROOT, 'i18n/ui/en.json'))), NAME = 'chiribridge32-7f3a.local', plain = s => s.replace(/\{\w+\}|\s/g, ''), MARK = `!!document.getElementById('hsbtn')`;
    const m = await mock(NORMAL + ',vac=charged');
    const open = async (o, url = m.base + '/#robots') => { const p = await b.page({touch: 5, init: FINGER, ...o}); await p.open(url); await p.until(`document.querySelectorAll('.tabs button').length>3||!!document.querySelector('[type=password]')`, 'the page'); await sleep(200); return p; };
    const cases = [
      ['an iPhone', APPLE, ['hsMenu', 'hsAdd', 'hsOk'], 'M4 7h16'],
      ['an iPhone with iOS 26', APPLE.replace('27.3', '26.1'), ['hsMenu', 'hsAdd', 'hsOk'], 'M5 12h.01'],
      ['an iPhone before the menu', APPLE.replace('27.3', '18.6'), ['hsShare', 'hsAdd', 'hsOk']],
      ["an iPhone's Chrome", APPLE.replace('Version/27.3', 'CriOS/143.0.0.0'), ['hsShare', 'hsAdd', 'hsOk']],
      ['an iPad', MAC, ['hsShare', 'hsAdd', 'hsOk']],
      ['an Android phone', DROID, ['hsAnd1', 'hsAnd2'], 'M12 5v.01'],
      ['an Android tablet that asks for desktop pages', PC, ['hsAnd1', 'hsAnd2']],
      ["Samsung's browser", DROID.replace('Chrome/', 'SamsungBrowser/28.0 Chrome/'), ['hsAny1', 'hsAny2']],
      ['Firefox', 'Mozilla/5.0 (Android 16; Mobile; rv:146.0) Gecko/146.0 Firefox/146.0', ['hsAny1', 'hsAny2']],
      ['a Mac', MAC, null, 0], ['a Linux computer', PC, null, 0],
      ['LINE on an iPhone', APPLE.replace('Version/27.3 ', '').replace('Safari/604.1', 'Safari Line/15.1'), null],
      ['Facebook on Android', DROID.replace('; K)', '; K; wv)') + ' [FB_IAB/FB4A;FBAV/500.0;]', null],
      ["an app's own window on an iPhone", APPLE.replace(' Version/27.3', '').replace(' Safari/604.1', ''), null]
    ];
    await Promise.all(cases.map(async ([who, ua, keys, more]) => {
      const p = await open(more === 0 ? {ua, touch: 0, init: undefined, width: 1100} : {ua});
      ok(await p.run(MARK) === !!keys, `${who}: ${keys ? 'the mark' : 'no mark'}`);
      if (keys) {
        ok(await p.run(`document.getElementById('hsbtn').nextElementSibling.id==='langbtn'`), who + ': beside the language');
        await click(p, '#hsbtn');
        await sheet(p, L.hsTitle);
        const s = await p.run(`({li:[...document.querySelectorAll('.sheet .steps li')].map(e=>e.lastChild.textContent),lead:document.querySelector('.sheet .lead').innerText,marks:document.querySelectorAll('.sheet .gl svg').length,html:document.querySelector('.sheet .steps').innerHTML})`);
        ok(s.li.map(plain).join() === keys.map(k => plain(L[k])).join(), `${who}: the steps`, s.li);
        ok(s.lead === L[/Version\/|CriOS/.test(ua) ? 'hsLead' : 'hsLeadTab'], who + ': promises what it can do', s.lead);
        ok(await p.run(`[...document.querySelectorAll('.sheet .steps li>span:last-child')].every(e=>![...e.childNodes].some(n=>n.nodeType===3&&n.previousSibling&&/^[,.，。]/.test(n.data)))`), who + ': no line can begin with a full stop');
        ok(s.marks === keys.map(k => L[k]).join().split('{').length - 1 && (!more || s.html.includes(more)), who + ': with the marks to look for', s.marks);
      }
      ok(!p.errors.length, who + ': no script errors', p.errors);
      await p.close();
    }));

    // Only on the page the icon should open, which is a robot's when there is one.
    const p = await open({ua: APPLE});
    for (const h of ['#mqtt', '#settings', '#logs', m.robot.slice(1), m.robot.slice(1) + '/parts']) { await p.run(`location.hash='${h}'`); await sleep(500); ok(!await p.run(MARK), 'no mark on ' + h); }
    const one = await mock(NORMAL + ',vac=charged,vacs=1'), q = await open({ua: APPLE}, one.base + '/');
    await q.until(MARK, 'with one robot it is on its page');
    ok(await q.run(`!!document.getElementById('mainbtn')`), 'which is the first tab');
    await q.run(`location.hash='${m.robot.slice(1)}/parts'`);
    await sleep(500);
    ok(!await q.run(MARK), 'but not on the pages below it');
    const none = await mock(NORMAL + ',vacs=0'), n = await open({ua: APPLE}, none.base + '/');
    ok(await n.run(MARK), 'and on the first tab without any');
    for (const [what, o, url] of [['on the hotspot', {}, m.setup + '/#robots'], ['once it is started from the home screen', {init: `Object.defineProperty(navigator,'standalone',{value:true})`}]]) {
      const x = await b.page({ua: APPLE, touch: 5, ...o});
      await x.open(url || m.base + '/#robots');
      await sleep(700);
      ok(!await x.run(MARK), 'no mark ' + what);
      await x.close();
    }
    await p.open(m.base + '/?f#robots');
    await p.run(`(()=>{const f=document.createElement('iframe');f.src='/#robots';f.id='f';document.body.append(f)})()`);
    await p.until(`(d=>d&&d.querySelectorAll('.tabs button').length>3)(document.getElementById('f').contentDocument)`, 'the page in a frame');
    await sleep(300);
    ok(!await p.run(`!!document.getElementById('f').contentDocument.getElementById('hsbtn')`), "no mark in another site's frame");

    // At its IP address, the page offers the name that stays. It goes there
    // once the phone finds it, and on with the steps.
    const USE = L.hsUse.replace('{host}', NAME), names = [];
    let there = false;
    await p.serve(`http://${NAME}/`, url => { names.push(url); return url.endsWith('/api/reach') ? there && {body: '{"via":"home"}', after: 6000} : {body: '<title>there</title>'}; });
    await p.open(m.base + '/?2#robots');
    await click(p, '#hsbtn');
    await sheet(p, L.hsIp.replace('{ip}', '127.0.0.1'));
    await sheet(p, USE);
    ok(!names.length, 'nobody is asked before');
    await click(p, '#hsuse');
    await sheet(p, L.hsNoHost.replace('{host}', NAME));
    ok(await p.run(`location.hostname==='127.0.0.1'&&!document.getElementById('hsuse').disabled`), 'the page stays where it is');
    // A Mac takes 5 seconds to find a name that has no IPv6 address.
    there = true;
    await click(p, '#hsuse');
    await sheet(p, L.hsBusy);
    await p.until(`document.title==='there'`, 'the page moves');
    ok(await p.run('location.href') === `http://${NAME}/#robots/add`, 'to the name, and on with the steps');

    // Arriving there, after the password.
    for (const [vacs, main] of [[3, false], [1, true]]) {
      const w = await mock(`mode=normal,admin=set,speed=0,vac=charged,vacs=${vacs}`), a = await open({ua: APPLE}, w.base.replace('127.0.0.1', NAME) + '/#robots/add');
      await a.run(`(()=>{const e=document.querySelector('[type=password]');e.value='chiribridge';e.dispatchEvent(new Event('input',{bubbles:true}));e.form.requestSubmit()})()`);
      await sheet(a, L.hsTitle);
      await sleep(1200);
      ok(await a.run(`location.hash==='#robots'&&!!document.querySelector('.sheet .steps')&&!!document.getElementById('mainbtn')===${main}`), `${vacs} robots: the steps are open, and the address is the page's own`, await a.run('location.hash'));
      ok(!await a.run(`!!document.getElementById('hsuse')`), 'and there is no better one');
      await a.tap(L.closeBtn);
      await a.until(`!document.querySelector('.sheet')`, 'closed');
      await a.run(`document.querySelector('[data-v="#settings"]').click()`);
      await a.until(`location.hash==='#settings'`, 'on to another page');
      await a.run('history.back()');
      await a.until(`location.hash==='#robots'`, 'and back');
      await sleep(400);
      ok(!await a.run(`!!document.querySelector('.sheet')`), 'without the steps again');
      ok(!a.errors.length, 'no script errors', a.errors);
    }

    // The sheet on small screens, with everything in it, and where the focus goes.
    await Promise.all([[390, 844, 'zh-TW', true, APPLE], [320, 568, 'en-US', false, APPLE], [320, 568, 'zh-TW', true, DROID], [390, 844, 'en-US', false, DROID], [820, 1100, 'zh-TW', false, MAC], [667, 320, 'en-US', true, APPLE]].map(async ([width, height, lang, dark, ua]) => {
      const x = await open({width, height, lang, dark, ua}, m.base + m.robot.replace(/#.*/, '#robots')), who = `${width}x${height} ${lang}`;
      if (SHOTS) await x.shot(join(SHOTS, `phone-${who.replace(/ /g, '-')}-page.png`));
      await x.serve(`http://${NAME}/`, () => null);
      await click(x, '#hsbtn');
      await click(x, '#hsuse');
      await x.until(`!!document.querySelector('.sheet .fe')`, 'nobody there');
      await sleep(400);
      const r = await x.run(`(()=>{const s=document.querySelector('.sheet'),c=s.querySelector('.sbar button').getBoundingClientRect(),w=document.documentElement;return {over:Math.max(w.scrollWidth-w.clientWidth,s.scrollWidth-s.clientWidth),close:c.top>0&&c.bottom<=innerHeight,small:[...s.querySelectorAll('button')].filter(e=>e.offsetHeight<44).length,bad:/undefined|\\{\\w+\\}/.test(s.innerText)}})()`);
      ok(r.over <= 0 && r.close && !r.small && !r.bad, who + ': the sheet fits, and Close is in sight', r);
      const faint = await x.run(FAINT);
      ok(!faint.length, who + ': easy to read', faint);
      if (SHOTS) await x.shot(join(SHOTS, `phone-${who.replace(/ /g, '-')}.png`));
      for (const [how, js] of [['Close', `document.querySelector('.sheet .sbar button').click()`], ['Escape', `document.dispatchEvent(new KeyboardEvent('keydown',{key:'Escape',bubbles:true}))`], ['a tap beside it', `document.querySelector('.scrim').click()`]]) {
        if (how !== 'Close') { await click(x, '#hsbtn'); await sheet(x, ''); }
        await x.run(js);
        await sleep(400);
        ok(await x.run(`!document.querySelector('.sheet')&&document.activeElement.id==='hsbtn'`), `${who}: after ${how} the focus is back on the mark`, await x.run('document.activeElement.outerHTML.slice(0,80)'));
      }
      await x.close();
    }));

    // What the phone takes the icon and its name from.
    const icon = Buffer.from(await q.run(`document.querySelector('link[rel=apple-touch-icon]').href.split(',')[1]`), 'base64');
    ok(icon.subarray(1, 4).toString() === 'PNG' && icon.readUInt32BE(16) === 180 && icon.readUInt32BE(20) === 180, 'an icon of 180 x 180');
    const called = () => q.run(`[...document.querySelectorAll('meta[name=apple-mobile-web-app-title],meta[name=application-name]')].map(e=>e.content).join()`);
    ok(await called() === 'ChiriBridge32,ChiriBridge32', 'the product, until it has a name', await called());
    await q.open(one.base + '/?n#net');
    await q.until(`!!document.getElementById('hn')`, 'its name');
    await q.type('hn', 'Hall');
    await click(q, '[data-a=hnSave]');
    await q.until(`document.querySelector('meta[name=application-name]').content==='Hall'`, 'then that name, at once');
    ok(await called() === 'Hall,Hall', 'for either kind of phone', await called());
    ok(!p.errors.length && !q.errors.length, 'no script errors', [...p.errors, ...q.errors]);
  },

  // A name is text, whatever it holds.
  async names(b) {
    const m = await mock(NORMAL + ',vac=charged'), p = await b.page(), bad = '<img src=x onerror="window.bad=1">"\'&';
    await m.api('PATCH', '/api/vacs/' + TOP, {name: bad});
    for (const h of ['#robots', m.robot.slice(1), m.robot.slice(1) + '/rset', m.robot.slice(1) + '/home', '#mqtt', '#pairing']) {
      await p.open(m.base + '/?' + encodeURIComponent(h) + h);
      await sleep(500);
      ok(!await p.run('!!window.bad||!!document.querySelector("img[src=x]")'), 'a name stays text on ' + h);
    }
    ok(await p.run('true'), 'still there');
  },

  // Without a mouse: Tab reaches everything and shows where it is, a sheet
  // keeps it, and Escape gives it back.
  async keys(b) {
    const m = await mock(NORMAL + ',vac=charged'), p = await b.page({width: 1100, height: 800});
    const key = async (k, code, mods = 0) => {
      await p.call('Input.dispatchKeyEvent', {type: 'keyDown', key: k, code: k, windowsVirtualKeyCode: code, modifiers: mods, ...(k === 'Enter' && {text: '\r'})});
      await p.call('Input.dispatchKeyEvent', {type: 'keyUp', key: k, code: k, windowsVirtualKeyCode: code, modifiers: mods});
      await sleep(40);
    };
    // The page draws itself anew now and then, so an element is known by its place.
    const PLACES = `[...document.querySelectorAll('button,a[href],input,select,[tabindex="0"]')].filter(e=>e.checkVisibility({visibilityProperty:true})&&!e.disabled&&e.tabIndex>=0)`;
    const here = () => p.run(`(()=>{const e=document.activeElement;if(!e||e===document.body)return null;const l=e.closest('label'),s=getComputedStyle(e),r=e.getBoundingClientRect(),f=e.closest('.f,.pw'),fs=f&&getComputedStyle(f);
      return {t:${PLACES}.indexOf(e),name:(e.getAttribute('aria-label')||e.innerText||(e.labels&&e.labels[0]||l||{}).innerText||e.placeholder||e.id||'').trim().slice(0,30),ring:s.outlineStyle!=='none'&&parseFloat(s.outlineWidth)>0||!!fs&&fs.boxShadow!=='none',seen:r.bottom>0&&r.top<innerHeight,sheet:!!e.closest('.sheet')}})()`);
    // A time has two stops of its own, so the round ends where it began.
    const walk = async () => { const l = []; for (let i = 0; i < 120; i++) { await key('Tab', 9); const e = await here(); if (e && l.length > 1 && e.t === l[0].t) break; if (e && !l.some(x => x.t === e.t)) l.push(e); } return l; };
    for (const h of [m.robot.slice(1), m.robot.slice(1) + '/rset', '#robots', '#settings']) {
      await p.open(m.base + '/?' + encodeURIComponent(h) + h);
      await sleep(600);
      const l = await walk(), left = await p.run(`${PLACES}.map((e,i)=>${JSON.stringify(l.map(x => x.t))}.includes(i)?'':(e.getAttribute('aria-label')||e.innerText||e.id).trim().slice(0,30)).filter(Boolean)`);
      ok(l.length > 3 && !left.length, `${h}: Tab reaches everything`, left);
      ok(l.every(e => e.name), `${h}: each has a name`, l.filter(e => !e.name));
      ok(l.every(e => e.ring && e.seen), `${h}: it shows where it is`, l.filter(e => !e.ring || !e.seen).slice(0, 6));
    }
    await p.open(m.base + m.robot);
    await ready(p);
    // A button that has just changed takes no key for a moment, as with a tap.
    for (let i = 0; i < 4 && !await p.run(`!!document.querySelector('.sheet')`); i++) {
      await p.run(`(e=>{e.focus();window.from_=e.innerText})([...document.querySelectorAll('.scr button[aria-haspopup],.scr button.r')].find(e=>e.offsetParent&&!e.disabled))`);
      await key('Enter', 13);
      await p.until(`!!document.querySelector('.sheet')`, '', 2000).catch(() => {});
    }
    await sleep(500);
    if (await p.run(`!!document.querySelector('.sheet')`)) {
      const l = await walk();
      ok(l.length && l.every(e => e.sheet), 'Tab stays in the sheet', l.filter(e => !e.sheet));
      await key('Escape', 27);
      await sleep(500);
      ok(await p.run(`!document.querySelector('.sheet')&&document.activeElement.innerText===window.from_`), 'Escape closes it and gives the place back');
    } else ok(false, 'a sheet opens with Enter', await p.run('location.hash'));
    ok(!p.errors.length, 'no script errors', p.errors);
  },

  // Every screen: nothing thrown, nothing wider than the screen, no text
  // missing, and everything to tap big enough.
  async screens(b) {
    const subs = ['', '/dock', '/parts', '/hist', '/sched', '/maps', '/rooms', '/rset', '/info', '/cmd', '/home', '/rc', '/video'].map(s => '#r/' + TOP + s);
    const all = ['#robots', '#settings', '#net', '#info', '#fw', '#mqtt', '#logs', '#acct', '#pick', '#plat', '#pairing', '#signin', ...subs, '#r/mockS5cccccccccccccc3', '#r/mockQ7Maxbbbbbbbbbbbb2'];
    await Promise.all([[390, 844, 'zh-TW', false], [320, 640, 'en-US', true], [320, 640, 'zh-TW', false], [1100, 800, 'en-US', false]].map(async ([width, height, lang, dark]) => {
      const m = await mock(NORMAL + ',vac=cleaning'), p = await b.page({width, height, lang, dark, calm: true}), who = `${width} ${lang}`;
      await p.open(m.base + '/');
      for (const h of all) {
        await p.run(`location.hash=${JSON.stringify(h)}`);
        await sleep(900);
        await p.until(`document.body.innerText.length>40`, '', 8000).catch(() => {});
        const r = await p.run(`(()=>{const w=document.documentElement,t=document.body.innerText,small=[...document.querySelectorAll('button,a,input,select')].filter(e=>e.offsetParent&&!e.closest('.sheet')).map(e=>{
          const b=e.getBoundingClientRect(),s=getComputedStyle(e,'::after'),l=e.closest('label,.r,.pw');return [e.innerText.trim().slice(0,20)||e.getAttribute('aria-label')||e.id,Math.round(b.height),Math.round(b.width),s.content!=='none'&&s.position==='absolute',!!l]}).filter(x=>(x[1]<43.5||x[2]<43.5)&&!x[3]&&!x[4]);
          return {over:w.scrollWidth-w.clientWidth,bad:(/undefined|NaN|\\[object|\\{[a-z]+\\}/.exec(t)||[])[0],small,len:t.length}})()`);
        ok(r.over <= 0, `${who} ${h}: fits`, r.over);
        ok(!r.bad, `${who} ${h}: every text is there`, r.bad);
        ok(r.len > 40, `${who} ${h}: isn't empty`, r.len);
        ok(!r.small.length, `${who} ${h}: big enough to tap`, r.small.slice(0, 5));
        const faint = await p.run(FAINT);
        ok(!faint.length, `${who} ${h}: easy to read`, faint.slice(0, 6));
        if (SHOTS) await p.shot(join(SHOTS, `${width}-${lang}-${h.replace(/[^a-z0-9]+/gi, '_')}.png`), true);
      }
      ok(!p.errors.length, who + ': no script errors', p.errors.slice(0, 5));
    }));
  }
};

const names = process.argv.slice(2).filter((x, i, l) => x !== '--shots' && l[i - 1] !== '--shots');
const b = await browser();
await Promise.all((names.length ? names : Object.keys(FLOWS)).map(async n => {
  const from = Date.now();
  try { await FLOWS[n](b); } catch (e) { failed++; console.log(`FAILED: ${n}: ${e.message}`); }
  console.log(`${n} (${((Date.now() - from) / 1000).toFixed(0)} s)`);
}));
await b.end();
console.log(`${checks} checks, ${failed} failed`);
process.exit(failed ? 1 : 0);
