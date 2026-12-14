#include "bar.h"
#include "overview.h"

#include <X11/Xatom.h>
#include <X11/Xft/Xft.h>
#include <X11/Xutil.h>

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "client.h"
#include "ewmh.h"
#include "state.h"
#include "sysmon.h"
#include "tray.h"

/* Nerd Font icons (UTF-8 via \U escapes so the source stays ASCII).
 * Verified against JetBrainsMono Nerd Font with fontTools (all present).
 * Missing font on the target machine -> pick_icon() falls back to ASCII. */
#define ICO_CPU  "\U000F06E0"
#define ICO_MEM  "\U000F035B"
#define ICO_BAT  "\U000F0079"
#define ICO_VOL  "\U000F057E"
#define ICO_VOL_LOW "\U000F057F"
#define ICO_VOL_MID "\U000F0580"
#define ICO_VOL_HIGH ICO_VOL
#define ICO_MUTE "\U000F0581"
#define ICO_BAT_EMPTY "\U000F007A"
#define ICO_BAT_LOW   "\U000F007B"
#define ICO_BAT_MID   "\U000F007C"
#define ICO_BAT_FULL  "\U000F0079"
#define ICO_BAT_CHG   "\U000F0085"
#define ICO_TILE "\U000F0640"
#define ICO_MON  "\U000F0359"
#define ICO_CLK  "\U0000F017"
#define SEP_DOT  "\u00B7"
#define ELLIPSIS "\u2026"

/* Nerd glyphs draw optically smaller than text at the same point size
 * (lots of bearing space), so icon fallbacks open ~20% larger to sit
 * level with the values next to them. Measurement and draw share
 * bar_runs(), so the bigger extents stay exactly aligned. */
#define ICON_FONT_SCALE 1
/* Mix two 0xRRGGBB colors: pct = share of b (0..100). */
static unsigned long mix(unsigned long a, unsigned long b, unsigned pct) {
    unsigned long rgb = 0;
    for (int bit = 0; bit <= 16; bit += 8)
        rgb |= ((((a >> bit) & 255) * (100 - pct) + ((b >> bit) & 255) * pct) / 100) << bit;
    return rgb;
}
Visual *bar_vis;
Colormap bar_cmap;
int bar_depth, bar_argb;
static int bar_has32; /* server has a 32-bit TrueColor visual */
/* Pick the bar visual once, before the bar window exists:
 * 32-bit ARGB when bar_alpha < 100 and the server has one. */
void bar_visual_init(void) {
    XVisualInfo vi;
    bar_vis = DefaultVisual(dpy, screen);
    bar_cmap = DefaultColormap(dpy, screen);
    bar_depth = DefaultDepth(dpy, screen);
    bar_argb = 0;
    bar_has32 = XMatchVisualInfo(dpy, screen, 32, TrueColor, &vi);
    if (BAR_ALPHA >= 100 || !bar_has32) return;
    bar_vis = vi.visual;
    bar_depth = 32;
    bar_cmap = XCreateColormap(dpy, root, vi.visual, AllocNone);
    bar_argb = 1;
}
/* GC pixel for 0xRRGGBB: fully opaque on the ARGB bar. */
static unsigned long bpx(unsigned long rgb) {
    return bar_argb ? (rgb & 0xffffff) | 0xff000000UL : rgb;
}
/* Bar background pixel: premultiplied by bar_alpha on the ARGB bar. */
unsigned long bar_bg_pixel(void) {
    if (!bar_argb) return BAR_BG;
    unsigned long a = (unsigned long)BAR_ALPHA * 255 / 100, p = a << 24;
    for (int bit = 0; bit <= 16; bit += 8)
        p |= (((BAR_BG >> bit) & 255) * a / 255) << bit;
    return p;
}
/* Rounded shapes: antialiased circle masks, one per radius, built once per
 * bar_style(). A triangle fan on every draw costs 3-8 ms on the server. */
#define BAR_NMASKS 4
static struct { int r; Pixmap pix; Picture pic; } bmasks[BAR_NMASKS];
static Picture barpic = None; /* barpm as a Render picture */
static const double quarter[17] = {1,0.99518473,0.98078528,0.95694034,0.92387953,
    0.88192126,0.83146961,0.77301045,0.70710678,0.63439328,0.55557023,0.47139674,
    0.38268343,0.29028468,0.19509032,0.09801714,0};
static Picture bar_mask(int r) {
    int k = 0;
    while (k < BAR_NMASKS && bmasks[k].r && bmasks[k].r != r) k++;
    if (k == BAR_NMASKS) return None;
    if (bmasks[k].r) return bmasks[k].pic;
    XRenderPictFormat *a8 = XRenderFindStandardFormat(dpy, PictStandardA8);
    if (!a8) return None;
    Pixmap pix = XCreatePixmap(dpy, root, (unsigned)(2 * r), (unsigned)(2 * r), 8);
    Picture pic = XRenderCreatePicture(dpy, pix, a8, 0, NULL);
    XRenderColor clear = {0, 0, 0, 0}, white = {0xffff, 0xffff, 0xffff, 0xffff};
    XRenderFillRectangle(dpy, PictOpSrc, pic, &clear, 0, 0, (unsigned)(2 * r), (unsigned)(2 * r));
    XPointFixed pt[2 + 4 * 17];
    int n = 0;
    pt[n].x = pt[n].y = XDoubleToFixed(r); n++;
    for (int q = 0; q < 4; q++) for (int i = 0; i <= 16; i++) {
        double c = quarter[i], sn = quarter[16 - i];
        double dx = q == 0 ? sn : q == 1 ? c : q == 2 ? -sn : -c;
        double dy = q == 0 ? -c : q == 1 ? sn : q == 2 ? c : -sn;
        pt[n].x = XDoubleToFixed(r + dx * r); pt[n++].y = XDoubleToFixed(r + dy * r);
    }
    pt[n++] = pt[1];
    Picture fill = XRenderCreateSolidFill(dpy, &white);
    XRenderCompositeTriFan(dpy, PictOpOver, fill, pic, a8, 0, 0, pt, n);
    XRenderFreePicture(dpy, fill);
    bmasks[k].r = r; bmasks[k].pix = pix; bmasks[k].pic = pic;
    return pic;
}
/* Rounded rect filled with 0xRRGGBB on the bar pixmap.
 * Radius = BAR_RADIUS px, or h/2 (capsule) when BAR_RADIUS < 0. */
