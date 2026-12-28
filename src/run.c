/* run.c - dani-run: rofi replacement for daniwm (drun + fav + power).
 * Single file, Xlib + Xft, no extra deps beyond the current Makefile.
 *
 *   dani-run            default drun: vertical fuzzy list
 *   dani-run --fav      favorite apps: icon grid (filterable via input)
 *   dani-run --power    power menu: icon grid (reuses fav UI)
 *   dani-run --list     dump "Name<TAB>Exec" to stdout, no X (test/headless)
 *
 * Config: $XDG_CONFIG_HOME/daniwm/run.config, fallback ~/.config/daniwm/run.config
 * (symlink from the repo resolves itself). key = value, # comment. app=/power= can
 * repeat over lines; the first line clears the defaults (like daniwm bind/rule).
 *
 *   font = SpaceMono Nerd Font:size=11
 *   cols = 5
 *   lines = 2         (requested grid rows, 1..16; paginated to fit screen)
 *   drun_lines = 12     (rows in the drun list)
 *   width = 800         (drun window width)
 *   cell_w = 136        (fav/power grid cell width, 32..240)
 *   cell_h = 112        (fav/power grid cell height)
 *   input_h = 44        (input band height)
 *   padding = 0         (inner margin, all sides: top/right/bottom/left)
 *   padding_top/right/bottom/left = N   (per-side override of padding)
 *   drun_padding*  / grid_padding* = N  (per-mode override for drun | grid)
 *   row_gap = 6         (vertical gap between drun rows)
 *   cell_gap = 6        (gap between grid cells, both axes)
 *   cell_gap_x / cell_gap_y = N         (per-axis override of cell_gap)
 *   margin = 12         (left/right margin of the selection pill)
 *   text_pad = 14       (inner gap between drun text and the pill border)
 *   drun_icons = 1      (0/1: real icon-theme PNG icon next to each .desktop app)
 *   icon_theme =        (optional: icon theme name; default = GTK theme)
 *   app = <icon>;<name>;<cmd>      (split only on the first 2 ';', cmd keeps spaces)
 *   power = <icon>;<name>;<cmd>
 *
 * Empty icon -> use the first letter of the name. cmd runs via wordexp like menucmd.
 * Theme (bg/fg/acc/dim + font fallback) is read from the daniwm config, run.config
 * `font` takes precedence when set.
 */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <X11/Xft/Xft.h>
#include <X11/keysym.h>

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <locale.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/file.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <time.h>
#include <sys/wait.h>
#include <unistd.h>
#include <wordexp.h>
#include <X11/extensions/Xinerama.h>
#include "font-fallback.h"

/* Rosé Pine Main (same as the daniwm defaults in config) */
#define DEF_BG  0x191724
#define DEF_FG  0xe0def4
#define DEF_ACC 0xc4a7e7
#define DEF_DIM 0x6e6a86

#define MAXQ 16384
#define HIST_MAX 200

typedef enum { MODE_DRUN, MODE_FAV, MODE_POWER, MODE_CALC, MODE_TRANSLATE } Mode;

typedef struct {
    char *name;     /* display name */
    char *exec;     /* command to run (%f stripped, wrapped in term if needed) */
    char *icon;     /* Nerd glyph (may be "" = use first letter) */
    int terminal;   /* .desktop Terminal=true (wrapped at load time) */
    int hist;       /* usage count (history) */
    int score;      /* fuzzy score for the current query */
} Entry;

/* ---- config ---- */
static char font_pat[256] = "";
static int opt_cols = 5, opt_lines = 2;
static int power_cols = -1, power_lines = -1, power_cell_w = -1, power_cell_h = -1;
#ifdef HAVE_CAIRO
static char icon_theme[64];
#endif

static Entry *entries = NULL;
static unsigned nentries = 0, capentries = 0;

static int saw_app = 0, saw_power = 0;
static Entry *fav = NULL, *power = NULL;
static unsigned nfav = 0, capfav = 0, npower = 0, cappower = 0;

/* theme read from the daniwm config (run.config `font` may override) */
static unsigned long T_BG = DEF_BG, T_FG = DEF_FG, T_ACC = DEF_ACC, T_DIM = DEF_DIM;
static int T_WALL; /* wallpaper_colors in the daniwm config */
static char T_FONT[256] = "";

/* ---- X ---- */
static Display *dpy;
static int screen;
static Window win;
static GC gc;
static XftDraw *xd;
static XftFont *f_main, *f_big;
static XftFont *fbs[FONT_FALLBACKS];
static int nfb;
static XftColor c_bg, c_fg, c_acc, c_dim;
static XftColor c_band, c_div, c_sel, c_selout;
/* macOS system colors, same family as the bar icons: icon tiles + power tints */
enum { PAL_BLUE, PAL_PURPLE, PAL_RED, PAL_ORANGE, PAL_YELLOW, PAL_GREEN, PAL_TEAL, PAL_INDIGO, NPAL };
static const unsigned long pal_hex[NPAL] = {
    0x0A84FF, 0xBF5AF2, 0xFF453A, 0xFF9F0A, 0xFFD60A, 0x30D158, 0x64D2FF, 0x5E5CE6,
};
static XftColor c_pal[NPAL];
static int opt_width = 560; /* drun window width */
static int opt_drun_icons = 1; /* Nerd glyph per .desktop app in the drun list */
static int opt_opacity = 100; /* window opacity %, _NET_WM_WINDOW_OPACITY (100 = opaque).
                               * Default opaque: semi-transparency washes out whatever sits
                               * behind the launcher (tray, terminal) and looks like a bug. */
static XIM xim;
static XIC xic;
static int WW, HH;
static int input_h = 44, row_h = 34, list_rows = 8; /* drun_lines */
static int cell_w = 136, cell_h = 112;
static int footer_h = 26;
/* spacing (all configurable):
 *   pad_t/pad_r/pad_b/pad_l = inner window margin per side
 *   row_gap   = vertical gap between drun rows
 *   cell_gap_x/cell_gap_y = horizontal/vertical gap between grid cells
 *   margin    = left/right margin of the selection pill (drun)
 *   text_pad  = inner gap between drun text and the pill border */
static int opt_pad_t = 0, opt_pad_r = 0, opt_pad_b = 0, opt_pad_l = 0;
/* per-mode padding overrides (default -1 = fall back to opt_pad_*):
 * drun_padding* applies to MODE_DRUN, grid_padding* to MODE_FAV/MODE_POWER. */
static int drun_pad_t = -1, drun_pad_r = -1, drun_pad_b = -1, drun_pad_l = -1;
static int grid_pad_t = -1, grid_pad_r = -1, grid_pad_b = -1, grid_pad_l = -1;
static int opt_row_gap = 6, opt_cell_gap_x = 0, opt_cell_gap_y = 6, opt_margin = 12;
static int opt_text_pad = 14; /* drun text inset inside the pill (both sides) */

/* ---- state ---- */
static Mode mode = MODE_DRUN;
static char query[MAXQ];
static int qlen;
static int *filt;
static int nfilt, capfilt;
static int sel, scroll;
static char run_err[160]; /* why the last launch or paste failed, shown in the footer */

/* ============ helpers ============ */
static char *xstrdup(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s) + 1;
    char *p = malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}
static char *trim(char *s) {
    while (*s && isspace((unsigned char)*s)) s++;
    char *e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) *--e = 0;
    return s;
}
/* Comments start at an unquoted # after whitespace. Keep colors, URL
 * fragments and quoted/escaped command arguments intact. */
static void strip_comment(char *v) {
    int quote = 0;
    if (!v) return;
    for (char *p = v; *p; p++) {
        if (*p == '\\' && quote != '\'' && p[1]) { p++; continue; }
        if ((*p == '\'' || *p == '"') && (!quote || quote == *p)) {
            quote = quote ? 0 : *p;
        } else if (*p == '#' && !quote && p > v && isspace((unsigned char)p[-1])) {
            *p = 0; trim(v); break;
        }
    }
}
static int parse_hex(const char *s, unsigned long *out) {
    char *e = NULL;
    unsigned long v;
    while (isspace((unsigned char)*s)) s++;
    if (*s == '#') s++;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    if (!*s) return 0;
    v = strtoul(s, &e, 16);
    if (!e || *e) return 0;
    *out = v & 0xffffff;
    return 1;
}
static int push_entry_vec(Entry **vec, unsigned *n, unsigned *cap,
        char *name, char *exec, char *icon) {
    Entry *nv;
    if (*n == *cap) {
        unsigned nc = *cap ? *cap * 2 : 16;
        nv = realloc(*vec, nc * sizeof(**vec));
        if (!nv) { free(name); free(exec); free(icon); return 0; }
        *vec = nv; *cap = nc;
    }
    (*vec)[*n].name = name;
    (*vec)[*n].exec = exec;
    (*vec)[*n].icon = icon ? icon : xstrdup("");
    (*vec)[*n].terminal = 0;
    (*vec)[*n].hist = 0;
    (*vec)[*n].score = 0;
    (*n)++;
    return 1;
}
/* triple "icon;name;cmd": split only on the first 2 ';'. 1 ';' -> empty icon. */
static int parse_triple(const char *val, char **icon, char **name, char **cmd) {
    const char *s1, *s2;
    char *a, *b, *c;
    *icon = *name = *cmd = NULL;
    s1 = strchr(val, ';');
    if (!s1) return 0;
    s2 = strchr(s1 + 1, ';');
    if (!s2) {
        /* "name;cmd", empty icon */
        a = xstrdup("");
        b = malloc((size_t)(s1 - val) + 1);
        if (!a || !b) { free(a); free(b); return 0; }
        memcpy(b, val, (size_t)(s1 - val));
        b[s1 - val] = 0;
        c = xstrdup(s1 + 1);
        if (!c) { free(a); free(b); return 0; }
    } else {
        a = malloc((size_t)(s1 - val) + 1);
        b = malloc((size_t)(s2 - s1));
        if (!a || !b) { free(a); free(b); return 0; }
        memcpy(a, val, (size_t)(s1 - val));
        a[s1 - val] = 0;
        memcpy(b, s1 + 1, (size_t)(s2 - s1 - 1));
        b[s2 - s1 - 1] = 0;
        c = xstrdup(s2 + 1);
        if (!c) { free(a); free(b); return 0; }
    }
    {
        char *ta = trim(a), *tb = trim(b), *tc = trim(c);
        if (!*tb || !*tc) { free(a); free(b); free(c); return 0; }
        *icon = xstrdup(ta);
        *name = xstrdup(tb);
        *cmd = xstrdup(tc);
        free(a); free(b); free(c);
        if (!*icon || !*name || !*cmd) {
            free(*icon); free(*name); free(*cmd);
            *icon = *name = *cmd = NULL;
            return 0;
        }
    }
    return 1;
}

/* ============ defaults (cleared when the config has its first app=/power= line) ============ */
/* after load_run_config(): merge per-mode padding overrides into opt_pad_*.
 * drun_padding* wins for MODE_DRUN, grid_padding* for fav/power; the plain
 * padding* keys act as the base for every mode. */
static void resolve_padding(void) {
    if (mode == MODE_DRUN) {
        if (drun_pad_t >= 0) opt_pad_t = drun_pad_t;
        if (drun_pad_r >= 0) opt_pad_r = drun_pad_r;
        if (drun_pad_b >= 0) opt_pad_b = drun_pad_b;
        if (drun_pad_l >= 0) opt_pad_l = drun_pad_l;
    } else if (mode == MODE_FAV || mode == MODE_POWER) {
        if (grid_pad_t >= 0) opt_pad_t = grid_pad_t;
        if (grid_pad_r >= 0) opt_pad_r = grid_pad_r;
        if (grid_pad_b >= 0) opt_pad_b = grid_pad_b;
        if (grid_pad_l >= 0) opt_pad_l = grid_pad_l;
    }
}
static void defaults(void) {
    char *a, *b, *c;
    a = xstrdup(""); b = xstrdup("Firefox"); c = xstrdup("firefox");
    if (a && b && c) push_entry_vec(&fav, &nfav, &capfav, b, c, a);
    else { free(a); free(b); free(c); }
    a = xstrdup(""); b = xstrdup("Terminal"); c = xstrdup("alacritty");
    if (a && b && c) push_entry_vec(&fav, &nfav, &capfav, b, c, a);
    else { free(a); free(b); free(c); }
    a = xstrdup(""); b = xstrdup("Files"); c = xstrdup("thunar");
    if (a && b && c) push_entry_vec(&fav, &nfav, &capfav, b, c, a);
    else { free(a); free(b); free(c); }
    a = xstrdup(""); b = xstrdup("Lock"); c = xstrdup("loginctl lock-session");
    if (a && b && c) push_entry_vec(&power, &npower, &cappower, b, c, a);
    else { free(a); free(b); free(c); }
    a = xstrdup(""); b = xstrdup("Logout"); c = xstrdup("pkill daniwm");
    if (a && b && c) push_entry_vec(&power, &npower, &cappower, b, c, a);
    else { free(a); free(b); free(c); }
    a = xstrdup(""); b = xstrdup("Reboot"); c = xstrdup("systemctl reboot");
    if (a && b && c) push_entry_vec(&power, &npower, &cappower, b, c, a);
    else { free(a); free(b); free(c); }
    a = xstrdup(""); b = xstrdup("Off"); c = xstrdup("systemctl poweroff");
    if (a && b && c) push_entry_vec(&power, &npower, &cappower, b, c, a);
    else { free(a); free(b); free(c); }
}

