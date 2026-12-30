#include "tr_panel_peer_actions.h"
#include "host/tr_update.h"
#include "tr_proc.h"
#include <time.h>
#include "util/tr_hypr.h"
#include <time.h>
enum {
    TR_CLIP_OP_NONE = 0,
    TR_CLIP_OP_SHARE_URL = 1,
    TR_CLIP_OP_DIRECT_URL = 2,
    TR_CLIP_OP_PEER_URL = 3,
    TR_CLIP_OP_AI_COPY = 4,
    TR_CLIP_OP_AI_TERM = 5,
    TR_CLIP_OP_PUBLIC_INFO = 6,
    TR_CLIP_TIMEOUT_MS = 2000,
};

void tr_panel_show_toast(tr_wl_panel_t *p, const char *msg, int64_t duration_ms) {
    snprintf(p->state.toast_text, sizeof(p->state.toast_text), "%s", msg);
    p->state.toast_until_ms = tr_panel_monotonic_ms() + duration_ms;
    p->dirty = true;
}

static void panel_finalize_ai_fix(tr_wl_panel_t *p) {
    if (!p->pending_ai_fix.active ||
        !p->pending_ai_fix.copy_done ||
        !p->pending_ai_fix.term_done) {
        return;
    }
    p->pending_ai_fix.active = false;
    if (p->pending_ai_fix.term_ok) {
        char toast[96];
        snprintf(toast, sizeof(toast), "Opened %s to troubleshoot",
                 p->pending_ai_fix.cli[0] ? p->pending_ai_fix.cli : "AI CLI");
        tr_panel_show_toast(p, toast, 2400);
    } else if (p->pending_ai_fix.copy_ok) {
        tr_panel_show_toast(p, "Copied prompt for AI", 2400);
    } else {
        tr_panel_show_toast(p, "Clipboard copy failed", 2400);
    }
}

static void panel_track_clip_copy(tr_wl_panel_t *p, pid_t pid, int kind,
                                  uint32_t gen, const char *peer_id) {
    if (!p || pid <= 0) return;
    int slot = -1;
    for (int i = 0; i < 4; ++i) {
        if (p->pending_clips[i].pid <= 0) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        for (int i = 0; i < 4; ++i) {
            if (gen != 0 && p->pending_clips[i].gen == gen) continue;
            if (slot < 0 || p->pending_clips[i].deadline_ms < p->pending_clips[slot].deadline_ms) {
                slot = i;
            }
        }
        if (slot < 0) slot = 0;
        int evicted_kind = p->pending_clips[slot].kind;
        uint32_t evicted_gen = p->pending_clips[slot].gen;
        int st = 0;
        (void)kill(p->pending_clips[slot].pid, SIGKILL);
        while (waitpid(p->pending_clips[slot].pid, &st, 0) < 0 && errno == EINTR) {}
        p->pending_clips[slot].pid = 0;
        if (p->pending_ai_fix.active && evicted_gen == p->pending_ai_fix.gen) {
            if (evicted_kind == TR_CLIP_OP_AI_COPY) {
                p->pending_ai_fix.copy_done = true;
                p->pending_ai_fix.copy_ok = false;
                panel_finalize_ai_fix(p);
            } else if (evicted_kind == TR_CLIP_OP_AI_TERM) {
                p->pending_ai_fix.term_done = true;
                p->pending_ai_fix.term_ok = false;
                panel_finalize_ai_fix(p);
            }
        }
    }
    p->pending_clips[slot].pid = pid;
    p->pending_clips[slot].kind = kind;
    p->pending_clips[slot].gen = gen;
    if (peer_id && peer_id[0]) {
        snprintf(p->pending_clips[slot].peer_id, sizeof(p->pending_clips[slot].peer_id), "%s", peer_id);
    } else {
        p->pending_clips[slot].peer_id[0] = '\0';
    }
    p->pending_clips[slot].deadline_ms = tr_panel_monotonic_ms() + TR_CLIP_TIMEOUT_MS;
}

static void panel_apply_clip_result(tr_wl_panel_t *p, int kind, uint32_t gen,
                                    const char *peer_id, bool ok, int64_t now) {
    if (kind == TR_CLIP_OP_AI_COPY || kind == TR_CLIP_OP_AI_TERM) {
        if (!p->pending_ai_fix.active || p->pending_ai_fix.gen != gen) return;
        if (kind == TR_CLIP_OP_AI_COPY) {
            p->pending_ai_fix.copy_done = true;
            p->pending_ai_fix.copy_ok = ok;
        } else {
            p->pending_ai_fix.term_done = true;
            p->pending_ai_fix.term_ok = ok;
        }
        panel_finalize_ai_fix(p);
        return;
    }
    if (!ok) {
        tr_panel_show_toast(p, "Clipboard copy failed", 2200);
        return;
    }
    if (kind == TR_CLIP_OP_SHARE_URL) {
        p->state.copied_until_ms = now + 1600;
        p->dirty = true;
    } else if (kind == TR_CLIP_OP_DIRECT_URL) {
        p->state.direct_copied_until_ms = now + 1600;
        p->dirty = true;
    } else if (kind == TR_CLIP_OP_PUBLIC_INFO) {
        p->state.public_copied_until_ms = now + 1600;
        p->dirty = true;
    } else if (kind == TR_CLIP_OP_PEER_URL) {
        if (peer_id && peer_id[0]) {
            for (size_t i = 0; i < p->state.peer_count; ++i) {
                if (strcmp(p->state.peers[i].id, peer_id) == 0) {
                    p->state.peers[i].copied_until_ms = now + 1600;
                    p->dirty = true;
                    break;
                }
            }
        }
    }
}

void tr_panel_poll_pending_clips(tr_wl_panel_t *p, int64_t now, bool *any_pending) {
    for (int i = 0; i < 4; ++i) {
        pid_t pid = p->pending_clips[i].pid;
        if (pid <= 0) continue;

        int st = 0;
        pid_t r = waitpid(pid, &st, WNOHANG);
        if (r == 0) {
            if (now >= p->pending_clips[i].deadline_ms) {
                (void)kill(pid, SIGKILL);
                while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
                int kind = p->pending_clips[i].kind;
                uint32_t gen = p->pending_clips[i].gen;
                char peer_id[128];
                snprintf(peer_id, sizeof(peer_id), "%s", p->pending_clips[i].peer_id);
                p->pending_clips[i].pid = -1;
                p->pending_clips[i].kind = TR_CLIP_OP_NONE;
                p->pending_clips[i].peer_id[0] = '\0';
                panel_apply_clip_result(p, kind, gen, peer_id, false, now);
            } else if (any_pending) {
                *any_pending = true;
            }
            continue;
        }
        if (r < 0 && errno == EINTR) {
            if (any_pending) *any_pending = true;
            continue;
        }

        bool ok = (r == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0);
        int kind = p->pending_clips[i].kind;
        uint32_t gen = p->pending_clips[i].gen;
        char peer_id[128];
        snprintf(peer_id, sizeof(peer_id), "%s", p->pending_clips[i].peer_id);
        p->pending_clips[i].pid = -1;
        p->pending_clips[i].kind = TR_CLIP_OP_NONE;
        p->pending_clips[i].peer_id[0] = '\0';
        panel_apply_clip_result(p, kind, gen, peer_id, ok, now);
    }
}

