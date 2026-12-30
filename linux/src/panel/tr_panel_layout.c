#include "tr_panel_view.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

tr_rgba_t tr_panel_rgba_make(double r, double g, double b, double a) {
    tr_rgba_t c = { r, g, b, a };
    return c;
}

tr_rgba_t tr_panel_rgba_with_alpha(tr_rgba_t c, double a) {
    c.a = a;
    return c;
}

static tr_rgba_t rgba_mix(tr_rgba_t a, tr_rgba_t b, double t) {
    if (t < 0.0) t = 0.0;
    if (t > 1.0) t = 1.0;
    tr_rgba_t out = {
        a.r + (b.r - a.r) * t,
        a.g + (b.g - a.g) * t,
        a.b + (b.b - a.b) * t,
        a.a + (b.a - a.a) * t,
    };
    return out;
}

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

static bool parse_hex_color(const char *s, tr_rgba_t *out) {
    if (!s || s[0] != '#') return false;
    size_t len = strlen(s);
    if (len == 4) {
        int r = hex_nibble(s[1]), g = hex_nibble(s[2]), b = hex_nibble(s[3]);
        if (r < 0 || g < 0 || b < 0) return false;
        *out = tr_panel_rgba_make((r * 17) / 255.0, (g * 17) / 255.0, (b * 17) / 255.0, 1.0);
        return true;
    }
    if (len == 7 || len == 9) {
        int v[8];
        for (size_t i = 0; i < len - 1; ++i) {
            v[i] = hex_nibble(s[1 + i]);
            if (v[i] < 0) return false;
        }
        double r = (v[0] * 16 + v[1]) / 255.0;
        double g = (v[2] * 16 + v[3]) / 255.0;
        double b = (v[4] * 16 + v[5]) / 255.0;
        double a = (len == 9) ? ((v[6] * 16 + v[7]) / 255.0) : 1.0;
        *out = tr_panel_rgba_make(r, g, b, a);
        return true;
    }
    return false;
}

static double srgb_linearize(double c) {
    return (c <= 0.04045) ? (c / 12.92) : pow((c + 0.055) / 1.055, 2.4);
}

static double relative_luminance(tr_rgba_t c) {
    return 0.2126 * srgb_linearize(c.r)
         + 0.7152 * srgb_linearize(c.g)
         + 0.0722 * srgb_linearize(c.b);
}

static double contrast_ratio(tr_rgba_t a, tr_rgba_t b) {
    double la = relative_luminance(a);
    double lb = relative_luminance(b);
    double hi = (la > lb) ? la : lb;
    double lo = (la > lb) ? lb : la;
    return (hi + 0.05) / (lo + 0.05);
}

tr_rgba_t tr_panel_pick_wcag_button_fg(tr_rgba_t button_bg) {
    tr_rgba_t light_fg = tr_panel_rgba_make(1.0, 1.0, 1.0, 1.0);
    tr_rgba_t dark_fg = tr_panel_rgba_make(15.0 / 255.0, 17.0 / 255.0, 22.0 / 255.0, 1.0);
    return (contrast_ratio(button_bg, light_fg) >= contrast_ratio(button_bg, dark_fg))
        ? light_fg
        : dark_fg;
}

static void format_theme_display_name(const char *raw, char *out, size_t cap) {
    if (!raw || !raw[0]) {
        out[0] = '\0';
        return;
    }
    size_t j = 0;
    bool cap_next = true;
    for (size_t i = 0; raw[i] && j + 1 < cap; ++i) {
        char ch = raw[i];
        if (ch == '-' || ch == '_' || ch == ' ') {
            out[j++] = ' ';
            cap_next = true;
        } else {
            out[j++] = cap_next ? (char)toupper((unsigned char)ch) : ch;
            cap_next = false;
        }
    }
    out[j] = '\0';
}

