#pragma once
#include <stddef.h>
#include <X11/Xlib.h>

void bar_style(void);
/* bar visual: ARGB when bar_alpha < 100 at startup (bar.c) */
extern Visual *bar_vis;
extern Colormap bar_cmap;
extern int bar_depth, bar_argb;
void bar_visual_init(void);
unsigned long bar_bg_pixel(void);
void drawbar(void);
/* workspace names: label + variable-width cells (bar.c) */
const char *ws_name(int i);
void ws_label(int i, char *out, size_t n);
int ws_cell_w(int i);
int ws_block_w(void);
int ws_hit(int x); /* bar-relative x -> ws index, -1 = outside ws block */
/* ms to the next ws indicator slide frame, -1 = idle */
long bar_slide_next_ms(void);
