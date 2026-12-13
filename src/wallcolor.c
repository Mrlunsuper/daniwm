/* Bar and border colors from the root wallpaper pixmap. */
#include "wallcolor.h"

#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <math.h>
#include <string.h>

#include "state.h"
#include "xerr.h"

#define NBIN 36 /* 10 degree hue bins */
#define ROWS 64 /* sampled rows of the wallpaper */
#define COLS 96 /* samples per row */

static void rgb2hsv(unsigned long c, double *h, double *s, double *v) {
    double r = ((c >> 16) & 0xff) / 255.0, g = ((c >> 8) & 0xff) / 255.0, b = (c & 0xff) / 255.0;
    double mx = fmax(r, fmax(g, b)), mn = fmin(r, fmin(g, b)), d = mx - mn;
    *v = mx;
    *s = mx > 0 ? d / mx : 0;
    if (d <= 0) { *h = 0; return; }
    if (mx == r) *h = 60 * fmod((g - b) / d + 6, 6);
    else if (mx == g) *h = 60 * ((b - r) / d + 2);
    else *h = 60 * ((r - g) / d + 4);
}

static unsigned long hsv2rgb(double h, double s, double v) {
    double c = v * s, x = c * (1 - fabs(fmod(h / 60, 2) - 1)), m = v - c;
    double r = 0, g = 0, b = 0;
    if (h < 60) { r = c; g = x; }
    else if (h < 120) { r = x; g = c; }
    else if (h < 180) { g = c; b = x; }
    else if (h < 240) { g = x; b = c; }
    else if (h < 300) { r = x; b = c; }
    else { r = c; b = x; }
    return ((unsigned long)lround((r + m) * 255) << 16) |
           ((unsigned long)lround((g + m) * 255) << 8) |
           (unsigned long)lround((b + m) * 255);
}

static double luma(unsigned long c) {
    return (0.2126 * ((c >> 16) & 0xff) + 0.7152 * ((c >> 8) & 0xff) + 0.0722 * (c & 0xff)) / 255.0;
}

/* Bright, saturated color for text and icons; drop saturation on dark hues (blue). */
static unsigned long vivid(double h) {
    double s = 0.62;
    unsigned long c = hsv2rgb(h, s, 0.95);
    while (luma(c) < 0.45 && s > 0.3) { s -= 0.04; c = hsv2rgb(h, s, 0.95); }
    return c;
}

static int bin_dist(int a, int b) {
    int d = a > b ? a - b : b - a;
    return d > NBIN / 2 ? NBIN - d : d;
}

static int argmax(const double *a) {
    int best = 0;
    for (int i = 1; i < NBIN; i++) if (a[i] > a[best]) best = i;
    return best;
}

