#include "tr_settings.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/file.h>
#ifdef __linux__
#include <sys/random.h>
#endif
#include <sys/stat.h>
#include <unistd.h>

static bool verify_or_repair_parent_dir(const char *path, bool create_missing) {
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s", path);
    char *slash = strrchr(dir, '/');
    if (!slash || slash == dir) return true;
    *slash = '\0';

    if (create_missing) {
        for (char *p = dir + 1; *p; ++p) {
            if (*p == '/') {
                *p = '\0';
                (void)mkdir(dir, 0755);
                *p = '/';
            }
        }
        (void)mkdir(dir, 0700);
    }

    struct stat st;
    if (lstat(dir, &st) != 0 || !S_ISDIR(st.st_mode)) {
        return false;
    }
    uid_t uid = geteuid();
    if (st.st_uid == uid) {
        if ((st.st_mode & 0777) != 0700) {
            if (chmod(dir, 0700) != 0) return false;
        }
        return true;
    }
    return st.st_uid == 0 && (st.st_mode & S_ISVTX) != 0;
}

bool tr_settings_config_dir(char *out, size_t cap) {
    if (!out || cap == 0) return false;
    const char *xdg = getenv("XDG_CONFIG_HOME");
    if (xdg && xdg[0]) {
        int n = snprintf(out, cap, "%s/tailremote", xdg);
        return n > 0 && (size_t)n < cap;
    }
    const char *home = getenv("HOME");
    if (!home || !home[0]) return false;
    int n = snprintf(out, cap, "%s/.config/tailremote", home);
    return n > 0 && (size_t)n < cap;
}

bool tr_settings_path(char *out, size_t cap) {
    if (!out || cap == 0) return false;
    const char *override = getenv("TAILREMOTE_SETTINGS_PATH");
    if (override && override[0]) {
        int n = snprintf(out, cap, "%s", override);
        return n > 0 && (size_t)n < cap;
    }
    char dir[PATH_MAX];
    if (!tr_settings_config_dir(dir, sizeof(dir))) return false;
    int n = snprintf(out, cap, "%s/settings.json", dir);
    return n > 0 && (size_t)n < cap;
}

int tr_settings_lock_acquire(const char *path) {
    if (!path || !path[0]) return -1;
    if (!verify_or_repair_parent_dir(path, true)) return -1;

    char lock_path[PATH_MAX];
    int n = snprintf(lock_path, sizeof(lock_path), "%s.lock", path);
    if (n <= 0 || (size_t)n >= sizeof(lock_path)) return -1;

    int fd = open(lock_path, O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return -1;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != geteuid()) {
        close(fd);
        return -1;
    }
    (void)fchmod(fd, 0600);

    while (flock(fd, LOCK_EX) != 0) {
        if (errno == EINTR) continue;
        close(fd);
        return -1;
    }
    return fd;
}

void tr_settings_lock_release(int lock_fd) {
    if (lock_fd < 0) return;
    (void)flock(lock_fd, LOCK_UN);
    close(lock_fd);
}

bool tr_settings_write_atomic_0600(const char *path, const char *data, size_t len) {
    if (!path || !path[0] || (!data && len > 0)) return false;
    if (!verify_or_repair_parent_dir(path, true)) return false;

    char tmp[PATH_MAX];
    int fd = -1;
    for (int attempt = 0; attempt < 8; ++attempt) {
        uint8_t rnd[8] = {0};
        size_t got = 0;
#ifdef __linux__
        while (got < sizeof(rnd)) {
            ssize_t r = getrandom(rnd + got, sizeof(rnd) - got, 0);
            if (r > 0) {
                got += (size_t)r;
                continue;
            }
            if (r < 0 && errno == EINTR) continue;
            break;
        }
#endif
        if (got < sizeof(rnd)) {
            int ufd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
            if (ufd >= 0) {
                while (got < sizeof(rnd)) {
                    ssize_t r = read(ufd, rnd + got, sizeof(rnd) - got);
                    if (r > 0) {
                        got += (size_t)r;
                        continue;
                    }
                    if (r < 0 && errno == EINTR) continue;
                    break;
                }
                close(ufd);
            }
        }
        static const char hex[] = "0123456789abcdef";
        char suffix[17];
        for (size_t i = 0; i < sizeof(rnd); ++i) {
            suffix[i * 2] = hex[rnd[i] >> 4];
            suffix[i * 2 + 1] = hex[rnd[i] & 0x0F];
        }
        suffix[16] = '\0';
        int tn = snprintf(tmp, sizeof(tmp), "%s.%ld.%s.tmp", path, (long)getpid(), suffix);
        if (tn <= 0 || (size_t)tn >= sizeof(tmp)) return false;
        fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (fd >= 0) break;
        if (errno != EEXIST) return false;
    }
    if (fd < 0) return false;
    if (fchmod(fd, 0600) != 0) {
        close(fd);
        (void)unlink(tmp);
        return false;
    }

    size_t written = 0;
    while (written < len) {
        ssize_t n = write(fd, data + written, len - written);
        if (n < 0) {
            if (errno == EINTR) continue;
            close(fd);
            (void)unlink(tmp);
            return false;
        }
        written += (size_t)n;
    }

    if (fsync(fd) != 0) {
        close(fd);
        (void)unlink(tmp);
        return false;
    }
    if (close(fd) != 0) {
        (void)unlink(tmp);
        return false;
    }
    if (rename(tmp, path) != 0) {
        (void)unlink(tmp);
        return false;
    }
    return true;
}

