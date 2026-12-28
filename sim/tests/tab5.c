/* Exercise the same HID decoder and coordinate transforms as the P4 build. */
#include <assert.h>
#include "tab5.h"

int main(void)
{
    assert(tab5_hid_key(0, 0) == K_NONE);
    assert(tab5_hid_key(0, 4) == 'a');
    assert(tab5_hid_key(0x20, 4) == 'A');
    assert(tab5_hid_key(2, 56) == '?');
    assert(tab5_hid_key(1, 20) == CHORD('q'));
    assert(tab5_hid_key(0x12, 9) == CHORD('F'));
    assert(tab5_hid_key(1, 44) == CHORD(' '));
    assert(tab5_hid_key(0, 40) == K_ENTER);
    assert(tab5_hid_key(1, 40) == K_OK);
    assert(tab5_hid_key(0, 41) == K_ESC);
    assert(tab5_hid_key(0, 82) == K_UP);
    assert(tab5_hid_key(0, 79) == K_RIGHT);

    assert(LCD_W == 1280 && LCD_H == 720);
    for (int flip = 0; flip < 2; ++flip) {
        for (int y = 0; y < LCD_H; ++y) {
            for (int x = 0; x < LCD_W; ++x) {
                int offset = tab5_pixel(x, y, flip);
                assert(offset >= 0 && offset < PANEL_W * PANEL_H);
                int u = offset % PANEL_W, v = offset / PANEL_W;
                assert(tab5_landscape(&u, &v, flip));
                assert(u == x && v == y);
            }
        }
        int a = -1, b = 0, c = PANEL_H;
        assert(!tab5_landscape(&a, &b, flip));
        assert(!tab5_landscape(&b, &c, flip));
    }
}