void wallcolor_palette(const unsigned long *px, size_t n, WallPalette *out) {
    double area[NBIN] = {0}, sat[NBIN] = {0}, viv[NBIN] = {0};
    double sa[NBIN], sv[NBIN];
    size_t nchroma = 0;
    for (size_t i = 0; i < n; i++) {
        double h, s, v;
        rgb2hsv(px[i], &h, &s, &v);
        if (s < 0.15 || v < 0.15) continue;
        int b = (int)(h / 10) % NBIN;
        area[b] += 1; sat[b] += s; viv[b] += s * s * v;
        nchroma++;
    }
    for (int i = 0; i < NBIN; i++) {
        int l = (i + NBIN - 1) % NBIN, r = (i + 1) % NBIN;
        sa[i] = area[l] + 2 * area[i] + area[r];
        sv[i] = viv[l] + 2 * viv[i] + viv[r];
    }

    int gray = nchroma * 33 < n || nchroma == 0; /* under ~3% colored pixels */
    int bb = gray ? 0 : argmax(sa);
    int ab = gray ? 21 : argmax(sv); /* gray wallpaper: blue accent */
    double bh = bb * 10 + 5, ah = ab * 10 + 5;
    double bs = 0;
    if (!gray && area[bb] > 0) {
        bs = 0.5 * sat[bb] / area[bb];
        if (bs < 0.12) bs = 0.12;
        if (bs > 0.30) bs = 0.30;
    }

    out->bg = hsv2rgb(bh, bs, 0.13);
    out->ws_act = hsv2rgb(bh, bs * 0.9, 0.25);
    out->sep = hsv2rgb(bh, bs, 0.19);
    out->border_normal = hsv2rgb(bh, bs, 0.22);
    out->fg = hsv2rgb(bh, bs * 0.2, 0.96);
    out->dim = hsv2rgb(bh, bs * 0.4, 0.62);
    out->ws_emp = hsv2rgb(bh, bs * 0.4, 0.42);
    out->acc = vivid(ah);

    /* Icons: hue peaks of the wallpaper, 30 degrees apart; fill with hues next to the accent. */
    int pick[5], np = 0;
    if (!gray) {
        double left[NBIN], floor = sv[ab] * 0.05;
        memcpy(left, sv, sizeof(left));
        while (np < 5) {
            int b = argmax(left);
            if (left[b] <= floor) break;
            left[b] = 0;
            int ok = 1;
            for (int k = 0; k < np; k++) if (bin_dist(b, pick[k]) < 3) ok = 0;
            if (ok) pick[np++] = b;
        }
    }
    for (int k = 1; np < 5; k++) {
        int b = (ab + (k % 2 ? 1 : -1) * 3 * ((k + 1) / 2) + 2 * NBIN) % NBIN, ok = 1;
        for (int j = 0; j < np; j++) if (bin_dist(b, pick[j]) < 2) ok = 0;
        if (ok || k > NBIN) pick[np++] = b;
    }
    for (int i = 0; i < 5; i++) out->ico[i] = vivid(pick[i] * 10 + 5);
}

static Atom a_rootpmap;

/* Color keys that wallpaper_keep accepts. */
static const char *keys[] = {
    "bar_bg", "bar_fg", "bar_acc", "bar_dim", "border_focus", "border_normal",
    "bar_ws_active", "bar_ws_active_text", "bar_ws_occ", "bar_ws_empty",
    "bar_mode", "bar_title", "bar_sys", "bar_sep",
    "bar_task_active", "bar_task_active_text", "bar_task_text",
    "bar_cpu_icon", "bar_mem_icon", "bar_bat_icon", "bar_vol_icon", "bar_clock_icon",
};

/* 1 if the key is a word in WALLPAPER_KEEP. */
static int in_keep(const char *key) {
    size_t len = strlen(key);
    for (const char *s = WALLPAPER_KEEP; s && *s;) {
        while (*s == ' ' || *s == '\t' || *s == ',') s++;
        size_t w = strcspn(s, " \t,");
        if (w == len && !strncmp(s, key, len)) return 1;
        s += w;
    }
    return 0;
}

int wallcolor_is_atom(Atom a) {
    if (!a_rootpmap) a_rootpmap = XInternAtom(dpy, "_XROOTPMAP_ID", False);
    return a == a_rootpmap;
}

/* Share the bar colors with dani-run: _DANIWM_PALETTE = bg fg acc dim. */
static void publish(void) {
    Atom a = XInternAtom(dpy, "_DANIWM_PALETTE", False);
    if (!WALLPAPER_COLORS) { XDeleteProperty(dpy, root, a); return; }
    long v[4] = { (long)BAR_BG, (long)BAR_FG, (long)BAR_ACC, (long)BAR_DIM };
    XChangeProperty(dpy, root, a, XA_CARDINAL, 32, PropModeReplace, (unsigned char *)v, 4);
}

static Pixmap root_pixmap(void) {
    Atom rt; int rf; unsigned long n = 0, extra = 0;
    unsigned char *data = NULL;
    Pixmap pm = None;
    wallcolor_is_atom(None); /* intern atoms */
    if (XGetWindowProperty(dpy, root, a_rootpmap, 0, 1, False, XA_PIXMAP,
            &rt, &rf, &n, &extra, &data) != Success || !data)
        return None;
    if (rt == XA_PIXMAP && rf == 32 && n == 1) pm = (Pixmap)*(unsigned long *)data;
    XFree(data);
    return pm;
}