bool tr_settings_is_valid_direct_port(int port, uint16_t host_port) {
    if (port < 1024 || port > 65535) return false;
    if (port == 7443 || port == 17581) return false;
    if (host_port != 0 && port == (int)host_port) return false;
    return true;
}

bool tr_settings_parse_direct_port_jv(const tr_jv_t *v, uint16_t host_port, uint16_t *port_out) {
    if (!v || v->type != TR_JV_NUMBER) return false;
    int64_t p = 0;
    if (v->u.num.is_int) {
        p = v->u.num.i;
    } else {
        double d = v->u.num.d;
        if (!(d >= 1024.0 && d <= 65535.0)) return false;
        int64_t di = (int64_t)d;
        if ((double)di != d) return false;
        p = di;
    }
    if (p < 1024 || p > 65535) return false;
    if (!tr_settings_is_valid_direct_port((int)p, host_port)) return false;
    if (port_out) *port_out = (uint16_t)p;
    return true;
}

static tr_jv_t *read_settings_doc(void) {
    char path[PATH_MAX];
    if (!tr_settings_path(path, sizeof(path))) return NULL;
    if (!verify_or_repair_parent_dir(path, false)) return NULL;
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return NULL;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != geteuid()) {
        close(fd);
        return NULL;
    }
    if ((st.st_mode & 0777) != 0600) {
        (void)fchmod(fd, 0600);
    }
    enum { kMaxBytes = 65536 };
    char *buf = (char *)malloc(kMaxBytes);
    if (!buf) {
        close(fd);
        return NULL;
    }
    size_t n = 0;
    while (n < (size_t)(kMaxBytes - 1)) {
        ssize_t r = read(fd, buf + n, (size_t)(kMaxBytes - 1) - n);
        if (r < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (r == 0) break;
        n += (size_t)r;
    }
    close(fd);
    if (n == 0) {
        free(buf);
        return NULL;
    }
    buf[n] = '\0';
    tr_jv_t *root = tr_json_parse(buf, n);
    free(buf);
    if (!tr_jv_is_obj(root)) {
        tr_json_free(root);
        return NULL;
    }
    return root;
}

static void parse_direct_from_doc(const tr_jv_t *root, tr_direct_settings_t *out) {
    memset(out, 0, sizeof(*out));
    out->enabled = false;
    out->has_enabled = false;
    out->port = TR_DIRECT_DEFAULT_PORT;
    if (!root) return;

    const tr_jv_t *dn = tr_jv_get(root, "directNetwork");
    if (!tr_jv_is_obj(dn)) return;
    const tr_jv_t *en = tr_jv_get(dn, "enabled");
    if (en && en->type == TR_JV_BOOL) {
        out->enabled = en->u.b;
        out->has_enabled = true;
    }
    uint16_t p = TR_DIRECT_DEFAULT_PORT;
    if (tr_settings_parse_direct_port_jv(tr_jv_get(dn, "port"), 0, &p)) {
        out->port = p;
    }
    const char *tok = tr_jv_str(tr_jv_get(dn, "token"), NULL);
    if (tok && tok[0]) {
        snprintf(out->token, sizeof(out->token), "%s", tok);
    }
}

static int parse_share_tab_from_doc(const tr_jv_t *root) {
    if (!root) return 0;
    const char *tab = tr_jv_str(tr_jv_get(root, "shareTab"), NULL);
    if (tab && strcmp(tab, "direct") == 0) return 1;
    if (tab && strcmp(tab, "public") == 0) return 2;
    return 0;
}

static bool fill_csprng_bytes(uint8_t *buf, size_t len) {
    size_t got = 0;
#ifdef __linux__
    while (got < len) {
        ssize_t r = getrandom(buf + got, len - got, 0);
        if (r > 0) {
            got += (size_t)r;
            continue;
        }
        if (r < 0 && errno == EINTR) continue;
        if (r < 0 && errno == ENOSYS) break;
        return false;
    }
    if (got == len) return true;
#endif
    int ufd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (ufd < 0) return false;
    while (got < len) {
        ssize_t r = read(ufd, buf + got, len - got);
        if (r > 0) {
            got += (size_t)r;
            continue;
        }
        if (r < 0 && errno == EINTR) continue;
        close(ufd);
        return false;
    }
    close(ufd);
    return true;
}

