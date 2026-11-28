/* render_boot: draws the GRUB background with the real UI code.
   usage: render_boot <w> <h> <theme index> <out dir>  -> background.ppm, select_c.ppm, colors.txt */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include "ui.h"
static void save(uint32_t *b, int w, int h, const char *fn) {
    FILE *f = fopen(fn, "wb"); fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int i = 0; i < w * h; i++) { unsigned char p[3] = { b[i] >> 16, b[i] >> 8, b[i] }; fwrite(p, 1, 3, f); }
    fclose(f);
}
int main(int argc, char **argv) {
    int W = atoi(argv[1]), H = atoi(argv[2]); const char *out = argv[4];
    UI_VS = H >= 700 ? 3 : 2; UI_TS = UI_VS == 3 ? 4 : 3;
    uint32_t *b = malloc((size_t)W * H * 4);
    ui_mascot_style = 1;
    ui_init(b, W, H);
    ui_sprites_reload();   /* the pixel art from assets/sprites (ATV_SPRITES), so edits reach the boot menu too */
    ui_set_theme(atoi(argv[3]));
    ui_bg(0.2);
    ui_header("okOS", "boot", 0.2, MOOD_SLEEP);
    int x = 4, y = 38, w = UW - 8, h = UH - 38 - 30;
    ui_win(x, y, w, h);
    ui_mascot(UW - 100, y + (h - 80) / 2, 3, MOOD_SLEEP, 0.2);
    ui_text(UW - 106, y + (h - 80) / 2 + 86, "waking up...", 1);
    ui_footer("ENTER:Start  UP/DOWN:Choose");
    char p[512];
    snprintf(p, sizeof p, "%s/background.ppm", out); save(b, W, H, p);
    uint32_t hl[4] = { ui_color("hilite"), ui_color("hilite"), ui_color("hilite"), ui_color("hilite") };
    snprintf(p, sizeof p, "%s/select_c.ppm", out); save(hl, 2, 2, p);
    snprintf(p, sizeof p, "%s/colors.txt", out);
    FILE *f = fopen(p, "w");
    /* boot menu box in real pixels, then colours */
    fprintf(f, "VS=%d\nMENU_X=%d\nMENU_Y=%d\nMENU_W=%d\nMENU_H=%d\n", UI_VS, (x + 10) * UI_VS, (y + 8) * UI_VS, (w - 130) * UI_VS, (h - 16) * UI_VS);
    fprintf(f, "TEXT=#%06x\nHITEXT=#%06x\nDIM=#%06x\nACCENT=#%06x\n", ui_color("text") & 0xffffff, ui_color("hitext") & 0xffffff, ui_color("dim") & 0xffffff, ui_color("accent") & 0xffffff);
    fclose(f);
    return 0;
}