/* ============ config paths ============ */
static void run_config_path(char *out, size_t n) {
    const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
    if (xdg && *xdg) snprintf(out, n, "%s/daniwm/run.config", xdg);
    else if (home && *home) snprintf(out, n, "%s/.config/daniwm/run.config", home);
    else snprintf(out, n, "%s", "");
}
static void wm_config_path(char *out, size_t n) {
    const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
    if (xdg && *xdg) snprintf(out, n, "%s/daniwm/config", xdg);
    else if (home && *home) snprintf(out, n, "%s/.config/daniwm/config", home);
    else snprintf(out, n, "%s", "");
}
/* read 5 theme keys from the daniwm config: bar_bg/fg/acc/dim + font */
static void load_wm_theme(void) {
    char path[1024], line[1024];
    FILE *f;
    wm_config_path(path, sizeof(path));
    if (!path[0]) return;
    f = fopen(path, "r");
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        char *s = trim(line), *eq, *k, *v;
        unsigned long h;
        if (!*s || *s == '#' || *s == ';') continue;
        eq = strchr(s, '=');
        if (!eq) continue;
        *eq = 0;
        k = trim(s); v = trim(eq + 1);
        for (char *p = k; *p; p++) *p = (char)tolower((unsigned char)*p);
        strip_comment(v);
        if (!strcmp(k, "bar_bg") && parse_hex(v, &h)) T_BG = h;
        else if (!strcmp(k, "bar_fg") && parse_hex(v, &h)) T_FG = h;
        else if (!strcmp(k, "bar_acc") && parse_hex(v, &h)) T_ACC = h;
        else if (!strcmp(k, "bar_dim") && parse_hex(v, &h)) T_DIM = h;
        else if (!strcmp(k, "font") && *v) snprintf(T_FONT, sizeof(T_FONT), "%.255s", v);
        else if (!strcmp(k, "wallpaper_colors")) {
            if (!strcasecmp(v, "1") || !strcasecmp(v, "true") || !strcasecmp(v, "yes") || !strcasecmp(v, "on")) T_WALL = 1;
            else if (!strcasecmp(v, "0") || !strcasecmp(v, "false") || !strcasecmp(v, "no") || !strcasecmp(v, "off")) T_WALL = 0;
        }
    }
    fclose(f);
}
/* wallpaper colors from daniwm (wallpaper_colors = 1): bg fg acc dim */
static void load_wm_palette(void) {
    Atom a = XInternAtom(dpy, "_DANIWM_PALETTE", True), rt;
    int rf; unsigned long n = 0, extra = 0;
    unsigned char *data = NULL;
    if (!T_WALL || a == None) return;
    if (XGetWindowProperty(dpy, RootWindow(dpy, screen), a, 0, 4, False, XA_CARDINAL,
            &rt, &rf, &n, &extra, &data) != Success || !data)
        return;
    if (rt == XA_CARDINAL && rf == 32 && n == 4) {
        unsigned long *v = (unsigned long *)data;
        T_BG = v[0] & 0xffffff; T_FG = v[1] & 0xffffff;
        T_ACC = v[2] & 0xffffff; T_DIM = v[3] & 0xffffff;
    }
    XFree(data);
}
static int valid_run_number(const char *key, const char *value) {
    static const struct { const char *key; long min, max; } limits[] = {
        { "power_cols", 1, 9 },
        { "power_lines", 1, 16 },
        { "power_cell_w", 32, 240 },
        { "power_cell_h", 48, 200 },
        { "cols", 1, 9 },
        { "lines", 1, 16 },
        { "drun_lines", 3, 16 },
        { "width", 320, 1200 },
        { "cell_w", 32, 240 },
        { "cell_h", 48, 200 },
        { "input_h", 24, 96 },
        { "footer_h", 20, 96 },
        { "opacity", 1, 100 },
        { "drun_icons", 0, 1 },
        { "row_gap", 0, 32 },
        { "padding", 0, 64 },
        { "padding_top", 0, 64 },
        { "padding_right", 0, 64 },
        { "padding_bottom", 0, 64 },
        { "padding_left", 0, 64 },
        { "drun_padding", 0, 64 },
        { "drun_padding_top", 0, 64 },
        { "drun_padding_right", 0, 64 },
        { "drun_padding_bottom", 0, 64 },
        { "drun_padding_left", 0, 64 },
        { "grid_padding", 0, 64 },
        { "grid_padding_top", 0, 64 },
        { "grid_padding_right", 0, 64 },
        { "grid_padding_bottom", 0, 64 },
        { "grid_padding_left", 0, 64 },
        { "cell_gap", 0, 64 },
        { "cell_gap_x", 0, 64 },
        { "cell_gap_y", 0, 64 },
        { "margin", 0, 64 },
        { "text_pad", 0, 64 },
    };
    for (size_t i = 0; i < sizeof(limits) / sizeof(limits[0]); i++) {
        if (strcmp(key, limits[i].key)) continue;
        char *end;
        errno = 0;
        long n = strtol(value, &end, 10);
        if (errno || end == value || *end || n < limits[i].min || n > limits[i].max) {
            fprintf(stderr, "dani-run: invalid %s='%s' (expected %ld..%ld); keeping default\n",
                    key, value, limits[i].min, limits[i].max);
            return 0;
        }
    }
    return 1;
}
static void load_run_config(void) {
    char path[1024], line[1024];
    FILE *f;
    long v;
    run_config_path(path, sizeof(path));
    if (!path[0]) return;
    f = fopen(path, "r");
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        char *s = trim(line), *eq, *k, *vv;
        if (!*s || *s == '#' || *s == ';') continue;
        eq = strchr(s, '=');
        if (!eq) continue;
        *eq = 0;
        k = trim(s); vv = trim(eq + 1);
        for (char *p = k; *p; p++) *p = (char)tolower((unsigned char)*p);
        strip_comment(vv);
        if (!valid_run_number(k, vv)) continue;
        if (!strcmp(k, "font")) {
            if (*vv) snprintf(font_pat, sizeof(font_pat), "%.255s", vv);
        } else if (!strcmp(k, "power_cols")) {
            power_cols = (int)strtol(vv, NULL, 10);
        } else if (!strcmp(k, "power_lines")) {
            power_lines = (int)strtol(vv, NULL, 10);
        } else if (!strcmp(k, "power_cell_w")) {
            power_cell_w = (int)strtol(vv, NULL, 10);
        } else if (!strcmp(k, "power_cell_h")) {
            power_cell_h = (int)strtol(vv, NULL, 10);
        } else if (!strcmp(k, "cols")) {
            v = strtol(vv, NULL, 10);
            if (v >= 1 && v <= 9) opt_cols = (int)v;
        } else if (!strcmp(k, "lines")) {
            v = strtol(vv, NULL, 10);
            if (v >= 1 && v <= 16) opt_lines = (int)v;
        } else if (!strcmp(k, "drun_lines")) {
            v = strtol(vv, NULL, 10);
            if (v >= 3 && v <= 16) list_rows = (int)v;
        } else if (!strcmp(k, "width")) {
            v = strtol(vv, NULL, 10);
            if (v >= 320 && v <= 1200) opt_width = (int)v;
        } else if (!strcmp(k, "cell_w")) {
            v = strtol(vv, NULL, 10);
            if (v >= 32 && v <= 240) cell_w = (int)v;
        } else if (!strcmp(k, "cell_h")) {
            v = strtol(vv, NULL, 10);
            if (v >= 48 && v <= 200) cell_h = (int)v;
        } else if (!strcmp(k, "drun_icons")) {
            long iv = strtol(vv, NULL, 10);
            opt_drun_icons = iv != 0;
        } else if (!strcmp(k, "opacity")) {
            v = strtol(vv, NULL, 10);
            if (v >= 1 && v <= 100) opt_opacity = (int)v;
        } else if (!strcmp(k, "padding")) {
            v = strtol(vv, NULL, 10);
            if (v >= 0 && v <= 64)
                opt_pad_t = opt_pad_r = opt_pad_b = opt_pad_l = (int)v;
        } else if (!strcmp(k, "padding_top")) {
            v = strtol(vv, NULL, 10);
            if (v >= 0 && v <= 64) opt_pad_t = (int)v;
        } else if (!strcmp(k, "padding_right")) {
            v = strtol(vv, NULL, 10);
            if (v >= 0 && v <= 64) opt_pad_r = (int)v;
        } else if (!strcmp(k, "padding_bottom")) {
            v = strtol(vv, NULL, 10);
            if (v >= 0 && v <= 64) opt_pad_b = (int)v;
        } else if (!strcmp(k, "padding_left")) {
            v = strtol(vv, NULL, 10);
            if (v >= 0 && v <= 64) opt_pad_l = (int)v;
        } else if (!strcmp(k, "drun_padding")) {
            v = strtol(vv, NULL, 10);
            if (v >= 0 && v <= 64)
                drun_pad_t = drun_pad_r = drun_pad_b = drun_pad_l = (int)v;
        } else if (!strcmp(k, "drun_padding_top")) {
            v = strtol(vv, NULL, 10);
            if (v >= 0 && v <= 64) drun_pad_t = (int)v;
        } else if (!strcmp(k, "drun_padding_right")) {
            v = strtol(vv, NULL, 10);
            if (v >= 0 && v <= 64) drun_pad_r = (int)v;
        } else if (!strcmp(k, "drun_padding_bottom")) {
            v = strtol(vv, NULL, 10);
            if (v >= 0 && v <= 64) drun_pad_b = (int)v;
        } else if (!strcmp(k, "drun_padding_left")) {
            v = strtol(vv, NULL, 10);
            if (v >= 0 && v <= 64) drun_pad_l = (int)v;
        } else if (!strcmp(k, "grid_padding")) {
            v = strtol(vv, NULL, 10);
            if (v >= 0 && v <= 64)
                grid_pad_t = grid_pad_r = grid_pad_b = grid_pad_l = (int)v;
        } else if (!strcmp(k, "grid_padding_top")) {
            v = strtol(vv, NULL, 10);
            if (v >= 0 && v <= 64) grid_pad_t = (int)v;
        } else if (!strcmp(k, "grid_padding_right")) {
            v = strtol(vv, NULL, 10);
            if (v >= 0 && v <= 64) grid_pad_r = (int)v;
        } else if (!strcmp(k, "grid_padding_bottom")) {
            v = strtol(vv, NULL, 10);
            if (v >= 0 && v <= 64) grid_pad_b = (int)v;
        } else if (!strcmp(k, "grid_padding_left")) {
            v = strtol(vv, NULL, 10);
            if (v >= 0 && v <= 64) grid_pad_l = (int)v;
        } else if (!strcmp(k, "row_gap")) {
            v = strtol(vv, NULL, 10);
            if (v >= 0 && v <= 32) opt_row_gap = (int)v;
        } else if (!strcmp(k, "cell_gap")) {
            v = strtol(vv, NULL, 10);
            if (v >= 0 && v <= 64) opt_cell_gap_x = opt_cell_gap_y = (int)v;
        } else if (!strcmp(k, "cell_gap_x")) {
            v = strtol(vv, NULL, 10);
            if (v >= 0 && v <= 64) opt_cell_gap_x = (int)v;
        } else if (!strcmp(k, "cell_gap_y")) {
            v = strtol(vv, NULL, 10);
            if (v >= 0 && v <= 64) opt_cell_gap_y = (int)v;
        } else if (!strcmp(k, "margin")) {
            v = strtol(vv, NULL, 10);
            if (v >= 0 && v <= 64) opt_margin = (int)v;
        } else if (!strcmp(k, "text_pad")) {
            v = strtol(vv, NULL, 10);
            if (v >= 0 && v <= 64) opt_text_pad = (int)v;
        } else if (!strcmp(k, "footer_h")) {
            footer_h = (int)strtol(vv, NULL, 10);
        } else if (!strcmp(k, "input_h")) {
            v = strtol(vv, NULL, 10);
            if (v >= 24 && v <= 96) input_h = (int)v;
#ifdef HAVE_CAIRO
        } else if (!strcmp(k, "icon_theme")) {
            if (*vv) snprintf(icon_theme, sizeof(icon_theme), "%.63s", vv);
#endif
        } else if (!strcmp(k, "app")) {
            char *ic, *nm, *cm;
            if (!parse_triple(vv, &ic, &nm, &cm)) {
                fprintf(stderr, "dani-run: bad app '%s' (want icon;name;cmd)\n", vv);
                continue;
            }
            if (!saw_app) {
                for (unsigned i = 0; i < nfav; i++) {
                    free(fav[i].name); free(fav[i].exec); free(fav[i].icon);
                }
                nfav = 0; saw_app = 1;
            }
            push_entry_vec(&fav, &nfav, &capfav, nm, cm, ic);
        } else if (!strcmp(k, "power")) {
            char *ic, *nm, *cm;
            if (!parse_triple(vv, &ic, &nm, &cm)) {
                fprintf(stderr, "dani-run: bad power '%s' (want icon;name;cmd)\n", vv);
                continue;
            }
            if (!saw_power) {
                for (unsigned i = 0; i < npower; i++) {
                    free(power[i].name); free(power[i].exec); free(power[i].icon);
                }
                npower = 0; saw_power = 1;
            }
            push_entry_vec(&power, &npower, &cappower, nm, cm, ic);
        }
    }
    fclose(f);
}

/* ============ .desktop scan (drun) ============ */
/* Desktop Exec is NOT shell syntax. Parse into literal arguments, expand
 * supported field codes, then serialize with single quotes for launch().
 * No variable, tilde, glob or command substitution can survive serialization. */
typedef struct { char **v; size_t n, cap; } Args;
static void args_free(Args *a) {
    for (size_t i = 0; i < a->n; i++) free(a->v[i]);
    free(a->v); memset(a, 0, sizeof(*a));
}
static int args_add(Args *a, const char *s) {
    if (a->n + 1 >= a->cap) {
        size_t cap = a->cap ? a->cap * 2 : 8;
        char **v = realloc(a->v, cap * sizeof(*v));
        if (!v) return 0;
        a->v = v; a->cap = cap;
    }
    char *copy = xstrdup(s);
    if (!copy) return 0;
    a->v[a->n++] = copy; a->v[a->n] = NULL;
    return 1;
}
static char *desktop_unescape(const char *src) {
    char *out = malloc(strlen(src) + 1), *d;
    if (!out) return NULL;
    d = out;
    for (; *src; src++) {
        if (*src == '\\' && src[1]) {
            src++;
            switch (*src) {
            case 's': *d++ = ' '; break;
            case 'n': *d++ = '\n'; break;
            case 't': *d++ = '\t'; break;
            case 'r': *d++ = '\r'; break;
            case '\\': *d++ = '\\'; break;
            default: *d++ = '\\'; *d++ = *src; break;
            }
        } else *d++ = *src;
    }
    *d = 0;
    return out;
}
static char *desktop_exec(const char *src, const char *name,
                          const char *path, const char *icon) {
    Args tokens = {0}, args = {0};
    char *raw = desktop_unescape(src), *buf = NULL, *result = NULL;
    if (!raw) return NULL;
    buf = malloc(strlen(raw) + 1);
    if (!buf) goto done;
    const char *p = raw;
    while (*p) {
        while (isspace((unsigned char)*p)) p++;
        if (!*p) break;
        size_t k = 0;
        int quoted = 0;
        while (*p && (quoted || !isspace((unsigned char)*p))) {
            if (*p == '"') { quoted = !quoted; p++; }
            else if (*p == '\\' && p[1]) { p++; buf[k++] = *p++; }
            else buf[k++] = *p++;
        }
        if (quoted) goto done;
        buf[k] = 0;
        if (!args_add(&tokens, buf)) goto done;
    }
    for (size_t i = 0; i < tokens.n; i++) {
        const char *t = tokens.v[i];
        if (!strcmp(t, "%c")) { if (!args_add(&args, name)) goto done; }
        else if (!strcmp(t, "%k")) { if (!args_add(&args, path)) goto done; }
        else if (!strcmp(t, "%i")) {
            if (icon && *icon && (!args_add(&args, "--icon") || !args_add(&args, icon))) goto done;
        } else if (!strcmp(t, "%f") || !strcmp(t, "%F") ||
                   !strcmp(t, "%u") || !strcmp(t, "%U") ||
                   !strcmp(t, "%d") || !strcmp(t, "%D") ||
                   !strcmp(t, "%n") || !strcmp(t, "%N") ||
                   !strcmp(t, "%v") || !strcmp(t, "%m")) {
            /* No files/URLs supplied by this launcher; obsolete fields omitted. */
        } else {
            size_t k = 0;
            for (size_t j = 0; t[j]; j++) {
                if (t[j] == '%') {
                    if (t[j + 1] != '%') goto done; /* invalid/embedded field */
                    j++;
                }
                buf[k++] = t[j];
            }
            buf[k] = 0;
            if (!args_add(&args, buf)) goto done;
        }
    }
    if (!args.n || !*args.v[0]) goto done;
    size_t size = 1;
    for (size_t i = 0; i < args.n; i++) size += strlen(args.v[i]) * 4 + 3;
    result = malloc(size);
    if (result) {
        char *d = result;
        for (size_t i = 0; i < args.n; i++) {
            if (i) *d++ = ' ';
            *d++ = '\'';
            for (const char *q = args.v[i]; *q; q++) {
                if (*q == '\'') { memcpy(d, "'\\''", 4); d += 4; }
                else *d++ = *q;
            }
            *d++ = '\'';
        }
        *d = 0;
    }
done:
    free(buf); free(raw); args_free(&tokens); args_free(&args);
    return result;
}

static Args desktop_ids;
/* IDs are reserved before filtering so a user's Hidden=true masks system apps. */
static int reserve_desktop_id(const char *id) {
    for (size_t i = 0; i < desktop_ids.n; i++)
        if (!strcmp(desktop_ids.v[i], id)) return 0;
    return args_add(&desktop_ids, id);
}
static void scan_desktop(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return;
    char *line = NULL, *name = NULL, *localized = NULL, *exec = NULL, *icon = NULL;
    size_t cap = 0;
    int section = 0, application = 0, terminal = 0, hidden = 0, best_locale = 0;
    char locale[128];
    snprintf(locale, sizeof(locale), "%s", setlocale(LC_MESSAGES, NULL));
    /* Desktop locale keys omit the codeset, retaining an optional modifier. */
    char *dot = strchr(locale, '.');
    if (dot) {
        char *modifier = strchr(dot, '@');
        if (modifier) memmove(dot, modifier, strlen(modifier) + 1);
        else *dot = 0;
    }
    while (getline(&line, &cap, f) >= 0) {
        char *s = trim(line);
        if (*s == '[') { section = !strcmp(s, "[Desktop Entry]"); continue; }
        if (!section || !*s || *s == '#') continue;
        char *eq = strchr(s, '=');
        if (!eq) continue;
        *eq++ = 0;
        char *key = trim(s), *value = trim(eq);
        if (!strcmp(key, "Name") && !name) name = desktop_unescape(value);
        else if (!strncmp(key, "Name[", 5)) {
            char *end = strchr(key + 5, ']');
            if (end && !end[1]) {
                *end = 0;
                char *tag = key + 5;
                size_t language = strcspn(locale, "_@");
                int rank = !strcmp(tag, locale) ? 3 :
                    (strlen(tag) == language && !strncmp(tag, locale, language) ? 1 : 0);
                /* country fallback for language_COUNTRY@modifier */
                char *modifier = strchr(locale, '@');
                if (modifier && strlen(tag) == (size_t)(modifier - locale) &&
                    !strncmp(tag, locale, (size_t)(modifier - locale))) rank = 2;
                if (rank > best_locale) {
                    char *copy = desktop_unescape(value);
                    if (copy) { free(localized); localized = copy; best_locale = rank; }
                }
            }
        } else if (!strcmp(key, "Exec") && !exec) exec = xstrdup(value);
        else if (!strcmp(key, "Icon") && !icon) icon = desktop_unescape(value);
        else if (!strcmp(key, "Type")) application = !strcmp(value, "Application");
        else if (!strcmp(key, "Terminal")) terminal = !strcasecmp(value, "true");
        else if (!strcmp(key, "Hidden") || !strcmp(key, "NoDisplay"))
            hidden |= !strcasecmp(value, "true");
    }
    free(line); fclose(f);
    if (localized) { free(name); name = localized; }
    if (application && !hidden && name && *name && exec && *exec) {
        char *ce = desktop_exec(exec, name, path, icon);
        if (ce && terminal) {
            const char *te = getenv("TERMINAL");
            if (!te || !*te) te = "alacritty";
            size_t size = strlen(te) + strlen(ce) + 5;
            char *wrapped = malloc(size);
            if (wrapped) snprintf(wrapped, size, "%s -e %s", te, ce);
            free(ce); ce = wrapped;
        }
        if (ce) {
            /* push owns the strings on success and failure. */
            if (push_entry_vec(&entries, &nentries, &capentries, name, ce, icon))
                entries[nentries - 1].terminal = terminal;
            name = icon = NULL;
        }
    }
    free(name); free(exec); free(icon);
}
/* A FIFO or device would block or never end. */
static int is_regular(const char *path) {
    struct stat st;
    return !stat(path, &st) && S_ISREG(st.st_mode);
}
static void scan_dir(const char *dir, const char *prefix, unsigned depth) {
    if (depth > 32) return;
    DIR *dp = opendir(dir);
    if (!dp) return;
    struct dirent *de;
    while ((de = readdir(dp))) {
        if (de->d_name[0] == '.') continue;
        char path[4096], id[4096];
        if (snprintf(path, sizeof(path), "%s/%s", dir, de->d_name) >= (int)sizeof(path) ||
            snprintf(id, sizeof(id), "%s%s", prefix, de->d_name) >= (int)sizeof(id)) continue;
        struct stat st;
        if (lstat(path, &st)) continue;
        if (S_ISDIR(st.st_mode)) {
            size_t len = strlen(id);
            if (len + 1 < sizeof(id)) { id[len] = '-'; id[len + 1] = 0; scan_dir(path, id, depth + 1); }
        } else {
            size_t len = strlen(id);
            /* reserve first: a link to /dev/null hides the system entry */
            if (len > 8 && !strcmp(id + len - 8, ".desktop") && reserve_desktop_id(id) && is_regular(path))
                scan_desktop(path);
        }
    }
    closedir(dp);
}
static void load_drun(void) {
    char path[4096];
    const char *home = getenv("HOME"), *data = getenv("XDG_DATA_HOME");
    if (data && *data) {
        if (snprintf(path, sizeof(path), "%s/applications", data) < (int)sizeof(path)) scan_dir(path, "", 0);
    } else if (home && *home) {
        if (snprintf(path, sizeof(path), "%s/.local/share/applications", home) < (int)sizeof(path)) scan_dir(path, "", 0);
    }
    const char *dirs = getenv("XDG_DATA_DIRS");
    char *copy = xstrdup(dirs && *dirs ? dirs : "/usr/local/share:/usr/share");
    if (copy) {
        char *save = NULL;
        for (char *d = strtok_r(copy, ":", &save); d; d = strtok_r(NULL, ":", &save))
            if (*d == '/' && snprintf(path, sizeof(path), "%s/applications", d) < (int)sizeof(path)) scan_dir(path, "", 0);
        free(copy);
    }
    args_free(&desktop_ids);
}