void tr_panel_build_palette(const tr_omarchy_theme_t *theme, tr_palette_t *p) {
    memset(p, 0, sizeof(*p));

    /* TailRemote refined dark fallback (#121316 bg, #1B1D22 surface, #F4F5F7 fg, #1D6CE0 accent, #22C55E emerald) */
    tr_rgba_t bg = tr_panel_rgba_make(0x12 / 255.0, 0x13 / 255.0, 0x16 / 255.0, 1.0);
    tr_rgba_t fg = tr_panel_rgba_make(0xF4 / 255.0, 0xF5 / 255.0, 0xF7 / 255.0, 1.0);
    tr_rgba_t accent = tr_panel_rgba_make(0x1D / 255.0, 0x6C / 255.0, 0xE0 / 255.0, 1.0);
    tr_rgba_t emerald = tr_panel_rgba_make(0x22 / 255.0, 0xC5 / 255.0, 0x5E / 255.0, 1.0);
    tr_rgba_t warning = tr_panel_rgba_make(0xF5 / 255.0, 0x9E / 255.0, 0x0B / 255.0, 1.0);
    tr_rgba_t destructive = tr_panel_rgba_make(0xEF / 255.0, 0x44 / 255.0, 0x44 / 255.0, 1.0);

    if (theme && theme->detected) {
        p->omarchy_detected = true;
        format_theme_display_name(theme->theme_name, p->theme_name, sizeof(p->theme_name));
        (void)parse_hex_color(theme->bg, &bg);
        (void)parse_hex_color(theme->fg, &fg);
        (void)parse_hex_color(theme->accent, &accent);
        tr_rgba_t c;
        if (theme->color2[0] && parse_hex_color(theme->color2, &c)) {
            if (contrast_ratio(c, bg) >= 2.8) emerald = c;
        }
        if (theme->color3[0] && parse_hex_color(theme->color3, &c)) {
            if (contrast_ratio(c, bg) >= 2.8) warning = c;
        }
        if (theme->color1[0] && parse_hex_color(theme->color1, &c)) {
            if (contrast_ratio(c, bg) >= 2.8) destructive = c;
        }
    }

    p->is_light = (relative_luminance(bg) > 0.42);
    p->bg = bg;
    p->fg = fg;
    /* Secondary and muted text colors */
    p->fg_secondary = tr_panel_rgba_with_alpha(fg, p->is_light ? 0.68 : 0.72);
    p->fg_muted = tr_panel_rgba_with_alpha(fg, p->is_light ? 0.50 : 0.54);

    /* Light and dark surface colors */
    if (p->is_light) {
        p->surface = rgba_mix(bg, tr_panel_rgba_make(1.0, 1.0, 1.0, 1.0), 0.72);
        p->surface_alt = rgba_mix(bg, fg, 0.032);
        p->seg_active = tr_panel_rgba_make(1.0, 1.0, 1.0, 1.0);
    } else {
        p->surface = rgba_mix(bg, fg, 0.055);
        p->surface_alt = rgba_mix(bg, fg, 0.028);
        p->seg_active = rgba_mix(bg, fg, 0.14);
    }
    p->seg_track = tr_panel_rgba_with_alpha(fg, p->is_light ? 0.06 : 0.07);
    p->hover = rgba_mix(bg, fg, 0.11);
    p->press = rgba_mix(bg, fg, 0.15);
    p->border = tr_panel_rgba_with_alpha(fg, p->is_light ? 0.12 : 0.10);
    p->border_strong = tr_panel_rgba_with_alpha(fg, p->is_light ? 0.22 : 0.20);
    p->divider = tr_panel_rgba_with_alpha(fg, p->is_light ? 0.10 : 0.08);

    p->accent = accent;
    p->accent_hover = rgba_mix(accent, p->is_light ? tr_panel_rgba_make(0, 0, 0, 1) : tr_panel_rgba_make(1, 1, 1, 1), 0.10);
    p->accent_press = rgba_mix(accent, tr_panel_rgba_make(0, 0, 0, 1), 0.14);
    p->accent_fg = tr_panel_pick_wcag_button_fg(accent);
    p->accent_bg = tr_panel_rgba_with_alpha(accent, p->is_light ? 0.12 : 0.16);
    p->accent_icon = (contrast_ratio(accent, p->surface) >= 3.0)
                         ? accent
                         : rgba_mix(accent, fg, 0.35);

    if (p->is_light) {
        p->btn_secondary = tr_panel_rgba_with_alpha(fg, 0.06);
        p->btn_secondary_hover = tr_panel_rgba_with_alpha(fg, 0.11);
        p->btn_secondary_press = tr_panel_rgba_with_alpha(fg, 0.15);
        p->btn_secondary_border = p->border;
        p->btn_secondary_fg = fg;
    } else if (!p->omarchy_detected) {
        p->btn_secondary = tr_panel_rgba_make(0x2B / 255.0, 0x2F / 255.0, 0x3A / 255.0, 1.0);
        p->btn_secondary_hover = tr_panel_rgba_make(0x36 / 255.0, 0x3B / 255.0, 0x48 / 255.0, 1.0);
        p->btn_secondary_press = tr_panel_rgba_make(0x23 / 255.0, 0x27 / 255.0, 0x30 / 255.0, 1.0);
        p->btn_secondary_border = tr_panel_rgba_make(0x43 / 255.0, 0x49 / 255.0, 0x58 / 255.0, 1.0);
        p->btn_secondary_fg = tr_panel_rgba_make(0xF0 / 255.0, 0xF2 / 255.0, 0xF7 / 255.0, 1.0);
    } else {
        p->btn_secondary = rgba_mix(p->surface, fg, 0.08);
        p->btn_secondary_hover = rgba_mix(p->surface, fg, 0.14);
        p->btn_secondary_press = rgba_mix(p->surface, fg, 0.05);
        p->btn_secondary_border = tr_panel_rgba_with_alpha(fg, 0.16);
        p->btn_secondary_fg = fg;
    }

    p->emerald = emerald;
    p->emerald_bg = tr_panel_rgba_with_alpha(emerald, p->is_light ? 0.13 : 0.15);
    p->emerald_border = tr_panel_rgba_with_alpha(emerald, p->is_light ? 0.26 : 0.28);
    p->emerald_fg = p->is_light ? rgba_mix(emerald, tr_panel_rgba_make(0, 0, 0, 1), 0.30) : emerald;

    p->warning = warning;
    p->warning_bg = tr_panel_rgba_with_alpha(warning, p->is_light ? 0.13 : 0.15);
    p->warning_border = tr_panel_rgba_with_alpha(warning, p->is_light ? 0.26 : 0.28);
    p->destructive = destructive;
    p->shadow = tr_panel_rgba_make(0.0, 0.0, 0.0, p->is_light ? 0.07 : 0.30);
}

static bool rect_contains(tr_rect_t r, double x, double y) {
    return x >= r.x && x <= (r.x + r.w) && y >= r.y && y <= (r.y + r.h);
}

int tr_panel_compute_shadow_pad(bool compositor_sized, bool server_decorations, bool is_omarchy_hypr) {
    if (compositor_sized || server_decorations || is_omarchy_hypr) return 0;
    return TR_SHADOW_PAD;
}

void tr_panel_preferred_size(const tr_panel_state_t *st, int *out_w, int *out_h) {
    int w = TR_PANEL_DEFAULT_W;
    if (st && st->share_tab == TR_TAB_PUBLIC) {
        int host_h = 62;
        int connect_h = 96 + (st->public_viewer_error[0] ? 20 : 0);
        int peers_h = 72;
        if (st->public_peer_count > 0) {
            int rows = st->public_peer_count;
            if (rows > 16) rows = 16;
            peers_h = rows * TR_PEER_ROW_H + 2 * TR_PEERS_PAD_Y;
        }
        int share_h = 225;
        int h = 80 + host_h + 16 + 24 + connect_h + 16 + 26 + peers_h + 18 + 24 + share_h + 14 + TR_FOOTER_H;
        if (h < TR_PANEL_MIN_H) h = TR_PANEL_MIN_H;
        if (h > TR_PANEL_MAX_H) h = TR_PANEL_MAX_H;
        if (out_w) *out_w = w;
        if (out_h) *out_h = h;
        return;
    }
    int share_h = TR_QR_SIZE + 2 * TR_CARD_PAD;
    if (st && st->share_tab == TR_TAB_DIRECT) {
        share_h = st->direct_enabled ? (67 + TR_CARD_PAD + TR_QR_SIZE + TR_CARD_PAD) : 72;
    } else if (st && tr_panel_tailscale_action(st) == TR_HIT_GET_TAILSCALE) {
        share_h = 72;
    }
    int peers_y = 80 + share_h + 18 + 24;
    int peers_h = 72;
    if (st && st->peer_count > 0) {
        size_t rows = st->peer_count;
        if (rows > 16) rows = 16;
        peers_h = (int)rows * TR_PEER_ROW_H + 2 * TR_PEERS_PAD_Y;
    }
    int h = peers_y + peers_h + 14 + TR_FOOTER_H;
    if (h < TR_PANEL_MIN_H) h = TR_PANEL_MIN_H;
    if (h > TR_PANEL_MAX_H) h = TR_PANEL_MAX_H;
    if (out_w) *out_w = w;
    if (out_h) *out_h = h;
}