static void bar_round(int x, int y, int w, int h, unsigned long rgb) {
    if (w <= 0 || h <= 0) return;
    int r = BAR_RADIUS < 0 ? h / 2 : S(BAR_RADIUS);
    if (r > h / 2) r = h / 2;
    if (r > w / 2) r = w / 2;
    XSetForeground(dpy, bargc, bpx(rgb));
    XFillRectangle(dpy, barpm, bargc, x + r, y, (unsigned)(w - 2 * r), (unsigned)h);
    XFillRectangle(dpy, barpm, bargc, x, y + r, (unsigned)w, (unsigned)(h - 2 * r));
    if (r < 1) return;
    Picture m = barpic ? bar_mask(r) : None;
    if (!m) {
        int d = 2 * r;
        XFillArc(dpy, barpm, bargc, x, y, d, d, 90 * 64, 90 * 64);
        XFillArc(dpy, barpm, bargc, x + w - d, y, d, d, 0, 90 * 64);
        XFillArc(dpy, barpm, bargc, x, y + h - d, d, d, 180 * 64, 90 * 64);
        XFillArc(dpy, barpm, bargc, x + w - d, y + h - d, d, d, 270 * 64, 90 * 64);
        return;
    }
    XRenderColor rc = {(unsigned short)((rgb >> 16 & 255) * 257),
                       (unsigned short)((rgb >> 8 & 255) * 257),
                       (unsigned short)((rgb & 255) * 257), 0xffff};
    Picture fill = XRenderCreateSolidFill(dpy, &rc);
    unsigned ur = (unsigned)r;
    XRenderComposite(dpy, PictOpOver, fill, m, barpic, 0, 0, 0, 0, x, y, ur, ur);
    XRenderComposite(dpy, PictOpOver, fill, m, barpic, 0, 0, r, 0, x + w - r, y, ur, ur);
    XRenderComposite(dpy, PictOpOver, fill, m, barpic, 0, 0, 0, r, x, y + h - r, ur, ur);
    XRenderComposite(dpy, PictOpOver, fill, m, barpic, 0, 0, r, r, x + w - r, y + h - r, ur, ur);
    XRenderFreePicture(dpy, fill);
}
static void xft_alloc(unsigned long hex, XftColor *c) {
    XRenderColor rc = {
        (unsigned short)(((hex >> 16) & 0xff) * 257),
        (unsigned short)(((hex >> 8) & 0xff) * 257),
        (unsigned short)((hex & 0xff) * 257),
        0xffff
    };
    if (!XftColorAllocValue(dpy, bar_vis, bar_cmap, &rc, c)) {
        c->pixel = WhitePixel(dpy, screen);
        c->color = rc;
    }
}
static int bar_runs(const char *s, XftColor *c, int x, int y);
static void bar_text(XftColor *c, int x, int y, const char *s) {
    if (!barxd || !barfont || !s || !*s) return;
    bar_runs(s, c, x, y);
}
static int bar_textw(const char *s) {
    if (!barfont || !s || !*s) return s ? (int)strlen(s) * 6 : 0;
    return bar_runs(s, NULL, 0, 0);
}
static const char *pick_icon(const char *icon_utf8, const char *ascii);
static XftFont *bar_glyph_font(FcChar32 u);
static int utf8_decode(const unsigned char *s, size_t left, FcChar32 *out);
/* Icon width up to the right edge of its ink: some glyphs (the clock)
 * draw past their advance and would touch the text after them. */
static int bar_iconw(const char *s) {
    int w = bar_textw(s);
    if (!barfont || !s || !*s) return w;
    FcChar32 u;
    utf8_decode((const unsigned char *)s, strlen(s), &u);
    XGlyphInfo g;
    XftTextExtentsUtf8(dpy, bar_glyph_font(u), (const FcChar8 *)s, (int)strlen(s), &g);
    int ink = g.width - g.x;
    return ink > w ? ink : w;
}
/* ---- workspace names: label + variable-width cells ----
 * Custom name (config `ws_names` / `ws_name_N`) or "1".."10" fallback,
 * prefixed with `ws_icon_N` when set (hidden if the font lacks it).
 * Named cells grow to fit text (min = ws_w, max = 160px scaled) so
 * "Web"/"Code" never clip; unnamed cells stay fixed ws_w. */
const char *ws_name(int i) {
    if (i < 0 || i >= MAXWS) return NULL;
    return (ws_names[i] && *ws_names[i]) ? ws_names[i] : NULL;
}
void ws_label(int i, char *out, size_t n) {
    if (!out || n == 0) return;
    const char *nm = ws_name(i);
    const char *ic = NULL;
    if (i >= 0 && i < MAXWS && ws_icons[i] && *ws_icons[i])
        ic = pick_icon(ws_icons[i], "");
    if (ic && *ic) {
        /* two spaces: Nerd ink often fills its cell, one space looks glued */
        if (nm) snprintf(out, n, "%s  %.63s", ic, nm);
        else snprintf(out, n, "%s  %d", ic, i + 1);
    } else if (nm) snprintf(out, n, "%.63s", nm);
    else snprintf(out, n, "%d", i + 1);
}
int ws_cell_w(int i) {
    int base = S(WS_W);
    if (base < 8) base = 8;
    char label[96];
    ws_label(i, label, sizeof(label));
    /* numbered cell: fixed width (old behavior, keeps clicks stable) */
    if (!ws_name(i)) return base;
    int w = bar_textw(label) + S(BAR_WS_PAD) * 2;
    if (w < base) w = base;
    int maxw = S(160);
    if (maxw < base) maxw = base;
    if (w > maxw) w = maxw;
    return w;
}
int ws_block_w(void) {
    int tot = 0;
    for (int i = 0; i < NWS; i++) tot += ws_cell_w(i);
    return tot;
}
int ws_hit(int x) {
    int pad = S(BAR_PAD_L);
    if (x < pad) return -1;
    int cur = pad;
    for (int i = 0; i < NWS; i++) {
        int w = ws_cell_w(i);
        if (x >= cur && x < cur + w) return i;
        cur += w;
    }
    return -1;
}
/* Active ws indicator slides to the new cell (ease-out) on switch. */
#define WS_SLIDE_MS 180
#define WS_SLIDE_FRAME_MS 16
static int slide_ws = -1, slide_on;
static int slide_x0, slide_w0, slide_x, slide_w;
static long long slide_start, slide_last;
static long long bar_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
long bar_slide_next_ms(void) {
    if (!slide_on) return -1;
    long long now = bar_ms();
    /* drawbar() can bail out early (bar hidden): end the slide, no spin */
    if (!bar_on || !bar || now - slide_start > WS_SLIDE_MS + 100) {
        slide_on = 0;
        return -1;
    }
    long long left = slide_last + WS_SLIDE_FRAME_MS - now;
    return left < 0 ? 0 : (long)left;
}
/* Indicator rect for this frame; tx/tw = the real cell of curws. */
static void ws_slide_rect(int tx, int tw, int *x, int *w) {
    long long now = bar_ms();
    if (slide_ws < 0 || REDUCE_MOTION) {
        slide_on = 0;
    } else if (curws != slide_ws) {
        slide_x0 = slide_x; slide_w0 = slide_w;
        slide_start = now; slide_on = 1;
    }
    slide_ws = curws;
    slide_last = now;
    long long el = now - slide_start;
    if (slide_on && (el >= WS_SLIDE_MS || el < 0)) slide_on = 0;
    if (!slide_on) {
        slide_x = tx; slide_w = tw;
    } else {
        double t = 1.0 - (double)el / WS_SLIDE_MS;
        double p = 1.0 - t * t * t;
        slide_x = slide_x0 + (int)((tx - slide_x0) * p + (tx >= slide_x0 ? 0.5 : -0.5));
        slide_w = slide_w0 + (int)((tw - slide_w0) * p + (tw >= slide_w0 ? 0.5 : -0.5));
    }
    *x = slide_x; *w = slide_w;
}
/* Text fallbacks (Noto/DejaVu/Sans) open lazily on first missing glyph so
 * startup only pays for the main font + 2 Nerd icon fonts. One-shot per
 * bar_style(): after the attempt, misses just use barfont (tofu) instead
 * of re-probing fontconfig on every draw. */