/* ============ history (~/.cache/dani-run/history) ============ */
static void hist_path(char *out, size_t n) {
    const char *home = getenv("HOME");
    const char *xdg = getenv("XDG_CACHE_HOME");
    if (xdg && *xdg) snprintf(out, n, "%s/dani-run/history", xdg);
    else if (home && *home) snprintf(out, n, "%s/.cache/dani-run/history", home);
    else snprintf(out, n, "%s", "");
}
static Entry *cur_vec(unsigned *n) {
    if (mode == MODE_FAV) { *n = nfav; return fav; }
    if (mode == MODE_POWER) { *n = npower; return power; }
    if (mode == MODE_CALC || mode == MODE_TRANSLATE) { *n = 0; return NULL; }
    *n = nentries; return entries;
}
static void hist_load(void) {
    char path[1024], line[512];
    FILE *f;
    hist_path(path, sizeof(path));
    if (!path[0]) return;
    f = fopen(path, "r");
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        char *tab, *nm;
        long c;
        unsigned n;
        Entry *vec = cur_vec(&n);
        tab = strchr(line, '\t');
        if (!tab) continue;
        *tab = 0;
        c = strtol(trim(line), NULL, 10);
        nm = trim(tab + 1);
        if (c <= 0 || !*nm) continue;
        for (unsigned i = 0; i < n; i++)
            if (!strcmp(vec[i].name, nm) && vec[i].hist == 0) { vec[i].hist = c > INT_MAX ? INT_MAX : (int)c; break; }
    }
    fclose(f);
}
static int make_parents(const char *path) {
    char *dir = xstrdup(path);
    if (!dir) return 0;
    for (char *p = dir + 1; *p; p++) {
        if (*p != '/') continue;
        *p = 0;
        if (mkdir(dir, 0700) && errno != EEXIST) { free(dir); return 0; }
        *p = '/';
    }
    free(dir);
    return 1;
}
static int hist_count(long n) {
    return n > INT_MAX ? INT_MAX : n > 0 ? (int)n : 0;
}
static void hist_save(const char *name) {
    char path[1024], line[512];
    FILE *f;
    /* read the old map */
    struct { char *k; int c; } map[HIST_MAX + 8];
    int nm = 0;
    hist_path(path, sizeof(path));
    if (!path[0] || !name || strchr(name, '\n') || strchr(name, '\t')) return;
    if (!make_parents(path)) return;
    char lockpath[1100];
    snprintf(lockpath, sizeof(lockpath), "%s.lock", path);
    int lockfd = open(lockpath, O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (lockfd < 0) return;
    if (flock(lockfd, LOCK_EX)) { close(lockfd); return; }
    f = fopen(path, "r");
    if (f) {
        while (nm < HIST_MAX && fgets(line, sizeof(line), f)) {
            char *tab = strchr(line, '\t');
            long c;
            if (!tab) continue;
            *tab = 0;
            c = strtol(trim(line), NULL, 10);
            if (c > 0 && *trim(tab + 1)) {
                map[nm].k = xstrdup(trim(tab + 1));
                map[nm].c = hist_count(c);
                if (map[nm].k) nm++;
            }
        }
        fclose(f);
    }
    {
        int found = 0;
        for (int i = 0; i < nm; i++)
            if (!strcmp(map[i].k, name)) { if (map[i].c < INT_MAX) map[i].c++; found = 1; break; }
        if (!found && nm < HIST_MAX) {
            map[nm].k = xstrdup(name);
            map[nm].c = 1;
            if (map[nm].k) nm++;
        }
        char tmp[1100];
        snprintf(tmp, sizeof(tmp), "%s.XXXXXX", path);
        int fd = mkstemp(tmp);
        f = fd >= 0 ? fdopen(fd, "w") : NULL;
        if (f) {
            for (int i = 0; i < nm; i++) fprintf(f, "%d\t%s\n", map[i].c, map[i].k);
            int ok = !ferror(f);
            if (fflush(f) || fsync(fd)) ok = 0;
            if (fclose(f)) ok = 0;
            if (ok) { if (rename(tmp, path)) unlink(tmp); }
            else unlink(tmp);
        } else if (fd >= 0) { close(fd); unlink(tmp); }
        for (int i = 0; i < nm; i++) free(map[i].k);
    }
    flock(lockfd, LOCK_UN);
    close(lockfd);
}

/* ============ calc: recursive-descent (+ - * / % ^, (), funcs, pi/e) ============ */
typedef struct { const char *p; int ok; } PExpr;
static void pe_skip(PExpr *x) { while (isspace((unsigned char)*x->p)) x->p++; }
static double pe_expr(PExpr *x);
static double pe_unary(PExpr *x);
static double pe_func(PExpr *x, const char *name, double v) {
    if (!strcmp(name, "sqrt")) { if (v < 0) { x->ok = 0; return 0; } return sqrt(v); }
    if (!strcmp(name, "sin")) return sin(v);
    if (!strcmp(name, "cos")) return cos(v);
    if (!strcmp(name, "tan")) return tan(v);
    if (!strcmp(name, "asin")) { if (v < -1 || v > 1) { x->ok = 0; return 0; } return asin(v); }
    if (!strcmp(name, "acos")) { if (v < -1 || v > 1) { x->ok = 0; return 0; } return acos(v); }
    if (!strcmp(name, "atan")) return atan(v);
    if (!strcmp(name, "exp")) return exp(v);
    if (!strcmp(name, "abs")) return fabs(v);
    if (!strcmp(name, "ln")) { if (v <= 0) { x->ok = 0; return 0; } return log(v); }
    if (!strcmp(name, "log")) { if (v <= 0) { x->ok = 0; return 0; } return log10(v); }
    x->ok = 0; return 0;
}
static double pe_primary(PExpr *x) {
    double v;
    char *e;
    pe_skip(x);
    if (*x->p == '(') {
        x->p++;
        v = pe_expr(x);
        pe_skip(x);
        if (*x->p == ')') x->p++;
        else x->ok = 0;
        return v;
    }
    if (isalpha((unsigned char)*x->p)) {
        char name[16];
        int k = 0;
        while (isalpha((unsigned char)*x->p) && k < 15) name[k++] = (char)tolower((unsigned char)*x->p++);
        name[k] = 0;
        if (!strcmp(name, "pi")) return 3.141592653589793;
        if (!strcmp(name, "e")) return 2.718281828459045;
        pe_skip(x);
        if (*x->p != '(') { x->ok = 0; return 0; }
        x->p++;
        v = pe_expr(x);
        pe_skip(x);
        if (*x->p != ')') { x->ok = 0; return 0; }
        x->p++;
        return pe_func(x, name, v);
    }
    v = strtod(x->p, &e); /* LC_NUMERIC=C: decimal point is '.' (set in main) */
    if (e == x->p) { x->ok = 0; return 0; }
    x->p = e;
    return v;
}
static double pe_pow(PExpr *x) {
    double b = pe_primary(x);
    pe_skip(x);
    if (*x->p == '^') {
        double e;
        x->p++;
        e = pe_unary(x); /* right-assoc, including negative exponents */
        b = pow(b, e);
        if (!isfinite(b)) x->ok = 0;
    }
    return b;
}
static double pe_unary(PExpr *x) {
    pe_skip(x);
    if (*x->p == '-') { x->p++; return -pe_unary(x); }
    if (*x->p == '+') { x->p++; return pe_unary(x); }
    return pe_pow(x);
}
static double pe_term(PExpr *x) {
    double v = pe_unary(x);
    for (;;) {
        pe_skip(x);
        if (*x->p == '*') { x->p++; v *= pe_unary(x); }
        else if (*x->p == '/') {
            double d;
            x->p++; d = pe_unary(x);
            if (d == 0) { x->ok = 0; return 0; }
            v /= d;
        } else if (*x->p == '%') {
            double d;
            x->p++; d = pe_unary(x);
            if (d == 0) { x->ok = 0; return 0; }
            v = fmod(v, d);
        } else break;
        if (!isfinite(v)) { x->ok = 0; return 0; }
    }
    return v;
}
static double pe_expr(PExpr *x) {
    double v = pe_term(x);
    for (;;) {
        pe_skip(x);
        if (*x->p == '+') { x->p++; v += pe_term(x); }
        else if (*x->p == '-') { x->p++; v -= pe_term(x); }
        else break;
        if (!isfinite(v)) { x->ok = 0; return 0; }
    }
    return v;
}
/* 1 = valid, sets *out. Empty string / trailing chars / div-by-0 -> 0. */
static int calc_eval(const char *s, double *out) {
    PExpr x = { s, 1 };
    double v;
    if (!s || !*s) return 0;
    v = pe_expr(&x);
    pe_skip(&x);
    if (!x.ok || *x.p || !isfinite(v)) return 0;
    if (v == 0) v = 0; /* -0 -> 0 */
    *out = v;
    return 1;
}
static void calc_str(double v, char *out, size_t n) {
    snprintf(out, n, "%.10g", v);
}
/* Detached worker owns bounded helper waits; UI never waits for clipboard. */
static void clipboard_worker(const char *s) {
    signal(SIGPIPE, SIG_IGN);
    static const char *tools[][4] = {
        { "xclip", "-selection", "clipboard", NULL },
        { "xsel", "--clipboard", "--input", NULL },
    };
    for (unsigned t = 0; t < 2; t++) {
        int pfd[2];
        pid_t pid;
        if (pipe(pfd) != 0) return;
        pid = fork();
        if (pid == -1) { close(pfd[0]); close(pfd[1]); return; }
        if (pid == 0) {
            if (dpy) close(ConnectionNumber(dpy));
            setpgid(0, 0);
            dup2(pfd[0], 0);
            close(pfd[0]); close(pfd[1]);
            execvp(tools[t][0], (char *const *)tools[t]);
            _exit(127);
        }
        setpgid(pid, pid);
        close(pfd[0]);
        {
            ssize_t w = write(pfd[1], s, strlen(s));
            (void)w; /* clipboard: best-effort, on error try the next tool/stdout */
        }
        close(pfd[1]);
        {
            int st = 0;
            pid_t w = 0;
            for (int i = 0; i < 100; i++) {
                w = waitpid(pid, &st, WNOHANG);
                if (w == pid || (w < 0 && errno != EINTR)) break;
                usleep(10000);
            }
            if (w == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0) return;
            if (w == 0) {
                kill(-pid, SIGKILL);
                while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
            }
        }
        /* Missing, failed or timed out: try the next tool. */
    }
}
static void to_clipboard(const char *s) {
    pid_t pid = fork();
    if (pid < 0) return;
    if (pid == 0) {
        if (dpy) close(ConnectionNumber(dpy));
        dpy = NULL;
        setsid();
        pid_t worker = fork();
        if (worker < 0) _exit(1);
        if (worker > 0) _exit(0);
        /* Do not keep caller stdout/stderr pipes open after UI exits. */
        int nullfd = open("/dev/null", O_RDWR);
        if (nullfd >= 0) {
            dup2(nullfd, 0); dup2(nullfd, 1); dup2(nullfd, 2);
            if (nullfd > 2) close(nullfd);
        }
        clipboard_worker(s);
        _exit(0);
    }
    while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
}

/* Read the PRIMARY or CLIPBOARD text with xclip or xsel. Returns its length. */
static size_t read_selection(int clipboard, char *out, size_t cap) {
    const char *tools[2][5] = {
        { "xclip", "-o", "-selection", clipboard ? "clipboard" : "primary", NULL },
        { "xsel", "-o", clipboard ? "--clipboard" : "--primary", NULL, NULL },
    };
    for (unsigned t = 0; t < 2; t++) {
        int pfd[2], st = 0, done = 0;
        size_t len = 0;
        pid_t pid;
        if (pipe(pfd) != 0) return 0;
        pid = fork();
        if (pid == -1) { close(pfd[0]); close(pfd[1]); return 0; }
        if (pid == 0) {
            int nullfd = open("/dev/null", O_RDWR);
            if (dpy) close(ConnectionNumber(dpy));
            setpgid(0, 0);
            dup2(pfd[1], 1);
            if (nullfd >= 0) { dup2(nullfd, 0); dup2(nullfd, 2); }
            close(pfd[0]); close(pfd[1]);
            execvp(tools[t][0], (char *const *)tools[t]);
            _exit(127);
        }
        setpgid(pid, pid);
        close(pfd[1]);
        for (int i = 0; i < 20 && !done; i++) {   /* at most 1 s */
            struct pollfd pf = { pfd[0], POLLIN, 0 };
            char tmp[1024];
            ssize_t r;
            if (poll(&pf, 1, 50) <= 0) continue;
            r = read(pfd[0], tmp, sizeof(tmp));
            if (r < 0 && errno == EINTR) continue;
            if (r <= 0) { done = 1; break; }
            size_t k = (size_t)r < cap - 1 - len ? (size_t)r : cap - 1 - len;
            memcpy(out + len, tmp, k);
            len += k;
            if (len == cap - 1) break;   /* full: keep the start, drop the rest */
            i--;   /* data keeps the deadline open */
        }
        close(pfd[0]);
        if (!done) kill(-pid, SIGKILL);
        while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
        out[len] = 0;
        if (len == cap - 1) return len;
        if (done && WIFEXITED(st) && WEXITSTATUS(st) == 0 && len) return len;
        /* Missing, failed or timed out: try the next tool. */
    }
    return 0;
}

static void utf8_pop(char *s) {
    size_t n = strlen(s);
    size_t j;
    if (!n) return;
    j = n - 1;
    while (j > 0 && (s[j] & 0xC0) == 0x80) j--;
    s[j] = 0;
}
/* ============ translate: "dani-ai --translate" in a child, UI keeps running ============ */
#define TR_MAX 65536
#define TR_TIMEOUT 300
enum { TR_IDLE, TR_BUSY, TR_DONE, TR_FAIL };
static int tr_state = TR_IDLE, tr_out = -1, tr_err = -1;
static pid_t tr_pid = -1;
static char tr_buf[TR_MAX], tr_msg[1024];
static size_t tr_len, tr_mlen;
static int tr_full;   /* the result did not fit in tr_buf */
static time_t tr_start, tr_drawn;
/* Scroll: first line shown (-1 = pick it in draw), all lines, lines that fit. */
static int tr_top = -1, tr_total, tr_vis = 1;

static void tr_stop(void) {
    if (tr_pid > 0) {
        kill(-tr_pid, SIGKILL);
        while (waitpid(tr_pid, NULL, 0) < 0 && errno == EINTR) {}
    }
    tr_pid = -1;
    if (tr_out >= 0) close(tr_out);
    if (tr_err >= 0) close(tr_err);
    tr_out = tr_err = -1;
}
static void tr_reset(void) {
    tr_stop();
    tr_state = TR_IDLE;
    tr_len = tr_mlen = 0;
    tr_full = 0;
    tr_buf[0] = tr_msg[0] = 0;
    tr_top = -1;
}
static void tr_fail(const char *msg) {
    tr_stop();
    tr_state = TR_FAIL;
    tr_top = -1;
    snprintf(tr_msg, sizeof(tr_msg), "%s", msg);
}
static void tr_begin(void) {
    int in[2] = { -1, -1 }, o[2] = { -1, -1 }, e[2] = { -1, -1 };
    const char *p = query;
    size_t left = strlen(query);
    tr_reset();
    if (!left) return;
    if (pipe(in) || pipe(o) || pipe(e) || (tr_pid = fork()) < 0) {
        char m[160];
        snprintf(m, sizeof(m), "cannot start dani-ai: %s", strerror(errno));
        for (int i = 0; i < 2; i++) {
            if (in[i] >= 0) close(in[i]);
            if (o[i] >= 0) close(o[i]);
            if (e[i] >= 0) close(e[i]);
        }
        tr_pid = -1;
        tr_fail(m);
        return;
    }
    if (tr_pid == 0) {
        if (dpy) close(ConnectionNumber(dpy));
        setsid();
        signal(SIGPIPE, SIG_DFL);
        dup2(in[0], 0); dup2(o[1], 1); dup2(e[1], 2);
        close(in[0]); close(in[1]); close(o[0]); close(o[1]); close(e[0]); close(e[1]);
        execlp("dani-ai", "dani-ai", "--translate", (char *)NULL);
        fprintf(stderr, "cannot run dani-ai: %s\n", strerror(errno));
        _exit(127);
    }
    close(in[0]); close(o[1]); close(e[1]);
    while (left > 0) {   /* the query fits in the pipe buffer */
        ssize_t w = write(in[1], p, left);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) break;
        p += w; left -= (size_t)w;
    }
    close(in[1]);
    tr_out = o[0]; tr_err = e[0];
    fcntl(tr_out, F_SETFL, O_NONBLOCK);
    fcntl(tr_err, F_SETFL, O_NONBLOCK);
    tr_state = TR_BUSY;
    tr_start = time(NULL);
}
/* Read what is ready; close the fd at EOF. */
static void tr_read(int *fd, char *buf, size_t cap, size_t *len) {
    for (;;) {
        char tmp[4096];
        ssize_t r = read(*fd, tmp, sizeof(tmp));
        if (r > 0) {
            size_t k = (size_t)r < cap - 1 - *len ? (size_t)r : cap - 1 - *len;
            memcpy(buf + *len, tmp, k);
            *len += k;
            buf[*len] = 0;
            if (k < (size_t)r && buf == tr_buf) tr_full = 1;
            continue;
        }
        if (r < 0 && errno == EINTR) continue;
        if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;
        close(*fd);
        *fd = -1;
        return;
    }
}
static void rtrim(char *s, size_t *len) {
    while (*len > 0 && isspace((unsigned char)s[*len - 1])) s[--(*len)] = 0;
}
/* Wait up to ms for X events or child output. Returns 1 when the UI must redraw. */
static int tr_wait(int ms) {
    struct pollfd pf[3];
    int n = 0, st = 0;
    time_t now;
    pf[n].fd = ConnectionNumber(dpy); pf[n++].events = POLLIN;
    if (tr_out >= 0) { pf[n].fd = tr_out; pf[n++].events = POLLIN; }
    if (tr_err >= 0) { pf[n].fd = tr_err; pf[n++].events = POLLIN; }
    poll(pf, (nfds_t)n, ms);
    if (tr_out >= 0) tr_read(&tr_out, tr_buf, sizeof(tr_buf), &tr_len);
    if (tr_err >= 0) tr_read(&tr_err, tr_msg, sizeof(tr_msg), &tr_mlen);
    if (tr_out < 0 && tr_err < 0) {
        while (waitpid(tr_pid, &st, 0) < 0 && errno == EINTR) {}
        tr_pid = -1;
        tr_top = -1;
        rtrim(tr_buf, &tr_len);
        rtrim(tr_msg, &tr_mlen);
        if (WIFEXITED(st) && WEXITSTATUS(st) == 0 && tr_len) {
            const char *nl = strrchr(tr_msg, '\n');
            tr_state = TR_DONE;
            if (tr_full) {
                utf8_pop(tr_buf);   /* the last character may be cut */
                tr_len = strlen(tr_buf);
                snprintf(run_err, sizeof(run_err), "result too long: only the first %d KB is kept", TR_MAX / 1024);
            } else if (tr_msg[0])   /* a warning, such as a reply cut by the token limit */
                snprintf(run_err, sizeof(run_err), "%.150s", nl ? nl + 1 : tr_msg);
        }
        else if (!tr_msg[0]) tr_fail("dani-ai failed with no message");
        else tr_state = TR_FAIL;
        return 1;
    }
    now = time(NULL);
    if (now - tr_start >= TR_TIMEOUT) {
        char m[64];
        snprintf(m, sizeof(m), "timed out after %d s", TR_TIMEOUT);
        tr_fail(m);
        return 1;
    }
    if (now != tr_drawn) { tr_drawn = now; return 1; }   /* tick the seconds */
    return 0;
}
/* Scroll the translate text. Returns 1 when the key is a scroll key. */
static int tr_scroll(KeySym ks, int ctrl) {
    int page = tr_vis > 1 ? tr_vis - 1 : 1;
    if (ks == XK_Up || (ctrl && (ks == XK_k || ks == XK_K))) tr_top--;
    else if (ks == XK_Down || (ctrl && (ks == XK_j || ks == XK_J))) tr_top++;
    else if (ks == XK_Page_Up) tr_top -= page;
    else if (ks == XK_Page_Down) tr_top += page;
    else if (ks == XK_Home) tr_top = 0;
    else if (ks == XK_End) tr_top = tr_total;
    else return 0;
    if (tr_top < 0) tr_top = 0;   /* draw() limits the other end */
    return 1;
}
/* Add the PRIMARY or CLIPBOARD text to the query, on one line. */
static int paste_text(int clipboard) {
    char tmp[MAXQ];
    size_t len = read_selection(clipboard, tmp, sizeof(tmp));
    size_t i = 0;
    int full = len == sizeof(tmp) - 1;   /* read_selection dropped the rest */
    if (!len) return 0;
    for (size_t k = 0; k < len; k++)
        if ((unsigned char)tmp[k] < 0x20 || tmp[k] == 0x7f) tmp[k] = ' ';
    while (tmp[i] == ' ') i++;
    while (len > i && tmp[len - 1] == ' ') tmp[--len] = 0;
    for (; i < len && qlen < MAXQ - 1; ) {
        unsigned char c = (unsigned char)tmp[i];
        int cl = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
        if (i + (size_t)cl > len || qlen + cl > MAXQ - 1) break;   /* never split a char */
        memcpy(query + qlen, tmp + i, (size_t)cl);
        qlen += cl;
        i += (size_t)cl;
    }
    query[qlen] = 0;
    if (full || i < len)
        snprintf(run_err, sizeof(run_err), "text too long: only the first %d KB is used", MAXQ / 1024);
    return 1;
}