static void write_jv_to_jb(tr_jb_t *jb, const tr_jv_t *v) {
    if (!v) {
        tr_jb_null(jb);
        return;
    }
    switch (v->type) {
    case TR_JV_NULL:
        tr_jb_null(jb);
        break;
    case TR_JV_BOOL:
        tr_jb_bool(jb, v->u.b);
        break;
    case TR_JV_NUMBER:
        if (v->u.num.is_int) tr_jb_int(jb, v->u.num.i);
        else tr_jb_double(jb, v->u.num.d);
        break;
    case TR_JV_STRING:
        tr_jb_strn(jb, v->u.str.s ? v->u.str.s : "", v->u.str.len);
        break;
    case TR_JV_ARRAY:
        tr_jb_arr_begin(jb);
        for (size_t i = 0; i < v->u.arr.count; ++i) {
            write_jv_to_jb(jb, v->u.arr.items[i]);
        }
        tr_jb_arr_end(jb);
        break;
    case TR_JV_OBJECT:
        tr_jb_obj_begin(jb);
        for (size_t i = 0; i < v->u.obj.count; ++i) {
            if (!v->u.obj.pairs[i].key) continue;
            tr_jb_key(jb, v->u.obj.pairs[i].key);
            write_jv_to_jb(jb, v->u.obj.pairs[i].val);
        }
        tr_jb_obj_end(jb);
        break;
    }
}

static void copy_other_root_keys(tr_jb_t *jb, const tr_jv_t *root,
                                 const char *skip1, const char *skip2) {
    if (!tr_jv_is_obj(root)) return;
    for (size_t i = 0; i < root->u.obj.count; ++i) {
        const char *k = root->u.obj.pairs[i].key;
        if (!k) continue;
        if (skip1 && strcmp(k, skip1) == 0) continue;
        if (skip2 && strcmp(k, skip2) == 0) continue;
        tr_jb_key(jb, k);
        write_jv_to_jb(jb, root->u.obj.pairs[i].val);
    }
}

static bool write_jb_atomic_locked(const char *path, tr_jb_t *jb) {
    size_t len = 0;
    char *json = tr_jb_take(jb, &len);
    if (!json) return false;
    bool ok = tr_settings_write_atomic_0600(path, json, len);
    free(json);
    return ok;
}

void tr_settings_load_direct(tr_direct_settings_t *out) {
    if (!out) return;
    tr_jv_t *root = read_settings_doc();
    parse_direct_from_doc(root, out);
    tr_json_free(root);
}

bool tr_settings_resolve_direct_enabled(const tr_direct_settings_t *cfg, bool tailscale_installed) {
    if (cfg && cfg->has_enabled) {
        return cfg->enabled;
    }
    return !tailscale_installed;
}

bool tr_settings_save_direct(const tr_direct_settings_t *cfg) {
    if (!cfg) return false;
    char path[PATH_MAX];
    if (!tr_settings_path(path, sizeof(path))) return false;
    int lock_fd = tr_settings_lock_acquire(path);
    if (lock_fd < 0) return false;
    tr_jv_t *root = read_settings_doc();
    int tab = parse_share_tab_from_doc(root);
    tr_jb_t jb;
    tr_jb_init(&jb, 512);
    tr_jb_obj_begin(&jb);
    copy_other_root_keys(&jb, root, "directNetwork", "shareTab");
    tr_jb_kv_obj_begin(&jb, "directNetwork");
    tr_jb_kv_bool(&jb, "enabled", cfg->enabled);
    tr_jb_kv_uint(&jb, "port", cfg->port ? cfg->port : TR_DIRECT_DEFAULT_PORT);
    tr_jb_kv_str(&jb, "token", cfg->token);
    tr_jb_obj_end(&jb);
    tr_jb_kv_str(&jb, "shareTab", tab == 2 ? "public" : tab == 1 ? "direct" : "tailscale");
    tr_jb_obj_end(&jb);
    tr_json_free(root);
    bool ok = write_jb_atomic_locked(path, &jb);
    tr_settings_lock_release(lock_fd);
    return ok;
}

int tr_settings_load_share_tab(void) {
    tr_jv_t *root = read_settings_doc();
    int tab = parse_share_tab_from_doc(root);
    tr_json_free(root);
    return tab;
}

bool tr_settings_load_share_tab_is_direct(void) {
    return tr_settings_load_share_tab() == 1;
}

static bool settings_sibling_path(const char *filename, char *out, size_t cap) {
    if (!out || cap == 0) return false;
    const char *override = getenv("TAILREMOTE_SETTINGS_PATH");
    if (override && override[0]) {
        const char *slash = strrchr(override, '/');
        if (slash && slash != override) {
            size_t dir_len = (size_t)(slash - override);
            int n = snprintf(out, cap, "%.*s/%s", (int)dir_len, override, filename);
            return n > 0 && (size_t)n < cap;
        }
        int n = snprintf(out, cap, "%s", filename);
        return n > 0 && (size_t)n < cap;
    }
    char dir[PATH_MAX];
    if (!tr_settings_config_dir(dir, sizeof(dir))) return false;
    int n = snprintf(out, cap, "%s/%s", dir, filename);
    return n > 0 && (size_t)n < cap;
}

bool tr_settings_local_key_path(char *out, size_t cap) {
    return settings_sibling_path("local.key", out, cap);
}