static int text_fb_done = 0;
static void ensure_text_fbs(void) {
    static const char *text_cands[] = { "Noto Sans", "DejaVu Sans", "Sans", NULL };
    text_fb_done = 1;
    for (int i = 0; text_cands[i] && bar_nfb < 6; i++) {
        XftFont *f = XftFontOpenName(dpy, screen, text_cands[i]);
        if (f) barfont_fbs[bar_nfb++] = f;
    }
}
/* font holding ucs4 u: main first, then first fallback that has it */
static XftFont *bar_glyph_font(FcChar32 u) {
    /* fast path: ASCII almost always in the primary font */
    if (u < 0x80 && barfont) return barfont;
    if (barfont && XftCharExists(dpy, barfont, u)) return barfont;
    for (int i = 0; i < bar_nfb; i++)
        if (barfont_fbs[i] && XftCharExists(dpy, barfont_fbs[i], u)) return barfont_fbs[i];
    if (!text_fb_done) {
        int before = bar_nfb;
        ensure_text_fbs();
        for (int i = before; i < bar_nfb; i++)
            if (barfont_fbs[i] && XftCharExists(dpy, barfont_fbs[i], u)) return barfont_fbs[i];
    }
    return barfont;
}
static int utf8_decode(const unsigned char *s, size_t left, FcChar32 *out) {
    unsigned char b0 = s[0];
    if (b0 < 0x80) { *out = b0; return 1; }
    if ((b0 >> 5) == 0x6 && left >= 2 && (s[1] & 0xC0) == 0x80) {
        *out = ((FcChar32)(b0 & 0x1f) << 6) | (s[1] & 0x3f); return 2;
    }
    if ((b0 >> 4) == 0xE && left >= 3 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80) {
        *out = ((FcChar32)(b0 & 0x0f) << 12) | ((FcChar32)(s[1] & 0x3f) << 6) | (s[2] & 0x3f); return 3;
    }
    if ((b0 >> 3) == 0x1E && left >= 4 && (s[1] & 0xC0) == 0x80 &&
        (s[2] & 0xC0) == 0x80 && (s[3] & 0xC0) == 0x80) {
        *out = ((FcChar32)(b0 & 0x07) << 18) | ((FcChar32)(s[1] & 0x3f) << 12) |
               ((FcChar32)(s[2] & 0x3f) << 6) | (s[3] & 0x3f); return 4;
    }
    *out = 0xFFFD; return 1;
}
/* walk runs of same-font chars; draw when c != NULL, else just measure.
 * Missing glyphs fall back to barfont_fb so Vietnamese + symbols render
 * with any base font. Measure and draw share this path, so alignment is exact. */
static int bar_runs(const char *s, XftColor *c, int x, int y) {
    const unsigned char *p = (const unsigned char *)s;
    size_t left = strlen(s);
    int xoff = 0;
    if (!barfont || !*s) return 0;
    while (left > 0) {
        FcChar32 u;
        int cl = utf8_decode(p, left, &u);
        XftFont *f = bar_glyph_font(u);
        /* extend run while the font stays the same */
        const unsigned char *q = p + cl;
        size_t qleft = left - (size_t)cl;
        while (qleft > 0) {
            FcChar32 u2;
            int cl2 = utf8_decode(q, qleft, &u2);
            if (bar_glyph_font(u2) != f) break;
            q += cl2; qleft -= (size_t)cl2;
        }
        if (c) XftDrawStringUtf8(barxd, c, f, x + xoff, y, (const FcChar8 *)p, (int)(q - p));
        {
            XGlyphInfo e;
            XftTextExtentsUtf8(dpy, f, (const FcChar8 *)p, (int)(q - p), &e);
            xoff += e.xOff;
        }
        left = qleft; p = q;
    }
    return xoff;
}
/* bytes to copy (<= cap-1) ending on a UTF-8 char boundary */
static size_t utf8_fit_len(const unsigned char *s, size_t n, size_t cap) {
    size_t m = n > cap - 1 ? cap - 1 : n;
    if (m > 0 && cap > 1) {
        size_t j = m;
        while (j > 0 && (s[j - 1] & 0xC0) == 0x80) j--;
        if (j < m) {
            unsigned char lead = s[j];
            size_t want;
            if (j == 0 && (lead & 0xC0) == 0x80) want = m + 1; /* broken head: drop */
            else if (lead < 0x80) want = 1;
            else if ((lead >> 5) == 0x6) want = 2;
            else if ((lead >> 4) == 0xE) want = 3;
            else want = 4;
            if (m - j < want) m = j;
        }
    }
    return m;
}
/* drop the last UTF-8 char from a NUL-terminated string */
static void utf8_pop(char *s) {
    size_t n = strlen(s);
    if (!n) return;
    size_t j = n - 1;
    while (j > 0 && (s[j] & 0xC0) == 0x80) j--;
    s[j] = 0;
}
/* module separator: BAR_GAP spaces around BAR_SEP_STR (default "·"),
 * built fresh per draw so measure and draw always use the identical
 * string (alignment stays exact). BAR_GAP = 3 reproduces airy spacing. */
static void build_msep(char *out, size_t n) {
    int g = BAR_GAP;
    const char *sep = (BAR_SEP_STR && *BAR_SEP_STR) ? BAR_SEP_STR : SEP_DOT;
    size_t slen = strlen(sep);
    size_t k = 0;
    if (g < 0) g = 0;
    if (g > 8) g = 8;
    for (int i = 0; i < g && k + 1 < n; i++) out[k++] = ' ';
    for (size_t i = 0; i < slen && k + 1 < n; i++) out[k++] = sep[i];
    for (int i = 0; i < g && k + 1 < n; i++) out[k++] = ' ';
    out[k < n ? k : n - 1] = 0;
}
/* bar_modules filter: "cpu mem bat vol clock" order+visibility.
 * NULL/empty = show all. Unknown tokens ignored. */
static int mod_wanted(const char *name) {
    char buf[128];
    if (!BAR_MODULES || !*BAR_MODULES) return 1;
    snprintf(buf, sizeof(buf), "%.127s", BAR_MODULES);
    for (char *p = buf; *p; p++) *p = (char)tolower((unsigned char)*p);
    return strstr(buf, name) != NULL;
}
/* icon or ASCII fallback: first codepoint must exist in barfont/fallbacks,
 * else return ascii so machines without a Nerd Font never show tofu. */