/* ============ fuzzy: case-insensitive subsequence, word-start > mid-word ============ */
static int fuzzy_score(const char *name, const char *q) {
    size_t n, m, ni = 0;
    int score = 0, last = -2;
    if (!q[0]) return 0;
    n = strlen(name); m = strlen(q);
    for (size_t qi = 0; qi < m; qi++) {
        char qc = (char)tolower((unsigned char)q[qi]);
        int found = -1;
        for (size_t k = ni; k < n; k++) {
            if ((char)tolower((unsigned char)name[k]) == qc) { found = (int)k; break; }
        }
        if (found < 0) return -1;
        if (found == 0 || name[found - 1] == ' ' || name[found - 1] == '-' ||
            name[found - 1] == '_' || name[found - 1] == '/') score += 10;
        else if (found == last + 1) score += 6;
        else if (found == last + 2) score += 3;
        else score += 1;
        last = found; ni = (size_t)found + 1;
    }
    return score * 100 - (int)n;
}
static int cmp_filt(const void *a, const void *b) {
    unsigned n;
    Entry *vec = cur_vec(&n);
    int ia = *(const int *)a, ib = *(const int *)b;
    if (vec[ib].score != vec[ia].score) return vec[ib].score - vec[ia].score;
    if (vec[ib].hist != vec[ia].hist) return vec[ib].hist - vec[ia].hist;
    return strcasecmp(vec[ia].name, vec[ib].name);
}
static void refilter(void) {
    unsigned n;
    Entry *vec = cur_vec(&n);
    if (mode == MODE_TRANSLATE) tr_reset();   /* the query changed */
    nfilt = 0;
    if ((int)n + 1 > capfilt) {
        int nc = (int)n + 1;
        int *nv = realloc(filt, (size_t)nc * sizeof(*nv));
        if (!nv) return;
        filt = nv; capfilt = nc;
    }
    for (unsigned i = 0; i < n; i++) {
        int s = fuzzy_score(vec[i].name, query);
        if (s < 0) continue;
        vec[i].score = s;
        filt[nfilt++] = (int)i;
    }
    qsort(filt, (size_t)nfilt, sizeof(*filt), cmp_filt);
    if (sel >= nfilt) sel = nfilt ? nfilt - 1 : 0;
    if (sel < 0) sel = 0;
    if (mode == MODE_DRUN) {
        scroll = (sel / list_rows) * list_rows;
    } else {
        int per = opt_cols * opt_lines;
        if (per < 1) per = 1;
        scroll = (sel / per) * per;
    }
}

/* ============ font / draw (reuses the bar.c pattern) ============ */
static FcChar32 u8dec(const unsigned char *s, size_t left, int *cl) {
    unsigned char b0 = s[0];
    FcChar32 u;
    if (b0 < 0x80) { *cl = 1; return b0; }
    if ((b0 >> 5) == 0x6 && left >= 2 && (s[1] & 0xC0) == 0x80) {
        *cl = 2; u = ((FcChar32)(b0 & 0x1f) << 6) | (s[1] & 0x3f); return u;
    }
    if ((b0 >> 4) == 0xE && left >= 3 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80) {
        *cl = 3;
        u = ((FcChar32)(b0 & 0x0f) << 12) | ((FcChar32)(s[1] & 0x3f) << 6) | (s[2] & 0x3f);
        return u;
    }
    if ((b0 >> 3) == 0x1E && left >= 4 && (s[1] & 0xC0) == 0x80 &&
        (s[2] & 0xC0) == 0x80 && (s[3] & 0xC0) == 0x80) {
        *cl = 4;
        u = ((FcChar32)(b0 & 0x07) << 18) | ((FcChar32)(s[1] & 0x3f) << 12) |
            ((FcChar32)(s[2] & 0x3f) << 6) | (s[3] & 0x3f);
        return u;
    }
    *cl = 1; return 0xFFFD;
}
static FontMisses misses;
static XftFont *glyph_font(FcChar32 u) {
    if (u < 0x80 && f_main) return f_main;
    if (f_main && XftCharExists(dpy, f_main, u)) return f_main;
    return f_main ? font_fallback(dpy, screen, f_main, u, fbs, &nfb, &misses) : NULL;
}
/* icon or ASCII fallback: the first codepoint must exist, otherwise tofu */
static const char *pick_icon(const char *icon_utf8, const char *ascii) {
    FcChar32 u;
    int cl;
    if (!icon_utf8 || !*icon_utf8 || !f_main) return ascii;
    u = u8dec((const unsigned char *)icon_utf8, strlen(icon_utf8), &cl);
    if (XftCharExists(dpy, f_main, u)) return icon_utf8;
    for (int i = 0; i < nfb; i++)
        if (fbs[i] && XftCharExists(dpy, fbs[i], u)) return icon_utf8;
    return ascii;
}
static int runs_w(XftFont *alt, const char *s) {
    const unsigned char *p = (const unsigned char *)s;
    size_t left = strlen(s);
    int xoff = 0;
    if (!f_main || !*s) return 0;
    while (left > 0) {
        FcChar32 u;
        int cl;
        XftFont *f;
        const unsigned char *q;
        size_t qleft;
        XGlyphInfo e;
        u = u8dec(p, left, &cl);
        f = alt ? alt : glyph_font(u);
        if (alt && !XftCharExists(dpy, alt, u)) f = glyph_font(u);
        q = p + cl; qleft = left - (size_t)cl;
        while (qleft > 0) {
            FcChar32 u2;
            int cl2;
            XftFont *f2;
            u2 = u8dec(q, qleft, &cl2);
            f2 = alt ? alt : glyph_font(u2);
            if (alt && !XftCharExists(dpy, alt, u2)) f2 = glyph_font(u2);
            if (f2 != f) break;
            q += cl2; qleft -= (size_t)cl2;
        }
        XftTextExtentsUtf8(dpy, f, (const FcChar8 *)p, (int)(q - p), &e);
        xoff += e.xOff;
        left = qleft; p = q;
    }
    return xoff;
}
static void runs_draw(XftFont *alt, XftColor *c, int x, int y, const char *s) {
    const unsigned char *p = (const unsigned char *)s;
    size_t left = strlen(s);
    int xoff = 0;
    if (!f_main || !xd || !*s) return;
    while (left > 0) {
        FcChar32 u;
        int cl;
        XftFont *f;
        const unsigned char *q;
        size_t qleft;
        XGlyphInfo e;
        u = u8dec(p, left, &cl);
        f = alt ? alt : glyph_font(u);
        if (alt && !XftCharExists(dpy, alt, u)) f = glyph_font(u);
        q = p + cl; qleft = left - (size_t)cl;
        while (qleft > 0) {
            FcChar32 u2;
            int cl2;
            XftFont *f2;
            u2 = u8dec(q, qleft, &cl2);
            f2 = alt ? alt : glyph_font(u2);
            if (alt && !XftCharExists(dpy, alt, u2)) f2 = glyph_font(u2);
            if (f2 != f) break;
            q += cl2; qleft -= (size_t)cl2;
        }
        XftDrawStringUtf8(xd, c, f, x + xoff, y, (const FcChar8 *)p, (int)(q - p));
        XftTextExtentsUtf8(dpy, f, (const FcChar8 *)p, (int)(q - p), &e);
        xoff += e.xOff;
        left = qleft; p = q;
    }
}
/* truncate a label to cell_w: trailing "...", never split a UTF-8 char */
static void ellipsize(const char *src, int maxw, char *out, size_t n) {
    if (maxw < runs_w(NULL, "...")) {
        snprintf(out, n, "%s", src);
        while (*out && runs_w(NULL, out) > maxw) utf8_pop(out);
        return;
    }
    if (runs_w(NULL, src) <= maxw) { snprintf(out, n, "%s", src); return; }
    {
        char tmp[160];
        snprintf(tmp, sizeof(tmp), "%.150s", src);
        while (tmp[0] && runs_w(NULL, tmp) > maxw - runs_w(NULL, "...")) utf8_pop(tmp);
        snprintf(out, n, "%s...", tmp);
    }
}
static void xft_alloc(unsigned long hex, XftColor *c) {
    XRenderColor rc = {
        (unsigned short)(((hex >> 16) & 0xff) * 257),
        (unsigned short)(((hex >> 8) & 0xff) * 257),
        (unsigned short)((hex & 0xff) * 257),
        0xffff
    };
    if (!XftColorAllocValue(dpy, DefaultVisual(dpy, screen),
            DefaultColormap(dpy, screen), &rc, c)) {
        c->pixel = WhitePixel(dpy, screen);
        c->color = rc;
    }
}

/* first letter as the fallback icon ("Firefox" -> "F") */
static void first_letter(const char *name, char *out, size_t n) {
    while (*name && isspace((unsigned char)*name)) name++;
    if (!*name) { snprintf(out, n, "?"); return; }
    {
        int cl;
        FcChar32 u = u8dec((const unsigned char *)name, strlen(name), &cl);
        if (u >= 'a' && u <= 'z') u -= 32;
        if (cl >= (int)n) cl = (int)n - 1;
        memcpy(out, name, (size_t)cl);
        /* uppercase ASCII byte dau neu la chu thuong */
        if (cl == 1 && out[0] >= 'a' && out[0] <= 'z') out[0] -= 32;
        out[cl] = 0;
    }
}

/* ============ polish: soft palette + rounded shapes ============ */
/* mix a toward b by pct_b percent; both 0xRRGGBB */
static unsigned long mix_hex(unsigned long a, unsigned long b, int pct_b) {
    int pct_a = 100 - pct_b;
    return (((((a >> 16) & 0xff) * pct_a + ((b >> 16) & 0xff) * pct_b) / 100) << 16)
         | (((((a >> 8) & 0xff) * pct_a + ((b >> 8) & 0xff) * pct_b) / 100) << 8)
         | (((a & 0xff) * pct_a + (b & 0xff) * pct_b) / 100);
}
/* Antialiased circle masks for rounded corners, one per radius (like bar.c). */
static const double quarter[17] = {1,0.99518473,0.98078528,0.95694034,0.92387953,
    0.88192126,0.83146961,0.77301045,0.70710678,0.63439328,0.55557023,0.47139674,
    0.38268343,0.29028468,0.19509032,0.09801714,0};
#define RUN_NMASKS 8
static struct { int r; Pixmap pix; Picture pic; } rmasks[RUN_NMASKS];
static Picture winpic = None; /* win as a Render picture */
static Picture round_mask(int r) {
    int k = 0;
    while (k < RUN_NMASKS && rmasks[k].r && rmasks[k].r != r) k++;
    if (k == RUN_NMASKS) return None;
    if (rmasks[k].r) return rmasks[k].pic;
    XRenderPictFormat *a8 = XRenderFindStandardFormat(dpy, PictStandardA8);
    if (!a8) return None;
    Pixmap pix = XCreatePixmap(dpy, win, (unsigned)(2 * r), (unsigned)(2 * r), 8);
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
    rmasks[k].r = r; rmasks[k].pix = pix; rmasks[k].pic = pic;
    return pic;
}
/* rounded rectangle fill on the window; antialiased corners when XRender works.
 * pixel is 0xRRGGBB (TrueColor), same as bar.c. */
