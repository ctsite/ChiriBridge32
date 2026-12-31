# Usage statistics

From 0.4.0 (0.4.0-beta.3 among its betas) a bridge can report, once a day and only after its owner agreed, on which version it runs, which models of robots it has, how often it restarts or crashes, and where. The reports are for making the project more stable and for knowing which models to work on.

What visitors of the project's site and owners of a bridge are told is on the [privacy page](https://chiribridge32.ctsite.cc/privacy/). It and this document change together.

## Principles

- **Nothing is sent before somebody chooses Share.** The question is never answered in advance, closing it is no answer, and "Don't Share" is as easy to reach as "Share".
- **What is asked for is what is sent.** The question names what a report tells in broad terms, who gets it and what is never in it. **Details** opens **What Is Sent**: this bridge's own numbers and the whole report as the bridge would send it now.
- **Honest words.** The reports aren't called anonymous, since they carry an ID that stays the same; the question says so.
- **No secret on the bridge.** Google Analytics takes reports from anyone who has its API secret. The bridge has none: it posts to a relay on the project's own host, and only the relay has the secret.
- **Asked once per question, not per version.** The answer outlives every change of firmware. Only when a report comes to tell more than people were asked about is everybody asked again, whatever they answered before.
- **A yes is for one address.** A build that reports to another host than the one agreed to sends nothing.
- **Less important than anything else the bridge does.** No report during an update or its self-test, or while memory is short.

## Which bridges ask

