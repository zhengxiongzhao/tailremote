#pragma once

#include "MiniQr.h"
#include "tr_panel.h"
#include "tr_settings.h"
#include "tr_tailscale.h"
#include "wol/tr_wol.h"

#ifndef TAILREMOTE_VERSION
#define TAILREMOTE_VERSION "2.5.1"
#endif

typedef enum {
    TR_TAB_TAILSCALE = 0,
    TR_TAB_DIRECT = 1,
    TR_TAB_PUBLIC = 2,
} tr_share_tab_t;

enum { TR_PUBLIC_MAX = 128 };
typedef struct {
    char id[16], name[80];
    bool online;
    bool is_recent;
} tr_public_peer_t;

long tr_panel_public_login(const char *base, const char *id, const char *password, char *link, size_t cap);

typedef enum {
    TR_PUBLIC_STOPPED = 0,
    TR_PUBLIC_CONNECTING = 1,
    TR_PUBLIC_ONLINE = 2,
    TR_PUBLIC_ERROR = 3,
} tr_public_status_t;

typedef enum {
    TR_FOCUS_NONE = 0,
    TR_FOCUS_DIRECT_PORT = 1,
    TR_FOCUS_PUBLIC_HOST_PW = 2,
    TR_FOCUS_PUBLIC_REMOTE_ID,
    TR_FOCUS_PUBLIC_ACCESS,
    TR_FOCUS_PUBLIC_SERVER_URL,
    TR_FOCUS_PUBLIC_SERVER_KEY,
} tr_panel_focus_t;

typedef struct {
    char id[128];
    char hostname[128];
    char dns[256];
    char ipv4[64];
    char ipv6[64];
    char url[300];
    char relay[64];
    tr_lan_iface_t wol_lans[TR_WOL_MAX_PEER_LANS];
    size_t wol_lan_count;
    bool online;
    bool viewing;
    bool incoming;
    bool is_relayed;
    bool is_peer_relay;
    bool can_wake;
    bool is_desktop;
    int latency_ms; /* < 0 if unknown */
    int probe_misses;
    int64_t last_seen_epoch;

    /* Transient UI states matching macOS / Windows Hub */
    int64_t connecting_until_ms;
    int64_t waking_until_ms;
    int64_t copied_until_ms;
    char pending_wake_feedback[96];
    bool pending_wake_is_err;
    char wake_feedback[96];
    bool wake_feedback_is_err;
    int64_t wake_feedback_until_ms;
} tr_panel_peer_t;

typedef struct {
    char hostname[128];
    char url[300];
    char version[64];
    char network_error[192];
    bool host_running;
    uint16_t host_port;
    int active_sessions;
    int display_count;
    bool launch_at_login;
    bool server_decorations;
    int shadow_pad;

    /* Share tab & Direct Network (LAN / VPN) */
    tr_share_tab_t share_tab;
    bool direct_enabled;
    uint16_t direct_port;
    char direct_token[64];
    char direct_addrs[8][64];
    size_t direct_addr_count;
    size_t direct_addr_index;
    char direct_url[300];
    uint8_t direct_qr_buf[MINIQR_BUF_LEN];
    bool direct_qr_valid;
    char direct_qr_url[300];
    int64_t direct_copied_until_ms;
    char direct_error[128];
    bool port_editing;
    char port_buf[8];
    bool port_err;

    /* Public Server (RustDesk-style relay) */
    bool public_enabled;
    tr_public_status_t public_status;
    char public_server_url[256];
    char public_server_key[128];
    char public_password[128];
    bool public_insecure_tls;
    char public_device_id[32];
    char public_device_pw[64];
    char public_error[128];
    char public_saved_server_url[256];
    char public_remote_id[32], public_access[128];
    char public_viewer_error[128];
    bool public_connecting;
    tr_public_peer_t public_peers[TR_PUBLIC_MAX];
    int public_peer_count;
    bool public_list_error;
    bool public_remove_open;
    char public_remove_id[16];
    char public_remove_name[80];
    int64_t public_copied_until_ms;
    bool public_dirty;
    bool public_host_pw_dirty;
    tr_panel_focus_t focus;
    bool focus_select_all;

    /* Cached AI CLI detection for One-Click Fix with AI */
    bool has_ai_cli;
    char ai_cli_name[32];

    tr_panel_peer_t peers[TR_DISCOVERY_MAX_PEERS];
    size_t peer_count;
    bool peers_scanning;
    char incoming_ips[16][64];
    size_t incoming_ip_count;

    uint8_t qr_buf[MINIQR_BUF_LEN];
    bool qr_valid;
    char qr_url[300];

    /* In-app update notification */
    bool update_available;
    bool update_sheet_open;
    char update_latest[64];
    char update_notes[512];
    char update_release_url[320];
    char update_pkg_url[320];
    char update_sha256[65];

    int64_t copied_until_ms;
    char toast_text[128];
    int64_t toast_until_ms;
} tr_panel_state_t;

int64_t tr_panel_monotonic_ms(void);
void tr_panel_update_direct_url_and_qr(tr_panel_state_t *st);
bool tr_panel_autostart_is_enabled(void);
bool tr_panel_autostart_set_enabled(bool enable);
bool tr_panel_sync_peer_incoming_flags(tr_panel_state_t *st);
bool tr_panel_local_http_request(uint16_t port, const char *method, const char *path,
                                 const char *json_body, int timeout_ms,
                                 char *resp_buf, size_t resp_cap,
                                 const char **body_out, size_t *body_len_out,
                                 int *http_status_out);
bool tr_panel_post_local_direct(uint16_t port, const char *json_body, tr_panel_state_t *st,
                                char *err_out, size_t err_cap);
bool tr_panel_post_local_public(uint16_t port, const char *json_body, tr_panel_state_t *st,
                                char *err_out, size_t err_cap);
void tr_panel_init_state_defaults(tr_panel_state_t *st);
void tr_panel_refresh_live_state(tr_panel_state_t *st, uint16_t host_port, bool fuzz_mode);
bool tr_panel_merge_live_state(tr_panel_state_t *dst, const tr_panel_state_t *src);
void tr_panel_populate_preview_state(tr_panel_state_t *st);
void tr_panel_apply_preview_update_sheet(tr_panel_state_t *st, bool force_open);
