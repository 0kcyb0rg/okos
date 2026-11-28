/* export_sprites <dir>: writes the built-in mascots and icons as .spr files (the defaults the Pixel app edits) */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include "ui.h"
int main(int argc, char **argv) {
    static uint32_t buf[640 * 480];
    ui_init(buf, 640, 480);
    if (argc < 2 || ui_export_sprites(argv[1]) < 0) { fprintf(stderr, "usage: export_sprites <dir>\n"); return 1; }
    return 0;
}