void tr_panel_cleanup_pending_clips(tr_wl_panel_t *p) {
    for (int i = 0; i < 4; ++i) {
        pid_t pid = p->pending_clips[i].pid;
        if (pid <= 0) continue;
        int st = 0;
        pid_t r = waitpid(pid, &st, WNOHANG);
        if (r == 0) {
            (void)kill(pid, SIGKILL);
            while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
        }
        p->pending_clips[i].pid = -1;
        p->pending_clips[i].kind = TR_CLIP_OP_NONE;
    }
}

static void action_ai_fix(tr_wl_panel_t *p) {
    const char *platform_label = p->theme.detected ? "Linux/Omarchy"
                               : tr_hypr_detect()  ? "Linux/Hyprland"
                                                   : "Linux/Wayland";
    const char *ts_status = p->state.network_error[0] ? p->state.network_error
                          : p->state.url[0]           ? p->state.url
                                                      : "not connected";
    char prompt[1024];
    snprintf(prompt, sizeof(prompt),
             "Help me troubleshoot TailRemote on %s (host: %s). "
             "Status: Tailscale=%s; tailremote host=%s%s%s. "
             "Please help get Tailscale (tailscale up / serve), hardware video encoding "
             "(NVENC / VA-API), and Wayland screen capture working cleanly.",
             platform_label,
             p->state.hostname[0] ? p->state.hostname : "linux-host",
             ts_status,
             p->state.host_running ? "reachable" : "not reachable",
             p->state.direct_error[0] ? "; directError=" : "",
             p->state.direct_error[0] ? p->state.direct_error : "");

    char cli[32] = { 0 };
    pid_t copy_pid = -1;
    pid_t helper_pid = -1;
    (void)tr_omarchy_launch_ai_fix_async(prompt, cli, sizeof(cli), &copy_pid, &helper_pid);
    if (copy_pid <= 0 && helper_pid <= 0) {
        tr_panel_show_toast(p, "Install wl-clipboard to copy", 2400);
        return;
    }

    uint32_t gen = p->pending_ai_fix.gen + 1;
    p->pending_ai_fix.active = true;
    p->pending_ai_fix.gen = gen;
    p->pending_ai_fix.copy_done = (copy_pid <= 0);
    p->pending_ai_fix.copy_ok = false;
    p->pending_ai_fix.term_done = (helper_pid <= 0);
    p->pending_ai_fix.term_ok = false;
    snprintf(p->pending_ai_fix.cli, sizeof(p->pending_ai_fix.cli), "%s", cli);

    if (copy_pid > 0) {
        panel_track_clip_copy(p, copy_pid, TR_CLIP_OP_AI_COPY, gen, NULL);
    }
    if (helper_pid > 0) {
        panel_track_clip_copy(p, helper_pid, TR_CLIP_OP_AI_TERM, gen, NULL);
    }
}

void tr_panel_action_copy_url(tr_wl_panel_t *p) {
    if (!p->state.url[0]) {
        tr_panel_show_toast(p, "No Share URL available", 1800);
        return;
    }
    pid_t pid = tr_omarchy_copy_text_spawn(p->state.url);
    if (pid > 0) {
        panel_track_clip_copy(p, pid, TR_CLIP_OP_SHARE_URL, 0, NULL);
    } else {
        tr_panel_show_toast(p, "Install wl-clipboard to copy", 2200);
    }
}

void tr_panel_action_copy_direct_url(tr_wl_panel_t *p) {
    if (!p->state.direct_url[0]) {
        tr_panel_show_toast(p, "No Direct Network URL available", 1800);
        return;
    }
    pid_t pid = tr_omarchy_copy_text_spawn(p->state.direct_url);
    if (pid > 0) {
        panel_track_clip_copy(p, pid, TR_CLIP_OP_DIRECT_URL, 0, NULL);
    } else {
        tr_panel_show_toast(p, "Install wl-clipboard to copy", 2200);
    }
}

void tr_panel_relayout(tr_wl_panel_t *p) {
    tr_panel_sync_size_limits(p);
    p->state.shadow_pad = tr_panel_compute_shadow_pad(p->compositor_sized,
                                                      p->state.server_decorations,
                                                      p->is_hypr_session);
    if (p->width != p->layout.width || p->height != p->layout.height)
        p->scroll_dragging = false;
    tr_panel_compute_layout(&p->gfx, p->width, p->height, &p->state, &p->layout);
    double max_sc = tr_panel_max_content_scroll(&p->layout);
    if (p->scroll_y > max_sc) p->scroll_y = max_sc;
    if (max_sc <= 0.0 || p->state.update_sheet_open) p->scroll_dragging = false;
    p->hovered = tr_panel_hit_test(&p->layout, &p->state, p->scroll_y, p->ptr_x, p->ptr_y);
    p->dirty = true;
}

static void action_toggle_direct(tr_wl_panel_t *p) {
    if (!p->state.host_running || p->state.host_port == 0) {
        tr_panel_show_toast(p, "Start TailRemote host to enable Direct Network", 2200);
        return;
    }
    p->state.port_editing = false;
    bool next = !p->state.direct_enabled;
    const char *payload = next ? "{\"enabled\":true}" : "{\"enabled\":false}";
    char err[128] = {0};
    if (!tr_panel_post_local_direct(p->state.host_port, payload, &p->state, err, sizeof(err))) {
        tr_panel_show_toast(p, err[0] ? err : "Failed to update Direct Network listener", 2200);
        return;
    }
    if (p->state.direct_enabled && p->state.direct_addr_count == 0) {
        p->state.direct_addr_count = tr_tailscale_local_ipv4s(p->state.direct_addrs, 8);
    }
    tr_panel_invalidate_refresh(p);
    tr_panel_update_direct_url_and_qr(&p->state);
    tr_panel_relayout(p);
}

static void action_start_port_edit(tr_wl_panel_t *p) {
    p->state.port_editing = true;
    p->state.port_err = false;
    snprintf(p->state.port_buf, sizeof(p->state.port_buf), "%u",
             (unsigned)(p->state.direct_port ? p->state.direct_port : TR_DIRECT_DEFAULT_PORT));
    p->dirty = true;
}

