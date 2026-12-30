#include "tr_panel_view.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static const char *friendly_ts_subtitle(const tr_panel_state_t *st) {
    const char *e = st->network_error;
    if (e[0]) {
        if (strstr(e, "NeedsLogin") || strstr(e, "login")) return "Tailscale needs sign-in";
        if (tr_panel_tailscale_action(st) == TR_HIT_GET_TAILSCALE) return "Tailscale isn't installed.";
        if (strstr(e, "not running") || strstr(e, "stopped") || strstr(e, "Stopped"))
            return "Tailscale isn't running";
        return "Tailscale needs attention";
    }
    return st->url[0] ? "Scan QR or copy link to connect" : "Tailscale isn't connected";
}

static void draw_text_field(const tr_gfx_t *g, cairo_t *cr, tr_rect_t r,
                            const char *value, const char *placeholder,
                            bool masked, bool focused, bool select_all, bool hovered,
                            const tr_text_style_t *style, const tr_palette_t *pal) {
    tr_rgba_t bg = focused ? pal->bg : tr_panel_rgba_with_alpha(pal->fg, 0.045);
    tr_rgba_t bd = focused ? pal->accent : (hovered ? pal->border_strong : pal->border);
    tr_panel_fill_stroke_rounded_rect(g, cr, r.x, r.y, r.w, r.h, 7.0, bg, bd, focused ? 1.5 : 1.0);
    if (focused && select_all && value && value[0]) {
        tr_panel_fill_stroke_rounded_rect(g, cr, r.x + 4.0, r.y + 4.0, r.w - 8.0, r.h - 8.0, 4.0,
                                          pal->accent_bg, tr_panel_rgba_make(0, 0, 0, 0), 0.0);
    }
    char disp[320];
    bool empty = (!value || !value[0]);
    if (empty) {
        snprintf(disp, sizeof(disp), "%s", focused ? "|" : (placeholder ? placeholder : ""));
    } else if (masked) {
        size_t n = strlen(value);
        if (n > 32) n = 32;
        size_t pos = 0;
        for (size_t i = 0; i < n && pos + 4 < sizeof(disp); ++i) {
            disp[pos++] = '\xE2';
            disp[pos++] = '\x80';
            disp[pos++] = '\xA2';
        }
        if (focused && pos + 2 < sizeof(disp)) disp[pos++] = '|';
        disp[pos] = '\0';
    } else {
        snprintf(disp, sizeof(disp), "%s%s", value, focused ? "|" : "");
    }
    tr_rgba_t fg = (empty && !focused) ? pal->fg_muted : pal->fg;
    tr_panel_draw_text_box(g, cr, disp, r.x + 9.0, r.y, r.w - 18.0, r.h, style, fg);
}

