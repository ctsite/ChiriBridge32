// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests of the usage statistics relay (relay/usage/worker.mjs), with Google
// Analytics played by the test: node --test test/relay/worker_test.mjs
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {test} from 'node:test';
import worker from '../../relay/usage/worker.mjs';

const read = (name) => readFileSync(new URL(name, import.meta.url), 'utf8');
const report = () => JSON.parse(read('../fixtures/usage/report.json'));
const update = () => JSON.parse(read('../fixtures/usage/update.json'));
const ENV = {GA_MEASUREMENT_ID: 'measurement', GA_API_SECRET: 'secret&more'};
const HOST = 'https://bridge.example';

// Sends a request to the relay and returns its answer, with what it sent on.
async function send(body, {path = '/usage/v1', method = 'POST', headers = {}, country = 'TW', env = ENV, google = 204} = {}) {
  const text = typeof body === 'string' ? body : JSON.stringify(body);
  const all = {
    'Content-Type': 'application/json',
    'Content-Length': String(Buffer.byteLength(text ?? '')),
    'User-Agent': 'ChiriBridge32',
    'CF-Connecting-IP': '192.0.2.7',
    ...headers,
  };
  for (const name of Object.keys(all)) if (all[name] === null) delete all[name];
  const request = new Request(HOST + path, {method, headers: all, body: method === 'POST' ? text : undefined});
  Object.defineProperty(request, 'cf', {value: {country}});
  const sent = [];
  const real = globalThis.fetch;
  globalThis.fetch = async (url, init) => {
    sent.push({url: new URL(url), init, body: JSON.parse(init.body)});
    if (google === 'down') throw new TypeError('no connection');
    return new Response(null, {status: google});
  };
  try {
    const res = await worker.fetch(request, env);
    const answer = await res.text();
    return {status: res.status, headers: res.headers, body: answer ? JSON.parse(answer) : null, sent};
  } finally {
    globalThis.fetch = real;
  }
}

test('a daily report becomes two bridge events and one per model', async () => {
  const r = await send(report());
  assert.equal(r.status, 204);
  assert.equal(r.headers.get('Cache-Control'), 'no-store');
  assert.equal(r.sent.length, 1);
  const {url, init, body} = r.sent[0];
  assert.equal(url.origin + url.pathname, 'https://www.google-analytics.com/mp/collect');
  assert.deepEqual([...url.searchParams], [['measurement_id', 'measurement'], ['api_secret', 'secret&more']]);
  assert.equal(init.method, 'POST');
  assert.deepEqual(init.headers, {'Content-Type': 'application/json'});

  const session = body.events[0].params.session_id;
  assert.match(session, /^[0-9]{10}$/);
  const always = {session_id: session, engagement_time_msec: 1};
  const bridge = {
    schema: '1', fw_version: '0.4.1', release: 'stable', fw_origin: 'official', channel: 'stable', build: 'esp32s3', platform: 'matter',
  };
  const group = (robot_model, group_robots, group_cloud) => ({name: 'robot_group', params: {
    ...always, robot_model, group_robots, group_cloud,
    fw_version: '0.4.1', release: 'stable', fw_origin: 'official', build: 'esp32s3', platform: 'matter',
  }});
  assert.deepEqual(body, {
    client_id: '1804289383.846930886',
    consent: {ad_user_data: 'DENIED', ad_personalization: 'DENIED'},
    user_location: {country_id: 'TW'},
    events: [
      {name: 'bridge_report', params: {
        ...always, ...bridge, report_type: 'daily', psram: 'yes', paired: 'yes', mqtt: 'off',
        robot_count: '4', model_count: '3', models: 'unknown+a00+s00', robots: 4, cloud_robots: 1,
      }},
      {name: 'bridge_health', params: {
        ...always, ...bridge, psram: 'yes',
        uptime_range: 'under_1d', crashed: 'yes', crash_after: '1h_24h', crash_at: '4201848e 42018a10 4201b0c4',
        uptime_h: 17, restarts: 3, crashes: 2, hangs: 0, rollbacks: 0, low_voltage: 0, power_ons: 0,
      }},
      group('unknown', 1, 0),
      group('roborock.vacuum.a00', 1, 0),
      group('roborock.vacuum.s00', 2, 1),
    ],
  });
});

