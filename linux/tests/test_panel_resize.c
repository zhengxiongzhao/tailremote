#include "panel/tr_panel_view.h"

#undef NDEBUG
#include <assert.h>

int main(void) {
    tr_panel_state_t st = { .share_tab = TR_TAB_PUBLIC, .public_device_id = "123456789" };
    tr_layout_t l;
    tr_panel_compute_layout(TR_PANEL_MIN_W, TR_PANEL_MIN_H, &st, &l);
    double scroll = tr_panel_max_scroll(&l, 0);
    assert(scroll > 0);
    double x = l.public_save_btn.x + 10;
    double y = l.public_save_btn.y + 10 - scroll;
    assert(y < l.footer.y);
    assert(tr_panel_hit_test(&l, &st, scroll, x, y).kind == TR_HIT_PUBLIC_SAVE);
    assert(tr_panel_hit_test(&l, &st, scroll, l.launch_login_hit.x + 8,
                             l.launch_login_hit.y + 8).kind == TR_HIT_LAUNCH_LOGIN);
    double narrow = l.public_remote_id_box.w;
    tr_panel_compute_layout(820, 900, &st, &l);
    assert(tr_panel_max_scroll(&l, 0) == 0);
    assert(l.public_remote_id_box.w == narrow + 820 - TR_PANEL_MIN_W);
    assert(l.footer.y + l.footer.h == 900);
    return 0;
}