void tr_panel_compute_layout(const tr_gfx_t *g, int w, int h, const tr_panel_state_t *st, tr_layout_t *l) {
    memset(l, 0, sizeof(*l));
    l->width = w;
    l->height = h;

    double content_w = w;
    double content_h = h;
    const double ox = 0, oy = 0;
    l->content_x = ox;
    l->content_y = oy;
    l->content_w = content_w;
    l->content_h = content_h;

    double m = (double)TR_OUTER_MARGIN;
    double cw = content_w - 2.0 * m;

    /* 1. Fixed Header (46px): Left status pill | Center segmented tabs | Right close button */
    l->header = (tr_rect_t){ ox, oy, content_w, (double)TR_HEADER_H };
    double seg_w = (content_w < 430.0) ? (content_w - 180.0) : 258.0;
    if (seg_w < 192.0) seg_w = 192.0;
    double seg_h = 26.0;
    double seg_x = ox + floor((content_w - seg_w) * 0.5);
    double seg_y = oy + 10.0;
    l->seg_track = (tr_rect_t){ seg_x, seg_y, seg_w, seg_h };
    double tab_w = (seg_w - 6.0) / 3.0;
    l->tab_tailscale = (tr_rect_t){ seg_x + 2.0, seg_y + 2.0, tab_w, seg_h - 4.0 };
    l->tab_direct = (tr_rect_t){ seg_x + 3.0 + tab_w, seg_y + 2.0, tab_w, seg_h - 4.0 };
    l->tab_public = (tr_rect_t){ seg_x + 4.0 + 2.0 * tab_w, seg_y + 2.0, tab_w, seg_h - 4.0 };

    if (st && st->server_decorations) {
        l->close_btn = (tr_rect_t){ 0.0, 0.0, 0.0, 0.0 };
    } else {
        l->close_btn = (tr_rect_t){ ox + content_w - m - 26.0, oy + 10.0, 26.0, 26.0 };
    }

    /* 2. Share Section */
    l->share_title_y = oy + 54.0;
    double share_y = oy + 80.0;
    double pad = (double)TR_CARD_PAD;
    double qr_sz = (double)TR_QR_SIZE;
    if (st && st->share_tab == TR_TAB_PUBLIC) {
        double cpad_x = 14.0;
        double cbtn_w = 68.0;
        double gap = 6.0;
        double vfield_w = (cw - 2.0 * cpad_x - cbtn_w - 2.0 * gap) * 0.5;
        if (vfield_w < 60.0) vfield_w = 60.0;

        l->public_host_title_y = oy + 54.0;
        l->public_host_card = (tr_rect_t){ ox + m, share_y, cw, 62.0 };
        double hrow_y = l->public_host_card.y + 14.0;
        l->public_host_id_box = (tr_rect_t){ ox + m + cpad_x, hrow_y, vfield_w, 34.0 };
        l->public_host_pw_box = (tr_rect_t){ ox + m + cpad_x + vfield_w + gap, hrow_y, vfield_w, 34.0 };
        l->public_copy_btn = (tr_rect_t){
            l->public_host_card.x + l->public_host_card.w - cpad_x - cbtn_w,
            hrow_y, cbtn_w, 34.0
        };

        l->share_title_y = l->public_host_card.y + l->public_host_card.h + 16.0;
        double cy_card = l->share_title_y + 24.0;
        bool has_verr = (st->public_viewer_error[0] != '\0');
        double connect_h = 96.0 + (has_verr ? 20.0 : 0.0);
        l->public_connect_card = (tr_rect_t){ ox + m, cy_card, cw, connect_h };
        double row_y = cy_card + 14.0;
        l->public_remote_id_box = (tr_rect_t){ ox + m + cpad_x, row_y, vfield_w, 34.0 };
        l->public_access_box = (tr_rect_t){ ox + m + cpad_x + vfield_w + gap, row_y, vfield_w, 34.0 };
        l->public_connect_btn = (tr_rect_t){
            l->public_connect_card.x + l->public_connect_card.w - cpad_x - cbtn_w,
            row_y, cbtn_w, 34.0
        };
        l->public_viewer_error_y = row_y + 40.0;
        double paste_y = row_y + 34.0 + 8.0 + (has_verr ? 20.0 : 0.0);
        l->public_paste_row_y = paste_y;
        l->public_paste_btn = (tr_rect_t){ l->public_connect_btn.x, paste_y, cbtn_w, 28.0 };

        l->peers_title_y = l->public_connect_card.y + l->public_connect_card.h + 16.0;
        l->public_refresh_btn = (tr_rect_t){ ox + m + cw - 68.0, l->peers_title_y - 1.0, 68.0, 22.0 };
        double peers_y = l->peers_title_y + 26.0;
        double peers_h = (st->public_peer_count > 0)
                             ? ((double)st->public_peer_count * (double)TR_PEER_ROW_H + 2.0 * (double)TR_PEERS_PAD_Y)
                             : 72.0;
        l->peers_card = (tr_rect_t){ ox + m, peers_y, cw, peers_h };

        l->public_server_title_y = l->peers_card.y + l->peers_card.h + 18.0;
        double pcard_y = l->public_server_title_y + 24.0;
        double pcard_h = 225.0;
        l->share_card = (tr_rect_t){ ox + m, pcard_y, cw, pcard_h };
        l->public_toggle = (tr_rect_t){
            l->share_card.x + l->share_card.w - pad - 38.0,
            l->share_card.y + 24.0,
            38.0, 22.0
        };
        double fy = l->share_card.y + 67.0 + 12.0;
        double fx = l->share_card.x + pad + 82.0 + 8.0;
        double fw = l->share_card.x + l->share_card.w - pad - fx;
        if (fw < 120.0) fw = 120.0;
        l->public_server_box = (tr_rect_t){ fx, fy, fw, 28.0 };
        l->public_key_box = (tr_rect_t){ fx, fy + 34.0, fw, 28.0 };
        double cy = fy + 70.0;
        l->public_insecure_hit = (tr_rect_t){ l->share_card.x + pad, cy, 210.0, 22.0 };
        l->public_insecure_box = (tr_rect_t){ l->share_card.x + pad, cy + 3.5, 15.0, 15.0 };
        double by = cy + 28.0;
        double sbtn_w = 148.0;
        l->public_save_btn = (tr_rect_t){
            l->share_card.x + floor((l->share_card.w - sbtn_w) * 0.5),
            by, sbtn_w, 32.0
        };
        l->public_server_copy_btn = (tr_rect_t){ l->public_save_btn.x - 76, by, 68, 32 };
        l->public_server_paste_btn = (tr_rect_t){ l->public_save_btn.x + sbtn_w + 8, by, 68, 32 };
        l->footer = (tr_rect_t){ ox, oy + content_h - (double)TR_FOOTER_H, content_w, (double)TR_FOOTER_H };
        goto layout_footer_controls;
    }
    double share_h = qr_sz + 2.0 * pad; /* 120px: exact 16px top/bottom/right around 88px QR */
    if (st && st->share_tab == TR_TAB_DIRECT) {
        /* Divider at y + 66.5 (bottom 67.0); QR zone below has exact 16px top/bottom/right around 88px QR */
        share_h = st->direct_enabled ? (67.0 + pad + qr_sz + pad) : 72.0;
    } else if (st && tr_panel_tailscale_action(st) == TR_HIT_GET_TAILSCALE) {
        share_h = 72.0;
    }
    l->share_card = (tr_rect_t){ ox + m, share_y, cw, share_h };

    /* Tailscale Share Card controls */
    l->qr_badge = (tr_rect_t){
        l->share_card.x + l->share_card.w - pad - qr_sz,
        l->share_card.y + pad,
        qr_sz, qr_sz
    };
    double ai_btn_w = (st && st->has_ai_cli) ? 122.0 : 158.0;
    tr_hit_kind_t ts_action = st ? tr_panel_tailscale_action(st) : TR_HIT_COPY_BTN;
    if (ts_action == TR_HIT_GET_TAILSCALE) {
        const tr_text_style_t f_hint = {
            "Inter, Sans", 12.0, TR_PANGO_WEIGHT_NORMAL, TR_PANGO_ALIGN_LEFT, TR_PANGO_ELLIPSIZE_END
        };
        double text_x = l->share_card.x + pad + 52.0;
        double text_w = (l->share_card.x + l->share_card.w - pad) - text_x;
        double prefix_w = 132.0, prefix_h = 15.0;
        double gap = 4.0;
        double link_w = 74.0, link_h = 15.0;
        if (g && g->image_surface_create && g->create) {
            cairo_surface_t *surf = g->image_surface_create(TR_CAIRO_FORMAT_ARGB32, 1, 1);
            if (surf) {
                cairo_t *cr = g->create(surf);
                if (cr) {
                    double prefix_sp_w = 0.0, prefix_sp_h = 0.0;
                    tr_panel_measure_text(g, cr, "Tailscale isn't installed.", &f_hint, text_w, &prefix_w, &prefix_h);
                    tr_panel_measure_text(g, cr, "Tailscale isn't installed. ", &f_hint, text_w, &prefix_sp_w, &prefix_sp_h);
                    gap = (prefix_sp_w > prefix_w + 1.0) ? (prefix_sp_w - prefix_w) : 4.0;
                    double link_max_w = text_w - prefix_w - gap;
                    if (link_max_w < 40.0) link_max_w = 40.0;
                    tr_panel_measure_text(g, cr, "Get Tailscale", &f_hint, link_max_w, &link_w, &link_h);
                    g->destroy(cr);
                }
                g->surface_destroy(surf);
            }
        }
        l->ts_link_prefix_w = prefix_w;
        l->ts_link_text_h = link_h;
        l->copy_btn = (tr_rect_t){
            text_x + prefix_w + gap,
            l->share_card.y + 37.0,
            link_w + 2.0,
            18.0
        };
    } else {
        l->copy_btn = (tr_rect_t){
            l->share_card.x + pad,
            l->share_card.y + 70.0,
            (ts_action == TR_HIT_AI_FIX) ? ai_btn_w : 122.0, 34.0
        };
    }

    /* Direct Network (LAN / VPN) Share Card controls */
    l->direct_toggle = (tr_rect_t){
        l->share_card.x + l->share_card.w - pad - 38.0,
        l->share_card.y + 24.0,
        38.0, 22.0
    };
    l->direct_port_pill = (tr_rect_t){
        l->share_card.x + pad + 52.0 + 114.0,
        l->share_card.y + 16.0,
        54.0, 20.0
    };
    l->direct_qr = (tr_rect_t){
        l->share_card.x + l->share_card.w - pad - qr_sz,
        l->share_card.y + 67.0 + pad,
        qr_sz, qr_sz
    };
    double addr_w = l->direct_qr.x - (l->share_card.x + pad) - 16.0;
    if (addr_w > 224.0) addr_w = 224.0;
    if (addr_w < 120.0) addr_w = 120.0;
    l->direct_addr = (tr_rect_t){
        l->share_card.x + pad,
        l->direct_qr.y + 8.0,
        addr_w, 30.0
    };
    bool dn_ready = st && st->direct_url[0] && !st->direct_error[0];
    l->direct_copy = (tr_rect_t){
        l->share_card.x + pad,
        l->direct_addr.y + l->direct_addr.h + 10.0,
        dn_ready ? 122.0 : ai_btn_w, 32.0
    };
    l->direct_rotate = (tr_rect_t){
        l->direct_copy.x + l->direct_copy.w + 8.0,
        l->direct_copy.y,
        34.0, 32.0
    };

    /* 3. Footer Bar (bottom 44px) */
    l->footer = (tr_rect_t){ ox, oy + content_h - (double)TR_FOOTER_H, content_w, (double)TR_FOOTER_H };

    /* 4. My Devices Section */
    l->peers_title_y = l->share_card.y + l->share_card.h + 18.0;
    double peers_y = l->peers_title_y + 24.0;
    double peers_h = st && st->peer_count
        ? (double)st->peer_count * TR_PEER_ROW_H + 2.0 * TR_PEERS_PAD_Y : 72.0;

    l->peers_card = (tr_rect_t){ ox + m, peers_y, cw, peers_h };

    /* 5. Footer controls: Left version or update pill | Right Launch at Login checkbox */
layout_footer_controls:
    l->body_viewport = (tr_rect_t){ ox, oy + TR_HEADER_H, content_w,
                                       l->footer.y - oy - TR_HEADER_H };
    bool has_update = (st && st->update_available && st->update_latest[0]);
    l->footer_version = (tr_rect_t){
        ox + (has_update ? m : (m - 6.0)),
        l->footer.y + ((double)TR_FOOTER_H - 24.0) * 0.5,
        88.0, 24.0
    };
    double login_w = 114.0;
    l->launch_login_hit = (tr_rect_t){
        ox + content_w - m - login_w,
        l->footer.y + ((double)TR_FOOTER_H - 24.0) * 0.5,
        login_w, 24.0
    };
    l->launch_login_box = (tr_rect_t){
        l->launch_login_hit.x,
        l->footer.y + ((double)TR_FOOTER_H - 15.0) * 0.5,
        15.0, 15.0
    };

    if (st && st->update_sheet_open) {
        double sw = content_w - 48.0;
        if (sw > 344.0) sw = 344.0;
        if (sw < 280.0) sw = 280.0;
        double sh = 244.0;
        if (sh > content_h - 64.0) sh = content_h - 64.0;
        double sx = floor(ox + (content_w - sw) * 0.5);
        double sy = floor(oy + (content_h - sh) * 0.5);
        l->update_sheet_card = (tr_rect_t){ sx, sy, sw, sh };

        double pad_s = 18.0;
        double btn_h = 32.0;
        double now_w = 122.0;
        double later_w = 84.0;
        double btn_y = sy + sh - pad_s - btn_h;
        l->update_sheet_now_btn = (tr_rect_t){ sx + sw - pad_s - now_w, btn_y, now_w, btn_h };
        l->update_sheet_later_btn = (tr_rect_t){ l->update_sheet_now_btn.x - 10.0 - later_w, btn_y, later_w, btn_h };
    }
    if (st && st->public_remove_open) {
        double sw = content_w - 48.0;
        if (sw > 344.0) sw = 344.0;
        if (sw < 280.0) sw = 280.0;
        double sh = 168.0;
        if (sh > content_h - 64.0) sh = content_h - 64.0;
        double sx = floor(ox + (content_w - sw) * 0.5);
        double sy = floor(oy + (content_h - sh) * 0.5);
        l->public_remove_card = (tr_rect_t){ sx, sy, sw, sh };

        double pad_s = 18.0;
        double btn_h = 32.0;
        double rem_w = 96.0;
        double can_w = 84.0;
        double btn_y = sy + sh - pad_s - btn_h;
        l->public_remove_confirm_btn = (tr_rect_t){ sx + sw - pad_s - rem_w, btn_y, rem_w, btn_h };
        l->public_remove_cancel_btn = (tr_rect_t){ l->public_remove_confirm_btn.x - 10.0 - can_w, btn_y, can_w, btn_h };
    }
}

