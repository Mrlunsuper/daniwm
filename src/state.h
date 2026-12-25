#pragma once
#include "types.h"
#include <time.h>

#define MAXWS 10
#define MAXMONS 16
#define MAXTASKHIT 32 /* tasklist click targets per draw */
#define FLOAT_STEP 20
#define RSZ_STEP 20

/* ---- display / root ---- */
extern Display *dpy;
extern Window root, bar, checkwin;
extern int screen, sw, sh;
/* timestamp of the event being dispatched right now (Key/Button/Crossing,
 * XI2 raw press, pager _NET_ACTIVE_WINDOW); reset to 0 at the start of every
 * dispatch, so it never outlives the event that set it (a stale time makes
 * the server silently drop XSetInputFocus, audit-0930 #1).
 * wm_time() prefers it over CurrentTime for focus/kill requests
 * (ICCCM 4.1.7); falls back to CurrentTime with no event to blame. */
extern Time last_evtime;
static inline Time wm_time(void) {
    return last_evtime ? last_evtime : CurrentTime;
}

/* ---- clients ---- */
extern Client *clients;
extern Client *sel;
extern Client **ws_sel;
extern int curws;
extern int prevws;
extern int nws_alloc;

/* ---- per-workspace layout arrays ---- */
extern Layout *ws_layout;
extern float *ws_mfact;
extern int *ws_nmaster;

/* ---- monitors ---- */
struct MonitorGeom { int x, y, w, h; };
extern struct MonitorGeom mons[MAXMONS];
extern int nmons;
extern StrutMargin mon_struts[MAXMONS];
extern int rr_event_base, rr_error_base, rr_present;

/* ---- docks / bar ---- */
extern Dock *docks;
extern TrayIcon *trayicons;
extern Window traywin;
extern int tray_on;
extern int tray_active;
extern int TRAY_GAP; /* px between tray icons (0..32, default 6) */
extern int TRAY_SIZE; /* tray icon px before scale (8..64); 0 = auto from bar_h */
extern int barw;
extern Pixmap barpm;
extern GC bargc;
extern XftFont *barfont;
extern XftFont *barfont_fbs[]; /* FONT_FALLBACKS */
extern int bar_nfb;
extern XftDraw *barxd;
extern BarColors barcol;
extern int barcol_ok;

/* ---- sysmon cache ---- */
extern unsigned long long cpu_prev_total, cpu_prev_idle;
extern char vol_cache[16];
extern time_t vol_ts;

/* ---- config ---- */
extern int COMPOSITOR, COMP_VSYNC, ANIMATIONS, REDUCE_MOTION, ANIMATION_OPEN_MS, ANIMATION_CLOSE_MS, ANIMATION_LAYOUT_MS,
    ANIMATION_WORKSPACE_MS, ANIMATION_OVERVIEW_MS, CORNER_RADIUS, BLUR_STRENGTH,
    WORKSPACE_STYLE, WINDOW_STYLE;
extern Rule *rules;
extern unsigned nrules, caprules;
extern OpacityRule *oprules;
extern unsigned noprules, capoprules;
extern char **blurcls;
extern unsigned nblur, capblur;
extern char **termcmd;
extern char **menucmd;
extern char **scratchcmd;
extern char **desktopcmd;
extern unsigned int MOD;
extern int BORDER;
extern unsigned long BORDER_FOCUS;
extern unsigned long BORDER_NORMAL;
extern unsigned long BAR_BG;
extern unsigned long BAR_FG;
extern unsigned long BAR_ACC;
extern unsigned long BAR_DIM;
extern unsigned long C_WS_ACT, C_WS_ACT_TX, C_WS_OCC, C_WS_EMP, C_MODE, C_TITLE, C_SYS, C_URGENT, C_SEP;
extern int h_ws_act, h_ws_act_tx, h_ws_occ, h_ws_emp, h_mode, h_title, h_sys, h_urgent, h_sep;
extern unsigned long C_TASK_ACT, C_TASK_ACT_TX, C_TASK_TEXT;
extern int h_task_act, h_task_act_tx, h_task_text;
extern unsigned long C_ICO[5];
extern int h_ico[5];
extern int BAR_WS_STYLE; /* 0=underline 1=block 2=pill (default) */
extern int BAR_TASK_STYLE; /* -1=follow ws 0=underline 1=block 2=pill 3=none */
extern int BAR_RADIUS; /* chip corner radius px; -1 = capsule (h/2) */
enum { BAR_EDGE_TOP = 1, BAR_EDGE_BOTTOM = 2, BAR_EDGE_LEFT = 4, BAR_EDGE_RIGHT = 8 };
extern int BAR_BORDER;   /* BAR_EDGE_* mask */
extern int BAR_BORDER_W; /* px before scale, 0 = none */
extern unsigned long C_BAR_BORDER; /* used when h_bar_border, else bar_sep */
extern int h_bar_border;
extern int BAR_ALPHA; /* bar background opacity 0..100 */
extern int BAR_BLUR;  /* 1 = ask the compositor to blur behind the bar */
extern int BAR_STATUS_BG; /* 1 = draw the capsule behind the status modules */
extern int WALLPAPER_COLORS; /* 1 = bar/border colors from the wallpaper */
extern char *WALLPAPER_KEEP; /* color keys that keep the config value */
extern char *BAR_MODULES;  /* order+visibility: e.g. "cpu mem bat vol clock" */
extern char *CLOCK_FMT;    /* strftime fmt, default "%d/%m %H:%M" */
extern char *BAR_SEP_STR;  /* separator between right modules, default "·" */
extern int BAR_SHOW_TITLE; /* 1/0 */
extern int BAR_SHOW_LAYOUT;/* 1/0 */
extern int BAR_SHOW_TASKS; /* 1/0: Awesome-style clickable task buttons */
extern int BAR_TASK_W; /* px per task button, 0 = auto equal-share */
extern int BAR_TASK_PAD; /* px text inset inside each task button (0..32) */
extern int BAR_WS_TASK_GAP; /* dead px between ws/layout block and tasklist (0..64) */
/* tasklist hitboxes (bar-relative x), refreshed every drawbar() */
extern int task_nhit;
extern int task_hit_x0[MAXTASKHIT];
extern int task_hit_x1[MAXTASKHIT];
extern Window task_hit_win[MAXTASKHIT];
/* vol segment hitbox (bar-relative x), refreshed every drawbar();
 * -1 when volume is unavailable so clicks fall through to ws view */
