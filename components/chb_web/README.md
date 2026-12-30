# chb_web

HTTP server on port 80: serves the embedded gzipped UI (built from `web/`), the JSON API, and the WebSocket for live updates. Handles admin password creation, login sessions and the setup-mode-only endpoints.

Depends on: `chb_core`, `chb_settings`, `chb_log`, `chb_net`, `chb_mqtt`, `chb_ota`. It reaches HomeKit and Matter only through `chb_core`'s platform interface. The page is built at compile time by `tools/build_web.py` with the languages the build options pick.

Spec: [http-api.md](../../docs/http-api.md), [web-ui.md](../../docs/web-ui.md)