static void fill_rrect(unsigned long pixel, int x, int y, int w, int h, int r) {
    XSetForeground(dpy, gc, pixel);
    if (w < 3 || h < 3 || r < 1) {
        XFillRectangle(dpy, win, gc, (unsigned)x, (unsigned)y, (unsigned)w, (unsigned)h);
        return;
    }
    if (r > h / 2) r = h / 2;
    if (r > w / 2) r = w / 2;
    XFillRectangle(dpy, win, gc, (unsigned)(x + r), (unsigned)y, (unsigned)(w - 2 * r), (unsigned)h);
    XFillRectangle(dpy, win, gc, (unsigned)x, (unsigned)(y + r), (unsigned)w, (unsigned)(h - 2 * r));
    Picture m = winpic ? round_mask(r) : None;
    if (m) {
        XRenderColor rc = {(unsigned short)((pixel >> 16 & 255) * 257),
                           (unsigned short)((pixel >> 8 & 255) * 257),
                           (unsigned short)((pixel & 255) * 257), 0xffff};
        Picture fill = XRenderCreateSolidFill(dpy, &rc);
        unsigned ur = (unsigned)r;
        XRenderComposite(dpy, PictOpOver, fill, m, winpic, 0, 0, 0, 0, x, y, ur, ur);
        XRenderComposite(dpy, PictOpOver, fill, m, winpic, 0, 0, r, 0, x + w - r, y, ur, ur);
        XRenderComposite(dpy, PictOpOver, fill, m, winpic, 0, 0, 0, r, x, y + h - r, ur, ur);
        XRenderComposite(dpy, PictOpOver, fill, m, winpic, 0, 0, r, r, x + w - r, y + h - r, ur, ur);
        XRenderFreePicture(dpy, fill);
        return;
    }
    XFillArc(dpy, win, gc, x, y, 2 * r, 2 * r, 90 * 64, 90 * 64);
    XFillArc(dpy, win, gc, x + w - 2 * r, y, 2 * r, 2 * r, 0, 90 * 64);
    XFillArc(dpy, win, gc, x + w - 2 * r, y + h - 2 * r, 2 * r, 2 * r, 270 * 64, 90 * 64);
    XFillArc(dpy, win, gc, x, y + h - 2 * r, 2 * r, 2 * r, 180 * 64, 90 * 64);
}
/* selection backdrop: rounded when r > 0, plain 1px-outline rect when r == 0 */
static void pill(int x, int y, int w, int h, int r, unsigned long fill, unsigned long ring) {
    if (r >= 1 && w >= 4 && h >= 4) {
        fill_rrect(ring, x, y, w, h, r);
        fill_rrect(fill, x + 1, y + 1, w - 2, h - 2, r - 1);
        return;
    }
    if (w < 3 || h < 3) { fill_rrect(fill, x, y, w, h, 0); return; }
    XSetForeground(dpy, gc, ring);
    XFillRectangle(dpy, win, gc, (unsigned)x, (unsigned)y, (unsigned)w, 1);
    XFillRectangle(dpy, win, gc, (unsigned)x, (unsigned)(y + h - 1), (unsigned)w, 1);
    XFillRectangle(dpy, win, gc, (unsigned)x, (unsigned)(y + 1), 1, (unsigned)(h - 2));
    XFillRectangle(dpy, win, gc, (unsigned)(x + w - 1), (unsigned)(y + 1), 1, (unsigned)(h - 2));
    XSetForeground(dpy, gc, fill);
    XFillRectangle(dpy, win, gc, (unsigned)(x + 1), (unsigned)(y + 1), (unsigned)(w - 2), (unsigned)(h - 2));
}
/* .desktop Icon= value -> lowercase basename without extension ("firefox.png"
 * or "/usr/share/icons/x/firefox.png" -> "firefox"). Empty -> returns 0. */
static int icon_key(const char *icon, char *out, size_t n) {
    const char *p = icon;
    size_t i = 0;
    if (!p || !*p) { out[0] = 0; return 0; }
    {
        const char *sl = strrchr(p, '/');
        if (sl) p = sl + 1;
    }
    while (p[i] && p[i] != '.' && i < n - 1) {
        out[i] = (char)tolower((unsigned char)p[i]);
        i++;
    }
    out[i] = 0;
    return i > 0;
}
/* Icon name -> Nerd glyph; exact match, or substring match for keys of 4+
 * chars. NULL when unmatched (caller then draws the first letter). All glyph
 * codepoints verified present in SpaceMono/JetBrainsMono Nerd Fonts. */
static const char *icon_glyph(const char *icon) {
    static const struct { const char *k; const char *g; } m[] = {
        /* browsers */
        { "firefox",  "\xef\x89\xa9" }, { "chrome", "\xef\x89\xa8" },
        { "brave",    "\xef\x89\xa8" }, { "edge",   "\xef\x89\xa8" },
        { "opera",    "\xef\x89\xa8" }, { "vivaldi","\xef\x89\xa8" },
        { "browser",  "\xef\x82\xac" }, { "web",    "\xef\x82\xac" },
        /* terminals */
        { "alacritty","\xef\x84\xa0" }, { "terminal","\xef\x84\xa0" },
        { "konsole",  "\xef\x84\xa0" }, { "kitty",  "\xef\x84\xa0" },
        { "wezterm",  "\xef\x84\xa0" }, { "console","\xef\x84\xa0" },
        { "xterm",    "\xef\x84\xa0" },
        /* dev */
        { "code",     "\xef\x84\xa1" }, { "visual-studio","\xef\x84\xa1" },
        { "codium",   "\xef\x84\xa1" }, { "idea",   "\xef\x84\xa1" },
        { "pycharm",  "\xef\x84\xa1" }, { "sublime","\xef\x84\xa1" },
        { "git",      "\xef\x82\x9b" }, { "github", "\xef\x82\x9b" },
        { "postgres", "\xef\x86\xb9" }, { "mysql",  "\xef\x86\xb9" },
        { "sqlite",   "\xef\x86\xb9" }, { "database","\xef\x86\xb9" },
        /* chat */
        { "slack",    "\xef\x86\x98" }, { "discord","\xef\x8a\x92" },
        { "irc",      "\xef\x8a\x92" }, { "telegram","\xef\x8b\x86" },
        { "whatsapp", "\xef\x88\xb2" }, { "chat",   "\xef\x81\xb5" },
        { "message",  "\xef\x81\xb5" }, { "comments","\xef\x8b\x9b" },
        /* mail / clock */
        { "thunderbird","\xef\x83\xa0" }, { "mail",  "\xef\x83\xa0" },
        { "evolution","\xef\x83\xa0" }, { "envelope","\xef\x83\xa0" },
        { "calendar","\xef\x84\xb3" }, { "clock",  "\xef\x80\x97" },
        /* files / docs */
        { "files",    "\xef\x81\xbb" }, { "nautilus","\xef\x81\xbb" },
        { "thunar",   "\xef\x81\xbb" }, { "nemo",   "\xef\x81\xbb" },
        { "folder",   "\xef\x81\xbb" }, { "directory","\xef\x81\xbb" },
        { "file",     "\xef\x85\x9b" }, { "document","\xef\x85\x9b" },
        { "text",     "\xef\x85\x9b" }, { "office", "\xef\x85\x9c" },
        { "libreoffice","\xef\x85\x9c" }, { "writer","\xef\x85\x9c" },
        { "pdf",      "\xef\x87\x81" }, { "reader", "\xef\x87\x81" },
        { "evince",   "\xef\x87\x81" },
        /* media */
        { "vlc",      "\xef\x80\xbd" }, { "mpv",    "\xef\x80\xbd" },
        { "video",    "\xef\x80\xbd" }, { "obs",    "\xef\x80\xbd" },
        { "handbrake","\xef\x80\xbd" }, { "music",  "\xef\x80\x81" },
        { "rhythmbox","\xef\x80\x81" }, { "audio",  "\xef\x80\x81" },
        { "spotify",  "\xef\x86\xbc" }, { "steam",  "\xef\x86\xb6" },
        { "game",     "\xef\x84\x9b" },
        /* graphics */
        { "gimp",     "\xef\x80\xbe" }, { "image",  "\xef\x80\xbe" },
        { "photo",    "\xef\x80\xbe" }, { "shotwell","\xef\x80\xbe" },
        { "krita",    "\xef\x80\xbe" }, { "inkscape","\xef\x80\xbe" },
        { "blender",  "\xef\x80\xbe" }, { "darktable","\xef\x80\xbe" },
        /* system */
        { "settings", "\xef\x80\x93" }, { "preferences","\xef\x80\x93" },
        { "control",  "\xef\x80\x93" }, { "monitor", "\xef\x82\x80" },
        { "htop",     "\xef\x82\x80" }, { "system", "\xef\x82\x80" },
        { "calculator","\xef\x87\xac" }, { "camera", "\xef\x80\xb0" },
        { "screenshot","\xef\x80\xb0" }, { "android","\xef\x85\xbb" },
        { "map",      "\xef\x94\x9b" }, { "coffee", "\xef\x83\xb4" },
        { "battery",  "\xef\x86\x86" }, { "bolt",   "\xef\x83\xa7" },
        { "ping",     "\xef\x8b\x8d" }, { "network","\xef\x8b\x8d" },
    };
    char key[64];
    if (!icon_key(icon, key, sizeof(key))) return NULL;
    for (unsigned i = 0; i < sizeof(m) / sizeof(m[0]); i++) {
        size_t kl = strlen(m[i].k);
        if (!strcmp(m[i].k, key) || (kl >= 4 && strstr(key, m[i].k)))
            return m[i].g;
    }
    return NULL;
}

#ifdef HAVE_CAIRO
/* ---- real .desktop app icons (PNG from the FDO icon theme), rofi-style.
 * Cairo decodes + scales + keeps alpha; the icon is alpha-blended onto the
 * row background, so selected pills don't show a square box. Missing files
 * fall back to the Nerd glyph table / first letter above. ---- */
#include <cairo/cairo.h>
#define ICONPIX 26
#define ICONPATH 300   /* max icon file path (ipath buffer size) */
#define ICONCACHE 48
typedef struct { char key[ICONPATH]; cairo_surface_t *surf; } IconEnt;
static IconEnt icache[ICONCACHE];
static int icache_n;
/* path cache: Icon= name -> resolved file ("" = negative). find_icon_file()
 * probes dozens of dirs/sizes per row, so it must not run every frame. */
#define PATHCACHE 128
typedef struct { char key[128]; char path[ICONPATH]; } PathEnt;
static PathEnt pcache[PATHCACHE];
static int pcache_n;
static int ico_rshift, ico_gshift, ico_bshift;
static int ico_rbits, ico_gbits, ico_bbits;

static void load_gtk_icon_theme(void) {
    char path[1024], line[512];
    const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
    FILE *f;
    if (icon_theme[0]) return;   /* run.config won */
    if (xdg && *xdg) snprintf(path, sizeof(path), "%s/gtk-3.0/settings.ini", xdg);
    else if (home && *home) snprintf(path, sizeof(path), "%s/.config/gtk-3.0/settings.ini", home);
    else return;
    f = fopen(path, "r");
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        char *s = trim(line), *eq;
        if (!*s || *s == '#') continue;
        eq = strchr(s, '=');
        if (!eq) continue;
        *eq = 0;
        if (!strcmp(trim(s), "gtk-icon-theme-name")) {
            snprintf(icon_theme, sizeof(icon_theme), "%.63s", trim(eq + 1));
            break;
        }
    }
    fclose(f);
}
static int file_is_png(const char *path) {
    unsigned char sig[4];
    if (!is_regular(path)) return 0;
    FILE *f = fopen(path, "rb");
    size_t r;
    if (!f) return 0;
    r = fread(sig, 1, 4, f);
    fclose(f);
    return r == 4 && sig[0] == 0x89 && sig[1] == 'P' && sig[2] == 'N' && sig[3] == 'G';
}
/* FDO-lite: theme dirs (user first) x [icon_theme, hicolor] x sizes, then
 * any category under 48x48, then flat /usr/share/pixmaps. */
static const char *find_icon_file(const char *icon, char *out, size_t n) {
    char key[64], udir[1024];
    const char *dirs[2];
    const char *themes[8];
    static const int sizes[] = { 48, 32, 64, 24, 22, 16, 128, 256, 96 };
    const char *xdg = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
    int nd = 0, nt = 0;
    out[0] = 0;
    if (!icon || !*icon) return NULL;
    if (icon[0] == '/') { snprintf(out, n, "%.200s", icon); return is_regular(out) ? out : NULL; }
    if (!icon_key(icon, key, sizeof(key))) return NULL;
    if (xdg && *xdg) snprintf(udir, sizeof(udir), "%s/icons", xdg);
    else if (home && *home) snprintf(udir, sizeof(udir), "%s/.local/share/icons", home);
    else udir[0] = 0;
    if (udir[0]) dirs[nd++] = udir;
    dirs[nd++] = "/usr/share/icons";
    if (icon_theme[0] && strcmp(icon_theme, "hicolor")) themes[nt++] = icon_theme;
    themes[nt++] = "hicolor";
    for (int d = 0; d < nd; d++)
        for (int t = 0; t < nt; t++) {
            for (unsigned s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
                snprintf(out, n, "%s/%s/%dx%d/apps/%s.png",
                         dirs[d], themes[t], sizes[s], sizes[s], key);
                if (file_is_png(out)) return out;
            }
            /* any category under 48x48 (misc/utility/... themes) */
            snprintf(out, n, "%s/%s/48x48", dirs[d], themes[t]);
            {
                DIR *dp = opendir(out);
                if (dp) {
                    struct dirent *de;
                    while ((de = readdir(dp))) {
                        if (de->d_name[0] == '.' || strlen(de->d_name) > 120) continue;
                        {
                            /* build in a scratch sized for the worst case, then
                             * copy bounded (gcc can't bound %s args here) */
                            char tmp[2048];
                            int tn = snprintf(tmp, sizeof(tmp), "%s/%s/48x48/%s/%s.png",
                                              dirs[d], themes[t], de->d_name, key);
                            if (tn <= 0) continue;
                            if (tn >= (int)n) tn = (int)n - 1;
                            memcpy(out, tmp, (size_t)tn);
                            out[tn] = 0;
                        }
                        if (file_is_png(out)) { closedir(dp); return out; }
                    }
                    closedir(dp);
                }
            }
        }
    snprintf(out, n, "/usr/share/pixmaps/%s.png", key);
    if (file_is_png(out)) return out;
    return NULL;
}
/* cached find_icon_file(): keyed by the Icon= value; "" means negative hit. */
static const char *icon_path_cached(const char *icon, char *out, size_t n) {
    char key[128];
    int i;
    if (!icon || !*icon) return NULL;
    snprintf(key, sizeof(key), "%.127s", icon);
    for (i = 0; i < pcache_n; i++)
        if (!strcmp(pcache[i].key, key)) break;
    if (i == pcache_n) {
        PathEnt e;
        char tmp[256];
        snprintf(e.key, sizeof(e.key), "%s", key);
        if (find_icon_file(icon, tmp, sizeof(tmp)))
            snprintf(e.path, sizeof(e.path), "%.255s", tmp);
        else
            e.path[0] = 0;
        if ((size_t)pcache_n >= PATHCACHE) {
            memmove(&pcache[1], &pcache[0], (PATHCACHE - 1) * sizeof(PathEnt));
            pcache[0] = e;
            i = 0;
        } else {
            pcache[pcache_n++] = e;
            i = pcache_n - 1;
        }
    }
    if (!pcache[i].path[0]) return NULL;
    snprintf(out, n, "%.299s", pcache[i].path);
    return out;
}
/* LRU cache of scaled ARGB32 surfaces (NULL entries = negative cache) */
static cairo_surface_t *icon_surface(const char *path) {
    for (int i = 0; i < icache_n; i++) {
        if (!strcmp(icache[i].key, path)) {
            IconEnt t = icache[i];
            memmove(&icache[1], &icache[0], (size_t)i * sizeof(t));
            icache[0] = t;
            return icache[0].surf;
        }
    }
    {
        cairo_surface_t *im = cairo_image_surface_create_from_png(path);
        cairo_surface_t *cs = NULL;
        if (im && cairo_surface_status(im) == CAIRO_STATUS_SUCCESS) {
            int w = cairo_image_surface_get_width(im);
            int h = cairo_image_surface_get_height(im);
            if (w > 0 && h > 0) {
                cs = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, ICONPIX, ICONPIX);
                if (cs && cairo_surface_status(cs) == CAIRO_STATUS_SUCCESS) {
                    cairo_t *cr = cairo_create(cs);
                    cairo_scale(cr, (double)ICONPIX / w, (double)ICONPIX / h);
                    cairo_set_source_surface(cr, im, 0, 0);
                    cairo_paint(cr);
                    cairo_destroy(cr);
                } else {
                    if (cs) cairo_surface_destroy(cs);
                    cs = NULL;
                }
            }
        }
        if (im) cairo_surface_destroy(im);
        if (icache_n < ICONCACHE) {
            snprintf(icache[icache_n].key, sizeof(icache[icache_n].key), "%.299s", path);
            icache[icache_n].surf = cs;
            icache_n++;
        } else {
            if (icache[ICONCACHE - 1].surf)
                cairo_surface_destroy(icache[ICONCACHE - 1].surf);
            memmove(&icache[1], &icache[0], (ICONCACHE - 1) * sizeof(IconEnt));
            snprintf(icache[0].key, sizeof(icache[0].key), "%.299s", path);
            icache[0].surf = cs;
        }
        return cs;
    }
}
static void mask_bits(unsigned long m, int *shift, int *bits) {
    int s = 0, b = 0;
    if (!m) { *shift = 0; *bits = 0; return; }
    while (!(m & 1)) { m >>= 1; s++; }
    while (m & 1) { m >>= 1; b++; }
    *shift = s; *bits = b;
}
/* premultiplied cairo ARGB32 (bytes B,G,R,A) blended onto row bg -> pixel */
static unsigned long blend_pixel(const unsigned char *s, unsigned long bg) {
    int a = s[3];
    int r = s[2] + ((int)((bg >> 16) & 0xff) * (255 - a) + 127) / 255;
    int g = s[1] + ((int)((bg >> 8) & 0xff) * (255 - a) + 127) / 255;
    int b = s[0] + ((int)(bg & 0xff) * (255 - a) + 127) / 255;
    unsigned long p = 0;
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    if (ico_rbits) {
        unsigned long rv = ico_rbits >= 8 ? (unsigned)(r << (ico_rbits - 8))
                                          : (unsigned)(r >> (8 - ico_rbits));
        p |= (rv & ((1UL << ico_rbits) - 1)) << ico_rshift;
    }
    if (ico_gbits) {
        unsigned long gv = ico_gbits >= 8 ? (unsigned)(g << (ico_gbits - 8))
                                          : (unsigned)(g >> (8 - ico_gbits));
        p |= (gv & ((1UL << ico_gbits) - 1)) << ico_gshift;
    }
    if (ico_bbits) {
        unsigned long bv = ico_bbits >= 8 ? (unsigned)(b << (ico_bbits - 8))
                                          : (unsigned)(b >> (8 - ico_bbits));
        p |= (bv & ((1UL << ico_bbits) - 1)) << ico_bshift;
    }
    return p;
}
static void draw_icon_img(cairo_surface_t *sf, int x, int y, unsigned long bg) {
    unsigned char *d = cairo_image_surface_get_data(sf);
    int stride = cairo_image_surface_get_stride(sf);
    int w = cairo_image_surface_get_width(sf), h = cairo_image_surface_get_height(sf);
    XImage *img = XCreateImage(dpy, DefaultVisual(dpy, screen), DefaultDepth(dpy, screen),
                               ZPixmap, 0, NULL, (unsigned)w, (unsigned)h, 32, 0);
    if (!img) return;
    img->byte_order = ImageByteOrder(dpy);
    img->bitmap_bit_order = ImageByteOrder(dpy);
    XInitImage(img);
    img->data = malloc((size_t)img->bytes_per_line * (unsigned)img->height);
    if (!img->data) { XDestroyImage(img); return; }
    {
        unsigned int *pp = (unsigned int *)img->data;
        for (int yy = 0; yy < h; yy++) {
            const unsigned char *row = d + (size_t)yy * (size_t)stride;
            for (int xx = 0; xx < w; xx++)
                pp[(size_t)yy * (size_t)w + (size_t)xx] = (unsigned int)blend_pixel(row + xx * 4, bg);
        }
    }
    XPutImage(dpy, win, gc, img, 0, 0, x, y, (unsigned)w, (unsigned)h);
    XDestroyImage(img);
}
#endif /* HAVE_CAIRO */
/* byte offsets of the query subsequence inside name (UTF-8 start bytes only,
 * so matchers never split a multibyte char while drawing) */