tr_rect_t tr_panel_peer_row_rect(const tr_layout_t *l, size_t idx, double scroll_y) {
    tr_rect_t r = {
        l->peers_card.x + 1.0,
        l->peers_card.y + (double)TR_PEERS_PAD_Y + (double)idx * (double)TR_PEER_ROW_H - scroll_y,
        l->peers_card.w - 2.0,
        (double)TR_PEER_ROW_H
    };
    return r;
}

tr_rect_t tr_panel_peer_action_btn_rect(const tr_rect_t *row) {
    double bw = (double)TR_PEER_ACTION_W;
    double bh = (double)TR_PEER_ACTION_H;
    /* Right-align action button inside the peer row */
    tr_rect_t r = {
        row->x + row->w - ((double)TR_CARD_PAD - 1.0) - bw,
        row->y + (row->h - bh) * 0.5,
        bw, bh
    };
    return r;
}

tr_rect_t tr_panel_peer_name_hit_rect(const tr_rect_t *row, const tr_rect_t *btn) {
    double x = row->x + 60.0;
    double w = btn->x - x - 12.0;
    if (w < 40.0) w = 40.0;
    tr_rect_t r = { x, row->y + 8.0, w, 22.0 };
    return r;
}

tr_rect_t tr_panel_public_peer_remove_btn_rect(const tr_rect_t *row) {
    double sz = (double)TR_PEER_ACTION_H;
    tr_rect_t r = {
        row->x + row->w - ((double)TR_CARD_PAD - 1.0) - sz,
        row->y + (row->h - sz) * 0.5,
        sz, sz
    };
    return r;
}

