#include "panel/tr_panel_view.h"

#undef NDEBUG
#include <assert.h>
#include <string.h>

int main(void) {
    tr_panel_state_t st = {
        .share_tab = TR_TAB_PUBLIC,
        .public_device_id = "123456789",
        .public_peer_count = 2,
        .public_peers = {
            { "222333444", "Studio", true, true },
            { "555666777", "Laptop", false, false },
        },
    };
    tr_layout_t l;
    tr_panel_compute_layout(NULL, TR_PANEL_MIN_W, TR_PANEL_MIN_H, &st, &l);
    assert(l.public_host_card.y + l.public_host_card.h < l.public_connect_card.y);
    assert(l.public_connect_card.y + l.public_connect_card.h < l.peers_card.y);
    assert(l.peers_card.y + l.peers_card.h < l.share_card.y);
    assert(l.public_host_id_box.y == l.public_host_pw_box.y);
    assert(l.public_host_id_box.x == l.public_remote_id_box.x);
    assert(l.public_host_id_box.w == l.public_remote_id_box.w);
    assert(l.public_host_pw_box.x == l.public_access_box.x);
    assert(l.public_host_pw_box.w == l.public_access_box.w);
    assert(l.public_host_id_box.h == l.public_connect_btn.h);
    assert(l.public_host_pw_box.h == l.public_connect_btn.h);
    assert(l.public_copy_btn.h == l.public_connect_btn.h);
    assert(l.public_copy_btn.x == l.public_connect_btn.x);
    assert(l.public_copy_btn.w == l.public_connect_btn.w);
    assert(l.public_remote_id_box.y == l.public_access_box.y);
    assert(l.public_remote_id_box.w == l.public_access_box.w);
    assert(l.public_remote_id_box.h == l.public_connect_btn.h);
    assert(l.public_access_box.h == l.public_connect_btn.h);
    assert(l.public_paste_btn.w == l.public_connect_btn.w);
    assert(l.public_paste_btn.x == l.public_connect_btn.x);
    assert(l.public_paste_btn.y > l.public_connect_btn.y);
    assert(tr_panel_hit_test(&l, &st, 0, l.public_paste_btn.x + 8,
                             l.public_paste_btn.y + 8).kind == TR_HIT_PUBLIC_PASTE);
    char pid[16], ppw[128], purl[256];
    assert(tr_panel_parse_public_info("https://example.org\nID: 477517348\nPassword: DEMO123456",
                                      pid, sizeof(pid), ppw, sizeof(ppw), purl, sizeof(purl)));
    assert(strcmp(pid, "477517348") == 0 && strcmp(ppw, "DEMO123456") == 0 &&
           strcmp(purl, "https://example.org") == 0);
    assert(tr_panel_parse_public_info("Server: https://example.org\nDevice ID: 477517348\nPassword: -",
                                      pid, sizeof(pid), ppw, sizeof(ppw), purl, sizeof(purl)));
    assert(strcmp(pid, "477517348") == 0 && ppw[0] == '\0' &&
           strcmp(purl, "https://example.org") == 0);
    assert(!tr_panel_parse_public_info("not-an-id", pid, sizeof(pid), ppw, sizeof(ppw), purl, sizeof(purl)));
    assert(tr_panel_hit_test(&l, &st, 0, l.public_host_pw_box.x + 8,
                             l.public_host_pw_box.y + 8).kind == TR_HIT_PUBLIC_HOST_PW);
    assert(tr_panel_hit_test(&l, &st, 0, l.public_copy_btn.x + 8,
                             l.public_copy_btn.y + 8).kind == TR_HIT_PUBLIC_COPY);
    st.focus = TR_FOCUS_PUBLIC_HOST_PW;
    assert(tr_panel_hit_test(&l, &st, 0, l.public_copy_btn.x + 8,
                             l.public_copy_btn.y + 8).kind == TR_HIT_PUBLIC_HOST_SAVE);
    st.focus = TR_FOCUS_NONE;
    assert(l.public_access_box.x + l.public_access_box.w < l.public_connect_btn.x);
    assert(tr_panel_hit_test(&l, &st, 0, l.public_refresh_btn.x + 8,
                             l.public_refresh_btn.y + 8).kind == TR_HIT_PUBLIC_REFRESH);
    tr_rect_t row0 = tr_panel_peer_row_rect(&l, 0, 0);
    tr_rect_t con0 = tr_panel_public_peer_connect_btn_rect(&row0);
    tr_rect_t rem0 = tr_panel_public_peer_remove_btn_rect(&row0);
    tr_hit_t h_con = tr_panel_hit_test(&l, &st, 0, con0.x + 8, con0.y + 8);
    assert(h_con.kind == TR_HIT_PUBLIC_PEER_CONNECT && h_con.peer_index == 0);
    tr_hit_t h_rem = tr_panel_hit_test(&l, &st, 0, rem0.x + 8, rem0.y + 8);
    assert(h_rem.kind == TR_HIT_PUBLIC_PEER_REMOVE && h_rem.peer_index == 0);
    tr_hit_t h_row = tr_panel_hit_test(&l, &st, 0, row0.x + 70, row0.y + 12);
    assert(h_row.kind == TR_HIT_PUBLIC_PEER && h_row.peer_index == 0);

    tr_hit_t hit;
    tr_rect_t rect;
    bool body;
    int connects = 0, removes = 0;
    for (int i = 0; tr_panel_focus_target(&l, &st, i, &hit, &rect, &body); ++i) {
        if (hit.kind == TR_HIT_PUBLIC_PEER_CONNECT) ++connects;
        if (hit.kind == TR_HIT_PUBLIC_PEER_REMOVE) ++removes;
        assert(hit.kind != TR_HIT_DIRECT_TOGGLE);
    }
    assert(connects == 1 && removes == 2);
    double scroll = tr_panel_max_content_scroll(&l);
    assert(scroll > 0);
    char key[128];
    assert(tr_panel_parse_server_info("Server: https://example.org:8443\r\nServer Key: demo:abc=+\r\nPassword: ignore", purl, key));
    assert(!strcmp(purl, "https://example.org:8443") && !strcmp(key, "demo:abc=+"));
    assert(!tr_panel_parse_server_info("Password: invalid", purl, key) && !strcmp(key, "demo:abc=+"));
    assert(tr_panel_parse_server_info("https://example.org", purl, key) && !key[0]);
    assert(tr_panel_hit_test(&l, &st, scroll, l.public_server_copy_btn.x + 8,
                             l.public_server_copy_btn.y + 8 - scroll).kind == TR_HIT_PUBLIC_SERVER_COPY);
    assert(tr_panel_hit_test(&l, &st, scroll, l.public_server_paste_btn.x + 8,
                             l.public_server_paste_btn.y + 8 - scroll).kind == TR_HIT_PUBLIC_SERVER_PASTE);
    double x = l.public_save_btn.x + 10;
    double y = l.public_save_btn.y + 10 - scroll;
    assert(y < l.footer.y);
    assert(tr_panel_hit_test(&l, &st, scroll, x, y).kind == TR_HIT_PUBLIC_SAVE);
    assert(tr_panel_hit_test(&l, &st, scroll, l.launch_login_hit.x + 8,
                             l.launch_login_hit.y + 8).kind == TR_HIT_LAUNCH_LOGIN);
    double narrow = l.public_remote_id_box.w;
    tr_panel_compute_layout(NULL, 820, 900, &st, &l);
    assert(tr_panel_max_content_scroll(&l) == 0);
    assert(l.public_remote_id_box.w == narrow + (820 - TR_PANEL_MIN_W) / 2.0);
    assert(l.public_access_box.w == l.public_remote_id_box.w);
    assert(l.public_host_id_box.w == l.public_remote_id_box.w);
    assert(l.public_host_pw_box.w == l.public_access_box.w);
    assert(l.footer.y + l.footer.h == 900);

    st.public_remove_open = true;
    tr_panel_compute_layout(NULL, TR_PANEL_DEFAULT_W, TR_PANEL_DEFAULT_H, &st, &l);
    assert(tr_panel_hit_test(&l, &st, 0, l.public_remove_confirm_btn.x + 8,
                             l.public_remove_confirm_btn.y + 8).kind == TR_HIT_PUBLIC_REMOVE_CONFIRM);
    assert(tr_panel_hit_test(&l, &st, 0, l.public_remove_cancel_btn.x + 8,
                             l.public_remove_cancel_btn.y + 8).kind == TR_HIT_PUBLIC_REMOVE_CANCEL);
    return 0;
}