void tr_panel_action_commit_port_edit(tr_wl_panel_t *p) {
    if (!p->state.port_editing) return;
    char *end = NULL;
    long val = strtol(p->state.port_buf, &end, 10);
    if (!p->state.port_buf[0] || !end || *end != '\0' ||
        !tr_settings_is_valid_direct_port((int)val, p->state.host_port)) {
        p->state.port_err = true;
        tr_panel_show_toast(p, "Port must be 1024-65535 (not 7443/17581)", 2400);
        return;
    }
    uint16_t cur = p->state.direct_port ? p->state.direct_port : TR_DIRECT_DEFAULT_PORT;
    if ((uint16_t)val == cur) {
        p->state.port_editing = false;
        p->state.port_err = false;
        p->dirty = true;
        return;
    }
    if (p->cfg.fuzz_steps > 0) {
        p->state.direct_port = (uint16_t)val;
        p->state.port_editing = false;
        p->state.port_err = false;
        tr_panel_update_direct_url_and_qr(&p->state);
        p->dirty = true;
        return;
    }
    if (!p->state.host_running || p->state.host_port == 0) {
        tr_panel_show_toast(p, "TailRemote host is not running", 2000);
        return;
    }
    char payload[48];
    snprintf(payload, sizeof(payload), "{\"port\":%ld}", val);
    char err[128] = {0};
    if (!tr_panel_post_local_direct(p->state.host_port, payload, &p->state, err, sizeof(err))) {
        p->state.port_err = true;
        tr_panel_show_toast(p, err[0] ? err : "Failed to update Direct Network port", 2400);
        return;
    }
    p->state.port_editing = false;
    p->state.port_err = false;
    tr_panel_invalidate_refresh(p);
    tr_panel_update_direct_url_and_qr(&p->state);
    tr_panel_show_toast(p, "Direct Network port updated", 1800);
}

static void action_cycle_direct_addr(tr_wl_panel_t *p) {
    if (p->state.direct_addr_count <= 1) return;
    p->state.direct_addr_index = (p->state.direct_addr_index + 1) % p->state.direct_addr_count;
    tr_panel_update_direct_url_and_qr(&p->state);
    p->dirty = true;
}

static void action_rotate_direct_token(tr_wl_panel_t *p) {
    if (!p->state.host_running || p->state.host_port == 0) {
        tr_panel_show_toast(p, "TailRemote host is not running", 2000);
        return;
    }
    char err[128] = {0};
    if (!tr_panel_post_local_direct(p->state.host_port, "{\"rotate\":true}", &p->state, err, sizeof(err))) {
        tr_panel_show_toast(p, err[0] ? err : "Failed to rotate Direct Network token", 2000);
        return;
    }
    tr_panel_invalidate_refresh(p);
    tr_panel_update_direct_url_and_qr(&p->state);
    tr_panel_show_toast(p, "Direct Network token rotated", 1600);
}

typedef struct {
    tr_wl_panel_t *panel;
    bool enable;
} tr_autostart_job_t;

static void *autostart_toggle_worker(void *arg) {
    tr_autostart_job_t *job = (tr_autostart_job_t *)arg;
    tr_wl_panel_t *p = job->panel;
    bool ok = tr_panel_autostart_set_enabled(job->enable);

    if (p->autostart_mu_init) {
        pthread_mutex_lock(&p->autostart_mu);
        p->autostart_ok = ok;
        p->autostart_done = true;
        pthread_mutex_unlock(&p->autostart_mu);
    }
    if (p->wake_evfd >= 0) {
        uint64_t one = 1;
        ssize_t wr = write(p->wake_evfd, &one, sizeof(one));
        (void)wr;
    }
    free(job);
    return NULL;
}

void tr_panel_poll_autostart_result(tr_wl_panel_t *p) {
    if (!p || !p->autostart_thread_active || !p->autostart_mu_init) return;
    bool done = false;
    bool target = false;
    bool ok = false;
    pthread_mutex_lock(&p->autostart_mu);
    if (p->autostart_done) {
        done = true;
        target = p->autostart_target;
        ok = p->autostart_ok;
        p->autostart_done = false;
    }
    pthread_mutex_unlock(&p->autostart_mu);
    if (!done) return;

    pthread_join(p->autostart_thread, NULL);
    p->autostart_thread_active = false;
    if (ok) {
        p->state.launch_at_login = target;
        tr_panel_invalidate_refresh(p);
        p->dirty = true;
    } else {
        p->state.launch_at_login = !target;
        tr_panel_show_toast(p, "Could not update autostart entry", 2000);
        p->dirty = true;
    }
}

void tr_panel_cleanup_autostart(tr_wl_panel_t *p) {
    if (!p) return;
    if (p->autostart_thread_active) {
        pthread_join(p->autostart_thread, NULL);
        p->autostart_thread_active = false;
    }
    if (p->autostart_mu_init) {
        pthread_mutex_destroy(&p->autostart_mu);
        p->autostart_mu_init = false;
    }
}

static void action_toggle_launch_at_login(tr_wl_panel_t *p) {
    bool next = !p->state.launch_at_login;
    if (p->cfg.fuzz_steps > 0) {
        p->state.launch_at_login = next;
        p->dirty = true;
        return;
    }
    if (p->autostart_thread_active || !p->autostart_mu_init) return;

    tr_autostart_job_t *job = (tr_autostart_job_t *)calloc(1, sizeof(*job));
    if (!job) {
        tr_panel_show_toast(p, "Could not update autostart entry", 2000);
        return;
    }
    job->panel = p;
    job->enable = next;

    pthread_mutex_lock(&p->autostart_mu);
    p->autostart_done = false;
    p->autostart_target = next;
    p->autostart_ok = false;
    pthread_mutex_unlock(&p->autostart_mu);

    if (pthread_create(&p->autostart_thread, NULL, autostart_toggle_worker, job) != 0) {
        free(job);
        tr_panel_show_toast(p, "Could not update autostart entry", 2000);
        return;
    }
    p->autostart_thread_active = true;
    p->state.launch_at_login = next;
    tr_panel_invalidate_refresh(p);
    p->dirty = true;
}

typedef struct {
    tr_wl_panel_t *panel;
    tr_update_info_t info;
    uint64_t checked_ms;
    bool show_sheet;
} tr_update_launch_job_t;