static const char *pick_icon(const char *icon_utf8, const char *ascii) {
    FcChar32 u;
    if (!icon_utf8 || !*icon_utf8 || !barfont) return ascii;
    utf8_decode((const unsigned char *)icon_utf8, strlen(icon_utf8), &u);
    if (XftCharExists(dpy, barfont, u)) return icon_utf8;
    for (int i = 0; i < bar_nfb; i++)
        if (barfont_fbs[i] && XftCharExists(dpy, barfont_fbs[i], u)) return icon_utf8;
    return ascii;
}
/* UTF-8 title: _NET_WM_NAME first, XFetchName fallback; never cuts a char */
static int get_title(Window w, char *buf, size_t cap) {
    static Atom a_name = None, a_utf8 = None;
    Atom rt; int rf; unsigned long n, extra;
    unsigned char *data = NULL;
    size_t len = 0;
    if (cap == 0) return 0;
    buf[0] = 0;
    if (a_name == None) {
        a_name = XInternAtom(dpy, "_NET_WM_NAME", False);
        a_utf8 = XInternAtom(dpy, "UTF8_STRING", False);
    }
    if (a_name != None &&
        XGetWindowProperty(dpy, w, a_name, 0, 256, False, a_utf8,
            &rt, &rf, &n, &extra, &data) == Success && data) {
        if (rf == 8 && n > 0) {
            len = utf8_fit_len(data, n, cap);
            memcpy(buf, data, len);
            buf[len] = 0;
        }
        XFree(data);
    }
    if (!len) {
        char *nm = NULL;
        if (XFetchName(dpy, w, &nm) && nm && *nm) {
            len = utf8_fit_len((unsigned char *)nm, strlen(nm), cap);
            memcpy(buf, nm, len);
            buf[len] = 0;
        }
        if (nm) XFree(nm);
    }
    return (int)len;
}
void drawbar(void) {
    if (!bar_on || !bar) return;
    int bar_h = S(BAR_H);
    if (bar_h < 8) bar_h = 8;
    if (!barpm)
        barpm = XCreatePixmap(dpy, root, (unsigned)barw, (unsigned)bar_h, (unsigned)bar_depth);
    if (!barpm) return;
    if (!barxd) {
        barxd = XftDrawCreate(dpy, barpm, bar_vis, bar_cmap);
        if (!barxd) return;
    }
    if (!barpic) {
        XRenderPictFormat *pf = XRenderFindVisualFormat(dpy, bar_vis);
        if (pf) barpic = XRenderCreatePicture(dpy, barpm, pf, 0, NULL);
    }
    if (!bargc) return;

    /* component colors: explicit override, else base color.
     * v4: values bright (FG) so sysmon reads at a glance;
     * title muted (DIM) so it never fights the status modules. */
    unsigned long c_ws_act   = h_ws_act   ? C_WS_ACT   : BAR_ACC;
    unsigned long c_ws_acttx = h_ws_act_tx ? C_WS_ACT_TX : BAR_BG;
    unsigned long c_ws_occ   = h_ws_occ   ? C_WS_OCC   : BAR_FG;
    unsigned long c_ws_emp   = h_ws_emp   ? C_WS_EMP   : BAR_DIM;
    /* tasklist: explicit override, else follow ws/title so old configs look identical */
    int tstyle = BAR_TASK_STYLE >= 0 ? BAR_TASK_STYLE : BAR_WS_STYLE;
    unsigned long c_mode     = h_mode     ? C_MODE     : BAR_FG;
    unsigned long c_title    = h_title    ? C_TITLE    : BAR_DIM;
    unsigned long c_sep      = h_sep      ? C_SEP      : BAR_DIM;

    /* text baseline from font metrics so bar_h != 24 stays vertically centered */
    int baseline = 16;
    if (barfont) baseline = (bar_h + barfont->ascent - barfont->descent) / 2;
    if (baseline < 4) baseline = 4;
    if (baseline > bar_h - 2) baseline = bar_h - 2;

    /* vol hitbox is only valid for the frame being drawn: drop it first so
     * a vanished backend can't leave a stale mute zone behind */
    vol_hit_x0 = vol_hit_x1 = -1;

    /* clear background of pixmap */
    XSetForeground(dpy, bargc, bar_bg_pixel());
    XFillRectangle(dpy, barpm, bargc, 0, 0, (unsigned)barw, (unsigned)bar_h);

    int n = count_tiled();
    /* edge padding: left inset before the ws block, right margin after
     * text/tray (tray.c uses the same pad_r so icons line up with text) */
    int pad_l = S(BAR_PAD_L), pad_r = S(BAR_PAD_R);
    /* ---- workspaces: pill (default) | underline | block ----
     * v4: one indicator only. pill = soft zone, no underline stacked,
     * no fake-bold double-strike (was blurry at small sizes).
     * occupied = bright text + tiny dot; empty = dim. */
    int ix = pad_l, iw = 0;
    if (BAR_WS_STYLE != 1 && curws >= 0 && curws < NWS) {
        for (int i = 0; i < curws; i++) ix += ws_cell_w(i);
        ws_slide_rect(ix, ws_cell_w(curws), &ix, &iw);
    }
    int imid = ix + iw / 2; /* accent label follows the indicator center */
    if (BAR_WS_STYLE == 1) {
        int x = pad_l;
        for (int i = 0; i < NWS; i++) {
            int w = ws_cell_w(i);
            char label[96];
            if (ws_name(i)) ws_label(i, label, sizeof(label));
            else snprintf(label, sizeof(label), "%s%d", ws_occupied(i) ? "*" : " ", i + 1);
            int tw = bar_textw(label);
            int tx = x + (w - tw) / 2;
            if (tx < x) tx = x;
            if (i == curws) {
                XSetForeground(dpy, bargc, bpx(c_ws_act));
                XFillRectangle(dpy, barpm, bargc, x, 0, (unsigned)w, (unsigned)bar_h);
                XSetForeground(dpy, bargc, bpx(c_ws_acttx));
                bar_text(&barcol.ws_acttx, tx, baseline, label);
            } else {
                int urg = ws_has_urgent(i);
                if (urg) {
                    XSetForeground(dpy, bargc, bpx(c_ws_act));
                    bar_text(&barcol.urgent, tx, baseline, label);
                } else {
                    XSetForeground(dpy, bargc, bpx(ws_occupied(i) ? c_ws_occ : c_ws_emp));
                    bar_text(ws_occupied(i) ? &barcol.ws_occ : &barcol.ws_emp, tx, baseline, label);
                }
            }
            x += w;
        }
    } else if (BAR_WS_STYLE == 0) {
        /* underline only: clean number + 2px accent line */
        int uh = S(2);
        if (bar_h >= 36) uh = S(3) < 3 ? 3 : S(3);
        if (uh < 2) uh = 2;
        int wpad = S(6);
        int dot = bar_h >= 36 ? 4 : 3;
        if (iw > wpad * 2) {
            XSetForeground(dpy, bargc, bpx(c_ws_act));
            XFillRectangle(dpy, barpm, bargc, ix + wpad, bar_h - uh - 1,
                (unsigned)(iw - wpad * 2), (unsigned)uh);
        }
        int x = pad_l;
        for (int i = 0; i < NWS; i++) {
            int w = ws_cell_w(i);
            char label[96];
            ws_label(i, label, sizeof(label));
            int tw = bar_textw(label);
            int tx = x + (w - tw) / 2;
            if (tx < x) tx = x;
            if (iw > 0 ? (imid >= x && imid < x + w) : i == curws) {
                XftColor *actx = h_ws_act_tx ? &barcol.ws_acttx : &barcol.ws_occ;
                XSetForeground(dpy, bargc, bpx(c_ws_act));
                bar_text(actx, tx, baseline, label);
            } else if (ws_has_urgent(i)) {
                XSetForeground(dpy, bargc, bpx(h_urgent ? C_URGENT : 0xeb6f92));
                bar_text(&barcol.urgent, tx, baseline, label);
            } else if (ws_occupied(i)) {
                XSetForeground(dpy, bargc, bpx(c_ws_occ));
                bar_text(&barcol.ws_occ, tx, baseline, label);
                if (!ws_name(i)) {
                    XSetForeground(dpy, bargc, bpx(c_ws_occ));
                    XFillRectangle(dpy, barpm, bargc,
                        x + (w - dot) / 2, bar_h - dot - 3,
                        (unsigned)dot, (unsigned)dot);
                }
            } else {
                XSetForeground(dpy, bargc, bpx(c_ws_emp));
                bar_text(&barcol.ws_emp, tx, baseline, label);
            }
            x += w;
        }
    } else {
        /* pill (default): rounded zone, label in the accent color */
        int dot = bar_h >= 36 ? 4 : 3;
        if (iw > 10) {
            int ph = bar_h - 8;
            if (ph < 12) ph = 12;
            if (ph > bar_h - 4) ph = bar_h - 4;
            bar_round(ix + 2, (bar_h - ph) / 2, iw - 4, ph, mix(BAR_BG, BAR_FG, 12));
        }
        int x = pad_l;
        for (int i = 0; i < NWS; i++) {
            int w = ws_cell_w(i);
            char label[96];
            ws_label(i, label, sizeof(label));
            int tw = bar_textw(label);
            int tx = x + (w - tw) / 2;
            if (tx < x) tx = x;
            if (iw > 0 ? (imid >= x && imid < x + w) : i == curws) {
                bar_text(&barcol.acc, tx, baseline, label);
            } else if (ws_has_urgent(i)) {
                XSetForeground(dpy, bargc, bpx(h_urgent ? C_URGENT : 0xeb6f92));
                bar_text(&barcol.urgent, tx, baseline, label);
            } else if (ws_occupied(i)) {
                XSetForeground(dpy, bargc, bpx(c_ws_occ));
                bar_text(&barcol.ws_occ, tx, baseline, label);
                if (!ws_name(i)) {
                    XSetForeground(dpy, bargc, bpx(c_ws_occ));
                    XFillRectangle(dpy, barpm, bargc,
                        x + (w - dot) / 2, bar_h - dot - 3,
                        (unsigned)dot, (unsigned)dot);
                }
            } else {
                XSetForeground(dpy, bargc, bpx(c_ws_emp));
                bar_text(&barcol.ws_emp, tx, baseline, label);
            }
            x += w;
        }
    }
    /* v4: no vertical rule after ws — breathing space reads cleaner
     * than chrome at 24px. Bottom border below stays as the anchor. */

    /* ---- layout + counts: icon (accent) + count, no brackets ----
     * v4: "icon 3" instead of "[M] 3n"; gaps-off appends dim " G-".
     * bar_show_layout = 0 hides the whole block (title slides left). */
    char modetxt[64];
    modetxt[0] = 0;
    const char *lay_icon = "";
    int mode_end;
    {
        int mx = pad_l + ws_block_w() + S(12);
        if (BAR_SHOW_LAYOUT) {
            snprintf(modetxt, sizeof(modetxt), "%d%s", n, gaps_on ? "" : " G-");
            lay_icon = LAYOUT == L_TILE
                ? pick_icon(ICO_TILE, "T")
                : pick_icon(ICO_MON, "M");
            XSetForeground(dpy, bargc, bpx(c_mode));
            bar_text(&barcol.ws_act, mx, baseline, lay_icon);
            int nx = mx + bar_textw(lay_icon) + bar_textw(" ");
            bar_text(&barcol.mode, nx, baseline, modetxt);
            mode_end = nx + bar_textw(modetxt);
        } else {
            mode_end = mx;
        }
    }

    /* ---- right segments: measure first (for title clipping), draw later ---- */
    struct RSeg { const char *icon; char val[24]; int alert; int draw; int isvol; int kind; };
    struct RSeg segs[4];
    int nsegs = 0;
    char clk[64] = "";
    {
        time_t now = time(NULL);
        static time_t sys_last_sec = 0;
        static int cached_cpu = -1;
        static int cached_mem = -1;
        static int cached_bat = -1;
        static char cached_bat_chg[4] = "";
        if (now != sys_last_sec) {
            cached_cpu = sys_cpu();
            cached_mem = sys_mem();
            cached_bat = sys_bat(cached_bat_chg, sizeof(cached_bat_chg));
            sys_last_sec = now;
        }
        const char *vol = sys_vol();
        if (cached_cpu >= 0 && nsegs < 4 && mod_wanted("cpu")) {
            /* custom ico_cpu (e.g. "CPU") -> honor it; default Nerd -> icon */
            int custom = ico_cpu && strcmp(ico_cpu, ICO_CPU);
            segs[nsegs].icon = custom ? pick_icon(ico_cpu, "C")
                                       : pick_icon(ICO_CPU, "C");
            snprintf(segs[nsegs].val, sizeof(segs[nsegs].val), "%d%%", cached_cpu);
            segs[nsegs].alert = cached_cpu >= 80; /* hot CPU glows urgent */
            segs[nsegs].kind = 0; segs[nsegs].draw = 1; segs[nsegs].isvol = 0; nsegs++;
        }
        if (cached_mem >= 0 && nsegs < 4 && mod_wanted("mem")) {
            int custom = ico_mem && strcmp(ico_mem, ICO_MEM);
            segs[nsegs].icon = custom ? pick_icon(ico_mem, "M")
                                       : pick_icon(ICO_MEM, "M");
            snprintf(segs[nsegs].val, sizeof(segs[nsegs].val), "%d%%", cached_mem);
            segs[nsegs].alert = cached_mem >= 80;
            segs[nsegs].kind = 1; segs[nsegs].draw = 1; segs[nsegs].isvol = 0; nsegs++;
        }
        if (cached_bat >= 0 && nsegs < 4 && mod_wanted("bat")) {
            int charging = cached_bat_chg[0] == '+';
            int low = cached_bat < 20 && !charging;
            const char *bi;
            int custom = ico_bat && strcmp(ico_bat, ICO_BAT);
            if (custom) bi = pick_icon(ico_bat, "B");
            else if (charging) bi = pick_icon(ICO_BAT_CHG, "B");
            else if (cached_bat < 10) bi = pick_icon(ICO_BAT_EMPTY, "B");
            else if (cached_bat < 40) bi = pick_icon(ICO_BAT_LOW, "B");
            else if (cached_bat < 80) bi = pick_icon(ICO_BAT_MID, "B");
            else bi = pick_icon(ICO_BAT_FULL, "B");
            segs[nsegs].icon = bi;
            snprintf(segs[nsegs].val, sizeof(segs[nsegs].val), "%d%s",
                cached_bat, cached_bat_chg);
            segs[nsegs].alert = low; segs[nsegs].kind = 2; segs[nsegs].draw = 1; segs[nsegs].isvol = 0; nsegs++;
        }
        if (vol && *vol && mod_wanted("vol")) {
            int mute = !strcmp(vol, "MUTE");
            if (nsegs < 4) {
                const char *vi;
                int custom_v = ico_vol && strcmp(ico_vol, ICO_VOL);
                int custom_m = ico_mute && strcmp(ico_mute, ICO_MUTE);
                if (mute) vi = pick_icon(custom_m ? ico_mute : ICO_MUTE, "V");
                else if (custom_v) vi = pick_icon(ico_vol, "V");
                else {
                    int pct = atoi(vol);
                    if (pct <= 0 && vol[0] != '0') pct = 50; /* unparsable -> mid */
                    if (pct < 30) vi = pick_icon(ICO_VOL_LOW, "V");
                    else if (pct < 70) vi = pick_icon(ICO_VOL_MID, "V");
                    else vi = pick_icon(ICO_VOL_HIGH, "V");
                }
                segs[nsegs].icon = vi;
                /* muted: icon only (dim); keep the word if the icon fell back to ASCII */
                snprintf(segs[nsegs].val, sizeof(segs[nsegs].val), "%.15s",
                    !mute ? vol : strcmp(vi, "V") ? "" : "MUTE");
                segs[nsegs].alert = 0; segs[nsegs].kind = 3; segs[nsegs].draw = 1; segs[nsegs].isvol = 1; nsegs++;
            }
        } else if (nsegs == 4) {
            /* slots full and no room for vol: vol dropped, like before when
             * the single-line buffer filled up; nothing to do */
        }
        {
            struct tm *tm = localtime(&now);
            const char *fmt = (CLOCK_FMT && *CLOCK_FMT) ? CLOCK_FMT : "%d/%m %H:%M";
            if (!mod_wanted("clock") && !mod_wanted("time") && !mod_wanted("date")) {
                clk[0] = 0; /* hidden via bar_modules */
            } else if (tm) {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
                strftime(clk, sizeof(clk), fmt, tm);
#pragma GCC diagnostic pop
                if (!*clk) snprintf(clk, sizeof(clk), "--:--");
            } else snprintf(clk, sizeof(clk), "--:--");
        }
    }
    int trayw = tray_width_px();
    char msep[24];
    build_msep(msep, sizeof(msep));
    int icon_gap = S(6); /* gap between an icon and its value */
    int mid_w = bar_textw(msep);
    /* clock icon: default Nerd clock (verified in JetBrainsMono Nerd Font);
     * empty (no Nerd Font, or `ico_clk =`) -> no icon, exactly the old look */
    const char *clk_icon = (*clk && mod_wanted("clock") + mod_wanted("time") + mod_wanted("date") > 0)
        ? pick_icon(ico_clk ? ico_clk : ICO_CLK, "") : "";
    int clk_icon_w = bar_iconw(clk_icon);
    int right_w = bar_textw(clk);
    int nright = nsegs + (*clk ? 1 : 0);
    if (clk_icon_w > 0) right_w += clk_icon_w + icon_gap; /* icon + gap */
    for (int i = 0; i < nsegs; i++)
        right_w += bar_iconw(segs[i].icon) + (segs[i].val[0] ? icon_gap : 0) + bar_textw(segs[i].val);
    if (nright > 1) right_w += (nright - 1) * mid_w;
    int cap_pad = nright > 0 && BAR_STATUS_BG ? S(12) : 0; /* status capsule inner padding */
    right_w += 2 * cap_pad;
    if (trayw > 0) right_w += mid_w; /* separator between clock and tray */

    /* task hitboxes live for one frame: drop them first (same as vol) so a
     * closed window can't leave a stale clickable zone behind */
    task_nhit = 0;

    /* ---- tasklist (Awesome-style): one button per window on this ws ----
     * Equal-share buttons between mode_end and the right modules; focused =
     * pill zone like the active ws, urgent = urgent text. Left-click focuses,
     * middle-click closes (see ButtonPress). Overflow past S(48)/button
     * collapses into a "+N" chip so we never paint over sysmon. */
    if (BAR_SHOW_TASKS) {
        Client *tasks[MAXTASKHIT];
        int nt = 0, ntotal = 0;
        for (Client *c = clients; c; c = c->next) {
            if (c->ws != curws) continue;
            ntotal++;
            if (nt < MAXTASKHIT) tasks[nt++] = c;
        }
        int gap = S(BAR_WS_TASK_GAP); /* dead zone after ws/layout: no hitbox */
        int tx0 = mode_end + gap;
        int avail = (barw - right_w - trayw - pad_r) - tx0 - S(8);
        /* bar_task_w > 0: widest a button may get, left-aligned, empty
         * space stays inert; 0: auto equal-share across the whole area.
         * Either way buttons shrink (down to S(48)) before any task is
         * hidden: a fixed width that only fits one slot used to turn that
         * slot into the "+N" chip and show no task at all. */
        int fixed = BAR_TASK_W > 0 ? S(BAR_TASK_W) : 0;
        if (fixed < 0) fixed = 0;
        if (nt > 0 && avail > S(48)) {
            int minw = S(48);
            int slots = nt, overflow = 0;
            if (nt * minw > avail) {
                slots = avail / minw;
                if (slots < 1) slots = 1;
                if (slots > nt) slots = nt;
            }
            /* last slot becomes "+N" only when tasks truly overflow */
            if (ntotal > slots) overflow = ntotal - slots + 1;
            int bw = avail / slots;
            if (fixed && bw > fixed) bw = fixed;
            int tpad = S(BAR_TASK_PAD);
            for (int i = 0; i < slots; i++) {
                int bx = tx0 + i * bw;
                int last = (i == slots - 1);
                if (overflow && last) {
                    char chip[16];
                    snprintf(chip, sizeof(chip), "+%d", overflow);
                    int cw = bar_textw(chip);
                    XSetForeground(dpy, bargc, bpx(c_ws_emp));
                    bar_text(&barcol.ws_emp, bx + (bw - cw) / 2, baseline, chip);
                    continue; /* chip is display-only: no hitbox */
                }
                Client *c = tasks[i];
                int is_sel = (c == sel);
                XftColor *task_acttx = h_task_act_tx ? &barcol.task_acttx
                                     : h_ws_act_tx ? &barcol.ws_acttx : &barcol.ws_occ;
                XftColor *task_text = h_task_text ? &barcol.task_text : &barcol.title;
                if (is_sel && bw > 10) {
                    if (tstyle == 2) { /* pill */
                        int ph = bar_h - 8;
                        if (ph < 12) ph = 12;
                        if (ph > bar_h - 4) ph = bar_h - 4;
                        bar_round(bx + 1, (bar_h - ph) / 2, bw - 2, ph,
                            h_task_act ? C_TASK_ACT : mix(BAR_BG, BAR_FG, 12));
                    } else if (tstyle == 1) { /* block */
                        if (h_task_act) XSetForeground(dpy, bargc, bpx(barcol.task_act.pixel));
                        else XSetForeground(dpy, bargc, bpx(c_ws_act));
                        XFillRectangle(dpy, barpm, bargc, bx, 0,
                            (unsigned)bw, (unsigned)bar_h);
                    } else if (tstyle == 0) { /* underline */
                        int uh = S(2);
                        if (bar_h >= 36) uh = S(3) < 3 ? 3 : S(3);
                        if (uh < 2) uh = 2;
                        if (h_task_act) XSetForeground(dpy, bargc, bpx(barcol.task_act.pixel));
                        else XSetForeground(dpy, bargc, bpx(c_ws_act));
                        if (bw > S(6) * 2)
                            XFillRectangle(dpy, barpm, bargc, bx + S(6), bar_h - uh - 1,
                                (unsigned)(bw - S(6) * 2), (unsigned)uh);
                    } /* none = no deco */
                }
                char t[128];
                if (get_title(c->win, t, sizeof(t) - 16) > 0) {
                    int maxw = bw - tpad * 2;
                    XftColor *tc = is_sel ? task_acttx
                                 : c->urgent ? &barcol.urgent : task_text;
                    XSetForeground(dpy, bargc, bpx(is_sel ? c_ws_act
                                 : c->urgent ? (h_urgent ? C_URGENT : 0xeb6f92) : c_title));
                    if (bar_textw(t) <= maxw) {
                        bar_text(tc, bx + tpad, baseline, t);
                    } else {
                        int ew = bar_textw(ELLIPSIS);
                        if (maxw > ew) {
                            char tmp[160];
                            snprintf(tmp, sizeof(tmp), "%.150s", t);
                            while (tmp[0] && bar_textw(tmp) > maxw - ew) utf8_pop(tmp);
                            size_t tn = strlen(tmp);
                            if (tn + 3 < sizeof(tmp) - 1) {
                                memcpy(tmp + tn, ELLIPSIS, 3);
                                tmp[tn + 3] = 0;
                            }
                            bar_text(tc, bx + tpad, baseline, tmp);
                        }
                    }
                }
                if (task_nhit < MAXTASKHIT) {
                    task_hit_x0[task_nhit] = bx;
                    task_hit_x1[task_nhit] = bx + bw - 1;
                    task_hit_win[task_nhit] = c->win;
                    task_nhit++;
                }
            }
        }
    } else if (sel && BAR_SHOW_TITLE) {
        char t[128];
        if (get_title(sel->win, t, sizeof(t) - 16) > 0) {
            int tx = mode_end + S(BAR_WS_TASK_GAP);
            int avail = (barw - right_w - trayw - pad_r) - tx - S(8);
            if (avail > 0) {
                XSetForeground(dpy, bargc, bpx(c_title));
                if (bar_textw(t) <= avail) {
                    bar_text(&barcol.title, tx, baseline, t);
                } else {
                    int ew = bar_textw(ELLIPSIS);
                    if (avail > ew) {
                        char tmp[160];
                        snprintf(tmp, sizeof(tmp), "%.150s", t);
                        while (tmp[0] && bar_textw(tmp) > avail - ew) utf8_pop(tmp);
                        size_t tn = strlen(tmp);
                        if (tn + 3 < sizeof(tmp) - 1) {
                            memcpy(tmp + tn, ELLIPSIS, 3);
                            tmp[tn + 3] = 0;
                        }
                        bar_text(&barcol.title, tx, baseline, tmp);
                    }
                }
            }
        }
    }

    /* ---- draw right segments left-to-right ---- */
    {
        int x = barw - right_w - trayw - pad_r;
        if (cap_pad) {
            int ph = bar_h - 8;
            if (ph < 12) ph = 12;
            if (ph > bar_h - 4) ph = bar_h - 4;
            bar_round(x, (bar_h - ph) / 2, right_w - (trayw > 0 ? mid_w : 0), ph,
                mix(BAR_BG, BAR_FG, 7));
            x += cap_pad;
        }
        for (int i = 0; i < nsegs; i++) {
            int muted = segs[i].isvol && (!segs[i].val[0] || !strcmp(segs[i].val, "MUTE"));
            XftColor *ic = segs[i].alert ? &barcol.urgent : muted ? &barcol.ws_emp
                         : &barcol.ico[segs[i].kind];
            XftColor *vc = segs[i].alert ? &barcol.urgent : muted ? &barcol.ws_emp : &barcol.sys;
            int seg_x0 = x;
            bar_text(ic, x, baseline, segs[i].icon);
            x += bar_iconw(segs[i].icon) + (segs[i].val[0] ? icon_gap : 0);
            bar_text(vc, x, baseline, segs[i].val);
            x += bar_textw(segs[i].val);
            /* mute zone: icon + value only, not the trailing separator */
            if (segs[i].isvol) { vol_hit_x0 = seg_x0; vol_hit_x1 = x; }
            bar_text(&barcol.sep, x, baseline, msep);
            x += mid_w;
        }
        /* clock: whole string one color (sys) so date + time read uniform */
        if (*clk) {
        if (clk_icon_w > 0) {
            bar_text(&barcol.ico[4], x, baseline, clk_icon);
            x += clk_icon_w + icon_gap;
        }
        bar_text(&barcol.sys, x, baseline, clk);
        x += bar_textw(clk);
        }
        x += cap_pad;
        /* gap between the status capsule and the tray (mid_w, as measured) */
        if (trayw > 0) x += mid_w;
    }

    tray_layout_icons();

    /* border on the bar_border edges, drawn over the content */
    int bw = BAR_BORDER_W;
    if (bw > bar_h) bw = bar_h;
    if (bw > 0 && BAR_BORDER) {
        XSetForeground(dpy, bargc, bpx(h_bar_border ? C_BAR_BORDER : c_sep));
        if (BAR_BORDER & BAR_EDGE_TOP)
            XFillRectangle(dpy, barpm, bargc, 0, 0, (unsigned)barw, (unsigned)bw);
        if (BAR_BORDER & BAR_EDGE_BOTTOM)
            XFillRectangle(dpy, barpm, bargc, 0, bar_h - bw, (unsigned)barw, (unsigned)bw);
        if (BAR_BORDER & BAR_EDGE_LEFT)
            XFillRectangle(dpy, barpm, bargc, 0, 0, (unsigned)bw, (unsigned)bar_h);
        if (BAR_BORDER & BAR_EDGE_RIGHT)
            XFillRectangle(dpy, barpm, bargc, barw - bw, 0, (unsigned)bw, (unsigned)bar_h);
    }

    /* copy double-buffer to bar */
    XCopyArea(dpy, barpm, bar, bargc, 0, 0, (unsigned)barw, (unsigned)bar_h, 0, 0);
    XFlush(dpy);
}

