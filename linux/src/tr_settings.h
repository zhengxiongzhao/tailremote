#pragma once

#include "tr_json.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TR_DIRECT_DEFAULT_PORT 7444
#define TR_LOCAL_KEY_HEADER "X-TailRemote-Local"
#define TR_LOCAL_KEY_BYTES 32
#define TR_LOCAL_KEY_HEX_LEN (TR_LOCAL_KEY_BYTES * 2)

typedef struct {
    bool enabled;
    bool has_enabled;
    uint16_t port;
    char token[65];
} tr_direct_settings_t;

typedef struct {
    bool enabled;
    char server_url[256];
    char server_key[128];
    char password[128];
    bool insecure_tls;
} tr_public_settings_t;

bool tr_settings_config_dir(char *out, size_t cap);
bool tr_settings_path(char *out, size_t cap);
bool tr_settings_local_key_path(char *out, size_t cap);
bool tr_settings_is_valid_local_key(const char *key);
bool tr_settings_write_local_key(const char *key);
bool tr_settings_read_local_key(char *out, size_t cap);
void tr_settings_remove_local_key(const char *expected_key);
int tr_settings_lock_acquire(const char *path);
void tr_settings_lock_release(int lock_fd);
bool tr_settings_write_atomic_0600(const char *path, const char *data, size_t len);

bool tr_settings_is_valid_direct_port(int port, uint16_t host_port);
bool tr_settings_parse_direct_port_jv(const tr_jv_t *v, uint16_t host_port, uint16_t *port_out);

void tr_settings_load_direct(tr_direct_settings_t *out);
bool tr_settings_resolve_direct_enabled(const tr_direct_settings_t *cfg, bool tailscale_installed);
bool tr_settings_save_direct(const tr_direct_settings_t *cfg);

bool tr_settings_load_share_tab_is_direct(void);
bool tr_settings_save_share_tab_is_direct(bool is_direct);
int tr_settings_load_share_tab(void);
bool tr_settings_save_share_tab(int tab);

void tr_settings_load_public(tr_public_settings_t *out);
bool tr_settings_save_public(const tr_public_settings_t *cfg);
bool tr_settings_load_public_identity(char *id_out, size_t id_cap, char *pw_out, size_t pw_cap);

/* Server-scoped viewer history contains device IDs only. */
size_t tr_public_recent(const char *server, const char *add, char ids[50][16]);

typedef struct {
    char recent[50][16];
    size_t recent_count;
    char removed[128][16];
    size_t removed_count;
} tr_public_viewer_lists_t;

void tr_public_viewer_normalize_server(const char *server, char *out, size_t cap);
void tr_public_viewer_load(const char *server, tr_public_viewer_lists_t *out);
bool tr_public_viewer_password(const char *server, const char *id, char *out, size_t cap);
bool tr_public_viewer_connected(const char *server, const char *id, const char *new_password);
bool tr_public_viewer_remove(const char *server, const char *id);

bool tr_settings_is_valid_device_id(const char *s);
bool tr_settings_load_or_create_device_id(char *out, size_t cap);

#ifdef __cplusplus
}
#endif
