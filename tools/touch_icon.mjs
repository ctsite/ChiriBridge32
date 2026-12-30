// SPDX-License-Identifier: GPL-3.0-or-later
//
// The page's icon on a phone's home screen, web/src/touch-icon.png, from
// site/assets/icon.svg:
//
//     node tools/touch_icon.mjs [file]
//
// Phones round the corners themselves, so the mark's ground fills the square
// here. The picture is part of the page (tools/build_web.py), so it is written
// with few colours. Run it after changing icon.svg. Needs Chrome and Node 22.

import {readFileSync, writeFileSync} from 'node:fs';
import {dirname, join} from 'node:path';
import {fileURLToPath} from 'node:url';
import {crc32, deflateSync} from 'node:zlib';
import {browser} from '../test/web/browser.mjs';

const ROOT = join(dirname(fileURLToPath(import.meta.url)), '..'), OUT = process.argv[2] || join(ROOT, 'web/src/touch-icon.png');
const SIZE = 180, COLOURS = 64;

const mark = readFileSync(join(ROOT, 'site/assets/icon.svg'), 'utf8');
const square = mark.replace('<rect width="64" height="64" rx="15"', '<rect width="64" height="64"').replace('<svg ', `<svg width="${SIZE}" height="${SIZE}" `);
if (square.length !== mark.length - 8 + ` width="${SIZE}" height="${SIZE}"`.length) throw new Error("icon.svg's ground isn't the rectangle this script knows");

const b = await browser(), p = await b.page();
const rgb = await p.run(`(async () => {
  const i = new Image(); i.src = 'data:image/svg+xml,' + encodeURIComponent(${JSON.stringify(square)}); await i.decode();
  const g = Object.assign(document.createElement('canvas'), {width: ${SIZE}, height: ${SIZE}}).getContext('2d'); g.drawImage(i, 0, 0);
  const d = g.getImageData(0, 0, ${SIZE}, ${SIZE}).data, out = [];
  for (let n = 0; n < d.length; n += 4) { if (d[n + 3] !== 255) throw new Error('the ground has a hole'); out.push(d[n] << 16 | d[n + 1] << 8 | d[n + 2]); }
  return out;
})()`);
await b.end();

// Few colours, spread evenly from the darkest to the lightest and then moved
// to the middle of those they stand for, so that the ground shows no bands.
const parts = c => [c >> 16, c >> 8 & 255, c & 255], light = c => parts(c).reduce((n, v) => n + v, 0);
const seen = new Map();
for (const c of rgb) seen.set(c, (seen.get(c) || 0) + 1);
const drawn = [...seen.keys()].sort((a, b) => light(a) - light(b)), ends = [light(drawn[0]), light(drawn.at(-1))], ground = light(rgb[rgb.length - 1]);
const steps = (from, to, n) => Array.from({length: n}, (_, i) => from + (to - from) * i / (n - 1));
let palette = [...steps(ends[0], ground, COLOURS - 8), ...steps(ground, ends[1], 9).slice(1)].map(l => parts(drawn.reduce((x, c) => (Math.abs(light(c) - l) < Math.abs(light(x) - l) ? c : x))));
const near = new Map(), far = (a, b) => a.reduce((n, v, i) => n + (v - b[i]) ** 2, 0);
for (let round = 0; round < 12; round++) {
  const sums = palette.map(() => [0, 0, 0, 0]);
  for (const [c, n] of seen) {
    const v = parts(c), i = palette.reduce((best, x, k) => (far(v, x) < far(v, palette[best]) ? k : best), 0);
    near.set(c, i);
    v.forEach((x, k) => { sums[i][k] += x * n; });
    sums[i][3] += n;
  }
  if (round < 11) palette = palette.map((x, i) => (sums[i][3] ? sums[i].slice(0, 3).map(v => Math.round(v / sums[i][3])) : x));
}

const rows = Buffer.alloc((SIZE + 1) * SIZE);
rgb.forEach((c, i) => { rows[Math.floor(i / SIZE) * (SIZE + 1) + 1 + i % SIZE] = near.get(c); });
const u32 = n => { const x = Buffer.alloc(4); x.writeUInt32BE(n); return x; };
const chunk = (kind, body) => { const x = Buffer.concat([Buffer.from(kind), body]); return Buffer.concat([u32(body.length), x, u32(crc32(x))]); };
const png = Buffer.concat([Buffer.from('\x89PNG\r\n\x1a\n', 'latin1'), chunk('IHDR', Buffer.concat([u32(SIZE), u32(SIZE), Buffer.from([8, 3, 0, 0, 0])])),
  chunk('PLTE', Buffer.from(palette.flat())), chunk('IDAT', deflateSync(rows, {level: 9})), chunk('IEND', Buffer.alloc(0))]);
writeFileSync(OUT, png);
console.log(`${OUT}: ${png.length} bytes, ${seen.size} colours drawn, ${palette.length} kept`);