bool tr_settings_is_valid_local_key(const char *key) {
    if (!key) return false;
    size_t len = strlen(key);
    if (len != TR_LOCAL_KEY_HEX_LEN) return false;
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)key[i];
        bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        if (!ok) return false;
    }
    return true;
}

bool tr_settings_write_local_key(const char *key) {
    if (!tr_settings_is_valid_local_key(key)) return false;
    char path[PATH_MAX];
    if (!tr_settings_local_key_path(path, sizeof(path))) return false;
    int lock_fd = tr_settings_lock_acquire(path);
    if (lock_fd < 0) return false;
    char payload[TR_LOCAL_KEY_HEX_LEN + 2];
    int n = snprintf(payload, sizeof(payload), "%s\n", key);
    bool ok = (n == TR_LOCAL_KEY_HEX_LEN + 1) &&
              tr_settings_write_atomic_0600(path, payload, (size_t)n);
    tr_settings_lock_release(lock_fd);
    return ok;
}

bool tr_settings_read_local_key(char *out, size_t cap) {
    if (!out || cap < TR_LOCAL_KEY_HEX_LEN + 1) return false;
    out[0] = '\0';
    char path[PATH_MAX];
    if (!tr_settings_local_key_path(path, sizeof(path))) return false;
    if (!verify_or_repair_parent_dir(path, false)) return false;
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return false;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != geteuid() ||
        (st.st_mode & 0077) != 0 || st.st_size <= 0 || st.st_size > 256) {
        close(fd);
        return false;
    }
    char buf[257];
    size_t n = 0;
    while (n < sizeof(buf) - 1) {
        ssize_t r = read(fd, buf + n, sizeof(buf) - 1 - n);
        if (r < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return false;
        }
        if (r == 0) break;
        n += (size_t)r;
    }
    close(fd);
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r' ||
                     buf[n - 1] == ' ' || buf[n - 1] == '\t')) {
        --n;
    }
    buf[n] = '\0';
    if (!tr_settings_is_valid_local_key(buf)) return false;
    memcpy(out, buf, TR_LOCAL_KEY_HEX_LEN + 1);
    return true;
}

static bool local_key_const_time_eq(const char *a, const char *b) {
    if (!a || !b) return false;
    size_t la = strlen(a), lb = strlen(b);
    if (la == 0 || la != lb) return false;
    unsigned char diff = 0;
    for (size_t i = 0; i < la; ++i) {
        diff |= (unsigned char)a[i] ^ (unsigned char)b[i];
    }
    return diff == 0;
}

void tr_settings_remove_local_key(const char *expected_key) {
    char path[PATH_MAX];
    if (!tr_settings_local_key_path(path, sizeof(path))) return;
    int lock_fd = tr_settings_lock_acquire(path);
    if (lock_fd < 0) return;
    if (expected_key && expected_key[0]) {
        char current[TR_LOCAL_KEY_HEX_LEN + 1];
        if (!tr_settings_read_local_key(current, sizeof(current)) ||
            !local_key_const_time_eq(current, expected_key)) {
            tr_settings_lock_release(lock_fd);
            return;
        }
    }
    (void)unlink(path);
    tr_settings_lock_release(lock_fd);
}

bool tr_settings_save_share_tab(int tab) {
    char path[PATH_MAX];
    if (!tr_settings_path(path, sizeof(path))) return false;
    int lock_fd = tr_settings_lock_acquire(path);
    if (lock_fd < 0) return false;
    tr_jv_t *root = read_settings_doc();
    tr_jb_t jb;
    tr_jb_init(&jb, 512);
    tr_jb_obj_begin(&jb);
    copy_other_root_keys(&jb, root, "shareTab", NULL);
    tr_jb_kv_str(&jb, "shareTab", tab == 2 ? "public" : tab == 1 ? "direct" : "tailscale");
    tr_jb_obj_end(&jb);
    tr_json_free(root);
    bool ok = write_jb_atomic_locked(path, &jb);
    tr_settings_lock_release(lock_fd);
    return ok;
}

bool tr_settings_save_share_tab_is_direct(bool is_direct) {
    return tr_settings_save_share_tab(is_direct ? 1 : 0);
}

static void trim_env_value(char *p) {
    size_t len = strlen(p);
    while (len > 0 && (p[len - 1] == '\n' || p[len - 1] == '\r' || p[len - 1] == ' ' || p[len - 1] == '\t')) {
        p[--len] = '\0';
    }
    if (len >= 2 && ((p[0] == '"' && p[len - 1] == '"') || (p[0] == '\'' && p[len - 1] == '\''))) {
        memmove(p, p + 1, len - 2);
        p[len - 2] = '\0';
    }
}