extern int vol_hit_x0, vol_hit_x1;
extern int BAR_H;
extern int BAR_GAP;
extern int BAR_PAD_L, BAR_PAD_R;
extern char *ico_cpu, *ico_mem, *ico_bat, *ico_vol, *ico_mute, *ico_clk;
extern int WS_W;
extern int BAR_WS_PAD; /* px text inset each side inside a named ws cell (0..32) */
extern float ui_scale;
extern char *font_name;
extern int bar_on;
extern int FOCUS_MODE; /* 0=hover 1=click 2=both (default 0) */
extern int gaps_on;
extern int gap_outer;
extern int gap_inner;
extern float def_mfact;
extern int def_nmaster;
extern int SWIPE_ENABLED;
extern double SWIPE_THRESHOLD;
extern int SWIPE_WRAP;
extern int SWIPE_REVERSE;
extern int SWIPE_DEBUG;
extern int NWS;
extern char *ws_names[MAXWS]; /* custom workspace names, NULL = number fallback */
extern char *RENAME_CMD; /* prompt cmd for ws_rename (stdout = new name) */
extern char *ws_icons[MAXWS]; /* per-ws bar icon glyph, NULL = none */

extern char progpath[1024]; /* argv[0] saved at startup for restart-in-place exec */

/* ---- EWMH atoms ---- */
extern Atom A_TRAY_SEL, A_TRAY_OPCODE, A_XEMBED, A_XEMBED_INFO,
    A_TRAY_ORIENT, A_MANAGER;
extern Atom A_NET_SUPPORTED, A_NET_CLIENT_LIST, A_NET_ACTIVE_WINDOW,
    A_NET_WM_STATE, A_NET_WM_STATE_FS, A_NET_WM_STATE_HIDDEN,
    A_NET_WM_STATE_DA, A_NET_WM_STATE_MODAL, A_NET_WM_STATE_ABOVE,
    A_NET_WM_WINDOW_TYPE,
    A_NET_WM_WINDOW_TYPE_DIALOG, A_NET_WM_WINDOW_TYPE_DOCK,
    A_NET_WM_WINDOW_TYPE_TOOLBAR, A_NET_WM_WINDOW_TYPE_SPLASH,
    A_NET_WM_WINDOW_TYPE_UTILITY, A_NET_WM_WINDOW_TYPE_MENU,
    A_NET_WM_WINDOW_TYPE_DROPDOWN, A_NET_WM_WINDOW_TYPE_POPUP,
    A_NET_WM_WINDOW_TYPE_TOOLTIP, A_NET_WM_WINDOW_TYPE_NOTIF,
    A_NET_WM_WINDOW_TYPE_COMBO, A_NET_WM_WINDOW_TYPE_DND,
    A_NET_CLOSE_WINDOW,
    A_NET_SUPPORTING_WM_CHECK, A_NET_WM_NAME, A_NET_WM_PID,
    A_NET_WM_STRUT, A_NET_WM_STRUT_PARTIAL, A_NET_WORKAREA,
    A_NET_NUMBER_OF_DESKTOPS, A_NET_CURRENT_DESKTOP,
    A_NET_WM_DESKTOP, A_NET_DESKTOP_NAMES;
extern Atom A_WM_STATE; /* ICCCM WM_STATE mirror (Normal/Withdrawn) */
extern Atom A_WM_DELETE, A_WM_PROTOCOLS, A_WM_TAKE_FOCUS; /* cached ICCCM */

/* ---- cursors ---- */
extern Cursor cur_move, cur_resize, cur_hsplit;

/* ---- drag ---- */
extern Drag drag;

/* Suppress synthetic hover crossings until the pointer actually moves. */
void hover_lock_arm(void);

/* per-workspace layout conveniences */
#define LAYOUT  (ws_layout[curws])
#define MFACT   (ws_mfact[curws])
#define NMASTER (ws_nmaster[curws])

/* scale raw UI px -> device px; v<=0 stays 0 so border 0 / gap 0 keep meaning */
static inline int S(int v) {
    if (v <= 0) return 0;
    return (int)((float)v * ui_scale + 0.5f);
}