tr_rect_t tr_panel_public_peer_connect_btn_rect(const tr_rect_t *row) {
    tr_rect_t rem = tr_panel_public_peer_remove_btn_rect(row);
    double bw = 74.0;
    double bh = (double)TR_PEER_ACTION_H;
    tr_rect_t r = {
        rem.x - 8.0 - bw,
        row->y + (row->h - bh) * 0.5,
        bw, bh
    };
    return r;
}

double tr_panel_max_content_scroll(const tr_layout_t *l) {
    tr_rect_t last = l->public_connect_card.h > 0 ? l->share_card : l->peers_card;
    double bottom = last.y + last.h + 14.0;
    double overflow = bottom - (l->body_viewport.y + l->body_viewport.h);
    return overflow > 0.0 ? overflow : 0.0;
}

bool tr_panel_scrollbar(const tr_layout_t *l, double scroll_y, tr_rect_t *track, tr_rect_t *thumb) {
    double max_sc = tr_panel_max_content_scroll(l);
    if (max_sc <= 0.0) return false;
    *track = (tr_rect_t){ l->body_viewport.x + l->body_viewport.w - 8.0,
                         l->body_viewport.y + 6.0, 3.5, l->body_viewport.h - 12.0 };
    double h = fmax(24.0, track->h * l->body_viewport.h / (l->body_viewport.h + max_sc));
    *thumb = (tr_rect_t){ track->x, track->y + (scroll_y / max_sc) * (track->h - h), track->w, h };
    return true;
}