/* scale a fontconfig pattern's size= by ui_scale so `scale=` also
 * enlarges bar text (fractional ok: size=10 @1.5 -> size=15).
 * No size= -> append one based on 10px. Output always NUL-terminated. */
static void scaled_font_pat(const char *pat, char *out, size_t n) {
    if (!pat || !*pat) pat = "monospace:size=10";
    const char *p = strstr(pat, "size=");
    if (!p) {
        snprintf(out, n, "%s:size=%.1f", pat, 10.0 * ui_scale);
        return;
    }
    double sz = strtod(p + 5, NULL);
    if (sz < 1.0 || sz > 128.0) sz = 10.0;
    size_t pre = (size_t)(p + 5 - pat);
    if (pre >= n) pre = n - 1;
    memcpy(out, pat, pre);
    out[pre] = 0;
    const char *q = p + 5;
    while (*q && (isdigit((unsigned char)*q) || *q == '.')) q++;
    snprintf(out + pre, n - pre, "%.1f%s", sz * ui_scale, q);
}
/* (re)apply bar font + colors: call at startup and on config reload.
 * Recreates GC, Xft font/draw/colors so `font =`/color changes apply live.
 * `font` is a fontconfig pattern (e.g. "monospace:size=11"); fallbacks
 * keep the bar readable when the pattern matches nothing. */
