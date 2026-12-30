// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "chb_core.h"

// The memory that runs short; PSRAM is counted by itself.
#define HEAP_INTERNAL (MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)

#define WEB_MAX_JSON_BODY (16 * 1024) // the offer of a live video is long
#define WEB_RECV_WAIT_S 3 // for the rest of a request; long enough for a lost packet to be sent again
#define WEB_MAX_BACKUP (48 * 1024)

typedef struct {
    httpd_req_t *req;
    uint32_t client_ip;   // IPv4, network byte order; 0 when unknown
    bool hotspot;         // the client is on the setup hotspot
    bool session;         // a valid admin session
    bool setup;           // setup mode
    const char *path;     // after "/api/", without the query
    char cookie[96];      // Set-Cookie value, kept until the response is sent
} web_ctx_t;

extern httpd_handle_t g_web;

// Responses. web_json takes ownership of `body` (NULL sends "{}").
esp_err_t web_json(httpd_req_t *req, int status, cJSON *body);
esp_err_t web_error(httpd_req_t *req, int status, const char *code);
esp_err_t web_text(httpd_req_t *req, const char *text);
const char *web_status_line(int status);

// Request bodies. NULL when missing, too large or malformed.
char *web_read_body(httpd_req_t *req, size_t max, size_t *len);
cJSON *web_read_json(httpd_req_t *req);

bool web_setup_mode(void);
// Whether a request counts as signed in: a session cookie, or without a
// password, a home-network request naming the bridge in its Host header.
// `*bad_host` is set when the Host header names something else.
bool web_signed_in(httpd_req_t *req, bool hotspot, bool *bad_host);
// Mark setup finished (needs the admin password): turns the setup
// endpoints off and the hotspot off after 5 minutes. `why` is logged.
esp_err_t web_finish_setup(const char *why);
uint32_t web_client_ip(httpd_req_t *req);

// Admin password and sessions (chb_web_auth.c).
typedef enum {
    WEB_ADMIN_UNSET,    // no password and no choice yet
    WEB_ADMIN_SET,
    WEB_ADMIN_DECLINED, // the person chose to go without one
} web_admin_t;
web_admin_t auth_admin(void);
const char *auth_admin_name(web_admin_t a);
bool auth_admin_set(void);
void auth_admin_forget(void); // the "admin" document changed behind auth's back
esp_err_t auth_decline(void);  // go without a password, removing any
bool auth_check_password(const char *password);
esp_err_t auth_set_password(const char *password);
bool auth_session_valid(httpd_req_t *req);
void auth_new_session(web_ctx_t *ctx);  // fills ctx->cookie
void auth_end_session(web_ctx_t *ctx);  // fills ctx->cookie with an expired one
void auth_end_all(void);
int auth_locked_s(uint32_t ip);
void auth_failed(uint32_t ip);
void auth_succeeded(uint32_t ip);

typedef esp_err_t (*web_handler_t)(web_ctx_t *ctx);

// JSON shapes (chb_web_json.c).
cJSON *json_bridge_status(void);
cJSON *json_bridge_info(void);
cJSON *json_info(const web_ctx_t *ctx);
char *text_bridge_debug(void);
int json_controllers(void);

// The robots and the account (chb_web_vacs.c).
esp_err_t vacs_init(void);
// Answers the request on a task that may wait, so that the server's can go on.
esp_err_t web_later(web_ctx_t *ctx, web_handler_t fn);
cJSON *json_vac(const chb_vac_t *v);
cJSON *json_account(bool with_email);
esp_err_t vacs_path(web_ctx_t *ctx);
esp_err_t get_scenes(web_ctx_t *ctx);
esp_err_t scenes_path(web_ctx_t *ctx);
esp_err_t later_code(web_ctx_t *ctx);
esp_err_t later_account(web_ctx_t *ctx);
esp_err_t later_sign_out(web_ctx_t *ctx);
esp_err_t later_found(web_ctx_t *ctx);
esp_err_t later_add(web_ctx_t *ctx);

// The API (chb_web_api.c).
esp_err_t api_dispatch(web_ctx_t *ctx);
esp_err_t api_logs(httpd_req_t *req);

// WebSocket (chb_web_ws.c).
void ws_init(void);
esp_err_t ws_admit(httpd_req_t *req);
esp_err_t ws_welcome(httpd_req_t *req);
esp_err_t ws_handler(httpd_req_t *req);
void ws_close_fd(int fd);
void ws_close_all(void);

// QR code for the pairing payload (chb_web_qr.c).
cJSON *qr_json(const char *text);