tr_hit_t tr_panel_hit_test(const tr_layout_t *l, const tr_panel_state_t *st,
                           double scroll_y, double x, double y) {
    tr_hit_t h = { TR_HIT_NONE, -1 };

    if (x < 0.0 || y < 0.0 || x > (double)l->width || y > (double)l->height) {
        return h;
    }

    if (st->update_sheet_open) {
        if (rect_contains(l->update_sheet_now_btn, x, y)) {
            h.kind = TR_HIT_UPDATE_SHEET_NOW;
            return h;
        }
        if (rect_contains(l->update_sheet_later_btn, x, y)) {
            h.kind = TR_HIT_UPDATE_SHEET_LATER;
            return h;
        }
        if (rect_contains(l->update_sheet_card, x, y)) {
            h.kind = TR_HIT_UPDATE_SHEET_CARD;
            return h;
        }
        h.kind = TR_HIT_UPDATE_SHEET_BACKDROP;
        return h;
    }
    if (st->public_remove_open) {
        if (rect_contains(l->public_remove_confirm_btn, x, y)) {
            h.kind = TR_HIT_PUBLIC_REMOVE_CONFIRM;
            return h;
        }
        if (rect_contains(l->public_remove_cancel_btn, x, y)) {
            h.kind = TR_HIT_PUBLIC_REMOVE_CANCEL;
            return h;
        }
        if (rect_contains(l->public_remove_card, x, y)) {
            h.kind = TR_HIT_PUBLIC_REMOVE_CARD;
            return h;
        }
        h.kind = TR_HIT_PUBLIC_REMOVE_BACKDROP;
        return h;
    }

    if (!st->server_decorations && l->close_btn.w > 0.0 && rect_contains(l->close_btn, x, y)) {
        h.kind = TR_HIT_CLOSE_BTN;
        return h;
    }
    if (rect_contains(l->tab_tailscale, x, y)) {
        h.kind = TR_HIT_TAB_TAILSCALE;
        return h;
    }
    if (rect_contains(l->tab_direct, x, y)) {
        h.kind = TR_HIT_TAB_DIRECT;
        return h;
    }
    if (rect_contains(l->tab_public, x, y)) {
        h.kind = TR_HIT_TAB_PUBLIC;
        return h;
    }
    if (!st->server_decorations && rect_contains(l->header, x, y)) {
        h.kind = TR_HIT_HEADER_DRAG;
        return h;
    }

    if (rect_contains(l->footer_version, x, y)) {
        h.kind = (st->update_available && st->update_latest[0])
                     ? TR_HIT_FOOTER_UPDATE
                     : TR_HIT_FOOTER_VERSION;
        return h;
    }
    if (rect_contains(l->launch_login_hit, x, y)) {
        h.kind = TR_HIT_LAUNCH_LOGIN;
        return h;
    }

    if (!rect_contains(l->body_viewport, x, y) || y >= l->footer.y) return h;
    y += scroll_y;

    if (st->share_tab == TR_TAB_TAILSCALE) {
        if (rect_contains(l->copy_btn, x, y)) {
            h.kind = tr_panel_tailscale_action(st);
            return h;
        }
        if (st->qr_valid && rect_contains(l->qr_badge, x, y)) {
            h.kind = TR_HIT_QR_BADGE;
            return h;
        }
    } else if (st->share_tab == TR_TAB_DIRECT) {
        if (rect_contains(l->direct_toggle, x, y)) {
            h.kind = TR_HIT_DIRECT_TOGGLE;
            return h;
        }
        if (rect_contains(l->direct_port_pill, x, y)) {
            h.kind = TR_HIT_DIRECT_PORT;
            return h;
        }
        if (st->direct_enabled) {
            if (st->direct_addr_count > 1 && rect_contains(l->direct_addr, x, y)) {
                h.kind = TR_HIT_DIRECT_ADDR;
                return h;
            }
            if (rect_contains(l->direct_copy, x, y)) {
                bool dn_ready = (st->direct_url[0] != '\0' && st->direct_error[0] == '\0');
                h.kind = dn_ready ? TR_HIT_DIRECT_COPY : TR_HIT_AI_FIX;
                return h;
            }
            if (rect_contains(l->direct_rotate, x, y)) {
                h.kind = TR_HIT_DIRECT_ROTATE;
                return h;
            }
            if (st->direct_qr_valid && rect_contains(l->direct_qr, x, y)) {
                h.kind = TR_HIT_DIRECT_QR;
                return h;
            }
        }
    } else {
        if (rect_contains(l->public_host_pw_box, x, y)) {
            h.kind = TR_HIT_PUBLIC_HOST_PW;
            return h;
        }
        if (rect_contains(l->public_copy_btn, x, y)) {
            h.kind = (st->focus == TR_FOCUS_PUBLIC_HOST_PW) ? TR_HIT_PUBLIC_HOST_SAVE : TR_HIT_PUBLIC_COPY;
            return h;
        }
        if (rect_contains(l->public_remote_id_box, x, y)) {
            h.kind = TR_HIT_PUBLIC_REMOTE_ID;
            return h;
        }
        if (rect_contains(l->public_access_box, x, y)) {
            h.kind = TR_HIT_PUBLIC_ACCESS;
            return h;
        }
        if (rect_contains(l->public_connect_btn, x, y)) {
            h.kind = TR_HIT_PUBLIC_CONNECT;
            return h;
        }
        if (rect_contains(l->public_paste_btn, x, y)) {
            h.kind = TR_HIT_PUBLIC_PASTE;
            return h;
        }
        if (rect_contains(l->public_refresh_btn, x, y)) {
            h.kind = TR_HIT_PUBLIC_REFRESH;
            return h;
        }
        if (rect_contains(l->peers_card, x, y) &&
            y >= l->peers_card.y + (double)TR_PEERS_PAD_Y &&
            y <= l->peers_card.y + l->peers_card.h - (double)TR_PEERS_PAD_Y) {
            for (int i = 0; i < st->public_peer_count; ++i) {
                tr_rect_t row = tr_panel_peer_row_rect(l, (size_t)i, 0.0);
                if (rect_contains(row, x, y)) {
                    tr_rect_t rem = tr_panel_public_peer_remove_btn_rect(&row);
                    if (rect_contains(rem, x, y)) {
                        h.kind = TR_HIT_PUBLIC_PEER_REMOVE;
                        h.peer_index = i;
                        return h;
                    }
                    if (st->public_peers[i].online) {
                        tr_rect_t cbtn = tr_panel_public_peer_connect_btn_rect(&row);
                        if (rect_contains(cbtn, x, y)) {
                            h.kind = TR_HIT_PUBLIC_PEER_CONNECT;
                            h.peer_index = i;
                            return h;
                        }
                    }
                    h.kind = TR_HIT_PUBLIC_PEER;
                    h.peer_index = i;
                    return h;
                }
            }
        }
        if (rect_contains(l->public_toggle, x, y)) {
            h.kind = TR_HIT_PUBLIC_TOGGLE;
            return h;
        }
        if (rect_contains(l->public_server_box, x, y)) {
            h.kind = TR_HIT_PUBLIC_SERVER_URL;
            return h;
        }
        if (rect_contains(l->public_key_box, x, y)) {
            h.kind = TR_HIT_PUBLIC_SERVER_KEY;
            return h;
        }
        if (rect_contains(l->public_insecure_hit, x, y)) {
            h.kind = TR_HIT_PUBLIC_INSECURE_TLS;
            return h;
        }
        if (rect_contains(l->public_server_copy_btn, x, y)) {
            h.kind = TR_HIT_PUBLIC_SERVER_COPY;
            return h;
        }
        if (rect_contains(l->public_server_paste_btn, x, y)) {
            h.kind = TR_HIT_PUBLIC_SERVER_PASTE;
            return h;
        }
        if (rect_contains(l->public_save_btn, x, y)) {
            h.kind = TR_HIT_PUBLIC_SAVE;
            return h;
        }
        return h;
    }

    if (rect_contains(l->peers_card, x, y) &&
        y >= l->peers_card.y + (double)TR_PEERS_PAD_Y &&
        y <= l->peers_card.y + l->peers_card.h - (double)TR_PEERS_PAD_Y) {
        for (size_t i = 0; i < st->peer_count; ++i) {
            tr_rect_t row = tr_panel_peer_row_rect(l, i, 0.0);
            if (rect_contains(row, x, y)) {
                bool has_action = st->peers[i].online || st->peers[i].can_wake;
                tr_rect_t btn = tr_panel_peer_action_btn_rect(&row);
                tr_rect_t name_r = tr_panel_peer_name_hit_rect(&row, &btn);
                if (!has_action) {
                    size_t nlen = strlen(st->peers[i].hostname);
                    double est_w = (double)nlen * 8.5 + 8.0;
                    if (est_w < 24.0) est_w = 24.0;
                    if (est_w < name_r.w) name_r.w = est_w;
                }
                h.peer_index = (int)i;
                if (has_action && rect_contains(btn, x, y)) {
                    h.kind = TR_HIT_PEER_ACTION;
                } else if (st->peers[i].url[0] && rect_contains(name_r, x, y)) {
                    h.kind = TR_HIT_PEER_NAME;
                } else {
                    h.kind = TR_HIT_PEER_ROW;
                }
                return h;
            }
        }
    }
    return h;
}