static int apply(void) {
    if (!WALLPAPER_COLORS) return 0;
    Pixmap pm = root_pixmap();
    if (pm == None) return 0;

    static unsigned long px[ROWS * COLS];
    size_t n = 0;
    Window rr; int x, y; unsigned w = 0, h = 0, bw, depth = 0;
    trap_errors(dpy);
    /* feh frees old pixmaps: a stale id fails here and we keep the config colors */
    if (XGetGeometry(dpy, pm, &rr, &x, &y, &w, &h, &bw, &depth) && depth >= 24 && w && h) {
        for (int r = 0; r < ROWS; r++) {
            int ry = (int)(((long)h * (2 * r + 1)) / (2 * ROWS));
            XImage *img = XGetImage(dpy, pm, 0, ry, w, 1, AllPlanes, ZPixmap);
            if (!img) break;
            for (int c = 0; c < COLS; c++)
                px[n++] = XGetPixel(img, (int)(((long)w * (2 * c + 1)) / (2 * COLS)), 0) & 0xffffff;
            XDestroyImage(img);
        }
    }
    untrap_errors(dpy);
    if (n < ROWS * COLS / 2) return 0;

    WallPalette p;
    wallcolor_palette(px, n, &p);
    /* fb: the color bar_style shows now, so a kept key that is not set keeps it */
    const struct { const char *key; unsigned long *var; int *set; unsigned long val, fb; } map[] = {
        { "bar_bg", &BAR_BG, NULL, p.bg, 0 },
        { "bar_fg", &BAR_FG, NULL, p.fg, 0 },
        { "bar_acc", &BAR_ACC, NULL, p.acc, 0 },
        { "bar_dim", &BAR_DIM, NULL, p.dim, 0 },
        { "border_focus", &BORDER_FOCUS, NULL, p.acc, 0 },
        { "border_normal", &BORDER_NORMAL, NULL, p.border_normal, 0 },
        { "bar_ws_active", &C_WS_ACT, &h_ws_act, p.ws_act, BAR_ACC },
        { "bar_ws_active_text", &C_WS_ACT_TX, &h_ws_act_tx, 0xffffff, BAR_BG },
        { "bar_ws_occ", &C_WS_OCC, &h_ws_occ, p.fg, BAR_FG },
        { "bar_ws_empty", &C_WS_EMP, &h_ws_emp, p.ws_emp, BAR_DIM },
        { "bar_mode", &C_MODE, &h_mode, p.fg, BAR_FG },
        { "bar_title", &C_TITLE, &h_title, p.fg, BAR_DIM },
        { "bar_sys", &C_SYS, &h_sys, p.fg, BAR_FG },
        { "bar_sep", &C_SEP, &h_sep, p.sep, BAR_DIM },
        { "bar_task_active", &C_TASK_ACT, &h_task_act, p.ws_act, h_ws_act ? C_WS_ACT : BAR_ACC },
        { "bar_task_active_text", &C_TASK_ACT_TX, &h_task_act_tx, 0xffffff, h_ws_act_tx ? C_WS_ACT_TX : BAR_BG },
        { "bar_task_text", &C_TASK_TEXT, &h_task_text, p.dim, h_title ? C_TITLE : BAR_DIM },
        { "bar_cpu_icon", &C_ICO[0], &h_ico[0], p.ico[0], BAR_ACC },
        { "bar_mem_icon", &C_ICO[1], &h_ico[1], p.ico[1], BAR_ACC },
        { "bar_bat_icon", &C_ICO[2], &h_ico[2], p.ico[2], BAR_ACC },
        { "bar_vol_icon", &C_ICO[3], &h_ico[3], p.ico[3], BAR_ACC },
        { "bar_clock_icon", &C_ICO[4], &h_ico[4], p.ico[4], BAR_ACC },
    };
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
        if (in_keep(map[i].key)) { /* wallpaper_keep: config value stays */
            if (map[i].set && !*map[i].set) { *map[i].var = map[i].fb; *map[i].set = 1; }
            continue;
        }
        *map[i].var = map[i].val;
        if (map[i].set) *map[i].set = 1;
    }
    return 1;
}

int wallcolor_apply(void) {
    int ok = apply();
    publish();
    return ok;
}

int wallcolor_key_ok(const char *key) {
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
        if (!strcmp(key, keys[i])) return 1;
    return 0;
}