void tr_settings_load_public(tr_public_settings_t *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    char path[PATH_MAX];
    if (!settings_sibling_path("public.env", path, sizeof(path))) return;
    FILE *f = fopen(path, "r");
    if (!f) return;
    bool has_enabled = false;
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        char *p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (*p == '#' || *p == '\0' || *p == '\n') continue;
        if (strncmp(p, "TR_ENABLED=", 11) == 0) {
            p += 11;
            trim_env_value(p);
            out->enabled = (strcmp(p, "1") == 0 || strcasecmp(p, "true") == 0);
            has_enabled = true;
        } else if (strncmp(p, "TR_SERVER=", 10) == 0) {
            p += 10;
            trim_env_value(p);
            snprintf(out->server_url, sizeof(out->server_url), "%s", p);
        } else if (strncmp(p, "TR_SERVER_KEY=", 14) == 0) {
            p += 14;
            trim_env_value(p);
            snprintf(out->server_key, sizeof(out->server_key), "%s", p);
        } else if (strncmp(p, "TR_PASSWORD=", 12) == 0) {
            p += 12;
            trim_env_value(p);
            snprintf(out->password, sizeof(out->password), "%s", p);
        } else if (strncmp(p, "TR_INSECURE_TLS=", 16) == 0) {
            p += 16;
            trim_env_value(p);
            out->insecure_tls = (strcmp(p, "1") == 0 || strcasecmp(p, "true") == 0);
        }
    }
    fclose(f);
    if (!has_enabled && out->server_url[0] != '\0') {
        out->enabled = true;
    }
}

static void sanitize_env_line_val(const char *src, char *dst, size_t cap) {
    size_t j = 0;
    if (!src || !dst || cap == 0) return;
    for (size_t i = 0; src[i] && j + 1 < cap; ++i) {
        unsigned char c = (unsigned char)src[i];
        if (c < 0x20 || c == 0x7f) continue;
        dst[j++] = (char)c;
    }
    dst[j] = '\0';
}

bool tr_settings_save_public(const tr_public_settings_t *cfg) {
    if (!cfg) return false;
    char path[PATH_MAX];
    if (!settings_sibling_path("public.env", path, sizeof(path))) return false;
    int lock_fd = tr_settings_lock_acquire(path);
    if (lock_fd < 0) return false;

    char url[256], key[128], pw[128];
    sanitize_env_line_val(cfg->server_url, url, sizeof(url));
    sanitize_env_line_val(cfg->server_key, key, sizeof(key));
    sanitize_env_line_val(cfg->password, pw, sizeof(pw));
    size_t ulen = strlen(url);
    while (ulen > 0 && url[ulen - 1] == '/') url[--ulen] = '\0';

    char buf[768];
    int n = snprintf(buf, sizeof(buf),
                     "TR_ENABLED=%s\nTR_SERVER=%s\nTR_SERVER_KEY=%s\n%s%s%sTR_INSECURE_TLS=%s\n",
                     cfg->enabled ? "1" : "0",
                     url, key,
                     pw[0] ? "TR_PASSWORD=" : "", pw[0] ? pw : "", pw[0] ? "\n" : "",
                     cfg->insecure_tls ? "1" : "0");
    bool ok = (n > 0 && (size_t)n < sizeof(buf)) &&
              tr_settings_write_atomic_0600(path, buf, (size_t)n);
    tr_settings_lock_release(lock_fd);
    return ok;
}

bool tr_settings_load_public_identity(char *id_out, size_t id_cap, char *pw_out, size_t pw_cap) {
    if (id_out && id_cap > 0) id_out[0] = '\0';
    if (pw_out && pw_cap > 0) pw_out[0] = '\0';
    char path[PATH_MAX];
    if (!settings_sibling_path("public.json", path, sizeof(path))) return false;
    FILE *f = fopen(path, "r");
    if (!f) return false;
    char buf[2048];
    size_t r = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[r] = '\0';
    tr_jv_t *doc = tr_json_parse(buf, r);
    if (!doc) return false;
    const char *id = tr_jv_str(tr_jv_get(doc, "deviceId"), "");
    const char *pw = tr_jv_str(tr_jv_get(doc, "password"), "");
    bool ok = (id[0] != '\0');
    if (ok && id_out && id_cap > 0) snprintf(id_out, id_cap, "%s", id);
    if (pw[0] != '\0' && pw_out && pw_cap > 0) snprintf(pw_out, pw_cap, "%s", pw);
    tr_json_free(doc);
    return ok;
}

size_t tr_public_recent(const char *server, const char *add, char ids[50][16]) {
    char path[PATH_MAX], line[320];
    if (!server || !*server || strlen(server) > 255 || strpbrk(server, "\r\n\t") ||
        !settings_sibling_path("public.recent", path, sizeof(path))) return 0;
    if (add && (strlen(add) < 6 || strlen(add) > 12 || strspn(add, "0123456789") != strlen(add))) return 0;
    int lock = add ? tr_settings_lock_acquire(path) : -1;
    if (add && lock < 0) return 0;
    size_t count = 0, used = 0;
    char saved[16384];
    if (add) {
        snprintf(ids[count++], 16, "%s", add);
        used = (size_t)snprintf(saved, sizeof(saved), "%s\t%s\n", server, add);
    }
    FILE *file = fopen(path, "r");
    if (file) {
        while (fgets(line, sizeof(line), file)) {
            char *id = strchr(line, '\t');
            if (!id) continue;
            *id++ = '\0';
            id[strcspn(id, "\r\n")] = '\0';
            size_t n = strlen(id);
            if (n < 6 || n > 12 || strspn(id, "0123456789") != n) continue;
            if (strcmp(line, server) == 0) {
                if (count == 50 || (add && !strcmp(add, id))) continue;
                memcpy(ids[count++], id, n + 1);
            }
            if (add && used + strlen(line) + n + 3 <= sizeof(saved))
                used += (size_t)snprintf(saved + used, sizeof(saved) - used, "%s\t%s\n", line, id);
        }
        fclose(file);
    }
    if (add) {
        (void)tr_settings_write_atomic_0600(path, saved, used);
        tr_settings_lock_release(lock);
    }
    return count;
}