test('a model is a model, or nothing', async () => {
  const told = (model) => send({...report(), robots: 1, models: [{model, robots: 1, cloud_robots: 0}]});
  // The firmware's test reads the same list.
  const cases = JSON.parse(read('../fixtures/usage/models.json'));
  assert.ok(cases.length > 15);
  for (const {given, serial, id, told: model} of cases) {
    const r = await told(model);
    assert.equal(r.status, 204, String(model));
    assert.equal(r.sent[0].body.events[2].params.robot_model, model ?? 'unknown');
    // What only the bridge can know, the robot's own numbers, aside.
    if (given !== model && !serial && !id) assert.equal((await told(given)).body?.field, 'models', given);
  }
  for (const v of [undefined, 7, {}]) assert.equal((await told(v)).body?.field, 'models', String(v));
});

test('nothing of the request itself is passed on', async () => {
  const r = await send(report());
  const all = r.sent[0].url.href + JSON.stringify(r.sent[0].init);
  for (const part of ['192.0.2.7', 'ChiriBridge32', 'bridge.example']) assert.ok(!all.includes(part), part);
});

test('an update is a single event with both versions', async () => {
  const r = await send(update());
  assert.equal(r.status, 204);
  const {events} = r.sent[0].body;
  assert.deepEqual(events, [{name: 'bridge_update', params: {
    session_id: events[0].params.session_id, engagement_time_msec: 1, schema: '1',
    fw_version: '0.4.1', prev_version: '0.4.0', release: 'stable', fw_origin: 'official', channel: 'stable',
    build: 'esp32s3', platform: 'matter',
  }}]);
});

test('the test path marks every event, the other none', async () => {
  const debug = await send(report(), {path: '/usage/test'});
  assert.equal(debug.status, 204);
  assert.ok(debug.sent[0].body.events.every((e) => e.params.debug_mode === 1));
  const real = await send(report());
  assert.ok(real.sent[0].body.events.every((e) => !('debug_mode' in e.params)));
});

test('the country only when it is known', async () => {
  for (const country of ['XX', 'T1', null, '', 'tw', 'TWN']) {
    const r = await send(report(), {country});
    assert.equal(r.status, 204);
    assert.ok(!('user_location' in r.sent[0].body), String(country));
  }
});

test("a build of one's own says so in every event", async () => {
  for (const r of [report(), update()]) {
    const {events} = (await send({...r, official: false, crash_at: null})).sent[0].body;
    assert.ok(events.length && events.every((e) => e.params.fw_origin === 'own'));
  }
});

test('how a bridge runs', async () => {
  const health = async (change) => {
    const r = await send({...report(), ...change});
    assert.equal(r.status, 204, JSON.stringify(change));
    return r.sent[0].body.events.find((e) => e.name === 'bridge_health').params;
  };
  const restarts = (change) => ({power: 0, planned: 0, rollback: 0, low_voltage: 0, crash: 0, watchdog: 0, other: 0, ...change});
  for (const [h, want] of [[0, 'under_1d'], [23, 'under_1d'], [24, '1d_7d'], [167, '1d_7d'], [168, '7d_30d'], [719, '7d_30d'], [720, 'over_30d']]) {
    assert.equal((await health({uptime_h: h})).uptime_range, want, String(h));
  }
  for (const [h, want] of [[0, 'under_1h'], [1, '1h_24h'], [23, '1h_24h'], [24, '1d_7d'], [168, 'over_7d'], [null, 'unknown']]) {
    assert.equal((await health({crash_after_h: h})).crash_after, want, String(h));
  }
  const quiet = await health({restarts: restarts(), crash_after_h: null, crash_at: null});
  assert.deepEqual([quiet.crashed, quiet.crash_after, quiet.crash_at, quiet.restarts, quiet.crashes], ['no', 'none', 'none', 0, 0]);
  assert.equal((await health({crash_at: null})).crash_at, 'unknown');
  assert.equal((await health({official: false, crash_at: null})).crash_at, 'unknown');
  const all = await health({restarts: {power: 1, planned: 2, rollback: 3, low_voltage: 4, crash: 5, watchdog: 6, other: 7}});
  assert.deepEqual([all.restarts, all.crashes, all.hangs, all.rollbacks, all.low_voltage, all.power_ons], [28, 11, 6, 3, 4, 1]);
  const hung = await health({restarts: restarts({watchdog: 1}), crash_after_h: 2});
  assert.deepEqual([hung.crashed, hung.crash_after], ['yes', '1h_24h']);
  // Nothing before an update counts for the version after it.
  const updated = await send(update());
  assert.deepEqual(updated.sent[0].body.events.map((e) => e.name), ['bridge_update']);
});

test('versions, builds and an empty bridge', async () => {
  const beta = {...report(), firmware: '0.5.0-beta.2', build: 'esp32p4', channel: 'beta', platform: 'off', robots: 0, models: []};
  const {events} = (await send(beta)).sent[0].body;
  assert.equal(events.length, 2);
  const {params} = events[0];
  assert.deepEqual([params.release, params.build, params.platform], ['beta', 'other', 'off']);
  assert.deepEqual([params.robot_count, params.model_count, params.models, params.robots, params.cloud_robots], ['0', '0', 'none', 0, 0]);
});