static void *update_launch_worker(void *arg) {
    tr_update_launch_job_t *job = (tr_update_launch_job_t *)arg;
    tr_wl_panel_t *p = job->panel;

    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    uint64_t now = (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
    tr_update_refresh_if_stale(TAILREMOTE_VERSION, NULL, &job->info, &job->checked_ms, now, 60000);
    char toast[96] = { 0 };
    if (!job->show_sheet) {
        if (!job->info.available) {
            snprintf(toast, sizeof(toast), "No update available");
        } else if (tr_update_launch_terminal(job->info.latest, job->info.pkg_url, job->info.sha256)) {
            snprintf(toast, sizeof(toast), "Opening terminal to update...");
        } else {
            char cmd[1024];
            if (!tr_update_format_command(job->info.latest, job->info.pkg_url, job->info.sha256, cmd, sizeof(cmd))) {
                snprintf(toast, sizeof(toast), "No update command available");
            } else if (tr_omarchy_copy_text(cmd)) {
                snprintf(toast, sizeof(toast), "Copied update command");
            } else {
                snprintf(toast, sizeof(toast), "Install wl-clipboard to copy");
            }
        }
    }

    if (p->update_mu_init) {
        pthread_mutex_lock(&p->update_mu);
        snprintf(p->update_toast, sizeof(p->update_toast), "%s", toast);
        p->update_show_sheet = job->show_sheet;
        p->update_checked_ms = job->checked_ms;
        p->update_result = job->info;
        p->update_done = true;
        pthread_mutex_unlock(&p->update_mu);
    }
    if (p->wake_evfd >= 0) {
        uint64_t one = 1;
        ssize_t wr = write(p->wake_evfd, &one, sizeof(one));
        (void)wr;
    }
    free(job);
    return NULL;
}

void tr_panel_poll_update_result(tr_wl_panel_t *p) {
    if (!p || !p->update_thread_active || !p->update_mu_init) return;
    bool done = false;
    char toast[96] = { 0 };
    pthread_mutex_lock(&p->update_mu);
    if (p->update_done) {
        done = true;
        p->state.update_available = p->update_result.available;
        snprintf(p->state.update_latest, sizeof(p->state.update_latest), "%s", p->update_result.latest);
        snprintf(p->state.update_notes, sizeof(p->state.update_notes), "%s", p->update_result.notes);
        snprintf(p->state.update_release_url, sizeof(p->state.update_release_url), "%s", p->update_result.release_url);
        snprintf(p->state.update_pkg_url, sizeof(p->state.update_pkg_url), "%s", p->update_result.pkg_url);
        snprintf(p->state.update_sha256, sizeof(p->state.update_sha256), "%s", p->update_result.sha256);
        if (p->update_show_sheet) p->state.update_sheet_open = p->state.update_available;
        tr_panel_relayout(p);
        p->dirty = true;
        snprintf(toast, sizeof(toast), "%s", p->update_toast);
        p->update_done = false;
        p->update_toast[0] = '\0';
    }
    pthread_mutex_unlock(&p->update_mu);
    if (!done) return;

    pthread_join(p->update_thread, NULL);
    p->update_thread_active = false;
    if (toast[0]) {
        tr_panel_show_toast(p, toast, 2000);
    }
}

void tr_panel_cleanup_update(tr_wl_panel_t *p) {
    if (!p) return;
    if (p->update_thread_active) {
        pthread_join(p->update_thread, NULL);
        p->update_thread_active = false;
    }
    if (p->update_mu_init) {
        pthread_mutex_destroy(&p->update_mu);
        p->update_mu_init = false;
    }
}

static void action_run_update(tr_wl_panel_t *p, bool show_sheet) {
    if (!p->state.update_available || !p->state.update_latest[0]) return;
    if (p->update_thread_active || !p->update_mu_init) return;

    tr_update_launch_job_t *job = (tr_update_launch_job_t *)calloc(1, sizeof(*job));
    if (!job) return;
    job->panel = p;
    job->info.available = p->state.update_available;
    job->checked_ms = p->update_checked_ms;
    job->show_sheet = show_sheet;
    snprintf(job->info.latest, sizeof(job->info.latest), "%s", p->state.update_latest);
    snprintf(job->info.notes, sizeof(job->info.notes), "%s", p->state.update_notes);
    snprintf(job->info.release_url, sizeof(job->info.release_url), "%s", p->state.update_release_url);
    snprintf(job->info.pkg_url, sizeof(job->info.pkg_url), "%s", p->state.update_pkg_url);
    snprintf(job->info.sha256, sizeof(job->info.sha256), "%s", p->state.update_sha256);

    if (p->update_checked_ms && tr_update_semver_is_newer(p->update_result.latest, job->info.latest))
        job->info = p->update_result;
    pthread_mutex_lock(&p->update_mu);
    p->update_done = false;
    p->update_toast[0] = '\0';
    pthread_mutex_unlock(&p->update_mu);

    if (pthread_create(&p->update_thread, NULL, update_launch_worker, job) == 0) {
        p->update_thread_active = true;
    } else {
        free(job);
        tr_panel_show_toast(p, "Failed to launch update", 2000);
    }
}

static void action_peer_copy_url(tr_wl_panel_t *p, int idx) {
    if (idx < 0 || (size_t)idx >= p->state.peer_count) return;
    tr_panel_peer_t *peer = &p->state.peers[idx];
    if (!peer->url[0]) return;
    pid_t pid = tr_omarchy_copy_text_spawn(peer->url);
    if (pid > 0) {
        panel_track_clip_copy(p, pid, TR_CLIP_OP_PEER_URL, 0, peer->id);
    } else {
        tr_panel_show_toast(p, "Install wl-clipboard to copy", 2200);
    }
}

typedef struct {
    tr_wl_panel_t *panel;
    bool enable;
    bool saved;
    uint16_t host_port;
    char remote_id[16], access[128];
    tr_public_settings_t cfg;
} tr_public_job_t;

static bool run_systemctl_user(const char *op, const char *unit) {
    if (!tr_proc_find_in_path("systemctl")) return false;
    const char *argv[] = { "systemctl", "--user", op, unit, NULL };
    char *out = NULL;
    int code = -1;
    int rc = tr_proc_capture(argv, 4000, 256, false, &out, NULL, &code);
    free(out);
    return rc == 0 && code == 0;
}

static bool run_systemctl_user_enable_now(bool enable, const char *unit) {
    if (!tr_proc_find_in_path("systemctl")) return false;
    const char *argv[] = { "systemctl", "--user", enable ? "enable" : "disable", "--now", unit, NULL };
    char *out = NULL;
    int code = -1;
    int rc = tr_proc_capture(argv, 5000, 256, false, &out, NULL, &code);
    free(out);
    return rc == 0 && code == 0;
}

static void cleanup_legacy_public_service(void) {
    if (run_systemctl_user("is-active", "tailremote-public.service") ||
        run_systemctl_user("is-enabled", "tailremote-public.service")) {
        (void)run_systemctl_user_enable_now(false, "tailremote-public.service");
    }
}

static void *public_worker_main(void *arg) {
    tr_public_job_t *job = (tr_public_job_t *)arg;
    tr_wl_panel_t *p = job->panel;
    bool ok = true;
    long http_code = 0;
    char toast[96] = {0};

    if (job->remote_id[0]) {
        http_code = tr_panel_public_login(job->cfg.server_url, job->remote_id, job->access,
                                          p->public_link, sizeof(p->public_link));
        ok = (http_code == 200);
        if (ok) {
            (void)tr_public_viewer_connected(job->cfg.server_url, job->remote_id,
                                             job->saved ? NULL : job->access);
        }
        snprintf(toast, sizeof(toast), "%s", ok ? "Opening remote session..." :
                 http_code == 401 ? "Device offline or incorrect password" : "Could not reach the HTTPS server");
    } else if (job->enable) {
        cleanup_legacy_public_service();
        job->cfg.enabled = true;
        if (!tr_settings_save_public(&job->cfg)) {
            ok = false;
            snprintf(toast, sizeof(toast), "Failed to save public.env");
        } else {
            bool host_was_active = run_systemctl_user("is-active", "tailremote-host.service");
            if (!host_was_active || !run_systemctl_user("is-enabled", "tailremote-host.service")) {
                (void)run_systemctl_user_enable_now(true, "tailremote-host.service");
            }
            tr_jb_t jb;
            tr_jb_init(&jb, 512);
            tr_jb_obj_begin(&jb);
            tr_jb_kv_bool(&jb, "enabled", true);
            tr_jb_kv_str(&jb, "serverUrl", job->cfg.server_url);
            tr_jb_kv_str(&jb, "serverKey", job->cfg.server_key);
            tr_jb_kv_str(&jb, "password", job->cfg.password);
            tr_jb_kv_bool(&jb, "insecureTls", job->cfg.insecure_tls);
            tr_jb_obj_end(&jb);
            char *payload = tr_jb_take(&jb, NULL);
            uint16_t port = job->host_port ? job->host_port : 7442;
            char err[128] = {0};
            bool posted = false;
            if (payload) {
                int tries = host_was_active ? 1 : 6;
                for (int i = 0; i < tries; ++i) {
                    if (tr_panel_post_local_public(port, payload, NULL, err, sizeof(err))) {
                        posted = true;
                        break;
                    }
                    if (err[0]) break;
                    struct timespec ts = { .tv_sec = 0, .tv_nsec = 250000000L };
                    nanosleep(&ts, NULL);
                }
                free(payload);
            }
            if (posted) {
                snprintf(toast, sizeof(toast), "Public server connected");
            } else if (err[0]) {
                ok = false;
                snprintf(toast, sizeof(toast), "%s", err);
            } else if (run_systemctl_user("is-active", "tailremote-host.service")) {
                snprintf(toast, sizeof(toast), "Public server connected");
            } else {
                ok = false;
                snprintf(toast, sizeof(toast), "Saved config; failed to start tailremote-host.service");
            }
        }
    } else {
        cleanup_legacy_public_service();
        job->cfg.enabled = false;
        if (!tr_settings_save_public(&job->cfg)) {
            ok = false;
            snprintf(toast, sizeof(toast), "Failed to save public.env");
        } else {
            uint16_t port = job->host_port ? job->host_port : 7442;
            char err[128] = {0};
            (void)tr_panel_post_local_public(port, "{\"enabled\":false}", NULL, err, sizeof(err));
            snprintf(toast, sizeof(toast), "Public server stopped");
        }
    }

    if (p->public_mu_init) {
        pthread_mutex_lock(&p->public_mu);
        p->public_ok = ok;
        p->public_http_code = http_code;
        snprintf(p->public_toast, sizeof(p->public_toast), "%s", toast);
        p->public_done = true;
        pthread_mutex_unlock(&p->public_mu);
    }
    if (p->wake_evfd >= 0) {
        uint64_t one = 1;
        ssize_t wr = write(p->wake_evfd, &one, sizeof(one));
        (void)wr;
    }
    free(job);
    return NULL;
}

void tr_panel_poll_public_result(tr_wl_panel_t *p) {
    if (!p || !p->public_thread_active || !p->public_mu_init) return;
    bool done = false;
    bool ok = false;
    bool target = false;
    char toast[96] = {0};
    pthread_mutex_lock(&p->public_mu);
    if (p->public_done) {
        done = true;
        ok = p->public_ok;
        target = p->public_target_enabled;
        snprintf(toast, sizeof(toast), "%s", p->public_toast);
        p->public_done = false;
    }
    pthread_mutex_unlock(&p->public_mu);
    if (!done) return;

    pthread_join(p->public_thread, NULL);
    p->public_thread_active = false;
    if (p->public_viewing) {
        p->public_viewing = false;
        p->state.public_connecting = false;
        bool was_saved = p->public_viewing_saved;
        p->public_viewing_saved = false;
        if (ok) {
            tr_panel_launch_url(p->public_link);
            memset(p->public_link, 0, sizeof(p->public_link));
            memset(p->state.public_access, 0, sizeof(p->state.public_access));
            p->state.public_viewer_error[0] = '\0';
            tr_panel_invalidate_refresh(p);
            tr_panel_start_refresh_async(p);
        } else {
            snprintf(p->state.public_viewer_error, sizeof(p->state.public_viewer_error), "%s",
                     toast[0] ? toast : "Could not reach the HTTPS server");
            if (was_saved) {
                p->scroll_y = 0;
                p->state.focus = TR_FOCUS_PUBLIC_ACCESS;
                p->state.focus_select_all = false;
            }
        }
    } else if (ok) {
        p->state.public_enabled = target;
        p->state.public_status = target ? TR_PUBLIC_ONLINE : TR_PUBLIC_STOPPED;
        p->state.public_error[0] = '\0';
        p->state.public_dirty = false;
        p->state.public_host_pw_dirty = false;
        if (target) {
            snprintf(p->state.public_saved_server_url, sizeof(p->state.public_saved_server_url),
                     "%s", p->state.public_server_url);
        }
        tr_panel_invalidate_refresh(p);
        tr_panel_start_refresh_async(p);
    } else {
        p->state.public_status = TR_PUBLIC_ERROR;
        snprintf(p->state.public_error, sizeof(p->state.public_error), "%s",
                 toast[0] ? toast : "Public server error");
    }
    if (toast[0]) tr_panel_show_toast(p, toast, 2200);
    tr_panel_relayout(p);
}

void tr_panel_cleanup_public(tr_wl_panel_t *p) {
    if (!p) return;
    if (p->public_thread_active) {
        pthread_join(p->public_thread, NULL);
        p->public_thread_active = false;
    }
    if (p->public_mu_init) {
        pthread_mutex_destroy(&p->public_mu);
        p->public_mu_init = false;
    }
}

static bool is_valid_server_url(const char *url) {
    if (!url) return false;
    size_t prefix = 0;
    if (strncmp(url, "https://", 8) == 0) prefix = 8;
    else if (strncmp(url, "http://", 7) == 0) prefix = 7;
    else return false;
    size_t len = strlen(url);
    if (len <= prefix) return false;
    for (size_t i = prefix; i < len; ++i) {
        unsigned char c = (unsigned char)url[i];
        if (c <= 0x20 || c == 0x7f) return false;
    }
    return true;
}

static void action_public_apply(tr_wl_panel_t *p, bool enable) {
    if (enable && !is_valid_server_url(p->state.public_server_url)) {
        tr_panel_show_toast(p, "Enter a valid http:// or https:// Server URL", 2400);
        p->state.focus = TR_FOCUS_PUBLIC_SERVER_URL;
        p->dirty = true;
        return;
    }
    if (p->cfg.fuzz_steps > 0) {
        p->state.public_enabled = enable;
        p->state.public_status = enable ? TR_PUBLIC_ONLINE : TR_PUBLIC_STOPPED;
        p->state.public_dirty = false;
        p->state.public_host_pw_dirty = false;
        tr_panel_relayout(p);
        return;
    }
    if (p->public_thread_active || !p->public_mu_init) return;

    tr_public_job_t *job = (tr_public_job_t *)calloc(1, sizeof(*job));
    if (!job) return;
    job->panel = p;
    job->enable = enable;
    job->host_port = p->state.host_port;
    job->cfg.enabled = enable;
    snprintf(job->cfg.server_url, sizeof(job->cfg.server_url), "%s", p->state.public_server_url);
    snprintf(job->cfg.server_key, sizeof(job->cfg.server_key), "%s", p->state.public_server_key);
    snprintf(job->cfg.password, sizeof(job->cfg.password), "%s", p->state.public_password);
    job->cfg.insecure_tls = p->state.public_insecure_tls;

    pthread_mutex_lock(&p->public_mu);
    p->public_done = false;
    p->public_ok = false;
    p->public_target_enabled = enable;
    p->public_toast[0] = '\0';
    pthread_mutex_unlock(&p->public_mu);

    if (pthread_create(&p->public_thread, NULL, public_worker_main, job) == 0) {
        p->public_thread_active = true;
        p->state.public_enabled = enable;
        p->state.public_status = enable ? TR_PUBLIC_CONNECTING : TR_PUBLIC_STOPPED;
        p->dirty = true;
    } else {
        free(job);
        tr_panel_show_toast(p, "Failed to start public server worker", 2000);
    }
}

static void normalize_public_id_input(const char *src, char *out, size_t cap) {
    size_t n = 0;
    if (!out || cap == 0) return;
    out[0] = '\0';
    if (!src) return;
    for (const char *s = src; *s; ++s) {
        if (*s == ' ' || *s == '\t' || *s == '-') continue;
        if (*s < '0' || *s > '9' || n + 1 >= cap) {
            out[0] = '\0';
            return;
        }
        out[n++] = *s;
    }
    out[n] = '\0';
}

static void action_public_connect_remote(tr_wl_panel_t *p, bool use_saved) {
    if (p->public_thread_active || p->state.public_connecting) return;
    if (!is_valid_server_url(p->state.public_server_url)) {
        snprintf(p->state.public_viewer_error, sizeof(p->state.public_viewer_error),
                 "Configure Server URL first");
        p->scroll_y = tr_panel_max_content_scroll(&p->layout);
        p->state.focus = TR_FOCUS_PUBLIC_SERVER_URL;
        tr_panel_relayout(p);
        return;
    }
    if (use_saved) {
        char norm_cur[256], norm_saved[256];
        tr_public_viewer_normalize_server(p->state.public_server_url, norm_cur, sizeof(norm_cur));
        tr_public_viewer_normalize_server(p->state.public_saved_server_url, norm_saved, sizeof(norm_saved));
        if (norm_saved[0] && strcmp(norm_cur, norm_saved) != 0) {
            snprintf(p->state.public_viewer_error, sizeof(p->state.public_viewer_error),
                     "Save server settings before connecting");
            p->scroll_y = 0;
            tr_panel_relayout(p);
            return;
        }
    }
    char id[16];
    normalize_public_id_input(p->state.public_remote_id, id, sizeof(id));
    size_t n = strlen(id);
    if (n < 6) {
        snprintf(p->state.public_viewer_error, sizeof(p->state.public_viewer_error),
                 "Device ID must be 6-12 digits");
        p->scroll_y = 0;
        p->state.focus = TR_FOCUS_PUBLIC_REMOTE_ID;
        tr_panel_relayout(p);
        return;
    }
    char base[256];
    tr_public_viewer_normalize_server(p->state.public_server_url, base, sizeof(base));
    char pw_buf[128] = {0};
    if (use_saved) {
        if (!tr_public_viewer_password(base, id, pw_buf, sizeof(pw_buf))) {
            snprintf(p->state.public_viewer_error, sizeof(p->state.public_viewer_error),
                     "Enter access password");
            p->scroll_y = 0;
            p->state.focus = TR_FOCUS_PUBLIC_ACCESS;
            tr_panel_relayout(p);
            return;
        }
    } else if (p->state.public_access[0]) {
        snprintf(pw_buf, sizeof(pw_buf), "%s", p->state.public_access);
    }
    if (pw_buf[0]) {
        p->state.public_viewer_error[0] = '\0';
        if (p->cfg.fuzz_steps) {
            tr_panel_show_toast(p, "Opening remote session...", 1500);
            tr_panel_relayout(p);
            return;
        }
        if (!p->public_mu_init) return;
        if (strlen(base) + 56 >= 296) {
            snprintf(p->state.public_viewer_error, sizeof(p->state.public_viewer_error),
                     "Server URL too long");
            tr_panel_relayout(p);
            return;
        }
        tr_public_job_t *job = calloc(1, sizeof(*job));
        if (!job) return;
        job->panel = p;
        job->saved = use_saved;
        snprintf(job->cfg.server_url, sizeof(job->cfg.server_url), "%s", base);
        snprintf(job->remote_id, sizeof(job->remote_id), "%s", id);
        snprintf(job->access, sizeof(job->access), "%s", pw_buf);
        p->public_done = false;
        if (pthread_create(&p->public_thread, NULL, public_worker_main, job) == 0) {
            p->public_thread_active = p->public_viewing = true;
            p->public_viewing_saved = use_saved;
            p->state.public_connecting = true;
            tr_panel_show_toast(p, "Signing in...", 1500);
            tr_panel_relayout(p);
        } else {
            free(job);
            snprintf(p->state.public_viewer_error, sizeof(p->state.public_viewer_error),
                     "Unable to start sign-in");
            tr_panel_relayout(p);
        }
        return;
    }
    p->state.public_viewer_error[0] = '\0';
    char url[300];
    snprintf(url, sizeof(url), "%s/_login?id=%s", base, id);
    if (p->cfg.fuzz_steps == 0) {
        tr_panel_launch_url(url);
    }
    tr_panel_show_toast(p, "Opening remote session...", 1800);
    tr_panel_relayout(p);
}

void tr_panel_commit_host_password(tr_wl_panel_t *p) {
    if (!p) return;
    if (strcmp(p->state.public_password, p->state.public_device_pw) == 0) {
        p->state.public_password[0] = '\0';
    }
    if (!p->state.public_host_pw_dirty) return;
    p->state.public_host_pw_dirty = false;
    if (p->cfg.fuzz_steps > 0) {
        p->state.public_dirty = false;
        return;
    }
    if (p->state.public_enabled) {
        action_public_apply(p, true);
    } else {
        tr_public_settings_t cfg = {0};
        cfg.enabled = false;
        snprintf(cfg.server_url, sizeof(cfg.server_url), "%s", p->state.public_server_url);
        snprintf(cfg.server_key, sizeof(cfg.server_key), "%s", p->state.public_server_key);
        snprintf(cfg.password, sizeof(cfg.password), "%s", p->state.public_password);
        cfg.insecure_tls = p->state.public_insecure_tls;
        if (tr_settings_save_public(&cfg)) {
            p->state.public_dirty = false;
            tr_panel_show_toast(p, "Host password saved", 1600);
        }
    }
}

static void action_public_copy_info(tr_wl_panel_t *p) {
    const char *pw = p->state.public_password[0] ? p->state.public_password : p->state.public_device_pw;
    if (!p->state.public_server_url[0] && !p->state.public_device_id[0]) {
        tr_panel_show_toast(p, "No public server info to copy", 1800);
        return;
    }
    char info[512];
    snprintf(info, sizeof(info), "Server: %s\nDevice ID: %s\nPassword: %s",
             p->state.public_server_url[0] ? p->state.public_server_url : "-",
             p->state.public_device_id[0] ? p->state.public_device_id : "-",
             pw[0] ? pw : "-");
    pid_t pid = tr_omarchy_copy_text_spawn(info);
    if (pid > 0) {
        panel_track_clip_copy(p, pid, TR_CLIP_OP_PUBLIC_INFO, 0, NULL);
    } else {
        tr_panel_show_toast(p, "Install wl-clipboard to copy", 2200);
    }
}

static void action_public_paste_info(tr_wl_panel_t *p) {
    char clip[512];
    if (!tr_omarchy_paste_text(clip, sizeof(clip))) {
        tr_panel_show_toast(p, "Clipboard empty or wl-paste missing", 1800);
        return;
    }
    char id[16], pw[128], url[256];
    if (!tr_panel_parse_public_info(clip, id, sizeof(id), pw, sizeof(pw), url, sizeof(url))) {
        snprintf(p->state.public_viewer_error, sizeof(p->state.public_viewer_error),
                 "No valid device ID found in clipboard");
        tr_panel_relayout(p);
        return;
    }
    snprintf(p->state.public_remote_id, sizeof(p->state.public_remote_id), "%s", id);
    snprintf(p->state.public_access, sizeof(p->state.public_access), "%s", pw);
    if (!p->state.public_server_url[0] && url[0]) {
        snprintf(p->state.public_server_url, sizeof(p->state.public_server_url), "%s", url);
        p->state.public_dirty = true;
    }
    p->state.public_viewer_error[0] = '\0';
    tr_panel_relayout(p);
}

void tr_panel_handle_click(tr_wl_panel_t *p, tr_hit_t hit) {
    if (p->state.port_editing && hit.kind != TR_HIT_DIRECT_PORT) {
        p->state.port_editing = false;
        p->state.port_err = false;
        p->dirty = true;
    }
    if (p->state.focus != TR_FOCUS_NONE &&
        hit.kind != TR_HIT_PUBLIC_HOST_PW &&
        hit.kind != TR_HIT_PUBLIC_REMOTE_ID &&
        hit.kind != TR_HIT_PUBLIC_ACCESS &&
        hit.kind != TR_HIT_PUBLIC_SERVER_URL &&
        hit.kind != TR_HIT_PUBLIC_SERVER_KEY) {
        if (p->state.focus == TR_FOCUS_PUBLIC_HOST_PW) {
            tr_panel_commit_host_password(p);
        }
        p->state.focus = TR_FOCUS_NONE;
        p->state.focus_select_all = false;
        p->dirty = true;
    }
    switch (hit.kind) {
    case TR_HIT_CLOSE_BTN:
        p->running = false;
        break;
    case TR_HIT_TAB_TAILSCALE:
        if (p->state.share_tab != TR_TAB_TAILSCALE) {
            p->scroll_y = 0;
            p->state.share_tab = TR_TAB_TAILSCALE;
            if (p->cfg.fuzz_steps == 0) (void)tr_settings_save_share_tab(TR_TAB_TAILSCALE);
            tr_panel_relayout(p);
        }
        break;
    case TR_HIT_TAB_DIRECT:
        if (p->state.share_tab != TR_TAB_DIRECT) {
            p->scroll_y = 0;
            p->state.share_tab = TR_TAB_DIRECT;
            if (p->cfg.fuzz_steps == 0) (void)tr_settings_save_share_tab(TR_TAB_DIRECT);
            tr_panel_relayout(p);
        }
        break;
    case TR_HIT_TAB_PUBLIC:
        if (p->state.share_tab != TR_TAB_PUBLIC) {
            p->scroll_y = 0;
            p->state.share_tab = TR_TAB_PUBLIC;
            if (p->cfg.fuzz_steps == 0) (void)tr_settings_save_share_tab(TR_TAB_PUBLIC);
            if (p->cfg.fuzz_steps == 0) tr_panel_start_refresh_async(p);
            tr_panel_relayout(p);
        }
        break;
    case TR_HIT_PUBLIC_REFRESH:
        if (!p->cfg.fuzz_steps) tr_panel_start_refresh_async(p);
        tr_panel_show_toast(p, "Refreshing devices...", 1200);
        p->dirty = true;
        break;
    case TR_HIT_PUBLIC_PEER:
        if (hit.peer_index < 0 || hit.peer_index >= p->state.public_peer_count) break;
        snprintf(p->state.public_remote_id, sizeof(p->state.public_remote_id), "%s",
                 p->state.public_peers[hit.peer_index].id);
        memset(p->state.public_access, 0, sizeof(p->state.public_access));
        p->state.public_viewer_error[0] = '\0';
        p->scroll_y = 0;
        /* fall through */
    case TR_HIT_PUBLIC_ACCESS:
        p->state.focus = TR_FOCUS_PUBLIC_ACCESS;
        p->state.focus_select_all = false;
        tr_panel_relayout(p);
        break;
    case TR_HIT_PUBLIC_PEER_CONNECT:
        if (hit.peer_index < 0 || hit.peer_index >= p->state.public_peer_count) break;
        if (p->public_thread_active || p->state.public_connecting) break;
        snprintf(p->state.public_remote_id, sizeof(p->state.public_remote_id), "%s",
                 p->state.public_peers[hit.peer_index].id);
        memset(p->state.public_access, 0, sizeof(p->state.public_access));
        p->state.public_viewer_error[0] = '\0';
        action_public_connect_remote(p, true);
        break;
    case TR_HIT_PUBLIC_PEER_REMOVE:
        if (hit.peer_index < 0 || hit.peer_index >= p->state.public_peer_count) break;
        if (p->public_thread_active || p->state.public_connecting) break;
        p->state.public_remove_open = true;
        snprintf(p->state.public_remove_id, sizeof(p->state.public_remove_id), "%s",
                 p->state.public_peers[hit.peer_index].id);
        snprintf(p->state.public_remove_name, sizeof(p->state.public_remove_name), "%s",
                 p->state.public_peers[hit.peer_index].name[0]
                     ? p->state.public_peers[hit.peer_index].name
                     : p->state.public_peers[hit.peer_index].id);
        tr_panel_relayout(p);
        break;
    case TR_HIT_PUBLIC_REMOVE_CONFIRM:
        if (p->state.public_remove_open) {
            const char *srv = p->state.public_saved_server_url[0]
                                  ? p->state.public_saved_server_url
                                  : p->state.public_server_url;
            if (p->cfg.fuzz_steps == 0 && p->state.public_remove_id[0]) {
                (void)tr_public_viewer_remove(srv, p->state.public_remove_id);
            }
            for (int i = 0; i < p->state.public_peer_count; ++i) {
                if (strcmp(p->state.public_peers[i].id, p->state.public_remove_id) == 0) {
                    p->state.public_peers[i].is_recent = false;
                    break;
                }
            }
            char cur_id[16];
            normalize_public_id_input(p->state.public_remote_id, cur_id, sizeof(cur_id));
            if (cur_id[0] && strcmp(cur_id, p->state.public_remove_id) == 0) {
                p->state.public_remote_id[0] = '\0';
                p->state.public_access[0] = '\0';
                p->state.public_viewer_error[0] = '\0';
            }
            p->state.public_remove_open = false;
            p->state.public_remove_id[0] = '\0';
            p->state.public_remove_name[0] = '\0';
            if (p->cfg.fuzz_steps == 0) {
                tr_panel_invalidate_refresh(p);
                tr_panel_start_refresh_async(p);
            }
            tr_panel_relayout(p);
        }
        break;
    case TR_HIT_PUBLIC_REMOVE_CANCEL:
    case TR_HIT_PUBLIC_REMOVE_BACKDROP:
        if (p->state.public_remove_open) {
            p->state.public_remove_open = false;
            p->state.public_remove_id[0] = '\0';
            p->state.public_remove_name[0] = '\0';
            tr_panel_relayout(p);
        }
        break;
    case TR_HIT_PUBLIC_HOST_PW:
        if (p->state.public_password[0] == '\0' && p->state.public_device_pw[0] != '\0') {
            snprintf(p->state.public_password, sizeof(p->state.public_password), "%s",
                     p->state.public_device_pw);
            p->state.focus_select_all = true;
        } else {
            p->state.focus_select_all = false;
        }
        p->state.focus = TR_FOCUS_PUBLIC_HOST_PW;
        p->dirty = true;
        break;
    case TR_HIT_PUBLIC_REMOTE_ID:
        p->state.focus = TR_FOCUS_PUBLIC_REMOTE_ID;
        p->state.focus_select_all = false;
        p->dirty = true;
        break;
    case TR_HIT_PUBLIC_SERVER_URL:
        p->state.focus = TR_FOCUS_PUBLIC_SERVER_URL;
        p->state.focus_select_all = false;
        p->dirty = true;
        break;
    case TR_HIT_PUBLIC_SERVER_KEY:
        p->state.focus = TR_FOCUS_PUBLIC_SERVER_KEY;
        p->state.focus_select_all = false;
        p->dirty = true;
        break;
    case TR_HIT_PUBLIC_INSECURE_TLS:
        p->state.public_insecure_tls = !p->state.public_insecure_tls;
        p->state.public_dirty = true;
        p->dirty = true;
        break;
    case TR_HIT_PUBLIC_TOGGLE:
        action_public_apply(p, !p->state.public_enabled);
        break;
    case TR_HIT_PUBLIC_SERVER_COPY: {
        if (!is_valid_server_url(p->state.public_server_url)) {
            tr_panel_show_toast(p, "Enter a valid server URL", 1800);
            break;
        }
        char text[512];
        snprintf(text, sizeof(text), "Server: %s\nServer Key: %s", p->state.public_server_url, p->state.public_server_key);
        pid_t pid = tr_omarchy_copy_text_spawn(text);
        if (pid > 0) panel_track_clip_copy(p, pid, TR_CLIP_OP_PUBLIC_INFO, 0, NULL);
        else tr_panel_show_toast(p, "Install wl-clipboard to copy", 2200);
        break;
    }
    case TR_HIT_PUBLIC_SERVER_PASTE: {
        char clip[512];
        if (!tr_omarchy_paste_text(clip, sizeof(clip)) ||
            !tr_panel_parse_server_info(clip, p->state.public_server_url, p->state.public_server_key)) {
            tr_panel_show_toast(p, "No valid server URL in clipboard", 1800);
            break;
        }
        p->state.public_dirty = true;
        p->dirty = true;
        break;
    }
    case TR_HIT_PUBLIC_SAVE:
        action_public_apply(p, true);
        break;
    case TR_HIT_PUBLIC_HOST_SAVE:
        tr_panel_commit_host_password(p);
        break;
    case TR_HIT_PUBLIC_COPY:
        tr_panel_commit_host_password(p);
        action_public_copy_info(p);
        break;
    case TR_HIT_PUBLIC_CONNECT:
        action_public_connect_remote(p, false);
        break;
    case TR_HIT_PUBLIC_PASTE:
        action_public_paste_info(p);
        break;
    case TR_HIT_COPY_BTN:
    case TR_HIT_QR_BADGE:
        tr_panel_action_copy_url(p);
        break;
    case TR_HIT_GET_TAILSCALE:
        tr_panel_open_default_browser("https://tailscale.com/download/linux");
        break;
    case TR_HIT_AI_FIX:
        action_ai_fix(p);
        break;
    case TR_HIT_DIRECT_TOGGLE:
        action_toggle_direct(p);
        break;
    case TR_HIT_DIRECT_PORT:
        action_start_port_edit(p);
        break;
    case TR_HIT_DIRECT_ADDR:
        action_cycle_direct_addr(p);
        break;
    case TR_HIT_DIRECT_COPY:
    case TR_HIT_DIRECT_QR:
        tr_panel_action_copy_direct_url(p);
        break;
    case TR_HIT_DIRECT_ROTATE:
        action_rotate_direct_token(p);
        break;
    case TR_HIT_FOOTER_UPDATE:
        if (p->state.update_available && p->state.update_latest[0]) {
            action_run_update(p, true);
        }
        break;
    case TR_HIT_UPDATE_SHEET_NOW:
        p->state.update_sheet_open = false;
        tr_panel_relayout(p);
        action_run_update(p, false);
        break;
    case TR_HIT_UPDATE_SHEET_LATER:
    case TR_HIT_UPDATE_SHEET_BACKDROP:
        if (p->state.update_sheet_open) {
            p->state.update_sheet_open = false;
            tr_panel_relayout(p);
        }
        break;
    case TR_HIT_FOOTER_VERSION: {
        char msg[96];
        snprintf(msg, sizeof(msg), "TailRemote v%s — Up to date",
                 p->state.version[0] ? p->state.version : TAILREMOTE_VERSION);
        tr_panel_show_toast(p, msg, 1800);
        break;
    }
    case TR_HIT_LAUNCH_LOGIN:
        action_toggle_launch_at_login(p);
        break;
    case TR_HIT_PEER_NAME:
        action_peer_copy_url(p, hit.peer_index);
        break;
    case TR_HIT_PEER_ACTION:
    case TR_HIT_PEER_ROW:
        tr_panel_action_peer_click(p, hit.peer_index);
        break;
    default:
        break;
    }
}