static void match_pos(const char *name, const char *q, int *pos, int npos) {
    size_t ni = 0;
    for (int qi = 0; qi < npos; qi++) {
        char qc = (char)tolower((unsigned char)q[qi]);
        while (name[ni] && (char)tolower((unsigned char)name[ni]) != qc) ni++;
        if (!name[ni] || ((unsigned char)name[ni] & 0xC0) == 0x80) {
            for (int j = qi; j < npos; j++) pos[j] = -1;
            return;
        }
        pos[qi] = (int)ni++;
    }
}
/* draw a name with the fuzzy-matched bytes in hl (base otherwise) */
static void draw_match_text(XftColor *base, XftColor *hl, int x, int y,
                            const char *name, const int *pos, int npos) {
    char tmp[240];
    size_t len = strlen(name);
    int s = 0, pi = 0;
    if (!name[0]) return;
    if (len >= sizeof(tmp)) { runs_draw(NULL, base, x, y, name); return; }
    while (s < (int)len) {
        int hit = (pi < npos && pos[pi] == s);
        int e;
        if (hit) pi++;
        e = s + 1;
        while (e < (int)len && !(pi < npos && pos[pi] == e)) e++;
        memcpy(tmp, name + s, (size_t)(e - s));
        tmp[e - s] = 0;
        runs_draw(NULL, hit ? hl : base, x, y, tmp);
        x += runs_w(NULL, tmp);
        s = e;
    }
}
/* case-insensitive substring (strcasestr is GNU-only; avoid the dep) */
static int has_ci(const char *hay, const char *needle) {
    size_t n = strlen(needle);
    if (!n) return 0;
    for (const char *p = hay; *p; p++)
        if (!strncasecmp(p, needle, n)) return 1;
    return 0;
}
/* power actions: tint + default Nerd glyph + vector symbol by name; -1 when not a power action */
enum { SYM_POWER, SYM_RESTART, SYM_LOGOUT, SYM_LOCK, SYM_SLEEP };
static int power_kind(const char *name, const char **glyph, int *sym) {
    static const struct { const char *key; int pal; const char *g; int sym; } k[] = {
        { "shutdown",  PAL_RED,    "\xef\x80\x91", SYM_POWER   }, /* U+F011 power-off */
        { "power off", PAL_RED,    "\xef\x80\x91", SYM_POWER   },
        { "poweroff",  PAL_RED,    "\xef\x80\x91", SYM_POWER   },
        { "reboot",    PAL_GREEN,  "\xef\x80\x9e", SYM_RESTART }, /* U+F01E rotate */
        { "restart",   PAL_GREEN,  "\xef\x80\x9e", SYM_RESTART },
        { "logout",    PAL_YELLOW, "\xef\x82\x8b", SYM_LOGOUT  }, /* U+F08B sign-out */
        { "log out",   PAL_YELLOW, "\xef\x82\x8b", SYM_LOGOUT  },
        { "lock",      PAL_BLUE,   "\xef\x80\xa3", SYM_LOCK    }, /* U+F023 lock */
        { "suspend",   PAL_PURPLE, "\xef\x86\x86", SYM_SLEEP   }, /* U+F186 moon */
        { "sleep",     PAL_PURPLE, "\xef\x86\x86", SYM_SLEEP   },
    };
    size_t i;
    for (i = 0; i < sizeof(k) / sizeof(k[0]); i++)
        if (has_ci(name, k[i].key)) break;
    if (i == sizeof(k) / sizeof(k[0])) {
        if (strcasecmp(name, "off")) return -1;
        i = 0; /* default entry */
    }
    if (glyph) *glyph = k[i].g;
    if (sym) *sym = k[i].sym;
    return k[i].pal;
}
/* tile color: power tint, else a stable pick from the name */
static int tile_pal(const char *name) {
    int p = power_kind(name, NULL, NULL);
    unsigned h = 2166136261u;
    if (p >= 0) return p;
    for (const unsigned char *s = (const unsigned char *)name; *s; s++) h = (h ^ *s) * 16777619u;
    return (int)(h % NPAL);
}
#ifdef HAVE_CAIRO
/* SF Symbols-style power icon, drawn as vectors on a sz x sz tile at (x, y).
 * bg = tile fill (0xRRGGBB), fg = symbol color. */
static void draw_power_sym(int sym, int x, int y, int sz, unsigned long bg, unsigned long fg) {
    cairo_surface_t *sf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, sz, sz);
    cairo_t *cr;
    double s = sz * 0.66, lw = s * 0.1;
    if (cairo_surface_status(sf) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(sf); return; }
    cr = cairo_create(sf);
    /* unit box: the symbol fills 0..1, centered on the tile */
    cairo_translate(cr, (sz - s) / 2.0, (sz - s) / 2.0);
    cairo_scale(cr, s, s);
    lw /= s;
    cairo_set_line_width(cr, lw < 0.08 ? 0.08 : lw);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_set_source_rgb(cr, ((fg >> 16) & 0xff) / 255.0, ((fg >> 8) & 0xff) / 255.0,
                         (fg & 0xff) / 255.0);
    switch (sym) {
    case SYM_POWER: /* power: open ring + bar */
        cairo_arc(cr, 0.5, 0.54, 0.42, -M_PI / 2 + 0.62, 3 * M_PI / 2 - 0.62);
        cairo_stroke(cr);
        cairo_move_to(cr, 0.5, 0.04);
        cairo_line_to(cr, 0.5, 0.5);
        cairo_stroke(cr);
        break;
    case SYM_RESTART: /* arrow.clockwise: ring with a head at 12 o'clock */
        cairo_arc(cr, 0.5, 0.54, 0.42, -M_PI / 2 + 0.75, 3 * M_PI / 2 - 0.05);
        cairo_stroke(cr);
        cairo_move_to(cr, 0.72, 0.12);
        cairo_line_to(cr, 0.46, 0.0);
        cairo_line_to(cr, 0.46, 0.24);
        cairo_close_path(cr);
        cairo_fill_preserve(cr);
        cairo_stroke(cr);
        break;
    case SYM_LOGOUT: /* rectangle.portrait.and.arrow.right: open frame + arrow */
        cairo_move_to(cr, 0.58, 0.3);
        cairo_arc_negative(cr, 0.46, 0.14, 0.12, 0, -M_PI / 2);
        cairo_arc_negative(cr, 0.18, 0.14, 0.12, -M_PI / 2, -M_PI);
        cairo_arc_negative(cr, 0.18, 0.86, 0.12, M_PI, M_PI / 2);
        cairo_arc_negative(cr, 0.46, 0.86, 0.12, M_PI / 2, 0);
        cairo_line_to(cr, 0.58, 0.7);
        cairo_stroke(cr);
        cairo_move_to(cr, 0.36, 0.5);
        cairo_line_to(cr, 0.96, 0.5);
        cairo_move_to(cr, 0.8, 0.33);
        cairo_line_to(cr, 0.97, 0.5);
        cairo_line_to(cr, 0.8, 0.67);
        cairo_stroke(cr);
        break;
    case SYM_LOCK: /* lock.fill: shackle + solid body */
        cairo_move_to(cr, 0.28, 0.48);
        cairo_arc(cr, 0.5, 0.3, 0.22, M_PI, 2 * M_PI);
        cairo_line_to(cr, 0.72, 0.48);
        cairo_stroke(cr);
        cairo_new_sub_path(cr);
        cairo_arc(cr, 0.24, 0.52, 0.08, M_PI, 3 * M_PI / 2);
        cairo_arc(cr, 0.76, 0.52, 0.08, 3 * M_PI / 2, 2 * M_PI);
        cairo_arc(cr, 0.76, 0.92, 0.08, 0, M_PI / 2);
        cairo_arc(cr, 0.24, 0.92, 0.08, M_PI / 2, M_PI);
        cairo_close_path(cr);
        cairo_fill(cr);
        break;
    case SYM_SLEEP: /* moon.fill: disc minus an offset disc */
        cairo_arc(cr, 0.48, 0.52, 0.46, 0, 2 * M_PI);
        cairo_fill(cr);
        cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
        cairo_arc(cr, 0.78, 0.26, 0.38, 0, 2 * M_PI);
        cairo_fill(cr);
        break;
    }
    cairo_destroy(cr);
    cairo_surface_flush(sf);
    draw_icon_img(sf, x, y, bg);
    cairo_surface_destroy(sf);
}
#endif
/* Nerd glyph prompt per mode, ASCII fallback when the font lacks the glyph */
static const char *mode_glyph(void) {
    static const char *g[5] = {
        "\xef\x80\x82",           /* U+F002 search  */
        "\xef\x80\x85",           /* U+F005 star    */
        "\xef\x80\x91",           /* U+F011 power   */
        "\xef\x87\xac",           /* U+F1EC calc    */
        "\xef\x86\xab",           /* U+F1AB language */
    };
    static const char *a[5] = { ">", "*", "\xc2\xbb", "\xe2\x88\x91", "\xe2\x87\x84" };
    return pick_icon(g[mode], a[mode]);
}
static const char *placeholder(void) {
    switch (mode) {
    case MODE_DRUN: return "type to filter apps\xe2\x80\xa6";
    case MODE_FAV:  return "type to filter favorites\xe2\x80\xa6";
    case MODE_POWER: return "what do you want to do\xe2\x80\xa6";
    case MODE_CALC: return "e.g. 2*(3+4)^2 + sqrt(16)";
    case MODE_TRANSLATE: return "type or ctrl+v the text to translate\xe2\x80\xa6";
    }
    return "";
}
static const char *help_hint(void) {
    if (mode == MODE_CALC) return "\xe2\x86\xb5 copy \xc2\xb7 esc quit";
    if (mode == MODE_TRANSLATE)
        return tr_state == TR_DONE && tr_total <= tr_vis ? "\xe2\x86\xb5 copy \xc2\xb7 esc quit"
            : tr_state == TR_DONE ? "\xe2\x86\xb5 copy \xc2\xb7 \xe2\x86\x91\xe2\x86\x93 scroll \xc2\xb7 esc quit"
            : "\xe2\x86\xb5 translate \xc2\xb7 ctrl+v paste \xc2\xb7 esc quit";
    return "\xe2\x86\x91\xe2\x86\x93 move \xc2\xb7 \xe2\x86\xb5 run \xc2\xb7 esc quit";
}

/* One hit-test for hover and clicks; reject bands, margins and gaps before
 * division (negative division truncates to zero in C). */
static int hit_entry(int mx, int my) {
    if (mx < 0 || mx >= WW || my < input_h + opt_pad_t ||
        my >= HH - footer_h - opt_pad_b || mode == MODE_CALC || mode == MODE_TRANSLATE) return -1;
    int idx;
    if (mode == MODE_DRUN) {
        if (mx < opt_margin + opt_pad_l || mx >= WW - opt_margin - opt_pad_r) return -1;
        int dy = my - input_h - opt_pad_t;
        int r = dy / row_h, y = dy % row_h;
        if (r >= list_rows || y >= row_h - opt_row_gap) return -1;
        idx = scroll + r;
    } else {
        int gw = opt_cols * cell_w + opt_cell_gap_x * (opt_cols - 1);
        int gx0 = opt_pad_l + (WW - opt_pad_l - opt_pad_r - gw) / 2;
        int dx = mx - gx0, dy = my - input_h - opt_pad_t;
        if (dx < 0 || dy < 0) return -1;
        int cx = dx / (cell_w + opt_cell_gap_x), cy = dy / (cell_h + opt_cell_gap_y);
        if (cx >= opt_cols || cy >= opt_lines ||
            dx % (cell_w + opt_cell_gap_x) >= cell_w ||
            dy % (cell_h + opt_cell_gap_y) >= cell_h) return -1;
        idx = scroll + cy * opt_cols + cx;
    }
    return idx >= 0 && idx < nfilt ? idx : -1;
}

/* The end of s that fits in maxw, so long input shows its last part. */
static const char *text_tail(const char *s, int maxw) {
    const char *p = s + strlen(s);
    while (p > s) {   /* never measure all of s: Xft widths overflow at 32767 px */
        const char *q = p - 1;
        while (q > s && ((unsigned char)*q & 0xC0) == 0x80) q--;
        if (runs_w(NULL, q) > maxw) break;
        p = q;
    }
    return p;
}
/* Wrap s at spaces to maxw and draw at most max of its lines, from line first,
 * with that line at y. Returns the number of lines in all of s. */
static int draw_wrapped(XftColor *c, int x, int y, int maxw, int lh, int first, int max, const char *s) {
    char line[1024];
    int nl = 0;
    for (; *s; nl++) {
        size_t in = 0, len = 0, cut_in = 0, cut = 0;
        int w = 0;
        while (s[in] && s[in] != '\n' && len < sizeof(line) - 5) {
            char ch[5];
            int cl;
            u8dec((const unsigned char *)s + in, strnlen(s + in, 4), &cl);
            memcpy(ch, s + in, (size_t)cl);
            ch[cl] = 0;
            if (cl == 1 && (ch[0] & 0x80)) ch[0] = '?';   /* bad byte */
            if (ch[0] == '\t') ch[0] = ' ';
            w += runs_w(NULL, ch);
            if (len > 0 && w > maxw && ch[0] != ' ') break;
            memcpy(line + len, ch, (size_t)cl);
            len += (size_t)cl;
            in += (size_t)cl;
            if (ch[0] == ' ') { cut = len; cut_in = in; }
        }
        if (s[in] && s[in] != '\n' && cut > 0) { len = cut; in = cut_in; }
        line[len] = 0;
        if (nl >= first && nl - first < max) runs_draw(NULL, c, x, y + (nl - first) * lh, line);
        s += in;
        if (*s == '\n') s++;
    }
    return nl;
}