All of them, official or not, except builds with `CHB_USAGE_URL` set to `""` ([custom-builds.md](custom-builds.md#usage-statistics)). There the page shows no question and no switch, and the API has no trace of it.

A report says whether the running image carries the project's signature (`official`). The bridge finds that out once after each start, by reading its own image. Until it knows (a few seconds), `/api/info` says `"usage": {"ready": false}` and the page asks again later.

`CHB_USAGE_URL` is where the reports go. Whoever publishes builds for other people changes it to a relay of their own or to `""`.

## The choice

Where it is asked and changed is in [settings-page.md](settings-page.md#usage-statistics). It is kept in system records, not in the settings documents, so no backup has it:

| Record | Holds |
|---|---|
| `use_share` | `1` or `0`. Missing: not answered |
| `use_answer` | Which question that answered, and the random number a yes made: `1 1804289383.846930886`, or `1 ` for a no |
| `use_seen` | The number of the last question that opened by itself, so that each does so only once |
| `use_host` | The host the yes was given for |
| `use_id` | The random number the reports carry, two numbers and a dot |
| `use_at` | When the last `first` or `daily` report was sent |
| `use_fw` | The version in the last report |
| `restarts` | Restarts by cause since the last `first` or `daily` report, and which build they belong to. `chb_settings` counts them at every start, whether or not anybody shares |

- **Turning it on** makes a new number. **Turning it off** deletes the number and the notes about the last report, so a later yes can't be connected with an earlier one. Both clear the counted restarts, so nothing from before a yes is ever told.
- **Reports to another address.** When `CHB_USAGE_URL` of the running build names another host than `use_host`, sharing is off there: nothing is sent, the API and the switch say so, and nobody is asked.
- **Erase All Settings** takes everything away, and the question comes again.
- **Asking again.** `USAGE_QUESTION` in `chb_usage_report.h` is the number of the question. It goes up by one whenever a report comes to tell more than the question before it said. An answer counts for its own question only: after such an update the choice is open again. A yes then goes on with the bridge's number.

## When

| `report` | When |
|---|---|
| `first` | About 15 seconds after somebody chose Share |
| `daily` | Once a day |
| `update` | Once after the version changed, besides that day's `daily` |

- The first check comes 10 to 20 minutes after a start, at random, so that bridges coming back from a power cut don't all report at once; then one every 15 minutes.
- A day begins at midnight UTC+8, the time zone of the Analytics property. Without a clock, a report goes out after an hour, then every 24 hours.
- A connection that fails is tried again at the next check, three times a day at most. An answer that the report itself is refused (`4xx` but `429`) ends the tries for that day. So does a relay that isn't there yet: the bridges that share begin to report within a day after it is.
- A report needs 53 KB of free internal RAM, with 20 KB of it in one piece, or it waits.
- The log says each time what happened, with the tag `usage`: `Usage statistics sent (2 robots)`, or why not.

## The report

`POST` to `CHB_USAGE_URL`, `Content-Type: application/json`, at most 4 KB. An example is `test/fixtures/usage/report.json`.

| Field | Meaning |
|---|---|
| `schema` | The format's number, 1 |
| `report` | `first`, `daily` or `update` |
| `updated_from` | With `update` only: the version in the report before |
| `id` | The random number |
| `firmware` | The version, `1.2.3` or `1.2.3-beta.4`. What a build of one's own adds to it is left out; `0.0.0` when it is no such version |
| `official` | Whether the running image carries the project's signature. The bridge says so itself; the relay can't check it |
| `build`, `channel`, `psram` | The build as in a release file's name, the update channel, and whether there is PSRAM |
| `platform`, `paired` | `homekit`, `matter`, `off` or `none` (not chosen yet), and whether at least one controller is paired |
| `mqtt` | Whether MQTT is on |
| `uptime_h` | Whole hours since the last start |
| `restarts` | How often the bridge restarted since the last `first` or `daily` report, by cause ([below](#restarts-and-crashes)); at most 999 each |
| `crash_after_h` | Whole hours it had run when it last crashed or hung. `null` without a crash in `restarts`, or when that isn't known |
| `crash_at` | Where in the firmware that was: up to eight addresses in hex, the crash first, then its callers. `null` when no address is known, and always in a build of one's own |
| `robots` | How many robots the bridge has |
| `models` | The same robots by model, sorted, each model once: `model`, `robots`, and `cloud_robots`, those reached through the cloud |

**What is never in it:** the log, the text of a crash, the bridge's name or ID, MAC and IP addresses, the Wi-Fi network, the names, IDs and serial numbers of robots, maps, rooms, schedules, the account, and anything somebody typed. A field that isn't in the table is refused by the relay, so adding one takes a new version of the relay, this document and the privacy page first.

**Models** are Roborock's own code, `maker.vacuum.model`, in lower-case letters, digits, `_` and `-`. Anything else is sent as `null`, and so is what could tell one robot from another: eight digits or twelve hexadecimal ones in a row, or the robot's own serial number or ID. `test/fixtures/usage/models.json` lists what counts, for the firmware and the relay.

### Restarts and crashes

| Cause | Counts |
|---|---|
| `power` | The power was connected again, or somebody pressed the reset button |
| `planned` | Somebody asked for it on the page, or an update was installed |
| `rollback` | An update went back to this version |
| `low_voltage` | The supply dropped too low (brownout) |
| `crash`, `watchdog` | The firmware crashed, or the chip's watchdog ended a hang |
| `other` | Anything else |

They are counted at the very beginning of a start, so that a bridge that crashes a few seconds later, over and over, counts every time. They belong to one build: when another image starts, the counts begin at zero.

An address of a crash counts only when it lies in this image's code or the chip's ROM: a damaged stack can hold anything, a password included. Look them up with the release's `symbols-<version>-esp32s3.elf.gz` ([firmware-update.md](firmware-update.md)):

```sh
xtensa-esp32s3-elf-addr2line -pfiaC -e symbols-0.4.0-esp32s3.elf 4201848e 42018a10 4201b0c4
```

## The relay

`relay/usage/worker.mjs`, a Cloudflare Worker on the project's own host. The bridges' own address there never changes; what is behind it may.

| Request | Answer |
|---|---|
| `POST /usage/v1` with a good report | `204` once Analytics has taken it |
| The same with anything wrong | `400` with `error` and the first bad `field`; `411`, `413`, `415` for the length, the size and the type |
| `GET /usage/v1` | `{"schemas": [1]}`, to see that it runs and which formats it takes |
| `POST /usage/test` | As `/usage/v1`, but the events are marked for Analytics' DebugView and enter no report |
| Analytics doesn't answer, or the secrets are missing | `502`, `503`: the bridge tries again |

- It checks every field, adds the country Cloudflare says the request came from, and passes the numbers on. **The bridge's IP address and headers are not passed on**, nothing is logged and nothing is stored.
- The secrets `GA_MEASUREMENT_ID` and `GA_API_SECRET` are set in Cloudflare and are nowhere in this repository, its history or its CI.
- Cloudflare must never challenge `/usage/`, as with `/firmware/`.
- **Order of a change:** the relay takes a new schema first, then a firmware sends it. It keeps taking the old ones.

### In Google Analytics

The number is the `client_id`, so a bridge is a "user". Advertising use is denied in every request.

| Event | For | Parameters |
|---|---|---|
| `bridge_report` | Each `first` and `daily` report | `report_type`, `psram`, `paired`, `mqtt`, `robot_count`, `model_count`, `models`, and the numbers `robots` and `cloud_robots` |
| `bridge_health` | The same reports | `psram`, `uptime_range`, `crashed`, `crash_after`, `crash_at`, and the numbers `uptime_h`, `restarts`, `crashes`, `hangs`, `rollbacks`, `low_voltage`, `power_ons` |
| `robot_group` | Each model in it | `robot_model`, and the numbers `group_robots` and `group_cloud` |
| `bridge_update` | Each `update` report | `prev_version` |

All but `robot_group` also have `schema`, `fw_version`, `release` (stable or beta), `fw_origin` (official or own), `channel`, `build` and `platform`; `robot_group` has those without `schema` and `channel`. A parameter shows in a report only after it was made a custom dimension, or a custom metric for the numbers. That doesn't work backwards, so they come before the relay.

### Reading the numbers

- Only owners who agreed are counted, so they are a lower bound, and nobody knows of how many.
- Turning sharing off and on, or erasing the bridge, makes a new number: the same bridge then counts twice in a longer period. Compare days, not months.
- How stable a version is: `crashes` by `fw_version`, divided by the number of `bridge_health` events, is about the crashes per bridge and day. Leave `low_voltage` and `power_ons` out of that: they are about the power supply.
- A bridge that never stays up long enough to report isn't in the numbers.
- To add up robots, take a single day: every daily report holds the full count.

## The website

The website asks its visitors a question of its own, about Google Analytics in the browser, and loads nothing from Google before a yes (`site/assets/analytics.js`). `GA_ID` in `tools/build_site.py` is its stream, another one than the bridges'. With `""` nothing of it is on the site.

## Testing

- `make -C test/host`: the report, the restarts, the days, the tries, the choice.
- `node --test test/relay/worker_test.mjs`: the relay, with Analytics replaced.
- `python3 test/emulator/e2e.py usage`: from the page's request to a report at the simulated cloud ([testing.md](testing.md)).
- `node test/web/test_page.mjs usage`: the question, its card and the switch.
- On a board: build with `CHB_USAGE_URL` set to a server on the computer, or to `…/usage/test`.