void tr_panel_render(const tr_gfx_t *g, cairo_t *cr, double scale_x, double scale_y,
                     tr_layout_t *l, const tr_palette_t *pal,
                     const tr_panel_state_t *st, double scroll_y,
                     tr_hit_t hovered, tr_hit_t pressed, tr_hit_t focused,
                     int64_t now_ms, int64_t now_epoch) {
    const tr_text_style_t f_tab_sel = { "Inter, Sans", 11.5, TR_PANGO_WEIGHT_SEMIBOLD, TR_PANGO_ALIGN_LEFT, TR_PANGO_ELLIPSIZE_END };
    const tr_text_style_t f_tab     = { "Inter, Sans", 11.5, TR_PANGO_WEIGHT_MEDIUM, TR_PANGO_ALIGN_LEFT, TR_PANGO_ELLIPSIZE_END };
    const tr_text_style_t f_section = { "Inter, Sans", 12.0, TR_PANGO_WEIGHT_SEMIBOLD, TR_PANGO_ALIGN_LEFT, TR_PANGO_ELLIPSIZE_END };
    const tr_text_style_t f_host    = { "Inter, Sans", 15.0, TR_PANGO_WEIGHT_SEMIBOLD, TR_PANGO_ALIGN_LEFT, TR_PANGO_ELLIPSIZE_END };
    const tr_text_style_t f_hint    = { "Inter, Sans", 12.0, TR_PANGO_WEIGHT_NORMAL, TR_PANGO_ALIGN_LEFT, TR_PANGO_ELLIPSIZE_END };
    const tr_text_style_t f_mono    = { "JetBrains Mono, Monospace", 11.5, TR_PANGO_WEIGHT_MEDIUM, TR_PANGO_ALIGN_LEFT, TR_PANGO_ELLIPSIZE_MIDDLE };
    const tr_text_style_t f_port    = { "JetBrains Mono, Monospace", 10.5, TR_PANGO_WEIGHT_MEDIUM, TR_PANGO_ALIGN_CENTER, TR_PANGO_ELLIPSIZE_END };
    const tr_text_style_t f_btn     = { "Inter, Sans", 12.5, TR_PANGO_WEIGHT_SEMIBOLD, TR_PANGO_ALIGN_LEFT, TR_PANGO_ELLIPSIZE_END };
    const tr_text_style_t f_pill    = { "Inter, Sans", 11.5, TR_PANGO_WEIGHT_SEMIBOLD, TR_PANGO_ALIGN_LEFT, TR_PANGO_ELLIPSIZE_END };
    const tr_text_style_t f_peer    = { "Inter, Sans", 13.5, TR_PANGO_WEIGHT_SEMIBOLD, TR_PANGO_ALIGN_LEFT, TR_PANGO_ELLIPSIZE_END };
    const tr_text_style_t f_sub     = { "Inter, Sans", 11.5, TR_PANGO_WEIGHT_NORMAL, TR_PANGO_ALIGN_LEFT, TR_PANGO_ELLIPSIZE_END };
    const tr_text_style_t f_pbtn    = { "Inter, Sans", 11.5, TR_PANGO_WEIGHT_SEMIBOLD, TR_PANGO_ALIGN_CENTER, TR_PANGO_ELLIPSIZE_END };
    const tr_text_style_t f_ver     = { "JetBrains Mono, Monospace", 11.0, TR_PANGO_WEIGHT_MEDIUM, TR_PANGO_ALIGN_LEFT, TR_PANGO_ELLIPSIZE_END };
    const tr_text_style_t f_footer  = { "Inter, Sans", 12.0, TR_PANGO_WEIGHT_NORMAL, TR_PANGO_ALIGN_LEFT, TR_PANGO_ELLIPSIZE_END };

    g->save(cr);
    g->scale(cr, scale_x, scale_y);

    int shadow_pad = st ? st->shadow_pad : 0;
    if (shadow_pad > 0) {
        tr_panel_draw_window_shadow(g, cr, (double)shadow_pad, (double)shadow_pad,
                                    (double)l->width, (double)l->height,
                                    (double)TR_CARD_RADIUS, pal);
        g->translate(cr, (double)shadow_pad, (double)shadow_pad);
        g->save(cr);
        tr_panel_path_rounded_rect(g, cr, 0.0, 0.0, (double)l->width, (double)l->height,
                                   (double)TR_CARD_RADIUS);
        g->clip(cr);
    }

    /* 1. Window background */
    tr_panel_set_color(g, cr, pal->bg);
    g->rectangle(cr, 0, 0, (double)l->width, (double)l->height);
    g->fill(cr);

    /* 2. Header bar: Left status pill | Center [Tailscale | LAN / VPN | Public] tabs | Right close button */
    bool ts_active = (st->url[0] != '\0' && st->network_error[0] == '\0');
    bool dn_active = st->direct_enabled;
    bool pub_active = (st->public_status == TR_PUBLIC_ONLINE);
    bool online = ts_active || dn_active || pub_active;
    bool has_display = (st->host_running || st->display_count > 0);
    bool is_ready = online && has_display;

    char status_txt[48];
    if (!online) {
        snprintf(status_txt, sizeof(status_txt), "Offline");
    } else if (!has_display) {
        snprintf(status_txt, sizeof(status_txt), "No Display");
    } else if (st->active_sessions > 0) {
        snprintf(status_txt, sizeof(status_txt), "%d connected", st->active_sessions);
    } else {
        snprintf(status_txt, sizeof(status_txt), "Ready");
    }

    double st_tw = 0.0, st_th = 0.0;
    tr_panel_measure_text(g, cr, status_txt, &f_pill, 110.0, &st_tw, &st_th);
    double max_pill_w = l->seg_track.x - (l->content_x + (double)TR_OUTER_MARGIN) - 10.0;
    double pill_w = st_tw + 28.0;
    if (pill_w < 68.0) pill_w = 68.0;
    if (pill_w > max_pill_w) pill_w = max_pill_w;
    double pill_h = 24.0;
    double pill_x = l->content_x + (double)TR_OUTER_MARGIN;
    double pill_y = l->content_y + 11.0;

    tr_rgba_t pill_bg = is_ready ? pal->emerald_bg : pal->warning_bg;
    tr_rgba_t pill_bd = is_ready ? pal->emerald_border : pal->warning_border;
    tr_rgba_t pill_fg = is_ready ? pal->emerald_fg : pal->warning;
    tr_rgba_t dot_col = is_ready ? pal->emerald : pal->warning;

    tr_panel_fill_stroke_rounded_rect(g, cr, pill_x, pill_y, pill_w, pill_h, pill_h * 0.5,
                                      pill_bg, pill_bd, 1.0);
    tr_panel_draw_circle_dot(g, cr, pill_x + 11.5, pill_y + pill_h * 0.5, 3.2, dot_col);
    tr_panel_draw_text_box(g, cr, status_txt, pill_x + 19.0, pill_y, pill_w - 24.0, pill_h,
                           &f_pill, pill_fg);

    /* Centered Segmented Tab Control: Tailscale | LAN / VPN | Public */
    tr_panel_draw_seg_control_bg(g, cr, l->seg_track, pal);
    for (int t = 0; t < 3; ++t) {
        bool selected = ((int)st->share_tab == t);
        bool active = (t == 0) ? ts_active : (t == 1) ? dn_active : pub_active;
        tr_rect_t tr = (t == 0) ? l->tab_tailscale : (t == 1) ? l->tab_direct : l->tab_public;
        tr_hit_kind_t hk = (t == 0) ? TR_HIT_TAB_TAILSCALE : (t == 1) ? TR_HIT_TAB_DIRECT : TR_HIT_TAB_PUBLIC;
        bool hot = (hovered.kind == hk);

        if (selected) {
            tr_panel_draw_seg_active_pill(g, cr, tr, pal);
        } else if (hot) {
            tr_panel_fill_stroke_rounded_rect(g, cr, tr.x, tr.y, tr.w, tr.h, 6.0,
                                              tr_panel_rgba_with_alpha(pal->fg, 0.05), tr_panel_rgba_make(0, 0, 0, 0), 0.0);
        }

        const char *tlabel = (t == 0) ? "Tailscale" : (t == 1) ? "LAN / VPN" : "Public";
        const tr_text_style_t *tf = selected ? &f_tab_sel : &f_tab;
        double ltw = 0.0, lth = 0.0;
        tr_panel_measure_text(g, cr, tlabel, tf, tr.w - 16.0, &ltw, &lth);
        double dot_d = 6.0;
        double gap = 5.0;
        double content_w = dot_d + gap + ltw;
        double sx = tr.x + (tr.w - content_w) * 0.5;
        if (sx < tr.x + 5.0) sx = tr.x + 5.0;

        tr_panel_draw_circle_dot(g, cr, sx + dot_d * 0.5, tr.y + tr.h * 0.5, dot_d * 0.5,
                                 active ? pal->emerald : tr_panel_rgba_with_alpha(pal->fg, 0.28));

        tr_panel_draw_text_box(g, cr, tlabel, sx + dot_d + gap, tr.y, tr.w - (sx - tr.x) - dot_d - gap, tr.h,
                               tf, selected ? pal->fg : pal->fg_secondary);
    }

    /* Header right: Close button */
    if (!st->server_decorations && l->close_btn.w > 0.0) {
        bool close_hot = (hovered.kind == TR_HIT_CLOSE_BTN);
        bool close_prs = (pressed.kind == TR_HIT_CLOSE_BTN);
        if (close_hot || close_prs) {
            tr_panel_fill_stroke_rounded_rect(g, cr, l->close_btn.x, l->close_btn.y,
                                              l->close_btn.w, l->close_btn.h, 13.0,
                                              close_prs ? pal->press : pal->hover,
                                              tr_panel_rgba_make(0, 0, 0, 0), 0.0);
        }
        tr_panel_draw_icon_close(g, cr, l->close_btn.x + l->close_btn.w * 0.5,
                                 l->close_btn.y + l->close_btn.h * 0.5,
                                 (close_hot || close_prs) ? pal->fg : pal->fg_muted);
    }

    if (st->share_tab == TR_TAB_PUBLIC) {
        g->save(cr);
        double top = l->header.y + l->header.h;
        g->rectangle(cr, l->content_x, top, l->content_w, l->footer.y - top);
        g->clip(cr);
        g->translate(cr, 0, -scroll_y);
        const tr_text_style_t f_cinput = { "Inter, Sans", 13.0, TR_PANGO_WEIGHT_MEDIUM, TR_PANGO_ALIGN_LEFT, TR_PANGO_ELLIPSIZE_MIDDLE };
        const tr_text_style_t f_cbtn = { "Inter, Sans", 13.0, TR_PANGO_WEIGHT_SEMIBOLD, TR_PANGO_ALIGN_CENTER, TR_PANGO_ELLIPSIZE_END };

        /* 1. This Device card */
        tr_panel_draw_text_box(g, cr, "This Device",
                               l->content_x + (double)TR_OUTER_MARGIN + 2.0, l->public_host_title_y,
                               240.0, 20.0, &f_section, pal->fg_secondary);
        tr_panel_draw_card(g, cr, l->public_host_card, pal);
        tr_panel_fill_stroke_rounded_rect(g, cr, l->public_host_id_box.x, l->public_host_id_box.y,
                                          34.0, 34.0, 9.0,
                                          pal->accent_bg, tr_panel_rgba_make(0, 0, 0, 0), 0.0);
        tr_panel_draw_icon_device(g, cr, l->public_host_id_box.x + 17.0, l->public_host_id_box.y + 17.0,
                                  true, pal->accent_icon);
        double tag_x = l->public_host_id_box.x + 34.0 + 8.0;
        double tag_y = l->public_host_id_box.y + 7.0;
        const tr_text_style_t f_id_tag = { "Inter, Sans", 10.5, TR_PANGO_WEIGHT_SEMIBOLD, TR_PANGO_ALIGN_CENTER, TR_PANGO_ELLIPSIZE_NONE };
        const tr_text_style_t f_id_val = { "JetBrains Mono, Monospace", 13.0, TR_PANGO_WEIGHT_SEMIBOLD, TR_PANGO_ALIGN_LEFT, TR_PANGO_ELLIPSIZE_MIDDLE };
        tr_panel_fill_stroke_rounded_rect(g, cr, tag_x, tag_y, 22.0, 20.0, 6.0,
                                          tr_panel_rgba_with_alpha(pal->fg, pal->is_light ? 0.06 : 0.08),
                                          tr_panel_rgba_make(0, 0, 0, 0), 0.0);
        tr_panel_draw_text_box(g, cr, "ID", tag_x, tag_y, 22.0, 20.0, &f_id_tag, pal->fg_secondary);
        double id_tx = tag_x + 22.0 + 6.0;
        double id_tw = l->public_host_id_box.x + l->public_host_id_box.w - id_tx;
        tr_panel_draw_text_box(g, cr, st->public_device_id[0] ? st->public_device_id : "—",
                               id_tx, l->public_host_id_box.y,
                               id_tw, l->public_host_id_box.h,
                               &f_id_val, st->public_device_id[0] ? pal->fg : pal->fg_muted);
        const char *host_pw_disp = st->public_password[0] ? st->public_password : st->public_device_pw;
        draw_text_field(g, cr, l->public_host_pw_box, host_pw_disp,
                        "Auto-generated", false,
                        st->focus == TR_FOCUS_PUBLIC_HOST_PW, st->focus_select_all,
                        hovered.kind == TR_HIT_PUBLIC_HOST_PW, &f_cinput, pal);
        bool host_editing = (st->focus == TR_FOCUS_PUBLIC_HOST_PW);
        bool pub_copied = (!host_editing && now_ms < st->public_copied_until_ms);
        tr_hit_kind_t hbtn_hit = host_editing ? TR_HIT_PUBLIC_HOST_SAVE : TR_HIT_PUBLIC_COPY;
        const char *hbtn_label = host_editing ? "Save" : (pub_copied ? "Copied" : "Copy");
        tr_panel_draw_secondary_btn(g, cr, l->public_copy_btn, hbtn_label,
                                    false, hovered.kind == hbtn_hit,
                                    pressed.kind == hbtn_hit, &f_cbtn, pal);

        /* 2. Compact Connect to Remote Device card */
        tr_panel_draw_text_box(g, cr, "Connect to Remote Device",
                               l->content_x + (double)TR_OUTER_MARGIN + 2.0, l->share_title_y,
                               240.0, 20.0, &f_section, pal->fg_secondary);
        tr_panel_draw_card(g, cr, l->public_connect_card, pal);
        draw_text_field(g, cr, l->public_remote_id_box, st->public_remote_id,
                        "Device ID", false,
                        st->focus == TR_FOCUS_PUBLIC_REMOTE_ID, st->focus_select_all,
                        hovered.kind == TR_HIT_PUBLIC_REMOTE_ID, &f_cinput, pal);
        draw_text_field(g, cr, l->public_access_box, st->public_access,
                        "Password", true,
                        st->focus == TR_FOCUS_PUBLIC_ACCESS, st->focus_select_all,
                        hovered.kind == TR_HIT_PUBLIC_ACCESS, &f_cinput, pal);
        bool c_busy = st->public_connecting;
        bool c_hot = (!c_busy && hovered.kind == TR_HIT_PUBLIC_CONNECT);
        bool c_prs = (!c_busy && pressed.kind == TR_HIT_PUBLIC_CONNECT);
        tr_rgba_t c_bg = c_busy ? tr_panel_rgba_with_alpha(pal->accent, 0.55)
                       : c_prs  ? pal->accent_press
                       : c_hot  ? pal->accent_hover
                                : pal->accent;
        tr_panel_draw_primary_btn_chrome(g, cr, l->public_connect_btn, 8.0, c_bg, pal);
        tr_panel_draw_text_box(g, cr, c_busy ? "..." : "Connect",
                               l->public_connect_btn.x, l->public_connect_btn.y,
                               l->public_connect_btn.w, l->public_connect_btn.h, &f_cbtn, pal->accent_fg);
        if (st->public_viewer_error[0]) {
            tr_panel_draw_text_box(g, cr, st->public_viewer_error,
                                   l->public_connect_card.x + 14.0, l->public_viewer_error_y,
                                   l->public_connect_card.w - 28.0, 16.0, &f_sub, pal->destructive);
        }
        double hint_w = l->public_paste_btn.x - (l->public_connect_card.x + 14.0) - 8.0;
        if (hint_w > 20.0) {
            tr_panel_draw_text_box(g, cr, "Paste device info, then click Connect",
                                   l->public_connect_card.x + 14.0, l->public_paste_row_y,
                                   hint_w, l->public_paste_btn.h, &f_hint, pal->fg_secondary);
        }
        tr_panel_draw_secondary_btn(g, cr, l->public_paste_btn, "Paste", false,
                                    hovered.kind == TR_HIT_PUBLIC_PASTE,
                                    pressed.kind == TR_HIT_PUBLIC_PASTE, &f_pbtn, pal);

        /* 2. My Devices section (shared peers_card style, above Public Server) */
        tr_panel_draw_text_box(g, cr, "My Devices",
                               l->content_x + (double)TR_OUTER_MARGIN + 2.0, l->peers_title_y,
                               180.0, 20.0, &f_section, pal->fg_secondary);
        tr_panel_draw_secondary_btn(g, cr, l->public_refresh_btn, "Refresh", false,
                                    hovered.kind == TR_HIT_PUBLIC_REFRESH,
                                    pressed.kind == TR_HIT_PUBLIC_REFRESH, &f_pbtn, pal);
        tr_panel_draw_card(g, cr, l->peers_card, pal);
        g->save(cr);
        tr_panel_path_rounded_rect(g, cr, l->peers_card.x + 1.0, l->peers_card.y + (double)TR_PEERS_PAD_Y,
                                   l->peers_card.w - 2.0, l->peers_card.h - 2.0 * (double)TR_PEERS_PAD_Y,
                                   (double)TR_CARD_RADIUS - 3.0);
        g->clip(cr);
        if (st->public_peer_count == 0) {
            tr_text_style_t f_empty = f_hint;
            f_empty.align = TR_PANGO_ALIGN_CENTER;
            tr_panel_draw_text_box(g, cr,
                                   st->public_list_error ? "Device list unavailable" : "No devices found",
                                   l->peers_card.x + 16.0, l->peers_card.y + l->peers_card.h * 0.5 - 12.0,
                                   l->peers_card.w - 32.0, 24.0, &f_empty, pal->fg_muted);
        } else {
            for (int i = 0; i < st->public_peer_count; ++i) {
                const tr_public_peer_t *peer = &st->public_peers[i];
                tr_rect_t row = tr_panel_peer_row_rect(l, (size_t)i, 0.0);
                bool row_hot = ((hovered.kind == TR_HIT_PUBLIC_PEER ||
                                 hovered.kind == TR_HIT_PUBLIC_PEER_CONNECT ||
                                 hovered.kind == TR_HIT_PUBLIC_PEER_REMOVE) &&
                                hovered.peer_index == i);
                if (row_hot) {
                    tr_panel_set_color(g, cr, pal->hover);
                    g->rectangle(cr, row.x, row.y, row.w, row.h);
                    g->fill(cr);
                }
                if (i > 0) {
                    tr_panel_draw_hline(g, cr, row.x + 60.0,
                                        row.x + row.w - ((double)TR_CARD_PAD - 1.0),
                                        row.y + 0.5, pal->divider);
                }
                double tile_x = row.x + ((double)TR_CARD_PAD - 1.0);
                double tile_y = row.y + (row.h - 34.0) * 0.5;
                tr_panel_fill_stroke_rounded_rect(g, cr, tile_x, tile_y, 34.0, 34.0, 9.0,
                                                  peer->online ? pal->accent_bg : tr_panel_rgba_with_alpha(pal->fg, 0.05),
                                                  tr_panel_rgba_make(0, 0, 0, 0), 0.0);
                tr_panel_draw_icon_device(g, cr, tile_x + 17.0, tile_y + 17.0, true,
                                          peer->online ? pal->accent_icon : pal->fg_muted);

                tr_rect_t rem_btn = tr_panel_public_peer_remove_btn_rect(&row);
                tr_rect_t con_btn = tr_panel_public_peer_connect_btn_rect(&row);
                double right_limit = peer->online ? con_btn.x : rem_btn.x;
                double text_x = row.x + 60.0;
                double text_w = right_limit - text_x - 10.0;
                if (text_w < 40.0) text_w = 40.0;

                const char *title = peer->name[0] ? peer->name : peer->id;
                tr_panel_draw_text_box(g, cr, title, text_x, row.y + 9.0, text_w, 21.0,
                                       &f_peer, peer->online ? pal->fg : pal->fg_secondary);

                char sub[128];
                bool show_id = (peer->name[0] && strcmp(peer->name, peer->id) != 0);
                snprintf(sub, sizeof(sub), "%s%s%s%s",
                         peer->online ? "Online" : "Offline",
                         show_id ? " · " : "",
                         show_id ? peer->id : "",
                         peer->is_recent ? " · Recent" : "");
                tr_panel_draw_dot_label(g, cr, text_x, row.y + 29.0, text_w,
                                        peer->online ? pal->emerald : pal->fg_muted,
                                        peer->online ? pal->fg_secondary : pal->fg_muted,
                                        sub, &f_sub);

                if (peer->online) {
                    bool cbtn_hot = (hovered.kind == TR_HIT_PUBLIC_PEER_CONNECT && hovered.peer_index == i);
                    bool cbtn_prs = (pressed.kind == TR_HIT_PUBLIC_PEER_CONNECT && pressed.peer_index == i);
                    tr_panel_draw_secondary_btn(g, cr, con_btn, "Connect", st->public_connecting,
                                                cbtn_hot && !st->public_connecting,
                                                cbtn_prs && !st->public_connecting, &f_pbtn, pal);
                }
                bool rbtn_hot = (hovered.kind == TR_HIT_PUBLIC_PEER_REMOVE && hovered.peer_index == i);
                bool rbtn_prs = (pressed.kind == TR_HIT_PUBLIC_PEER_REMOVE && pressed.peer_index == i);
                if (rbtn_hot || rbtn_prs) {
                    tr_panel_fill_stroke_rounded_rect(g, cr, rem_btn.x, rem_btn.y, rem_btn.w, rem_btn.h, 8.0,
                                                      rbtn_prs ? pal->press : pal->hover,
                                                      pal->border, 1.0);
                }
                tr_panel_draw_icon_trash(g, cr, rem_btn.x + rem_btn.w * 0.5, rem_btn.y + rem_btn.h * 0.5,
                                         rbtn_hot ? pal->destructive : pal->fg_muted);
            }
        }
        g->restore(cr);

        /* Public Server card */
        tr_panel_draw_text_box(g, cr, "Public Server",
                               l->content_x + (double)TR_OUTER_MARGIN + 2.0, l->public_server_title_y,
                               220.0, 20.0, &f_section, pal->fg_secondary);
        tr_panel_draw_card(g, cr, l->share_card, pal);

        double badge_x = l->share_card.x + (double)TR_CARD_PAD;
        double badge_y = l->share_card.y + (double)TR_CARD_PAD;
        bool p_on = (st->public_status == TR_PUBLIC_ONLINE || st->public_status == TR_PUBLIC_CONNECTING);
        tr_panel_fill_stroke_rounded_rect(g, cr, badge_x, badge_y, 40.0, 40.0, 10.0,
                                          p_on ? pal->accent_bg : tr_panel_rgba_with_alpha(pal->fg, 0.06),
                                          tr_panel_rgba_make(0, 0, 0, 0), 0.0);
        tr_panel_draw_icon_network(g, cr, badge_x + 20.0, badge_y + 20.0,
                                   p_on ? pal->accent_icon : pal->fg_muted);

        double text_x = badge_x + 52.0;
        double sub_w = l->public_toggle.x - text_x - 12.0;
        tr_panel_draw_text_box(g, cr, "Public Server", text_x, l->share_card.y + 15.0,
                               sub_w, 22.0, &f_host, pal->fg);
        char psub[96];
        tr_rgba_t psub_col = pal->fg_secondary;
        if (st->public_status == TR_PUBLIC_ONLINE) {
            snprintf(psub, sizeof(psub), "Online · ID %s",
                     st->public_device_id[0] ? st->public_device_id : "—");
        } else if (st->public_status == TR_PUBLIC_CONNECTING) {
            snprintf(psub, sizeof(psub), "Connecting...");
        } else if (st->public_status == TR_PUBLIC_ERROR && st->public_error[0]) {
            snprintf(psub, sizeof(psub), "%s", st->public_error);
            psub_col = pal->warning;
        } else {
            snprintf(psub, sizeof(psub), "Inactive");
        }
        tr_panel_draw_text_box(g, cr, psub, text_x, l->share_card.y + 37.0,
                               sub_w, 18.0, &f_hint, psub_col);
        tr_panel_draw_toggle_switch(g, cr, l->public_toggle, st->public_enabled,
                                    hovered.kind == TR_HIT_PUBLIC_TOGGLE, pal);

        tr_panel_draw_hline(g, cr, l->share_card.x + (double)TR_CARD_PAD,
                            l->share_card.x + l->share_card.w - (double)TR_CARD_PAD,
                            l->share_card.y + 66.5, pal->divider);

        double lx = l->share_card.x + (double)TR_CARD_PAD;
        tr_panel_draw_text_box(g, cr, "Server URL", lx, l->public_server_box.y, 82.0, 28.0, &f_hint, pal->fg_secondary);
        draw_text_field(g, cr, l->public_server_box, st->public_server_url,
                        "https://remote.example.com", false,
                        st->focus == TR_FOCUS_PUBLIC_SERVER_URL, st->focus_select_all,
                        hovered.kind == TR_HIT_PUBLIC_SERVER_URL, &f_mono, pal);

        tr_panel_draw_text_box(g, cr, "Server Key", lx, l->public_key_box.y, 82.0, 28.0, &f_hint, pal->fg_secondary);
        draw_text_field(g, cr, l->public_key_box, st->public_server_key,
                        "Optional", true,
                        st->focus == TR_FOCUS_PUBLIC_SERVER_KEY, st->focus_select_all,
                        hovered.kind == TR_HIT_PUBLIC_SERVER_KEY, &f_mono, pal);

        bool tls_hot = (hovered.kind == TR_HIT_PUBLIC_INSECURE_TLS);
        tr_panel_draw_checkbox(g, cr, l->public_insecure_box, st->public_insecure_tls, tls_hot, pal);
        tr_panel_draw_text_box(g, cr, "Skip TLS verification",
                               l->public_insecure_box.x + 23.0, l->public_insecure_hit.y,
                               185.0, l->public_insecure_hit.h, &f_hint,
                               tls_hot ? pal->fg : pal->fg_secondary);

        tr_panel_draw_secondary_btn(g, cr, l->public_server_copy_btn, "Copy", false,
                                    hovered.kind == TR_HIT_PUBLIC_SERVER_COPY,
                                    pressed.kind == TR_HIT_PUBLIC_SERVER_COPY, &f_pbtn, pal);
        tr_panel_draw_secondary_btn(g, cr, l->public_server_paste_btn, "Paste", false,
                                    hovered.kind == TR_HIT_PUBLIC_SERVER_PASTE,
                                    pressed.kind == TR_HIT_PUBLIC_SERVER_PASTE, &f_pbtn, pal);
        bool s_hot = (hovered.kind == TR_HIT_PUBLIC_SAVE);
        bool s_prs = (pressed.kind == TR_HIT_PUBLIC_SAVE);
        tr_rgba_t s_bg = s_prs ? pal->accent_press : s_hot ? pal->accent_hover : pal->accent;
        tr_panel_draw_primary_btn_chrome(g, cr, l->public_save_btn, 8.0, s_bg, pal);
        tr_text_style_t f_sbtn = f_btn;
        f_sbtn.align = TR_PANGO_ALIGN_CENTER;
        tr_panel_draw_text_box(g, cr, "Save & Share", l->public_save_btn.x, l->public_save_btn.y,
                               l->public_save_btn.w, l->public_save_btn.h, &f_sbtn, pal->accent_fg);
        g->restore(cr);
        double pub_max_sc = tr_panel_max_content_scroll(l);
        if (pub_max_sc > 0.5) {
            double view_h = l->footer.y - top;
            double total_h = view_h + pub_max_sc;
            double thumb_h = (view_h / total_h) * (view_h - 12.0);
            if (thumb_h < 24.0) thumb_h = 24.0;
            double frac = scroll_y / pub_max_sc;
            double thumb_y = top + 6.0 + frac * (view_h - 12.0 - thumb_h);
            tr_panel_path_rounded_rect(g, cr, l->content_x + l->content_w - 6.5, thumb_y, 3.5, thumb_h, 1.75);
            tr_panel_set_color(g, cr, tr_panel_rgba_with_alpha(pal->fg, 0.22));
            g->fill(cr);
        }
        goto render_footer;
    }
    g->save(cr);
    g->rectangle(cr, l->body_viewport.x, l->body_viewport.y,
                 l->body_viewport.w, l->body_viewport.h);
    g->clip(cr);
    g->translate(cr, 0.0, -scroll_y);

    /* 3. Share section header */
    tr_panel_draw_text_box(g, cr, "Share This Device", l->content_x + (double)TR_OUTER_MARGIN + 2.0, l->share_title_y,
                           220.0, 20.0, &f_section, pal->fg_secondary);

    /* 4. Share Card */
    tr_panel_draw_card(g, cr, l->share_card, pal);

    if (st->share_tab == TR_TAB_TAILSCALE) {
        /* 40x40 accent-tinted device icon badge */
        double badge_x = l->share_card.x + (double)TR_CARD_PAD;
        double badge_y = l->share_card.y + (double)TR_CARD_PAD;
        tr_panel_fill_stroke_rounded_rect(g, cr, badge_x, badge_y, 40.0, 40.0, 10.0,
                                          pal->accent_bg, tr_panel_rgba_make(0, 0, 0, 0), 0.0);
        tr_panel_draw_icon_device(g, cr, badge_x + 20.0, badge_y + 20.0, true, pal->accent_icon);

        bool ts_ready = (st->url[0] != '\0' && st->network_error[0] == '\0');
        tr_hit_kind_t btn_hit = tr_panel_tailscale_action(st);
        double text_x = badge_x + 52.0;
        double text_w = st->qr_valid
            ? (l->qr_badge.x - text_x - 14.0)
            : (l->share_card.x + l->share_card.w - (double)TR_CARD_PAD - text_x);
        tr_panel_draw_text_box(g, cr, st->hostname, text_x, l->share_card.y + 15.0,
                               text_w, 22.0, &f_host, pal->fg);

        const char *hint_txt = friendly_ts_subtitle(st);
        tr_rgba_t hint_col = ts_ready ? pal->fg_secondary : pal->warning;
        if (btn_hit == TR_HIT_GET_TAILSCALE) {
            const char *link_txt = "Get Tailscale";
            double prefix_w = l->ts_link_prefix_w > 0.0 ? l->ts_link_prefix_w : (l->copy_btn.x - text_x - 4.0);
            double link_h = l->ts_link_text_h > 0.0 ? l->ts_link_text_h : 15.0;
            tr_panel_draw_text_box(g, cr, hint_txt, text_x, l->share_card.y + 37.0,
                                   prefix_w + 2.0, 18.0, &f_hint, hint_col);
            bool link_hot = (hovered.kind == TR_HIT_GET_TAILSCALE);
            bool link_prs = (pressed.kind == TR_HIT_GET_TAILSCALE);
            tr_rgba_t link_col = link_prs ? pal->accent_press
                               : link_hot ? pal->accent_hover
                                          : pal->accent_icon;
            tr_panel_draw_text_box(g, cr, link_txt, l->copy_btn.x, l->copy_btn.y,
                                   l->copy_btn.w, l->copy_btn.h, &f_hint, link_col);
            if (link_hot || link_prs) {
                double ul_y = floor(l->copy_btn.y + (l->copy_btn.h + link_h) * 0.5) - 0.5;
                tr_panel_draw_hline(g, cr, l->copy_btn.x, l->copy_btn.x + l->copy_btn.w - 2.0, ul_y, link_col);
            }
        } else {
            tr_panel_draw_text_box(g, cr, hint_txt, text_x, l->share_card.y + 37.0,
                                   text_w, 18.0, &f_hint, hint_col);
            tr_panel_draw_share_action_btn(g, cr, l->copy_btn, &f_btn, pal, ts_ready,
                                           ts_ready && (now_ms < st->copied_until_ms),
                                           st->has_ai_cli, hovered.kind == btn_hit, pressed.kind == btn_hit);
        }

        /* QR Code Badge */
        if (st->qr_valid) {
            tr_panel_draw_qr_badge(g, cr, l->qr_badge, st->qr_buf, st->qr_valid,
                                   hovered.kind == TR_HIT_QR_BADGE, pal);
        }
    } else {
        /* Direct Network (LAN / VPN) Share Card */
        double badge_x = l->share_card.x + (double)TR_CARD_PAD;
        double badge_y = l->share_card.y + (double)TR_CARD_PAD;
        tr_panel_fill_stroke_rounded_rect(g, cr, badge_x, badge_y, 40.0, 40.0, 10.0,
                                          st->direct_enabled ? pal->accent_bg : tr_panel_rgba_with_alpha(pal->fg, 0.06),
                                          tr_panel_rgba_make(0, 0, 0, 0), 0.0);
        tr_panel_draw_icon_network(g, cr, badge_x + 20.0, badge_y + 20.0,
                                   st->direct_enabled ? pal->accent_icon : pal->fg_muted);

        double text_x = badge_x + 52.0;
        double title_tw = 0.0, title_th = 0.0;
        tr_panel_measure_text(g, cr, "Direct Network", &f_host, 180.0, &title_tw, &title_th);
        tr_panel_draw_text_box(g, cr, "Direct Network", text_x, l->share_card.y + 15.0,
                               title_tw + 4.0, 22.0, &f_host, pal->fg);

        {
            char port_txt[20];
            if (st->port_editing) {
                snprintf(port_txt, sizeof(port_txt), ":%s|", st->port_buf);
            } else {
                snprintf(port_txt, sizeof(port_txt), ":%u",
                         (unsigned)(st->direct_port ? st->direct_port : TR_DIRECT_DEFAULT_PORT));
            }
            double ptw = 0.0, pth = 0.0;
            tr_panel_measure_text(g, cr, port_txt, &f_port, 72.0, &ptw, &pth);
            double pw = ptw + 14.0;
            if (st->port_editing && pw < 62.0) pw = 62.0;
            double px = text_x + title_tw + 8.0;
            double py = l->share_card.y + 16.0;
            double max_pw = l->direct_toggle.x - px - 8.0;
            if (max_pw > 36.0 && pw > max_pw) pw = max_pw;
            l->direct_port_pill = (tr_rect_t){ px, py, pw, 20.0 };

            bool port_hot = (hovered.kind == TR_HIT_DIRECT_PORT);
            tr_rgba_t pbg = st->port_editing ? pal->bg
                          : port_hot         ? pal->hover
                                             : pal->seg_track;
            tr_rgba_t pbd = st->port_editing ? (st->port_err ? pal->warning : pal->accent)
                          : port_hot         ? pal->border_strong
                                             : pal->border;
            tr_rgba_t pfg = st->port_editing ? pal->fg
                          : port_hot         ? pal->fg
                                             : pal->fg_secondary;
            tr_panel_fill_stroke_rounded_rect(g, cr, px, py, pw, 20.0, 10.0,
                                              pbg, pbd, st->port_editing ? 1.5 : 1.0);
            tr_panel_draw_text_box(g, cr, port_txt, px, py, pw, 20.0, &f_port, pfg);
        }

        const char *dsub = st->direct_error[0] ? "Direct Network needs attention"
            : st->direct_enabled
            ? "Accessible on your local network or VPN"
            : "Share over LAN or VPN without Tailscale";
        double sub_w = l->direct_toggle.x - text_x - 12.0;
        tr_panel_draw_text_box(g, cr, dsub, text_x, l->share_card.y + 37.0,
                               sub_w, 18.0, &f_hint, st->direct_error[0] ? pal->warning : pal->fg_secondary);

        tr_panel_draw_toggle_switch(g, cr, l->direct_toggle, st->direct_enabled,
                                    hovered.kind == TR_HIT_DIRECT_TOGGLE, pal);

        if (st->direct_enabled) {
            /* Crisp 1px hairline divider */
            tr_panel_draw_hline(g, cr, l->share_card.x + (double)TR_CARD_PAD,
                                l->share_card.x + l->share_card.w - (double)TR_CARD_PAD,
                                l->share_card.y + 66.5, pal->divider);

            /* Interface selector pill */
            if (st->direct_addr_count > 0) {
                bool addr_hot = (st->direct_addr_count > 1 && hovered.kind == TR_HIT_DIRECT_ADDR);
                tr_panel_fill_stroke_rounded_rect(g, cr, l->direct_addr.x, l->direct_addr.y,
                                                  l->direct_addr.w, l->direct_addr.h, 8.0,
                                                  addr_hot ? pal->hover : tr_panel_rgba_with_alpha(pal->fg, 0.05),
                                                  addr_hot ? pal->border_strong : pal->border, 1.0);
                const char *ip = st->direct_addrs[st->direct_addr_index];
                tr_panel_draw_text_box(g, cr, ip, l->direct_addr.x + 10.0, l->direct_addr.y,
                                       l->direct_addr.w - 28.0, l->direct_addr.h, &f_mono, pal->fg);
                if (st->direct_addr_count > 1) {
                    tr_panel_draw_icon_chevron_down(g, cr, l->direct_addr.x + l->direct_addr.w - 13.0,
                                                    l->direct_addr.y + l->direct_addr.h * 0.5, pal->fg_secondary);
                }
            } else {
                tr_panel_draw_text_box(g, cr, "No active network connection",
                                       l->direct_addr.x, l->direct_addr.y,
                                       l->direct_addr.w, l->direct_addr.h, &f_hint, pal->fg_muted);
            }

            /* Direct Copy Link button (or Fix with AI when Direct Network has an error / no URL) */
            bool has_durl = (st->direct_url[0] != '\0' && st->direct_error[0] == '\0');
            tr_hit_kind_t dhit = has_durl ? TR_HIT_DIRECT_COPY : TR_HIT_AI_FIX;
            tr_panel_draw_share_action_btn(g, cr, l->direct_copy, &f_btn, pal, has_durl,
                                           has_durl && (now_ms < st->direct_copied_until_ms),
                                           st->has_ai_cli, hovered.kind == dhit, pressed.kind == dhit);

            /* Rotate Token icon button */
            bool rot_hot = (hovered.kind == TR_HIT_DIRECT_ROTATE);
            bool rot_prs = (pressed.kind == TR_HIT_DIRECT_ROTATE);
            tr_panel_fill_stroke_rounded_rect(g, cr, l->direct_rotate.x, l->direct_rotate.y,
                                              l->direct_rotate.w, l->direct_rotate.h, 8.0,
                                              rot_prs ? pal->press : rot_hot ? pal->hover : tr_panel_rgba_with_alpha(pal->fg, 0.05),
                                              rot_hot ? pal->border_strong : pal->border, 1.0);
            tr_panel_draw_icon_refresh(g, cr, l->direct_rotate.x + l->direct_rotate.w * 0.5,
                                       l->direct_rotate.y + l->direct_rotate.h * 0.5,
                                       rot_hot ? pal->fg : pal->fg_secondary);

            /* Direct QR Code Badge */
            if (st->direct_qr_valid) {
                tr_panel_draw_qr_badge(g, cr, l->direct_qr, st->direct_qr_buf, st->direct_qr_valid,
                                       hovered.kind == TR_HIT_DIRECT_QR, pal);
            }
        }
    }

    /* 5. My Devices section header */
    tr_panel_draw_text_box(g, cr, "My Devices", l->content_x + (double)TR_OUTER_MARGIN + 2.0, l->peers_title_y,
                           180.0, 20.0, &f_section, pal->fg_secondary);

    /* 6. Peers Card */
    tr_panel_draw_card(g, cr, l->peers_card, pal);

    g->save(cr);
    tr_panel_path_rounded_rect(g, cr, l->peers_card.x + 1.0, l->peers_card.y + (double)TR_PEERS_PAD_Y,
                               l->peers_card.w - 2.0, l->peers_card.h - 2.0 * (double)TR_PEERS_PAD_Y,
                               (double)TR_CARD_RADIUS - 3.0);
    g->clip(cr);

    if (st->peer_count == 0) {
        tr_text_style_t f_empty = f_hint;
        f_empty.align = TR_PANGO_ALIGN_CENTER;
        tr_panel_draw_text_box(g, cr,
                               st->peers_scanning ? "Scanning devices..." : "No TailRemote devices found",
                               l->peers_card.x + 16.0, l->peers_card.y + l->peers_card.h * 0.5 - 12.0,
                               l->peers_card.w - 32.0, 24.0, &f_empty, pal->fg_muted);
    } else {
        for (size_t i = 0; i < st->peer_count; ++i) {
            const tr_panel_peer_t *peer = &st->peers[i];
            tr_rect_t row = tr_panel_peer_row_rect(l, i, 0.0);
            if (row.y + row.h - scroll_y < l->body_viewport.y ||
                row.y - scroll_y > l->footer.y) {
                continue;
            }

            bool row_hot = ((hovered.kind == TR_HIT_PEER_ROW ||
                             hovered.kind == TR_HIT_PEER_NAME ||
                             hovered.kind == TR_HIT_PEER_ACTION) &&
                            hovered.peer_index == (int)i);
            if (row_hot) {
                tr_panel_set_color(g, cr, pal->hover);
                g->rectangle(cr, row.x, row.y, row.w, row.h);
                g->fill(cr);
            }

            if (i > 0) {
                tr_panel_draw_hline(g, cr, row.x + 60.0,
                                    row.x + row.w - ((double)TR_CARD_PAD - 1.0),
                                    row.y + 0.5, pal->divider);
            }

            /* 34x34 device icon tile */
            double tile_x = row.x + ((double)TR_CARD_PAD - 1.0);
            double tile_y = row.y + (row.h - 34.0) * 0.5;
            tr_panel_fill_stroke_rounded_rect(g, cr, tile_x, tile_y, 34.0, 34.0, 9.0,
                                              peer->online ? pal->accent_bg : tr_panel_rgba_with_alpha(pal->fg, 0.05),
                                              tr_panel_rgba_make(0, 0, 0, 0), 0.0);
            tr_panel_draw_icon_device(g, cr, tile_x + 17.0, tile_y + 17.0, peer->is_desktop,
                                      peer->online ? pal->accent_icon : pal->fg_muted);

            bool has_action = peer->online || peer->can_wake;
            tr_rect_t btn = tr_panel_peer_action_btn_rect(&row);
            bool btn_hot = (has_action && hovered.kind == TR_HIT_PEER_ACTION && hovered.peer_index == (int)i);
            bool btn_prs = (has_action && pressed.kind == TR_HIT_PEER_ACTION && pressed.peer_index == (int)i);

            double text_x = row.x + 60.0;
            double text_w = has_action
                ? (btn.x - text_x - 12.0)
                : ((row.x + row.w - ((double)TR_CARD_PAD - 1.0)) - text_x);
            tr_panel_draw_text_box(g, cr, peer->hostname, text_x, row.y + 9.0, text_w, 21.0,
                                   &f_peer, peer->online ? pal->fg : pal->fg_secondary);

            bool peer_copied = (now_ms < peer->copied_until_ms);
            bool has_wake_fb = (!peer->online && peer->wake_feedback[0] && now_ms < peer->wake_feedback_until_ms);

            if (peer_copied) {
                tr_panel_draw_dot_label(g, cr, text_x, row.y + 29.0, text_w,
                                        pal->emerald, pal->emerald_fg, "Copied", &f_sub);
            } else if (has_wake_fb) {
                tr_rgba_t fb_col = peer->wake_feedback_is_err ? pal->warning : pal->emerald_fg;
                tr_panel_draw_dot_label(g, cr, text_x, row.y + 29.0, text_w,
                                        fb_col, fb_col, peer->wake_feedback, &f_sub);
            } else if (peer->incoming) {
                tr_panel_draw_dot_label(g, cr, text_x, row.y + 29.0, text_w,
                                        pal->accent, pal->accent_icon, "Controlling this PC", &f_sub);
            } else if (peer->online) {
                int bars = 3;
                if (peer->latency_ms >= 0) {
                    bars = (peer->latency_ms < 60) ? 3 : (peer->latency_ms < 150 ? 2 : 1);
                } else if (peer->is_relayed) {
                    bars = 2;
                }
                tr_rgba_t bar_col = peer->is_relayed ? pal->warning : pal->emerald;
                tr_panel_draw_signal_bars(g, cr, text_x, row.y + 42.5, bars,
                                          bar_col, tr_panel_rgba_with_alpha(pal->fg, 0.18));

                char sub[96];
                if (peer->latency_ms >= 0 && peer->is_relayed && peer->relay[0]) {
                    snprintf(sub, sizeof(sub), "%d ms · DERP (%s)", peer->latency_ms, peer->relay);
                } else if (peer->latency_ms >= 0 && peer->is_peer_relay) {
                    snprintf(sub, sizeof(sub), "%d ms · Peer relay", peer->latency_ms);
                } else if (peer->latency_ms >= 0) {
                    snprintf(sub, sizeof(sub), "%d ms", peer->latency_ms);
                } else if (peer->is_relayed && peer->relay[0]) {
                    snprintf(sub, sizeof(sub), "DERP (%s)", peer->relay);
                } else if (peer->is_peer_relay) {
                    snprintf(sub, sizeof(sub), "Peer relay");
                } else {
                    snprintf(sub, sizeof(sub), "Online");
                }
                double sub_x = text_x + 15.0;
                double sub_avail = text_w - 15.0;
                if (peer->is_relayed) {
                    double stw = 0.0, sth = 0.0;
                    double max_sw = sub_avail - 16.0;
                    if (max_sw < 30.0) max_sw = 30.0;
                    tr_panel_measure_text(g, cr, sub, &f_sub, max_sw, &stw, &sth);
                    tr_panel_draw_text_box(g, cr, sub, sub_x, row.y + 29.0, max_sw, 18.0, &f_sub, pal->warning);
                    tr_panel_draw_icon_question_circle(g, cr, sub_x + stw + 9.0, row.y + 38.0, pal->warning);
                } else {
                    tr_panel_draw_text_box(g, cr, sub, sub_x, row.y + 29.0, sub_avail, 18.0,
                                           &f_sub, pal->fg_secondary);
                }
            } else {
                char off_sub[64];
                if (peer->last_seen_epoch > 0) {
                    int64_t elapsed = now_epoch > peer->last_seen_epoch ? (now_epoch - peer->last_seen_epoch) : 0;
                    if (elapsed < 60) {
                        snprintf(off_sub, sizeof(off_sub), "Offline · just now");
                    } else if (elapsed < 3600) {
                        snprintf(off_sub, sizeof(off_sub), "Offline · %lldm ago", (long long)(elapsed / 60));
                    } else if (elapsed < 86400) {
                        snprintf(off_sub, sizeof(off_sub), "Offline · %lldh ago", (long long)(elapsed / 3600));
                    } else {
                        snprintf(off_sub, sizeof(off_sub), "Offline · %lldd ago", (long long)(elapsed / 86400));
                    }
                } else {
                    snprintf(off_sub, sizeof(off_sub), "Offline");
                }
                tr_panel_draw_dot_label(g, cr, text_x, row.y + 29.0, text_w,
                                        pal->fg_muted, pal->fg_muted, off_sub, &f_sub);
            }

            if (peer->online) {
                bool connecting = (now_ms < peer->connecting_until_ms);
                const char *plabel = connecting ? "Connecting..." : (peer->viewing ? "Show" : "Connect");
                tr_panel_draw_secondary_btn(g, cr, btn, plabel, connecting, btn_hot, btn_prs, &f_pbtn, pal);
            } else if (peer->can_wake) {
                bool waking = (now_ms < peer->waking_until_ms);
                tr_panel_draw_secondary_btn(g, cr, btn, waking ? "Waking..." : "Wake",
                                            waking, btn_hot, btn_prs, &f_pbtn, pal);
            }
        }

    }
    g->restore(cr);
    g->restore(cr);

    tr_rect_t track, thumb;
    if (tr_panel_scrollbar(l, scroll_y, &track, &thumb)) {
        tr_panel_path_rounded_rect(g, cr, track.x, track.y, track.w, track.h, 1.75);
        tr_panel_set_color(g, cr, tr_panel_rgba_with_alpha(pal->fg, 0.06));
        g->fill(cr);
        tr_panel_path_rounded_rect(g, cr, thumb.x, thumb.y, thumb.w, thumb.h, 1.75);
        tr_panel_set_color(g, cr, tr_panel_rgba_with_alpha(pal->fg, 0.24));
        g->fill(cr);
    }

    /* 7. Refined Subtle Footer Bar: Left muted version | Right Launch at Login */
render_footer: ;
    tr_panel_draw_hline(g, cr, l->content_x + (double)TR_OUTER_MARGIN,
                        l->content_x + l->content_w - (double)TR_OUTER_MARGIN,
                        l->footer.y + 0.5, tr_panel_rgba_with_alpha(pal->fg, pal->is_light ? 0.08 : 0.06));

    {
        bool login_hot = (hovered.kind == TR_HIT_LAUNCH_LOGIN);
        double login_tw = 0.0, login_th = 0.0;
        tr_panel_measure_text(g, cr, "Launch at Login", &f_footer, 200.0, &login_tw, &login_th);
        double right_edge = l->content_x + l->content_w - (double)TR_OUTER_MARGIN;
        double label_x = right_edge - login_tw;
        l->launch_login_box.x = floor(label_x - 8.0 - l->launch_login_box.w);
        l->launch_login_hit.x = l->launch_login_box.x;
        l->launch_login_hit.w = right_edge - l->launch_login_hit.x;
        tr_panel_draw_checkbox(g, cr, l->launch_login_box, st->launch_at_login, login_hot, pal);
        tr_panel_draw_text_box(g, cr, "Launch at Login",
                               label_x, l->footer.y,
                               login_tw + 2.0, l->footer.h,
                               &f_footer, login_hot ? pal->fg : pal->fg_secondary);

        if (st->update_available && st->update_latest[0]) {
            bool upd_hot = (hovered.kind == TR_HIT_FOOTER_UPDATE);
            bool upd_prs = (pressed.kind == TR_HIT_FOOTER_UPDATE);
            char ulabel[72];
            snprintf(ulabel, sizeof(ulabel), "v%s", st->update_latest);
            double utw = 0.0, uth = 0.0;
            double max_uw = l->launch_login_box.x - (l->content_x + (double)TR_OUTER_MARGIN) - 12.0;
            if (max_uw < 64.0) max_uw = 64.0;
            tr_panel_measure_text(g, cr, ulabel, &f_pill, max_uw - 30.0, &utw, &uth);
            double up_w = utw + 30.0;
            if (up_w > max_uw) up_w = max_uw;
            double up_h = 24.0;
            double up_x = l->content_x + (double)TR_OUTER_MARGIN;
            double up_y = l->footer.y + ((double)TR_FOOTER_H - up_h) * 0.5;
            l->footer_version = (tr_rect_t){ up_x, up_y, up_w, up_h };

            double bg_a = upd_prs ? (pal->is_light ? 0.20 : 0.26)
                        : upd_hot ? (pal->is_light ? 0.14 : 0.20)
                                  : (pal->is_light ? 0.08 : 0.12);
            double bd_a = upd_hot || upd_prs ? 0.44 : 0.24;
            tr_panel_fill_stroke_rounded_rect(g, cr, up_x, up_y, up_w, up_h, up_h * 0.5,
                                              tr_panel_rgba_with_alpha(pal->accent, bg_a),
                                              tr_panel_rgba_with_alpha(pal->accent, bd_a), 1.0);
            tr_rgba_t badge_col = upd_prs ? pal->accent_press
                                : upd_hot ? pal->accent_hover
                                          : pal->accent;
            tr_panel_draw_icon_update_arrow(g, cr, up_x + 11.5, up_y + up_h * 0.5, 7.0,
                                            badge_col, pal->accent_fg);
            tr_panel_draw_text_box(g, cr, ulabel, up_x + 22.0, up_y, up_w - 28.0, up_h,
                                   &f_pill, pal->fg);
        } else {
            bool ver_hot = (hovered.kind == TR_HIT_FOOTER_VERSION);
            bool ver_prs = (pressed.kind == TR_HIT_FOOTER_VERSION);
            if (ver_hot || ver_prs) {
                tr_panel_fill_stroke_rounded_rect(g, cr, l->footer_version.x, l->footer_version.y,
                                                  l->footer_version.w, l->footer_version.h, 6.0,
                                                  ver_prs ? pal->press : pal->hover,
                                                  tr_panel_rgba_make(0, 0, 0, 0), 0.0);
            }
            char ver_str[72];
            snprintf(ver_str, sizeof(ver_str), "v%s", st->version[0] ? st->version : TAILREMOTE_VERSION);
            tr_panel_draw_text_box(g, cr, ver_str, l->content_x + (double)TR_OUTER_MARGIN, l->footer_version.y,
                                   l->footer_version.w, l->footer_version.h,
                                   &f_ver, ver_hot ? pal->fg_secondary : pal->fg_muted);
        }
    }

    /* 8. Subtle toast overlay if active */
    if (st->toast_text[0] && now_ms < st->toast_until_ms) {
        double tw = 0.0, th = 0.0;
        tr_panel_measure_text(g, cr, st->toast_text, &f_pill, 280.0, &tw, &th);
        double box_w = tw + 24.0;
        double box_h = 28.0;
        double box_x = l->content_x + (l->content_w - box_w) * 0.5;
        double box_y = l->footer.y - box_h - 10.0;
        tr_panel_fill_stroke_rounded_rect(g, cr, box_x, box_y, box_w, box_h, 14.0,
                                          pal->fg, tr_panel_rgba_make(0, 0, 0, 0), 0.0);
        tr_text_style_t f_toast = f_pill;
        f_toast.align = TR_PANGO_ALIGN_CENTER;
        tr_panel_draw_text_box(g, cr, st->toast_text, box_x, box_y, box_w, box_h, &f_toast, pal->bg);
    }

    /* 9. In-panel Update Available modal sheet */
    if (st->update_sheet_open) {
        tr_panel_draw_update_sheet(g, cr, l, pal, st, hovered, pressed);
    }
    if (st->public_remove_open) {
        tr_panel_draw_public_remove_sheet(g, cr, l, pal, st, hovered, pressed);
    }

    if (focused.kind != TR_HIT_NONE) {
        tr_hit_t hit;
        tr_rect_t rect;
        bool body;
        for (int i = 0; tr_panel_focus_target(l, st, i, &hit, &rect, &body); ++i) {
            if (hit.kind != focused.kind || hit.peer_index != focused.peer_index) continue;
            g->save(cr);
            if (body) {
                g->rectangle(cr, l->body_viewport.x, l->body_viewport.y,
                             l->body_viewport.w, l->body_viewport.h);
                g->clip(cr);
                rect.y -= scroll_y;
            }
            tr_panel_path_rounded_rect(g, cr, rect.x - 2.0, rect.y - 2.0,
                                       rect.w + 4.0, rect.h + 4.0, 6.0);
            tr_panel_set_color(g, cr, pal->accent);
            g->set_line_width(cr, 2.0);
            g->stroke(cr);
            g->restore(cr);
            break;
        }
    }

    if (shadow_pad > 0) {
        g->restore(cr);
        tr_rgba_t frame_col = pal->is_light
                                  ? tr_panel_rgba_with_alpha(pal->fg, 0.13)
                                  : tr_panel_rgba_make(1.0, 1.0, 1.0, 0.12);
        tr_panel_path_rounded_rect(g, cr, 0.5, 0.5, (double)l->width - 1.0, (double)l->height - 1.0,
                                   (double)TR_CARD_RADIUS - 0.5);
        tr_panel_set_color(g, cr, frame_col);
        g->set_line_width(cr, 1.0);
        g->stroke(cr);
        if (!pal->is_light) {
            tr_panel_draw_top_specular(g, cr, 0.0, 0.0, (double)l->width, (double)l->height,
                                       (double)TR_CARD_RADIUS, tr_panel_rgba_make(1.0, 1.0, 1.0, 0.08));
        }
    } else {
        /* Crisp 1px outer frame hairline */
        tr_panel_set_color(g, cr, tr_panel_rgba_with_alpha(pal->fg, pal->is_light ? 0.14 : 0.12));
        g->set_line_width(cr, 1.0);
        g->rectangle(cr, 0.5, 0.5, (double)l->width - 1.0, (double)l->height - 1.0);
        g->stroke(cr);
    }

    g->restore(cr);
}