static bool is_valid_public_id(const char *id) {
    if (!id) return false;
    size_t n = strlen(id);
    return n >= 6 && n <= 12 && strspn(id, "0123456789") == n;
}

void tr_public_viewer_normalize_server(const char *server, char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = '\0';
    if (!server) return;
    while (*server == ' ' || *server == '\t' || *server == '\r' || *server == '\n') ++server;
    size_t len = strlen(server);
    while (len > 0 && (server[len - 1] == ' ' || server[len - 1] == '\t' ||
                       server[len - 1] == '\r' || server[len - 1] == '\n' ||
                       server[len - 1] == '/')) {
        --len;
    }
    if (len >= cap) len = cap - 1;
    memcpy(out, server, len);
    out[len] = '\0';
}

static tr_jv_t *read_viewer_doc(const char *path) {
    if (!path || !path[0] || !verify_or_repair_parent_dir(path, false)) return NULL;
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return NULL;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != geteuid()) {
        close(fd);
        return NULL;
    }
    if ((st.st_mode & 0777) != 0600) {
        (void)fchmod(fd, 0600);
    }
    enum { kMaxBytes = 131072 };
    char *buf = (char *)malloc(kMaxBytes);
    if (!buf) {
        close(fd);
        return NULL;
    }
    size_t n = 0;
    while (n < (size_t)(kMaxBytes - 1)) {
        ssize_t r = read(fd, buf + n, (size_t)(kMaxBytes - 1) - n);
        if (r < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (r == 0) break;
        n += (size_t)r;
    }
    close(fd);
    if (n == 0) {
        free(buf);
        return NULL;
    }
    buf[n] = '\0';
    tr_jv_t *root = tr_json_parse(buf, n);
    free(buf);
    if (!tr_jv_is_obj(root)) {
        tr_json_free(root);
        return NULL;
    }
    return root;
}

static bool list_contains_id(const char ids[][16], size_t count, const char *id) {
    for (size_t i = 0; i < count; ++i) {
        if (strcmp(ids[i], id) == 0) return true;
    }
    return false;
}

static void parse_viewer_server_entry(const tr_jv_t *srv, tr_public_viewer_lists_t *lists) {
    memset(lists, 0, sizeof(*lists));
    if (!tr_jv_is_obj(srv)) return;
    const tr_jv_t *rec = tr_jv_get(srv, "recent");
    if (tr_jv_is_arr(rec)) {
        size_t n = tr_jv_len(rec);
        for (size_t i = 0; i < n && lists->recent_count < 50; ++i) {
            const char *id = tr_jv_str(tr_jv_at(rec, i), NULL);
            if (is_valid_public_id(id) && !list_contains_id(lists->recent, lists->recent_count, id)) {
                snprintf(lists->recent[lists->recent_count++], 16, "%s", id);
            }
        }
    }
    const tr_jv_t *rem = tr_jv_get(srv, "removed");
    if (tr_jv_is_arr(rem)) {
        size_t n = tr_jv_len(rem);
        for (size_t i = 0; i < n && lists->removed_count < 128; ++i) {
            const char *id = tr_jv_str(tr_jv_at(rem, i), NULL);
            if (is_valid_public_id(id) && !list_contains_id(lists->removed, lists->removed_count, id)) {
                snprintf(lists->removed[lists->removed_count++], 16, "%s", id);
            }
        }
    }
}

void tr_public_viewer_load(const char *server, tr_public_viewer_lists_t *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    char norm[256];
    tr_public_viewer_normalize_server(server, norm, sizeof(norm));
    if (!norm[0]) return;

    char path[PATH_MAX];
    bool has_entry = false;
    if (settings_sibling_path("public.viewer.json", path, sizeof(path))) {
        tr_jv_t *root = read_viewer_doc(path);
        const tr_jv_t *servers = tr_jv_get(root, "servers");
        const tr_jv_t *srv = tr_jv_get(servers, norm);
        if (tr_jv_is_obj(srv)) {
            has_entry = true;
            parse_viewer_server_entry(srv, out);
        }
        tr_json_free(root);
    }
    if (!has_entry) {
        char legacy[50][16];
        size_t n = tr_public_recent(norm, NULL, legacy);
        for (size_t i = 0; i < n && out->recent_count < 50; ++i) {
            if (!list_contains_id(out->removed, out->removed_count, legacy[i]) &&
                !list_contains_id(out->recent, out->recent_count, legacy[i])) {
                snprintf(out->recent[out->recent_count++], 16, "%s", legacy[i]);
            }
        }
    }
}