void bar_style(void) {
    overview_hide(0);
    static const char *fallbacks[] = { NULL, "monospace:size=10", "monospace", "fixed", NULL };
    if (!bar) return;  /* nothing to (re)style without a bar window */
    Visual *vis = bar_vis;
    Colormap cmap = bar_cmap;
    if (barxd) { XftDrawDestroy(barxd); barxd = NULL; }
    if (barpic) { XRenderFreePicture(dpy, barpic); barpic = None; }
    for (int k = 0; k < BAR_NMASKS && bmasks[k].r; k++) {
        XRenderFreePicture(dpy, bmasks[k].pic);
        XFreePixmap(dpy, bmasks[k].pix);
        bmasks[k].r = 0;
    }
    if (barpm) { XFreePixmap(dpy, barpm); barpm = None; }
    if (barfont) { XftFontClose(dpy, barfont); barfont = NULL; }
    for (int i = 0; i < bar_nfb; i++)
        if (barfont_fbs[i]) XftFontClose(dpy, barfont_fbs[i]);
    bar_nfb = 0;
    text_fb_done = 0; /* lazy text fallbacks reopen on next glyph miss */
    if (barcol_ok) {
        XftColorFree(dpy, vis, cmap, &barcol.bg);
        XftColorFree(dpy, vis, cmap, &barcol.ws_act);
        XftColorFree(dpy, vis, cmap, &barcol.ws_acttx);
        XftColorFree(dpy, vis, cmap, &barcol.ws_occ);
        XftColorFree(dpy, vis, cmap, &barcol.ws_emp);
        XftColorFree(dpy, vis, cmap, &barcol.mode);
        XftColorFree(dpy, vis, cmap, &barcol.title);
        XftColorFree(dpy, vis, cmap, &barcol.sys);
        XftColorFree(dpy, vis, cmap, &barcol.urgent);
        XftColorFree(dpy, vis, cmap, &barcol.sep);
        XftColorFree(dpy, vis, cmap, &barcol.task_act);
        XftColorFree(dpy, vis, cmap, &barcol.task_acttx);
        XftColorFree(dpy, vis, cmap, &barcol.task_text);
        XftColorFree(dpy, vis, cmap, &barcol.acc);
        for (int i = 0; i < 5; i++) XftColorFree(dpy, vis, cmap, &barcol.ico[i]);
        barcol_ok = 0;
    }
    if (bargc) { XFreeGC(dpy, bargc); bargc = NULL; }
    XSetWindowBackground(dpy, bar, bar_bg_pixel());
    bargc = XCreateGC(dpy, bar, 0, NULL);
    if (!bargc) return;
    XSetForeground(dpy, bargc, bpx(BAR_FG));
    XSetBackground(dpy, bargc, bpx(BAR_BG));
    fallbacks[0] = font_name ? font_name : "monospace:size=10";
    char fscaled[256];
    if (ui_scale != 1.0f) {
        scaled_font_pat(fallbacks[0], fscaled, sizeof(fscaled));
        fallbacks[0] = fscaled;
    }
    for (int i = 0; fallbacks[i] && !barfont; i++)
        barfont = XftFontOpenName(dpy, screen, fallbacks[i]);
    /* Eager fallback chain: Nerd Fonts only (main size x ICON_FONT_SCALE,
     * so icons sit level with text) so icons resolve on the very first draw. Text fallbacks
     * (Noto/DejaVu/Sans for VN/symbols) open lazily via ensure_text_fbs()
     * on the first glyph miss — see bar_glyph_font(). NOTE: a custom
     * ico_* glyph living only in a text font falls back to ASCII until the
     * lazy load triggers; the 1s tick redraw then picks the real icon. */
    {
        double base_sz = 10.0;
        if (font_name) {
            const char *pp = strstr(font_name, "size=");
            if (pp) {
                double v = strtod(pp + 5, NULL);
                if (v >= 1.0 && v <= 128.0) base_sz = v;
            }
        }
        char nerd0[96], nerd1[96], nerd2[96];
        double isz = base_sz * (double)ui_scale * ICON_FONT_SCALE;
        /* non-Mono first: its icons are not squeezed into one cell */
        snprintf(nerd0, sizeof(nerd0), "JetBrainsMono Nerd Font:size=%.1f", isz);
        snprintf(nerd1, sizeof(nerd1), "JetBrainsMono Nerd Font Mono:size=%.1f", isz);
        snprintf(nerd2, sizeof(nerd2), "Symbols Nerd Font Mono:size=%.1f", isz);
        const char *fb_cands[] = { nerd0, nerd1, nerd2, NULL };
        for (int i = 0; fb_cands[i] && bar_nfb < 6; i++) {
            XftFont *f = XftFontOpenName(dpy, screen, fb_cands[i]);
            if (f) barfont_fbs[bar_nfb++] = f;
        }
    }
    xft_alloc(BAR_BG, &barcol.bg);
    xft_alloc(h_ws_act ? C_WS_ACT : BAR_ACC, &barcol.ws_act);
    xft_alloc(h_ws_act_tx ? C_WS_ACT_TX : BAR_BG, &barcol.ws_acttx);
    xft_alloc(h_ws_occ ? C_WS_OCC : BAR_FG, &barcol.ws_occ);
    xft_alloc(h_ws_emp ? C_WS_EMP : BAR_DIM, &barcol.ws_emp);
    xft_alloc(h_mode ? C_MODE : BAR_FG, &barcol.mode);
    xft_alloc(h_title ? C_TITLE : BAR_DIM, &barcol.title);
    xft_alloc(h_sys ? C_SYS : BAR_FG, &barcol.sys);
    xft_alloc(h_urgent ? C_URGENT : 0xeb6f92, &barcol.urgent);
    xft_alloc(h_sep ? C_SEP : BAR_DIM, &barcol.sep);
    xft_alloc(h_task_act ? C_TASK_ACT : (h_ws_act ? C_WS_ACT : BAR_ACC), &barcol.task_act);
    xft_alloc(h_task_act_tx ? C_TASK_ACT_TX : (h_ws_act_tx ? C_WS_ACT_TX : BAR_BG), &barcol.task_acttx);
    xft_alloc(h_task_text ? C_TASK_TEXT : (h_title ? C_TITLE : BAR_DIM), &barcol.task_text);
    xft_alloc(BAR_ACC, &barcol.acc);
    for (int i = 0; i < 5; i++) xft_alloc(h_ico[i] ? C_ICO[i] : BAR_ACC, &barcol.ico[i]);
    barcol_ok = 1;
    /* empty region = blur behind the whole bar (dani-comp) */
    Atom blur = XInternAtom(dpy, "_KDE_NET_WM_BLUR_BEHIND_REGION", False);
    if (BAR_BLUR && bar_argb)
        XChangeProperty(dpy, bar, blur, XA_CARDINAL, 32, PropModeReplace, NULL, 0);
    else
        XDeleteProperty(dpy, bar, blur);
    if (BAR_ALPHA < 100 && !bar_has32)
        fprintf(stderr, "daniwm: no 32-bit visual, bar_alpha ignored\n");
    else if ((BAR_ALPHA < 100) != bar_argb)
        fprintf(stderr, "daniwm: restart daniwm to switch the bar between opaque and bar_alpha < 100\n");
    drawbar();
}