// The most robots a bridge takes, by the firmware's own number.
const MOST = Number(read('../../components/chb_core/include/chb_core.h').match(/^#define CHB_VACS_MAX (\d+)$/m)[1]);
const each = (models) => models.map((model) => ({model, robots: 1, cloud_robots: 1}));

test('Analytics takes the largest report', async () => {
  const longest = Array.from({length: MOST}, (_, i) => `rockrobo.vacuum.abcdefghijklm${10 + i}`);
  const r = await send({...report(), robots: MOST, models: each(longest), crash_at: Array(8).fill('4201848e').join(' ')}, {path: '/usage/test'});
  assert.equal(r.status, 204);
  const {events} = r.sent[0].body;
  assert.equal(events.length, 2 + MOST);
  assert.ok(events.length <= 25);
  assert.equal(events[0].params.models, 'many');
  for (const e of events) {
    assert.ok(Object.keys(e.params).length <= 25, e.name);
    for (const [k, v] of Object.entries(e.params)) assert.ok(k.length <= 40 && String(v).length <= 100, `${k}: ${v}`);
  }
  // As many ordinary ones still fit one line.
  const usual = Array.from({length: MOST}, (_, i) => `roborock.vacuum.a0${i}`);
  assert.equal((await send({...report(), robots: MOST, models: each(usual)})).sent[0].body.events[0].params.models, 'a00+a01+a02+a03+a04+a05');
  const more = Array.from({length: MOST + 1}, (_, i) => `roborock.vacuum.a0${i}`);
  assert.equal((await send({...report(), robots: MOST + 1, models: each(more)})).status, 400);
});

test('a report that is not exactly right is refused, and not passed on', async () => {
  const first = (change) => ({...report(), models: [{...report().models[0], ...change}, ...report().models.slice(1)]});
  const without = (name) => { const r = report(); delete r[name]; return r; };
  const cases = [
    ['a field too many', {...report(), name: 'Dusty'}, 'name'],
    ['updated_from in a daily report', {...report(), updated_from: '0.3.0'}, 'updated_from'],
    ['an update without it', {...report(), report: 'update'}, 'updated_from'],
    ['no paired', without('paired'), 'paired'],
    ['no official', without('official'), 'official'],
    ['no models', without('models'), 'models'],
    ['no restarts', without('restarts'), 'restarts'],
    ['a cause too few', {...report(), restarts: {crash: 1}}, 'restarts'],
    ['a cause too many', {...report(), restarts: {...report().restarts, task: 1}}, 'restarts'],
    ['a cause as text', {...report(), restarts: {...report().restarts, crash: 'abort()'}}, 'restarts'],
    ['too many restarts', {...report(), restarts: {...report().restarts, crash: 1000}}, 'restarts'],
    ['restarts as a list', {...report(), restarts: [1]}, 'restarts'],
    ['an uptime below zero', {...report(), uptime_h: -1}, 'uptime_h'],
    ['no word on the crash', without('crash_after_h'), 'crash_after_h'],
    ['a time without a crash', {...report(), restarts: {...report().restarts, crash: 0}}, 'crash_after_h'],
    ['no word on its place', without('crash_at'), 'crash_at'],
    ['a place without a crash', {...report(), restarts: {...report().restarts, crash: 0}, crash_after_h: null}, 'crash_at'],
    ['a place in a build of one\'s own', {...report(), official: false}, 'crash_at'],
    ['a place in words', {...report(), crash_at: 'robot ABC'}, 'crash_at'],
    ['a place as a number', {...report(), crash_at: 1107395726}, 'crash_at'],
    ['nine places', {...report(), crash_at: Array(9).fill('4201848e').join(' ')}, 'crash_at'],
    ['an empty place', {...report(), crash_at: ''}, 'crash_at'],
    ['an unknown report', {...report(), report: 'hourly'}, 'report'],
    ['another platform', {...report(), platform: 'alexa'}, 'platform'],
    ['a number as text', {...report(), robots: '4'}, 'robots'],
    ['a flag as a number', {...report(), psram: 1}, 'psram'],
    ['half a robot', {...report(), robots: 3.5}, 'robots'],
    ['a sum that differs', {...report(), robots: 3}, 'robots'],
    ['too many robots', {...report(), robots: MOST + 1}, 'robots'],
    ['models that are not a list', {...report(), models: {}}, 'models'],
    ['a model that is not an object', {...report(), models: [null]}, 'models'],
    ['a model with a field too many', first({serial: 'A1'}), 'models'],
    ['a model without a robot', first({robots: 0}), 'models'],
    ['more through the cloud than there are', first({cloud_robots: 2}), 'models'],
    ['a name for a model', first({model: 'Living Room'}), 'models'],
    ['a robot without a word on its model', first({model: undefined}), 'models'],
    ['the same model twice', {...report(), robots: 2, models: [report().models[1], report().models[1]]}, 'models'],
    ['nothing known twice', {...report(), robots: 2, models: [report().models[0], report().models[0]]}, 'models'],
    ['models out of order', {...report(), models: report().models.reverse()}, 'models'],
    ['an id that starts with 0', {...report(), id: '0123.456'}, 'id'],
    ['an id in one part', {...report(), id: '1804289383'}, 'id'],
    ['an id with a line after it', {...report(), id: '1.2\n'}, 'id'],
    ['a version with words', {...report(), firmware: '1.0.0-dirty'}, 'firmware'],
    ['a build with capitals', {...report(), build: 'ESP32-S3'}, 'build'],
    ['another channel', {...report(), channel: 'nightly'}, 'channel'],
  ];
  for (const [what, body, field] of cases) {
    const r = await send(body);
    assert.equal(r.status, 400, what);
    assert.deepEqual(r.body, {error: 'bad_report', field}, what);
    assert.equal(r.sent.length, 0, what);
  }
});

test('formats it does not know', async () => {
  for (const schema of [0, 2, '1', undefined]) {
    const r = await send({...report(), schema});
    assert.equal(r.status, 400);
    assert.deepEqual(r.body, {error: 'schema'});
    assert.equal(r.sent.length, 0);
  }
  for (const body of ['', '{', '[]', 'null', '"x"']) {
    const r = await send(body);
    assert.equal(r.status, 400, body);
    assert.equal(r.body.error, 'bad_report', body);
  }
});

test('requests that are not a report', async () => {
  const status = async (body, options) => (await send(body, options)).status;
  assert.equal(await status(report(), {headers: {'Content-Type': 'text/plain'}}), 415);
  assert.equal(await status(report(), {headers: {'Content-Type': 'application/jsonp'}}), 415);
  assert.equal(await status(report(), {headers: {'Content-Type': 'application/json; charset=utf-8'}}), 204);
  assert.equal(await status(report(), {headers: {'Content-Length': null}}), 411);
  const long = JSON.stringify(report()) + ' '.repeat(4096);
  assert.equal(await status(long), 413);
  assert.equal(await status(long, {headers: {'Content-Length': '100'}}), 413);
  assert.equal(await status(report(), {headers: {'Content-Length': 'x'}}), 413);
  for (const path of ['/usage/', '/usage/v1/', '/usage/v2', '/usage']) assert.equal(await status(report(), {path}), 404, path);
  assert.equal(await status(null, {method: 'GET', path: '/usage/test'}), 405);
  const del = await send(null, {method: 'DELETE'});
  assert.equal(del.status, 405);
  assert.equal(del.headers.get('Allow'), 'GET, POST');
  const hello = await send(null, {method: 'GET'});
  assert.equal(hello.status, 200);
  assert.deepEqual(hello.body, {schemas: [1]});
  assert.equal(hello.headers.get('Access-Control-Allow-Origin'), null);
});

test('Google not answering, and secrets that are not set', async () => {
  for (const google of [500, 302, 'down']) {
    const r = await send(report(), {google});
    assert.equal(r.status, 502);
    assert.deepEqual(r.body, {error: 'upstream'});
  }
  for (const env of [{}, {GA_MEASUREMENT_ID: 'x'}, {GA_API_SECRET: 'x'}]) {
    const r = await send(report(), {env});
    assert.equal(r.status, 503);
    assert.equal(r.sent.length, 0);
  }
});

test('every build has a name', async () => {
  const builds = [...read('../../tools/build.sh').matchAll(/^\s*(esp32[a-z0-9-]*)\)/gm)].map((m) => m[1]);
  for (const build of new Set(['esp32s3', ...builds])) {
    assert.equal((await send({...report(), build})).sent[0].body.events[0].params.build, build);
  }
});

test('no key is written down', () => {
  for (const name of ['worker.mjs', 'wrangler.toml']) {
    const source = read(`../../relay/usage/${name}`);
    assert.doesNotMatch(source, /G-[A-Z0-9]{6,}/);
    assert.doesNotMatch(source, /api_secret=\w/);
    assert.doesNotMatch(source, /account_id|zone_id/);
  }
});