/* ============ draw ============ */
static void draw(void) {
    unsigned n;
    Entry *vec = cur_vec(&n);
    int base;
    char cnt[32];
    (void)n;
    if (!xd) return;
    XSetForeground(dpy, gc, c_bg.pixel);
    XFillRectangle(dpy, win, gc, 0, 0, (unsigned)WW, (unsigned)HH);

    /* ---- input band: rounded search field ---- */
    int bm = input_h >= 40 ? 10 : 4;          /* field margin */
    int bx = 12, bw = WW - 24, bh = input_h - 2 * bm;
    fill_rrect(c_band.pixel, bx, bm, bw, bh, bh / 2 < 10 ? bh / 2 : 10);
    base = input_h / 2 + (f_main ? (f_main->ascent - f_main->descent) / 2 : 5);
    static const char *badge[5] = { "drun", "fav", "power", "calc", "translate" };
    {
        const char *gly = mode_glyph(), *shown;
        int tx = bx + 14;
        runs_draw(NULL, &c_acc, tx, base, gly);
        tx += runs_w(NULL, gly) + 12;
        shown = text_tail(query, bx + bw - 6 - runs_w(NULL, badge[mode]) - 20 - 16 - tx);
        runs_draw(NULL, &c_fg, tx, base, shown);
        if (qlen == 0) runs_draw(NULL, &c_dim, tx + runs_w(NULL, shown) + 10, base, placeholder());
        fill_rrect(c_acc.pixel, tx + runs_w(NULL, shown) + 6, input_h / 2 - 10, 2, 20, 0);
    }
    {
        const char *b = badge[mode];
        int tw = runs_w(NULL, b), ph = bh - 12, pw = tw + 20;
        int px = bx + bw - 6 - pw;
        if (ph >= 12) fill_rrect(c_sel.pixel, px, bm + 6, pw, ph, ph / 2);
        runs_draw(NULL, &c_acc, px + 10, base, b);
    }

    if (mode == MODE_DRUN) {
        int icol = opt_drun_icons ? 40 : 0;   /* icon column width */
        int tx = opt_margin + opt_pad_l + opt_text_pad + icol; /* text origin */
        int maxw = WW - 2 * opt_margin - opt_pad_l - opt_pad_r - icol - 2 * opt_text_pad;
        for (int r = 0; r < list_rows; r++) {
            int idx = scroll + r;
            int y = input_h + opt_pad_t + r * row_h;
            int ty = y + (row_h - opt_row_gap) / 2 + (f_main ? (f_main->ascent - f_main->descent) / 2 : 5);
            char label[180];
            int pos[MAXQ];
            int npos = 0;
            if (idx >= nfilt) break;
            {
                char fl[16];
                const char *ic;
                int iw;
#ifdef HAVE_CAIRO
                char ipath[300];
                cairo_surface_t *isf = NULL;
                if (icol > 0 && icon_path_cached(vec[filt[idx]].icon, ipath, sizeof(ipath)))
                    isf = icon_surface(ipath);
#endif
                if (runs_w(NULL, vec[filt[idx]].name) > maxw) {
                    ellipsize(vec[filt[idx]].name, maxw, label, sizeof(label));
                } else {
                    snprintf(label, sizeof(label), "%s", vec[filt[idx]].name);
                }
                if (qlen > 0) { match_pos(label, query, pos, qlen); npos = qlen; }
                /* pill first: it is opaque and would erase anything under it */
                if (idx == sel)
                    pill(opt_margin + opt_pad_l, y,
                         WW - 2 * opt_margin - opt_pad_l - opt_pad_r,
                         row_h - opt_row_gap, 10, c_sel.pixel, c_selout.pixel);
                if (icol > 0) {
#ifdef HAVE_CAIRO
                    if (isf) {
                        unsigned long bg = (idx == sel) ? c_sel.pixel : T_BG;
                        draw_icon_img(isf, opt_margin + opt_pad_l + opt_text_pad + (icol - ICONPIX) / 2, y + (row_h - opt_row_gap - ICONPIX) / 2, bg);
                    } else
#endif
                    {
                        first_letter(vec[filt[idx]].name, fl, sizeof(fl));
                        ic = pick_icon(icon_glyph(vec[filt[idx]].icon), fl);
                        iw = runs_w(f_main, ic);
                        runs_draw(f_main, idx == sel ? &c_fg : &c_acc,
                            opt_margin + opt_pad_l + opt_text_pad + (icol - iw) / 2, ty, ic);
                    }
                }
                draw_match_text(&c_fg, &c_acc, tx, ty, label, npos ? pos : NULL, npos);
            }
        }
        if (!nfilt) {
            const char *msg = qlen ? "\xe2\x86\xb5 run as command" : "no apps found";
            runs_draw(NULL, &c_dim, tx - icol,
                input_h + opt_pad_t + row_h / 2 + (f_main ? (f_main->ascent - f_main->descent) / 2 : 5), msg);
        }
    } else if (mode == MODE_CALC) {
        double v;
        char res[64];
        int cy = input_h + opt_pad_t + ((HH - input_h - footer_h - opt_pad_t - opt_pad_b) / 2);
        int ty = cy + (f_big ? (f_big->ascent - f_big->descent) / 2 : 5);
        if (qlen) {
            char echo[160];
            ellipsize(query, WW - 40, echo, sizeof(echo));
            runs_draw(NULL, &c_dim, 20, input_h + 22, echo);
        }
        if (calc_eval(query, &v)) {
            calc_str(v, res, sizeof(res));
            runs_draw(f_big, &c_acc, 20, ty, res);
        } else if (qlen) {
            runs_draw(NULL, &c_dim, 20, ty, "nope - check the expression");
        }
    } else if (mode == MODE_TRANSLATE) {
        int lh = f_main ? f_main->ascent + f_main->descent + 4 : 20;
        int top = input_h + opt_pad_t + 8;
        int ty = top + (f_main ? f_main->ascent : 14);
        int lines = (HH - footer_h - opt_pad_b - 4 - top) / lh;
        char wait[64];
        const char *res = NULL;
        XftColor *rc = &c_fg;
        int nq, nr = 0, start, maxtop;
        if (lines < 1) lines = 1;
        if (tr_state == TR_DONE) res = tr_buf;
        else if (tr_state == TR_FAIL) { res = tr_msg; rc = &c_acc; }
        else if (tr_state == TR_BUSY) {
            snprintf(wait, sizeof(wait), "translating\xe2\x80\xa6 %ds", (int)(time(NULL) - tr_start));
            res = wait; rc = &c_dim;
        }
        /* one scrolled text: the original, a rule, the result */
        nq = draw_wrapped(&c_dim, 20, 0, WW - 40, lh, 0, 0, query);
        if (res) nr = draw_wrapped(rc, 20, 0, WW - 40, lh, 0, 0, res);
        start = nq && nr ? nq + 1 : nq;
        tr_total = start + nr;
        tr_vis = lines;
        maxtop = tr_total > lines ? tr_total - lines : 0;
        if (tr_top < 0) tr_top = tr_state == TR_DONE || tr_state == TR_FAIL ? start : maxtop;
        if (tr_top > maxtop) tr_top = maxtop;
        if (tr_top < nq) draw_wrapped(&c_dim, 20, ty, WW - 40, lh, tr_top, lines, query);
        if (start > nq && nq >= tr_top && nq - tr_top < lines) {
            XSetForeground(dpy, gc, c_div.pixel);
            XFillRectangle(dpy, win, gc, 20, top + (nq - tr_top) * lh + lh / 2, (unsigned)(WW - 40), 1);
        }
        if (res) {
            int skip = tr_top > start ? tr_top - start : 0;   /* result lines above the view */
            int row = start + skip - tr_top;
            draw_wrapped(rc, 20, ty + row * lh, WW - 40, lh, skip, lines - row, res);
        }
    } else {
        int per = opt_cols * opt_lines;
        int gw = opt_cols * cell_w + opt_cell_gap_x * (opt_cols - 1);
        int gx0 = opt_pad_l + (WW - opt_pad_l - opt_pad_r - gw) / 2;
        int gy0 = input_h + opt_pad_t;
        if (per < 1) per = 1;
        for (int k = 0; k < per; k++) {
            int idx = scroll + k;
            int cx = gx0 + (k % opt_cols) * (cell_w + opt_cell_gap_x);
            int cy = gy0 + (k / opt_cols) * (cell_h + opt_cell_gap_y);
            char fl[16], label[96];
            const char *ic;
            int iw, ty;
            if (idx >= nfilt) break;
            const char *name = vec[filt[idx]].name, *own = vec[filt[idx]].icon, *pg = NULL;
            int psym = -1, pk = power_kind(name, &pg, &psym);
            int compact = cell_w < 80 || cell_h < 80;
            if (idx == sel)
                pill(cx + 6, cy + 2, cell_w - 12, cell_h - 4, compact ? 6 : 12,
                    c_sel.pixel, c_selout.pixel);
            first_letter(name, fl, sizeof(fl));
            ic = pick_icon(own && *own ? own : pg, fl);
            if (compact) {
                if (runs_w(f_main, ic) > cell_w - 8) ic = fl;
                iw = runs_w(f_main, ic);
                runs_draw(f_main, idx == sel ? &c_fg : pk >= 0 ? &c_pal[pk] : &c_acc,
                    cx + (cell_w - iw) / 2, cy + cell_h / 2, ic);
                ellipsize(name, cell_w - 8, label, sizeof(label));
                ty = cy + cell_h - 8;
            } else {
                /* rounded color tile above the label, both centered in the cell */
                int lh = f_main ? f_main->ascent + f_main->descent : 16;
                int ts = cell_h - 24 - lh, p = tile_pal(name);
                if (ts > 56) ts = 56;
                if (ts > cell_w - 24) ts = cell_w - 24;
                int top = cy + (cell_h - ts - 8 - lh) / 2, tx0 = cx + (cell_w - ts) / 2;
                XftFont *icon_font = ts >= 44 ? f_big : f_main;
                unsigned long tbg = mix_hex(T_BG, pal_hex[p], idx == sel ? 34 : 22);
                fill_rrect(tbg, tx0, top, ts, ts, ts / 4);
#ifdef HAVE_CAIRO
                if (psym >= 0 && !(own && *own)) {
                    int pad = ts / 10;
                    draw_power_sym(psym, tx0 + pad, top + pad, ts - 2 * pad, tbg, pal_hex[p]);
                } else
#endif
                {
                    if (runs_w(icon_font, ic) > ts - 4) ic = fl;
                    iw = runs_w(icon_font, ic);
                    runs_draw(icon_font, &c_pal[p], cx + (cell_w - iw) / 2,
                        top + ts / 2 + (icon_font->ascent - icon_font->descent) / 2, ic);
                }
                ellipsize(name, cell_w - 24, label, sizeof(label));
                ty = top + ts + 8 + (f_main ? f_main->ascent : 12);
            }
            iw = runs_w(NULL, label);
            runs_draw(NULL, idx == sel ? &c_fg : &c_dim, cx + (cell_w - iw) / 2, ty, label);
        }
        if (!nfilt) {
            runs_draw(NULL, &c_dim, 26,
                input_h + ((HH - input_h - footer_h) / 2) +
                (f_main ? (f_main->ascent - f_main->descent) / 2 : 5),
                "no match - clear the filter to see all");
        }
    }

    /* footer band */
    {
        int fy = HH - footer_h / 2 + (f_main ? (f_main->ascent - f_main->descent) / 2 : 5);
        int vis = (mode == MODE_DRUN) ? list_rows : opt_cols * opt_lines;
        XSetForeground(dpy, gc, c_div.pixel);
        XFillRectangle(dpy, win, gc, 0, HH - footer_h, (unsigned)WW, 1);
        if (mode == MODE_TRANSLATE && tr_total > tr_vis) {
            int end = tr_top + tr_vis;
            snprintf(cnt, sizeof(cnt), "%s%s %d/%d", tr_top > 0 ? "\xe2\x96\xb4" : "",
                end < tr_total ? "\xe2\x96\xbe" : "", end, tr_total);
        } else if (mode == MODE_CALC || mode == MODE_TRANSLATE) {
            snprintf(cnt, sizeof(cnt), "%s", mode == MODE_CALC ? "math" : "dani-ai");
        } else {
            snprintf(cnt, sizeof(cnt), "%d/%d", nfilt ? sel + 1 : 0, nfilt);
            if (nfilt > 0 && (scroll + vis < nfilt || scroll > 0)) {
                const char *ch = scroll + vis < nfilt ? "\xe2\x96\xbe" : "\xe2\x96\xb4";
                runs_draw(NULL, &c_dim, WW - 16 - runs_w(NULL, cnt) - 20, fy, ch);
            }
        }
        runs_draw(NULL, &c_dim, WW - 16 - runs_w(NULL, cnt), fy, cnt);
        if (run_err[0]) {
            char msg[160];
            ellipsize(run_err, WW - 32 - runs_w(NULL, cnt) - 32, msg, sizeof(msg));
            runs_draw(NULL, &c_acc, 16, fy, msg);
        } else runs_draw(NULL, &c_dim, 16, fy, help_hint());
    }
    XFlush(dpy);
}

/* ============ launch: wordexp + fork+exec, like menucmd ============ */
/* 0 = started. On failure run_err tells the user why. */
static int launch(const char *cmd, const char *name) {
    wordexp_t w = {0};
    int fd[2], err = 0;
    run_err[0] = 0;
    if (!cmd || !*cmd) return -1;
    int rc = wordexp(cmd, &w, WRDE_NOCMD);
    if (rc) {
        if (rc == WRDE_NOSPACE) wordfree(&w);
        fprintf(stderr, "dani-run: invalid command (wordexp %d)\n", rc);
        snprintf(run_err, sizeof(run_err), "invalid command");
        return -1;
    }
    if (!w.we_wordc) { wordfree(&w); return -1; }
    /* the pipe closes on a good exec; on a bad one it carries errno */
    if (pipe(fd)) { fd[0] = fd[1] = -1; }
    else { fcntl(fd[0], F_SETFD, FD_CLOEXEC); fcntl(fd[1], F_SETFD, FD_CLOEXEC); }
    {
        pid_t pid = fork();
        if (pid == -1) err = errno;
        if (pid == 0) {
            if (dpy) close(ConnectionNumber(dpy));
            setsid();
            execvp(w.we_wordv[0], (char *const *)w.we_wordv);
            err = errno;
            fprintf(stderr, "dani-run: exec %s failed: %s\n", w.we_wordv[0], strerror(err));
            ssize_t sent = write(fd[1], &err, sizeof(err));
            (void)sent;
            _exit(1);
        }
        if (fd[1] >= 0) close(fd[1]);
        if (pid > 0 && fd[0] >= 0) {
            ssize_t n;
            while ((n = read(fd[0], &err, sizeof(err))) < 0 && errno == EINTR) {}
            if (n != (ssize_t)sizeof(err)) err = 0;
            else waitpid(pid, NULL, 0);
        }
        if (fd[0] >= 0) close(fd[0]);
    }
    if (err)
        snprintf(run_err, sizeof(run_err), "%.100s: %s", w.we_wordv[0],
            err == ENOENT ? "command not found" : strerror(err));
    else hist_save(name);
    wordfree(&w);
    return err ? -1 : 0;
}

/* ============ moves ============ */
static void move_sel(int d) {
    if (!nfilt) return;
    sel += d;
    if (sel < 0) sel = 0;
    if (sel >= nfilt) sel = nfilt - 1;
    if (mode == MODE_DRUN) {
        if (sel < scroll) scroll = sel;
        if (sel >= scroll + list_rows) scroll = sel - list_rows + 1;
    } else {
        int per = opt_cols * opt_lines;
        if (per < 1) per = 1;
        if (sel < scroll) scroll = (sel / per) * per;
        if (sel >= scroll + per) scroll = (sel / per) * per;
    }
}
static void activate(void) {
    unsigned n;
    Entry *vec = cur_vec(&n);
    if (mode == MODE_CALC) {
        double v;
        char res[64];
        if (!calc_eval(query, &v)) return; /* draw() already says so */
        calc_str(v, res, sizeof(res));
        printf("%s\n", res);
        fflush(stdout);
        XCloseDisplay(dpy);
        dpy = NULL;
        to_clipboard(res);
        exit(0);
    }
    if (mode == MODE_TRANSLATE) {
        if (tr_state == TR_DONE) {   /* second Enter: copy and quit */
            printf("%s\n", tr_buf);
            fflush(stdout);
            XCloseDisplay(dpy);
            dpy = NULL;
            to_clipboard(tr_buf);
            exit(0);
        }
        if (tr_state != TR_BUSY) { tr_begin(); draw(); }
        return;
    }
    if (nfilt > 0) {
        if (launch(vec[filt[sel]].exec, vec[filt[sel]].name)) { draw(); return; }
    } else if (mode == MODE_DRUN && qlen > 0) {
        /* drun with no match: run the query as a direct command (dmenu_run style) */
        if (launch(query, query)) { draw(); return; }
    } else return;
    XCloseDisplay(dpy);
    exit(0);
}

/* Validate lookup output before any indexing/copy. Overflow reports required
 * bytes, not initialized bytes; discard the commit without changing query. */
static int lookup_length(int n, size_t cap, int use_im, Status status, KeySym *ks) {
    if ((use_im && status == XBufferOverflow) || n < 0 || (size_t)n >= cap) return -1;
    if (use_im) {
        if (status != XLookupKeySym && status != XLookupBoth) *ks = NoSymbol;
        if (status != XLookupChars && status != XLookupBoth) return 0;
    }
    return n;
}

/* ============ main ============ */
static void usage(const char *a0) {
    printf("Usage: %s [--fav|--power|--calc|--translate|--list|--help]\n"
           "  (no flag)     drun: vertical fuzzy list from .desktop\n"
           "  --fav         grid of favorite apps (filterable)\n"
           "  --power       grid power menu\n"
           "  --calc        calculator: Enter = copy result + print to stdout\n"
           "  --translate   translate with dani-ai: Enter = translate, Enter again = copy\n"
           "  --list        dump Name<TAB>Exec, no X\n", a0);
}

