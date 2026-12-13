/*
 * ne_splash.c - LEGO EV3 1.10NE Early Boot Splash Screen
 * Displays "A new era for EV3" + "Firmware 1.10NE" directly on /dev/fb0.
 */
#include <stdio.h>
#include <string.h>
#include "ne_fb.h"
#include "../c_ui/source/mindstorms.xbm"

int main(int argc, char **argv)
{
    NeFb fb;
    int do_init = 1;
    const char *status_msg = "Starting...";
    int progress = 35;
    int i;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--no-init") == 0) {
            do_init = 0;
        } else if (strcmp(argv[i], "--stage2") == 0) {
            do_init = 0;
            status_msg = "Loading system...";
            progress = 72;
        } else if (strcmp(argv[i], "--ready") == 0) {
            do_init = 0;
            status_msg = "Ready!";
            progress = 100;
        }
    }

    if (ne_fb_open(&fb, do_init) < 0) {
        return 1;
    }

    ne_fb_clear(&fb);

    /* Sleek outer frame accent */
    ne_fb_rect(&fb, 2, 2, NE_LCD_W - 4, NE_LCD_H - 4, 1);
    ne_fb_fill_rect(&fb, 2, 2, NE_LCD_W - 4, 13, 1);
    ne_fb_text_centered(&fb, 5, "EV3 CUSTOM FIRMWARE 1.10NE", 0, 1);

    /* Main crisp banner: "A new era for EV3" (160x15) */
    ne_fb_draw_xbm(&fb, 9, 36, mindstorms_width, mindstorms_height,
                   (const uint8_t *)mindstorms_bits, 1);

    /* Accent divider */
    ne_fb_fill_rect(&fb, 24, 58, NE_LCD_W - 48, 2, 1);

    /* Status text */
    ne_fb_text_centered(&fb, 74, status_msg, 1, 1);

    /* Clean progress bar */
    ne_fb_rect(&fb, 24, 92, 130, 10, 1);
    if (progress > 0) {
        int fill_w = (126 * progress) / 100;
        if (fill_w > 126) fill_w = 126;
        ne_fb_fill_rect(&fb, 26, 94, fill_w, 6, 1);
    }

    /* Footer */
    ne_fb_text_centered(&fb, 112, "romdev1/ev3-1.10NE", 1, 1);

    ne_fb_flush(&fb);
    ne_fb_close(&fb);
    return 0;
}