bool tr_public_viewer_password(const char *server, const char *id, char *out, size_t cap) {
    if (out && cap > 0) out[0] = '\0';
    if (!out || cap == 0 || !is_valid_public_id(id)) return false;
    char norm[256];
    tr_public_viewer_normalize_server(server, norm, sizeof(norm));
    if (!norm[0]) return false;

    char path[PATH_MAX];
    if (!settings_sibling_path("public.viewer.json", path, sizeof(path))) return false;
    tr_jv_t *root = read_viewer_doc(path);
    const tr_jv_t *servers = tr_jv_get(root, "servers");
    const tr_jv_t *srv = tr_jv_get(servers, norm);
    const tr_jv_t *pws = tr_jv_get(srv, "passwords");
    const char *pw = tr_jv_str(tr_jv_get(pws, id), NULL);
    bool ok = (pw && pw[0] != '\0' && strlen(pw) < cap);
    if (ok) snprintf(out, cap, "%s", pw);
    tr_json_free(root);
    return ok;
}

static void jb_write_viewer_server(tr_jb_t *jb, const char *srv_key,
                                   const tr_public_viewer_lists_t *lists,
                                   const tr_jv_t *old_pws,
                                   const char *set_id, const char *set_pw,
                                   const char *del_id) {
    tr_jb_kv_obj_begin(jb, srv_key);
    tr_jb_kv_arr_begin(jb, "recent");
    for (size_t i = 0; i < lists->recent_count; ++i) {
        tr_jb_str(jb, lists->recent[i]);
    }
    tr_jb_arr_end(jb);
    tr_jb_kv_arr_begin(jb, "removed");
    for (size_t i = 0; i < lists->removed_count; ++i) {
        tr_jb_str(jb, lists->removed[i]);
    }
    tr_jb_arr_end(jb);
    tr_jb_kv_obj_begin(jb, "passwords");
    if (tr_jv_is_obj(old_pws)) {
        for (size_t i = 0; i < old_pws->u.obj.count; ++i) {
            const char *k = old_pws->u.obj.pairs[i].key;
            const tr_jv_t *v = old_pws->u.obj.pairs[i].val;
            if (!k || !is_valid_public_id(k) || !tr_jv_is_str(v) || !v->u.str.s[0]) continue;
            if (del_id && strcmp(k, del_id) == 0) continue;
            if (set_id && set_pw && strcmp(k, set_id) == 0) continue;
            tr_jb_kv_str(jb, k, v->u.str.s);
        }
    }
    if (set_id && set_pw && set_pw[0]) {
        tr_jb_kv_str(jb, set_id, set_pw);
    }
    tr_jb_obj_end(jb);
    tr_jb_obj_end(jb);
}

static bool update_viewer_store(const char *server, const char *id,
                                const char *new_password, bool is_remove) {
    if (!is_valid_public_id(id)) return false;
    char norm[256];
    tr_public_viewer_normalize_server(server, norm, sizeof(norm));
    if (!norm[0]) return false;

    char path[PATH_MAX];
    if (!settings_sibling_path("public.viewer.json", path, sizeof(path))) return false;
    int lock_fd = tr_settings_lock_acquire(path);
    if (lock_fd < 0) return false;

    tr_jv_t *root = read_viewer_doc(path);
    const tr_jv_t *servers = tr_jv_get(root, "servers");
    const tr_jv_t *cur_srv = tr_jv_get(servers, norm);

    tr_public_viewer_lists_t lists;
    if (tr_jv_is_obj(cur_srv)) {
        parse_viewer_server_entry(cur_srv, &lists);
    } else {
        memset(&lists, 0, sizeof(lists));
        char legacy[50][16];
        size_t n = tr_public_recent(norm, NULL, legacy);
        for (size_t i = 0; i < n && lists.recent_count < 50; ++i) {
            if (!list_contains_id(lists.recent, lists.recent_count, legacy[i])) {
                snprintf(lists.recent[lists.recent_count++], 16, "%s", legacy[i]);
            }
        }
    }

    tr_public_viewer_lists_t next;
    memset(&next, 0, sizeof(next));
    if (is_remove) {
        for (size_t i = 0; i < lists.recent_count; ++i) {
            if (strcmp(lists.recent[i], id) != 0) {
                snprintf(next.recent[next.recent_count++], 16, "%s", lists.recent[i]);
            }
        }
        for (size_t i = 0; i < lists.removed_count; ++i) {
            snprintf(next.removed[next.removed_count++], 16, "%s", lists.removed[i]);
        }
        if (!list_contains_id(next.removed, next.removed_count, id) && next.removed_count < 128) {
            snprintf(next.removed[next.removed_count++], 16, "%s", id);
        }
    } else {
        snprintf(next.recent[next.recent_count++], 16, "%s", id);
        for (size_t i = 0; i < lists.recent_count && next.recent_count < 50; ++i) {
            if (strcmp(lists.recent[i], id) != 0) {
                snprintf(next.recent[next.recent_count++], 16, "%s", lists.recent[i]);
            }
        }
        for (size_t i = 0; i < lists.removed_count; ++i) {
            if (strcmp(lists.removed[i], id) != 0) {
                snprintf(next.removed[next.removed_count++], 16, "%s", lists.removed[i]);
            }
        }
    }

    tr_jb_t jb;
    tr_jb_init(&jb, 512);
    tr_jb_obj_begin(&jb);
    tr_jb_kv_obj_begin(&jb, "servers");
    if (tr_jv_is_obj(servers)) {
        for (size_t i = 0; i < servers->u.obj.count; ++i) {
            const char *k = servers->u.obj.pairs[i].key;
            const tr_jv_t *v = servers->u.obj.pairs[i].val;
            if (!k || !k[0] || strcmp(k, norm) == 0 || !tr_jv_is_obj(v)) continue;
            tr_public_viewer_lists_t other;
            parse_viewer_server_entry(v, &other);
            jb_write_viewer_server(&jb, k, &other, tr_jv_get(v, "passwords"), NULL, NULL, NULL);
        }
    }
    jb_write_viewer_server(&jb, norm, &next, tr_jv_get(cur_srv, "passwords"),
                           is_remove ? NULL : id,
                           is_remove ? NULL : new_password,
                           is_remove ? id : NULL);
    tr_jb_obj_end(&jb);
    tr_jb_obj_end(&jb);

    size_t len = 0;
    char *json = tr_jb_take(&jb, &len);
    tr_json_free(root);
    bool ok = json && tr_settings_write_atomic_0600(path, json, len);
    free(json);
    tr_settings_lock_release(lock_fd);
    return ok;
}