/* Area of the monitor under the pointer; the whole screen without Xinerama. */
static void pointer_monitor(int *x, int *y, int *w, int *h) {
    int n = 0, px, py, wx, wy;
    unsigned mask;
    Window r, c;
    *x = *y = 0;
    *w = DisplayWidth(dpy, screen); *h = DisplayHeight(dpy, screen);
    if (!XQueryPointer(dpy, RootWindow(dpy, screen), &r, &c, &px, &py, &wx, &wy, &mask)) return;
    XineramaScreenInfo *m = XineramaIsActive(dpy) ? XineramaQueryScreens(dpy, &n) : NULL;
    for (int i = 0; i < n; i++)
        if (px >= m[i].x_org && px < m[i].x_org + m[i].width &&
            py >= m[i].y_org && py < m[i].y_org + m[i].height) {
            *x = m[i].x_org; *y = m[i].y_org;
            *w = m[i].width; *h = m[i].height;
            break;
        }
    if (m) XFree(m);
}
int main(int argc, char **argv) {
    int do_list = 0;
    setlocale(LC_ALL, "");
    setlocale(LC_NUMERIC, "C"); /* calc: strtod/printf always use '.' */
    /* Read XMODIFIERS (e.g. @im=fcitx or @im=ibus), so XOpenIM finds the input method. */
    if (!XSetLocaleModifiers("")) XSetLocaleModifiers("@im=none");
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--fav")) mode = MODE_FAV;
        else if (!strcmp(argv[i], "--power")) mode = MODE_POWER;
        else if (!strcmp(argv[i], "--calc")) mode = MODE_CALC;
        else if (!strcmp(argv[i], "--translate")) mode = MODE_TRANSLATE;
        else if (!strcmp(argv[i], "--list")) do_list = 1;
        else if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
            usage(argv[0]);
            return 0;
        } else {
            fprintf(stderr, "dani-run: unknown arg '%s'\n", argv[i]);
            usage(argv[0]);
            return 1;
        }
    }
    load_wm_theme();
    defaults();
    load_run_config();
    if (mode == MODE_POWER) {
        if (power_cols > 0) opt_cols = power_cols;
        if (power_lines > 0) opt_lines = power_lines;
        if (power_cell_w > 0) cell_w = power_cell_w;
        if (power_cell_h > 0) cell_h = power_cell_h;
    }
#ifdef HAVE_CAIRO
    load_gtk_icon_theme();
#endif
    resolve_padding();
    row_h = 34 + opt_row_gap;
    if (!font_pat[0]) {
        if (T_FONT[0]) snprintf(font_pat, sizeof(font_pat), "%.255s", T_FONT);
        else snprintf(font_pat, sizeof(font_pat), "SpaceMono Nerd Font:size=11");
    }
    if (mode == MODE_DRUN) load_drun();
    hist_load();
    refilter();

    if (do_list) {
        unsigned n;
        Entry *vec = cur_vec(&n);
        for (int i = 0; i < nfilt; i++)
            printf("%s\t%s\n", vec[filt[i]].name, vec[filt[i]].exec);
        return 0;
    }

    if (mode == MODE_TRANSLATE) {
        signal(SIGPIPE, SIG_IGN);   /* dani-ai may exit before it reads the query */
        paste_text(0);              /* selected text, if any */
    }
    dpy = XOpenDisplay(NULL);
    if (!dpy) { fprintf(stderr, "dani-run: cannot open display\n"); return 1; }
    screen = DefaultScreen(dpy);
    load_wm_palette();
    {
        int mx, my, sw, sh;
        pointer_monitor(&mx, &my, &sw, &sh);
        if (mode == MODE_DRUN || mode == MODE_CALC || mode == MODE_TRANSLATE) {
            /* fit short screens: shrink the visible rows, minimum 3 */
            int maxrows = (sh - 80 - input_h - footer_h - opt_pad_t - opt_pad_b) / row_h;
            if (maxrows < 3) maxrows = 3;
            if (list_rows > maxrows) { list_rows = maxrows; refilter(); }
            WW = opt_width; HH = input_h + row_h * list_rows + footer_h + opt_pad_t + opt_pad_b;
        }
        else {
            int available_w = sw - 40 - opt_pad_l - opt_pad_r - 32;
            int available_h = sh - 80 - input_h - footer_h - opt_pad_t - opt_pad_b;
            int fit_cols = (available_w + opt_cell_gap_x) / (cell_w + opt_cell_gap_x);
            int fit_rows = (available_h + opt_cell_gap_y) / (cell_h + opt_cell_gap_y);
            if (fit_cols < 1) fit_cols = 1;
            if (fit_rows < 1) fit_rows = 1;
            if (opt_cols > fit_cols) opt_cols = fit_cols;
            if (opt_lines > fit_rows) opt_lines = fit_rows;
            refilter();
            WW = opt_cols * cell_w + opt_cell_gap_x * (opt_cols - 1) + opt_pad_l + opt_pad_r + 32;
            HH = input_h + opt_pad_t + opt_lines * cell_h + (opt_lines - 1) * opt_cell_gap_y + opt_pad_b + footer_h;
        }
        if (WW > sw - 40) WW = sw - 40;
        if (HH > sh - 80) HH = sh - 80;
        {
            XSetWindowAttributes wa = { .override_redirect = True, .background_pixel = T_BG };
            win = XCreateWindow(dpy, RootWindow(dpy, screen),
                mx + (sw - WW) / 2, my + (sh - HH) / 3, (unsigned)WW, (unsigned)HH, 0,
                CopyFromParent, InputOutput, CopyFromParent,
                CWOverrideRedirect | CWBackPixel, &wa);
        }
        {
            Atom ty = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False);
            Atom dg = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DIALOG", False);
            if (ty != None && dg != None) XChangeProperty(dpy, win, ty, XA_ATOM, 32, PropModeReplace, (unsigned char *)&dg, 1);
            /* Mark as ABOVE so compositor and WM know this stays on top */
            Atom state = XInternAtom(dpy, "_NET_WM_STATE", False);
            Atom above = XInternAtom(dpy, "_NET_WM_STATE_ABOVE", False);
            if (state != None && above != None)
                XChangeProperty(dpy, win, state, XA_ATOM, 32, PropModeReplace, (unsigned char *)&above, 1);
            XStoreName(dpy, win, mode == MODE_FAV ? "dani-run fav" : mode == MODE_POWER ? "dani-run power" : mode == MODE_CALC ? "dani-run calc" : mode == MODE_TRANSLATE ? "dani-run translate" : "dani-run");
            /* whole-window translucency: dani-comp reads _NET_WM_WINDOW_OPACITY
             * for every window (incl. override-redirect) and composites alpha */
            if (opt_opacity < 100) {
                Atom opac = XInternAtom(dpy, "_NET_WM_WINDOW_OPACITY", False);
                if (opac != None) {
                    unsigned long op = 0xffffffffUL * (unsigned long)opt_opacity / 100UL;
                    XChangeProperty(dpy, win, opac, XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&op, 1);
                }
            }
        }
        XSelectInput(dpy, win, ExposureMask | KeyPressMask | ButtonPressMask | PointerMotionMask);
        XMapWindow(dpy, win);
        xim = XOpenIM(dpy, NULL, NULL, NULL);
        if (xim) {
            xic = XCreateIC(xim, XNInputStyle, XIMPreeditNothing | XIMStatusNothing,
                XNClientWindow, win, XNFocusWindow, win, NULL);
        }
        if (xic) {
            /* the input method may need more events than ours; it gets keys only with focus */
            long im_mask = 0;
            if (!XGetICValues(xic, XNFilterEvents, &im_mask, NULL))
                XSelectInput(dpy, win, ExposureMask | KeyPressMask | ButtonPressMask |
                    PointerMotionMask | im_mask);
            XSetICFocus(xic);
        }
        /* grab keyboard: let our WM pass (daniwm never grabs override windows) */
        int grabbed = 0;
        for (int i = 0; i < 100; i++) {
            if (XGrabKeyboard(dpy, win, True, GrabModeAsync, GrabModeAsync, CurrentTime) == GrabSuccess) {
                grabbed = 1; break;
            }
            usleep(10000);
        }
        if (!grabbed) {
            fprintf(stderr, "dani-run: cannot grab keyboard\n");
            XCloseDisplay(dpy);
            return 1;
        }
    }
    /* fonts: main + Nerd fallbacks (like bar.c), text fallbacks open on a glyph miss */
    f_main = XftFontOpenName(dpy, screen, font_pat);
    if (!f_main) f_main = XftFontOpenName(dpy, screen, "monospace:size=11");
    if (!f_main) f_main = XftFontOpenName(dpy, screen, "fixed");
    if (!f_main) { fprintf(stderr, "dani-run: no font\n"); return 1; }
    {
        /* big icon = Nerd at ~26pt, derive the size from the main font when parseable */
        double sz = 11.0;
        const char *pp = strstr(font_pat, "size=");
        if (pp) {
            double v = strtod(pp + 5, NULL);
            if (v >= 6.0 && v <= 64.0) sz = v;
        }
        {
            char b1[96], b2[96];
            snprintf(b1, sizeof(b1), "JetBrainsMono Nerd Font Mono:size=%.1f", sz * 2.2);
            snprintf(b2, sizeof(b2), "Symbols Nerd Font Mono:size=%.1f", sz * 2.2);
            f_big = XftFontOpenName(dpy, screen, b1);
            if (!f_big) f_big = XftFontOpenName(dpy, screen, b2);
            if (!f_big) f_big = f_main;
        }
        {
            char n1[96], n2[96];
            snprintf(n1, sizeof(n1), "JetBrainsMono Nerd Font Mono:size=%.1f", sz);
            snprintf(n2, sizeof(n2), "Symbols Nerd Font Mono:size=%.1f", sz);
            {
                const char *cands[] = { n1, n2, NULL };
                for (int i = 0; cands[i] && nfb < FONT_FALLBACKS; i++) {
                    XftFont *f = XftFontOpenName(dpy, screen, cands[i]);
                    if (f) fbs[nfb++] = f;
                }
            }
        }
    }
    gc = XCreateGC(dpy, win, 0, NULL);
    xd = XftDrawCreate(dpy, win, DefaultVisual(dpy, screen), DefaultColormap(dpy, screen));
#ifdef HAVE_CAIRO
    {
        Visual *v = DefaultVisual(dpy, screen);
        mask_bits(v->red_mask, &ico_rshift, &ico_rbits);
        mask_bits(v->green_mask, &ico_gshift, &ico_gbits);
        mask_bits(v->blue_mask, &ico_bshift, &ico_bbits);
    }
#endif
    xft_alloc(T_BG, &c_bg);
    xft_alloc(T_FG, &c_fg);
    xft_alloc(T_ACC, &c_acc);
    xft_alloc(T_DIM, &c_dim);
    xft_alloc(mix_hex(T_BG, T_FG, 8), &c_band);
    xft_alloc(mix_hex(T_BG, T_FG, 8), &c_div);
    xft_alloc(mix_hex(T_BG, T_ACC, 22), &c_sel);   /* soft iris tint (mostly bg) */
    xft_alloc(mix_hex(T_ACC, T_BG, 55), &c_selout); /* 1px accent ring */
    for (int i = 0; i < NPAL; i++) xft_alloc(pal_hex[i], &c_pal[i]);
    {
        XRenderPictFormat *pf = XRenderFindVisualFormat(dpy, DefaultVisual(dpy, screen));
        if (pf) winpic = XRenderCreatePicture(dpy, win, pf, 0, NULL);
    }
    XSetWindowBackground(dpy, win, c_bg.pixel);
    XClearWindow(dpy, win);
    if (mode == MODE_TRANSLATE && qlen) tr_begin();
    draw();
    /* grab pointer: a click outside closes us. The button that opened us
     * (desktop_click) can still be down, so retry; without it Esc still works. */
    for (int i = 0; i < 100; i++) {
        if (XGrabPointer(dpy, win, True, ButtonPressMask | PointerMotionMask,
                GrabModeAsync, GrabModeAsync, None, None, CurrentTime) == GrabSuccess) break;
        usleep(10000);
    }

    for (;;) {
        XEvent ev;
        if (tr_state == TR_BUSY && !XPending(dpy)) {
            if (tr_wait(250)) draw();
            continue;
        }
        XNextEvent(dpy, &ev);
        if (XFilterEvent(&ev, None)) continue;
        /* Stay on top: daniwm may raise docks/floating/fullscreen via
         * XRaiseWindow, pushing our override_redirect window down.
         * Re-raise ourselves after every event to counter this. */
        XRaiseWindow(dpy, win);
        if (ev.type == Expose) {
            if (ev.xexpose.count == 0) draw();
        } else if (ev.type == KeyPress) {
            char buf[64];
            KeySym ks = NoSymbol;
            Status st = XLookupNone;
            int n = xic
                ? Xutf8LookupString(xic, &ev.xkey, buf, sizeof(buf) - 1, &ks, &st)
                : XLookupString(&ev.xkey, buf, sizeof(buf) - 1, &ks, NULL);
            int ctrl = (ev.xkey.state & ControlMask) != 0;
            n = lookup_length(n, sizeof(buf), xic != NULL, st, &ks);
            if (n < 0) continue;
            buf[n] = 0;
            run_err[0] = 0;
            if (ks == XK_Escape) { tr_stop(); return 0; }
            else if (mode == MODE_TRANSLATE && tr_scroll(ks, ctrl)) draw();
            else if (ks == XK_Return || ks == XK_KP_Enter) activate();
            else if (ks == XK_BackSpace) {
                if (ctrl) { query[0] = 0; qlen = 0; }
                else utf8_pop(query);
                qlen = (int)strlen(query);
                sel = 0; refilter(); draw();
            } else if (ks == XK_Delete) {
                query[0] = 0; qlen = 0; sel = 0; refilter(); draw();
            } else if (ks == XK_Up || (ctrl && (ks == XK_k || ks == XK_K))) {
                if (mode == MODE_DRUN) move_sel(-1);
                else move_sel(-opt_cols);
                draw();
            } else if (ks == XK_Down || (ctrl && (ks == XK_j || ks == XK_J))) {
                if (mode == MODE_DRUN) move_sel(1);
                else move_sel(opt_cols);
                draw();
            } else if (ks == XK_Left || (ctrl && (ks == XK_h || ks == XK_H))) {
                move_sel(-1); draw();
            } else if (ks == XK_Right || (ctrl && (ks == XK_l || ks == XK_L))) {
                move_sel(1); draw();
            } else if (ks == XK_Tab) {
                move_sel(ev.xkey.state & ShiftMask ? -1 : 1); draw();
            } else if (ks == XK_Page_Up || ks == XK_Home) {
                if (mode == MODE_DRUN) move_sel(-list_rows);
                else move_sel(-opt_cols * opt_lines);
                draw();
            } else if (ks == XK_Page_Down || ks == XK_End) {
                if (mode == MODE_DRUN) move_sel(list_rows);
                else move_sel(opt_cols * opt_lines);
                draw();
            } else if (ctrl && (ks == XK_u || ks == XK_U)) {
                query[0] = 0; qlen = 0; sel = 0; refilter(); draw();
            } else if (ctrl && (ks == XK_w || ks == XK_W)) {
                /* delete one word: drop trailing spaces, then cut to the space */
                while (qlen > 0 && isspace((unsigned char)query[qlen - 1])) query[--qlen] = 0;
                while (qlen > 0 && !isspace((unsigned char)query[qlen - 1])) {
                    utf8_pop(query);
                    qlen = (int)strlen(query);
                }
                sel = 0; refilter(); draw();
            } else if (ctrl && (ks == XK_a || ks == XK_A)) {
                /* home: no mid-text cursor -> no-op, keep selection at top */
                sel = 0;
                if (mode == MODE_DRUN) scroll = 0;
                else scroll = 0;
                draw();
            } else if (ctrl && (ks == XK_v || ks == XK_V) && mode == MODE_TRANSLATE) {
                if (paste_text(1)) { sel = 0; refilter(); draw(); }
            } else if (n > 0) {
                /* typing always filters; move with arrows or Ctrl+hjkl above */
                if ((unsigned char)buf[0] >= 0x20 || (unsigned char)buf[0] >= 0x80) {
                    if (qlen + n < MAXQ - 1) {
                        memcpy(query + qlen, buf, (size_t)n);
                        qlen += n;
                        query[qlen] = 0;
                        sel = 0; refilter(); draw();
                    }
                }
            }
        } else if (ev.type == MotionNotify) {
            int idx = hit_entry(ev.xmotion.x, ev.xmotion.y);
            if (idx >= 0 && idx < nfilt && idx != sel) { sel = idx; draw(); }
        } else if (ev.type == ButtonPress) {
            int idx;
            if (ev.xbutton.x < 0 || ev.xbutton.x >= WW || ev.xbutton.y < 0 || ev.xbutton.y >= HH) {
                if (ev.xbutton.button > Button3) continue; /* wheel outside: ignore */
                tr_stop();
                return 0;
            }
            if (mode == MODE_TRANSLATE) {
                KeySym k = ev.xbutton.button == Button4 ? XK_Up : ev.xbutton.button == Button5 ? XK_Down : NoSymbol;
                for (int i = 0; i < 3; i++) tr_scroll(k, 0);
                if (k != NoSymbol) draw();
                continue;
            }
            if (ev.xbutton.button == Button4) { /* scroll up */
                if (mode == MODE_DRUN) move_sel(-1); else move_sel(-opt_cols);
                draw(); continue;
            }
            if (ev.xbutton.button == Button5) {
                if (mode == MODE_DRUN) move_sel(1); else move_sel(opt_cols);
                draw(); continue;
            }
            if (ev.xbutton.button != Button1) continue;
            idx = hit_entry(ev.xbutton.x, ev.xbutton.y);
            if (idx >= 0 && idx < nfilt) { sel = idx; activate(); }
        }
    }
    return 0;
}
