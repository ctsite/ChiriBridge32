# The page

`web/src/` holds plain JavaScript, one style sheet and one HTML file. `tools/build_web.py` puts them into one page and packs it: names inside functions are shortened (terser), then gzip as small as it gets (zopfli). The bridge sends that file from flash as it is.

## Rules

- **At most 128 KB packed.** The build stops above that.
- **It asks nobody but the bridge.** No fonts, scripts or pictures from elsewhere. The one exception is live video, which connects to the robot or Roborock's relay after a button is pressed.
- **Few connections.** The bridge takes seven at once, for all pages. A page uses one WebSocket and asks for one thing after another. A hidden page closes its WebSocket after a minute.
- **State goes in, HTML comes out.** `S` is the page's state, `V` its screens, `A` what a tap does, `I` what typing does. `R()` draws again and changes only what differs.
- **Nothing outside the page is trusted as HTML.** Names of robots and rooms, the log and error texts go through `esc()`.

## Files

| File | What |
|---|---|
| `core.js` | State, drawing, requests, WebSocket, languages |
| `views.js` | Icons and the pieces every screen is made of |
| `setup.js` | First-time setup, the account, pairing |
| `settings.js` | Settings, network, MQTT, firmware, logs, backup |
| `map.js` | Reading and drawing maps, and the fingers on them |
| `robots.js` | Robots |
| `homescreen.js` | Adding the page to a phone's home screen: who is offered it, and the steps |
| `main.js` | Addresses, history, start |
| `touch-icon.png` | The icon there, 180 x 180, in the page itself. `node tools/touch_icon.mjs` draws it from `site/assets/icon.svg` |

## Language

English is the default; the page starts in the browser's language when it is there. A choice made on the page is kept on the bridge. Texts are in `i18n/ui/<code>.json` ([i18n/README.md](../i18n/README.md)).

## Trying it without a bridge

```sh
python3 tools/mock_server.py
```

It pretends to be a bridge with robots that move ([testing.md](testing.md)).