bool tr_public_viewer_connected(const char *server, const char *id, const char *new_password) {
    return update_viewer_store(server, id, new_password, false);
}

bool tr_public_viewer_remove(const char *server, const char *id) {
    return update_viewer_store(server, id, NULL, true);
}

bool tr_settings_is_valid_device_id(const char *s) {
    if (!s) return false;
    size_t len = strlen(s);
    if (len < 16 || len >= 64) return false;
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
              (c >= 'A' && c <= 'Z') || c == '-')) {
            return false;
        }
    }
    return true;
}

bool tr_settings_load_or_create_device_id(char *out, size_t cap) {
    if (!out || cap < 33) return false;
    out[0] = '\0';
    char path[PATH_MAX];
    if (!tr_settings_path(path, sizeof(path))) return false;

    static pthread_mutex_t g_device_id_mu = PTHREAD_MUTEX_INITIALIZER;
    static char cached[64] = {0};
    static char cached_path[PATH_MAX] = {0};

    pthread_mutex_lock(&g_device_id_mu);
    if (cached[0] && strcmp(cached_path, path) == 0 && access(path, F_OK) == 0) {
        snprintf(out, cap, "%s", cached);
        pthread_mutex_unlock(&g_device_id_mu);
        return true;
    }

    int lock_fd = tr_settings_lock_acquire(path);
    if (lock_fd < 0) {
        pthread_mutex_unlock(&g_device_id_mu);
        return false;
    }

    tr_jv_t *root = read_settings_doc();
    const char *existing = tr_jv_str(tr_jv_get(root, "deviceId"), "");
    if (tr_settings_is_valid_device_id(existing)) {
        snprintf(cached, sizeof(cached), "%s", existing);
        snprintf(cached_path, sizeof(cached_path), "%s", path);
        snprintf(out, cap, "%s", cached);
        tr_json_free(root);
        tr_settings_lock_release(lock_fd);
        pthread_mutex_unlock(&g_device_id_mu);
        return true;
    }

    uint8_t raw[16];
    if (!fill_csprng_bytes(raw, sizeof(raw))) {
        tr_json_free(root);
        tr_settings_lock_release(lock_fd);
        pthread_mutex_unlock(&g_device_id_mu);
        return false;
    }
    static const char hex[] = "0123456789abcdef";
    char local_id[33];
    for (size_t i = 0; i < sizeof(raw); ++i) {
        local_id[i * 2] = hex[(raw[i] >> 4) & 0xF];
        local_id[i * 2 + 1] = hex[raw[i] & 0xF];
    }
    local_id[32] = '\0';

    tr_jb_t jb;
    tr_jb_init(&jb, 512);
    tr_jb_obj_begin(&jb);
    copy_other_root_keys(&jb, root, "deviceId", NULL);
    tr_jb_kv_str(&jb, "deviceId", local_id);
    tr_jb_obj_end(&jb);
    tr_json_free(root);

    bool ok = write_jb_atomic_locked(path, &jb);
    if (ok) {
        snprintf(cached, sizeof(cached), "%s", local_id);
        snprintf(cached_path, sizeof(cached_path), "%s", path);
        snprintf(out, cap, "%s", local_id);
    }
    tr_settings_lock_release(lock_fd);
    pthread_mutex_unlock(&g_device_id_mu);
    return ok;
}