static bool ascii_ieq(const char *a, const char *b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static bool starts_with_http(const char *s) {
    const char *p = "http://";
    const char *q = "https://";
    bool ok_http = true, ok_https = true;
    for (size_t i = 0; p[i]; ++i) {
        if (!s[i] || tolower((unsigned char)s[i]) != p[i]) { ok_http = false; break; }
    }
    if (ok_http) return true;
    for (size_t i = 0; q[i]; ++i) {
        if (!s[i] || tolower((unsigned char)s[i]) != q[i]) { ok_https = false; break; }
    }
    return ok_https;
}

static char *trim_ascii_ws(char *s) {
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' || s[len - 1] == '\n')) {
        s[--len] = '\0';
    }
    return s;
}

bool tr_panel_parse_server_info(const char *text, char url[256], char key[128]) {
    if (!text || strlen(text) >= 511) return false;
    char buf[512], *address = NULL, *secret = "", *save = NULL;
    strcpy(buf, text);
    for (char *s = strtok_r(buf, "\r\n", &save); s; s = strtok_r(NULL, "\r\n", &save)) {
        char *line = trim_ascii_ws(s);
        if (starts_with_http(line)) { address = line; continue; }
        char *sep = strpbrk(line, ":");
        char *wide = strstr(line, "：");
        if (wide && (!sep || wide < sep)) sep = wide;
        if (!sep) continue;
        char *value = trim_ascii_ws(sep + (sep == wide ? 3 : 1));
        *sep = '\0';
        char *label = trim_ascii_ws(line);
        if (ascii_ieq(label, "server") || ascii_ieq(label, "server url") || !strcmp(label, "服务器地址") || !strcmp(label, "服务器")) address = value;
        if (ascii_ieq(label, "server key") || ascii_ieq(label, "tr_server_key") || !strcmp(label, "服务器密钥") || !strcmp(label, "服务端密钥")) secret = value;
    }
    if (!address || !starts_with_http(address) || strlen(address) >= 256 || strlen(secret) >= 128 ||
        strpbrk(address, " \t@?#") || !address[strcspn(address, ":") + 3]) return false;
    strcpy(url, address);
    strcpy(key, secret);
    return true;
}

bool tr_panel_parse_public_info(const char *text,
                                char *out_id, size_t id_cap,
                                char *out_pw, size_t pw_cap,
                                char *out_url, size_t url_cap) {
    if (out_id && id_cap > 0) out_id[0] = '\0';
    if (out_pw && pw_cap > 0) out_pw[0] = '\0';
    if (out_url && url_cap > 0) out_url[0] = '\0';
    if (!text || !text[0]) return false;

    char found_id[16] = {0};
    char found_pw[128] = {0};
    char found_url[256] = {0};

    const char *cur = text;
    while (*cur) {
        const char *nl = cur;
        while (*nl && *nl != '\n' && *nl != '\r') nl++;
        size_t raw_len = (size_t)(nl - cur);
        char line_buf[512];
        if (raw_len >= sizeof(line_buf)) raw_len = sizeof(line_buf) - 1;
        memcpy(line_buf, cur, raw_len);
        line_buf[raw_len] = '\0';
        cur = nl;
        while (*cur == '\n' || *cur == '\r') cur++;

        char *line = trim_ascii_ws(line_buf);
        if (!line[0]) continue;

        if (starts_with_http(line)) {
            if (!found_url[0]) snprintf(found_url, sizeof(found_url), "%s", line);
            continue;
        }

        char *sep = strchr(line, ':');
        size_t sep_len = 1;
        char *full_colon = strstr(line, "\xEF\xBC\x9A");
        if (full_colon && (!sep || full_colon < sep)) {
            sep = full_colon;
            sep_len = 3;
        }
        if (sep) {
            *sep = '\0';
            char *key = trim_ascii_ws(line);
            char *val = trim_ascii_ws(sep + sep_len);
            if (ascii_ieq(key, "id") || ascii_ieq(key, "device id") ||
                strcmp(key, "\xE8\xAE\xBE\xE5\xA4\x87 id") == 0 ||
                strcmp(key, "\xE8\xAE\xBE\xE5\xA4\x87 ID") == 0 ||
                strcmp(key, "\xE8\xAE\xBE\xE5\xA4\x87ID") == 0) {
                char digits[16];
                size_t dn = 0;
                for (const char *p = val; *p; ++p) {
                    if (*p >= '0' && *p <= '9') {
                        if (dn + 1 < sizeof(digits)) digits[dn++] = *p;
                        else { dn = 99; break; }
                    }
                }
                if (dn >= 6 && dn <= 12) {
                    digits[dn] = '\0';
                    snprintf(found_id, sizeof(found_id), "%s", digits);
                }
                continue;
            }
            if (ascii_ieq(key, "password") || ascii_ieq(key, "pwd") || ascii_ieq(key, "pass") ||
                strcmp(key, "\xE5\xAF\x86\xE7\xA0\x81") == 0 ||
                strcmp(key, "\xE8\xAE\xBF\xE9\x97\xAE\xE5\xAF\x86\xE7\xA0\x81") == 0 ||
                strcmp(key, "\xE5\xBD\x93\xE5\x89\x8D\xE5\xAF\x86\xE7\xA0\x81") == 0) {
                if (strcmp(val, "-") != 0) {
                    snprintf(found_pw, sizeof(found_pw), "%s", val);
                }
                continue;
            }
            if (ascii_ieq(key, "server") || ascii_ieq(key, "server url") ||
                strcmp(key, "\xE6\x9C\x8D\xE5\x8A\xA1\xE5\x99\xA8") == 0 ||
                strcmp(key, "\xE6\x9C\x8D\xE5\x8A\xA1\xE5\x99\xA8\xE5\x9C\xB0\xE5\x9D\x80") == 0) {
                if (starts_with_http(val)) {
                    snprintf(found_url, sizeof(found_url), "%s", val);
                }
                continue;
            }
        }

        if (!found_id[0]) {
            char digits[16];
            size_t dn = 0;
            bool valid_chars = true;
            for (const char *p = line; *p; ++p) {
                if (*p >= '0' && *p <= '9') {
                    if (dn + 1 < sizeof(digits)) digits[dn++] = *p;
                    else { valid_chars = false; break; }
                } else if (*p != ' ' && *p != '\t' && *p != '-') {
                    valid_chars = false;
                    break;
                }
            }
            if (valid_chars && dn >= 6 && dn <= 12) {
                digits[dn] = '\0';
                snprintf(found_id, sizeof(found_id), "%s", digits);
            }
        }
    }

    if (!found_id[0]) return false;
    if (out_id && id_cap > 0) snprintf(out_id, id_cap, "%s", found_id);
    if (out_pw && pw_cap > 0) snprintf(out_pw, pw_cap, "%s", found_pw);
    if (out_url && url_cap > 0) snprintf(out_url, url_cap, "%s", found_url);
    return true;
}

