#pragma once
#include <X11/Xlib.h>
#include <stddef.h>

/* Bar and border colors taken from the wallpaper (wallpaper_colors = 1). */

typedef struct {
    unsigned long bg, fg, acc, dim, ws_act, ws_emp, sep, border_normal;
    unsigned long ico[5];
} WallPalette;

/* Pure: 0xRRGGBB samples in, palette out. */
void wallcolor_palette(const unsigned long *px, size_t n, WallPalette *out);

/* Overwrite the color globals from the root wallpaper and publish them
 * in _DANIWM_PALETTE for dani-run. 1 = applied. */
int wallcolor_apply(void);

/* 1 if the key is a color key that wallpaper_keep accepts. */
int wallcolor_key_ok(const char *key);

/* 1 if the atom is the root wallpaper property (_XROOTPMAP_ID). */
int wallcolor_is_atom(Atom a);