tr_hit_kind_t tr_panel_tailscale_action(const tr_panel_state_t *st) {
    if (strcmp(st->network_error, "tailscale CLI not found") == 0) return TR_HIT_GET_TAILSCALE;
    if (st->url[0] && !st->network_error[0]) return TR_HIT_COPY_BTN;
    return TR_HIT_AI_FIX;
}

bool tr_panel_focus_target(const tr_layout_t *l, const tr_panel_state_t *st, int index,
                           tr_hit_t *hit, tr_rect_t *rect, bool *body) {
#define TARGET(kind_, rect_, body_, peer_) do { \
    if (index-- == 0) { *hit = (tr_hit_t){ kind_, peer_ }; \
        *rect = (rect_); *body = (body_); return true; } \
} while (0)
    if (st->update_sheet_open) {
        TARGET(TR_HIT_UPDATE_SHEET_NOW, l->update_sheet_now_btn, false, -1);
        TARGET(TR_HIT_UPDATE_SHEET_LATER, l->update_sheet_later_btn, false, -1);
        return false;
    }
    TARGET(TR_HIT_TAB_TAILSCALE, l->tab_tailscale, false, -1);
    TARGET(TR_HIT_TAB_DIRECT, l->tab_direct, false, -1);
    TARGET(TR_HIT_TAB_PUBLIC, l->tab_public, false, -1);
    if (st->share_tab == TR_TAB_PUBLIC) {
        TARGET(TR_HIT_PUBLIC_HOST_PW, l->public_host_pw_box, true, -1);
        TARGET(TR_HIT_PUBLIC_COPY, l->public_copy_btn, true, -1);
        TARGET(TR_HIT_PUBLIC_REMOTE_ID, l->public_remote_id_box, true, -1);
        TARGET(TR_HIT_PUBLIC_ACCESS, l->public_access_box, true, -1);
        TARGET(TR_HIT_PUBLIC_CONNECT, l->public_connect_btn, true, -1);
        TARGET(TR_HIT_PUBLIC_PASTE, l->public_paste_btn, true, -1);
        TARGET(TR_HIT_PUBLIC_REFRESH, l->public_refresh_btn, true, -1);
        for (int i = 0; i < st->public_peer_count; ++i) {
            tr_rect_t row = tr_panel_peer_row_rect(l, (size_t)i, 0);
            if (st->public_peers[i].online)
                TARGET(TR_HIT_PUBLIC_PEER_CONNECT, tr_panel_public_peer_connect_btn_rect(&row), true, i);
            TARGET(TR_HIT_PUBLIC_PEER_REMOVE, tr_panel_public_peer_remove_btn_rect(&row), true, i);
        }
        TARGET(TR_HIT_PUBLIC_TOGGLE, l->public_toggle, true, -1);
        TARGET(TR_HIT_PUBLIC_SERVER_URL, l->public_server_box, true, -1);
        TARGET(TR_HIT_PUBLIC_SERVER_KEY, l->public_key_box, true, -1);
        TARGET(TR_HIT_PUBLIC_INSECURE_TLS, l->public_insecure_hit, true, -1);
        TARGET(TR_HIT_PUBLIC_SERVER_COPY, l->public_server_copy_btn, true, -1);
        TARGET(TR_HIT_PUBLIC_SAVE, l->public_save_btn, true, -1);
        TARGET(TR_HIT_PUBLIC_SERVER_PASTE, l->public_server_paste_btn, true, -1);
        goto footer_targets;
    }
    if (st->share_tab == TR_TAB_TAILSCALE) {
        TARGET(tr_panel_tailscale_action(st), l->copy_btn, true, -1);
        if (st->qr_valid) TARGET(TR_HIT_QR_BADGE, l->qr_badge, true, -1);
    } else {
        TARGET(TR_HIT_DIRECT_TOGGLE, l->direct_toggle, true, -1);
        TARGET(TR_HIT_DIRECT_PORT, l->direct_port_pill, true, -1);
        if (st->direct_enabled) {
            if (st->direct_addr_count > 1) TARGET(TR_HIT_DIRECT_ADDR, l->direct_addr, true, -1);
            bool ready = st->direct_url[0] && !st->direct_error[0];
            TARGET(ready ? TR_HIT_DIRECT_COPY : TR_HIT_AI_FIX, l->direct_copy, true, -1);
            TARGET(TR_HIT_DIRECT_ROTATE, l->direct_rotate, true, -1);
            if (st->direct_qr_valid) TARGET(TR_HIT_DIRECT_QR, l->direct_qr, true, -1);
        }
    }
    for (size_t i = 0; i < st->peer_count; ++i) {
        tr_rect_t row = tr_panel_peer_row_rect(l, i, 0.0);
        tr_rect_t btn = tr_panel_peer_action_btn_rect(&row);
        if (st->peers[i].url[0])
            TARGET(TR_HIT_PEER_NAME, tr_panel_peer_name_hit_rect(&row, &btn), true, (int)i);
        if (st->peers[i].online || st->peers[i].can_wake)
            TARGET(TR_HIT_PEER_ACTION, btn, true, (int)i);
    }
footer_targets:
    TARGET(st->update_available && st->update_latest[0] ? TR_HIT_FOOTER_UPDATE : TR_HIT_FOOTER_VERSION,
           l->footer_version, false, -1);
    TARGET(TR_HIT_LAUNCH_LOGIN, l->launch_login_hit, false, -1);
    if (l->close_btn.w > 0.0) TARGET(TR_HIT_CLOSE_BTN, l->close_btn, false, -1);
#undef TARGET
    return false;
}
