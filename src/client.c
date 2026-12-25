#include "client.h"
#include "overview.h"
#include "keys.h"
#include "animation-lifecycle.h"

#include <X11/Xutil.h>
#include <X11/Xatom.h>

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <time.h>
#include <unistd.h>

#include "bar.h"
#include "ewmh.h"
#include "layout.h"
#include "monitor.h"
#include "mouse.h"
#include "state.h"
#include "tray.h"
#include "xerr.h"

/* ---- helpers ---- */
Client *find(Window w) {
    for (Client *c = clients; c; c = c->next)
        if (c->win == w) return c;
    return NULL;
}

int ws_occupied(int n) {
    for (Client *c = clients; c; c = c->next)
        if (c->ws == n) return 1;
    return 0;
}

Client *first_in_ws(int n) {
    for (Client *c = clients; c; c = c->next)
        if (c->ws == n) return c;
    return NULL;
}

int count_tiled(void) {
    int n = 0;
    for (Client *c = clients; c; c = c->next)
    if (c->ws == curws && !c->floating && !c->fullscreen) n++;
    return n;
}

void attach(Client *c) {
    c->next = NULL;
    c->ws = curws;
    if (!clients) clients = c;
    else { Client *t = clients; while (t->next) t = t->next; t->next = c; }
}

void detach(Client *c) {
    Client **p = &clients;
    while (*p && *p != c) p = &(*p)->next;
    if (*p) *p = c->next;
    for (int i = 0; i < NWS; i++)
        if (ws_sel[i] == c)
            ws_sel[i] = NULL;
    if (sel == c) sel = NULL; /* unmanage() handles focus recovery after free */
}

/* swap list positions of a and b: tiling order follows the list, so this
 * swaps their tiles (bspwm-style swap drag). Pointers (sel/ws_sel) name
 * clients, not slots, so they stay valid. Adjacent-aware, missing-safe. */
void swap_order(Client *a, Client *b) {
    Client **pa = NULL, **pb = NULL, **p;
    Client *ta, *tb;
    if (!a || !b || a == b) return;
    for (p = &clients; *p; p = &(*p)->next) {
        if (*p == a) pa = p;
        if (*p == b) pb = p;
    }
    if (!pa || !pb) return;
    ta = a->next; tb = b->next;
    if (ta == b) { a->next = tb; b->next = a; *pa = b; }
    else if (tb == a) { b->next = ta; a->next = b; *pb = a; }
    else { *pa = b; b->next = ta; *pb = a; a->next = tb; }
}

/* ---- popups ----
 * Mapped override-redirect windows (menus, notifications, dani-run), kept
 * from root Map/Unmap events. Managed windows are never raised over them. */
static Window *popups = NULL;
static unsigned npopups = 0, cappopups = 0;
static int is_popup(Window w) {
    for (unsigned i = 0; i < npopups; i++) if (popups[i] == w) return 1;
    return 0;
}
void popup_add(Window w) {
    if (w == bar || w == traywin || is_popup(w)) return;
    if (ewmh_isdock(w)) return; /* a panel stays under fullscreen windows */
    if (npopups == cappopups) {
        unsigned nc = cappopups ? cappopups * 2 : 8;
        Window *np = realloc(popups, nc * sizeof(*np));
        if (!np) return;
        popups = np; cappopups = nc;
    }
    popups[npopups++] = w;
}
void popup_del(Window w) {
    for (unsigned i = 0; i < npopups; i++)
        if (popups[i] == w) { popups[i] = popups[--npopups]; return; }
}
/* Raise a managed window, but keep it under the popups. A popup below every
 * client (a desktop widget) does not count. */
void raise_win(Window w) {
    Window r, p, *kids = NULL, above = None;
    unsigned nk = 0;
    int seen = 0;
    if (npopups && XQueryTree(dpy, root, &r, &p, &kids, &nk) && kids)
        for (unsigned i = 0; i < nk && above == None; i++) {
            if (!seen) seen = find(kids[i]) != NULL;
            else if (is_popup(kids[i])) above = kids[i];
        }
    if (kids) XFree(kids);
    if (above == None) { XRaiseWindow(dpy, w); return; }
    XWindowChanges wc = { .sibling = above, .stack_mode = Below };
    XConfigureWindow(dpy, w, CWSibling | CWStackMode, &wc);
}

/* ---- actions ---- */
/* Stacking: docks/panels always on top of normal windows, fullscreen above
 * everything (covers bar/panels). _NET_WM_STATE_ABOVE windows (e.g. dani-run)
 * are raised last so they stay above everything including docks/fullscreen. */
void keep_docks_on_top(void) {
    for (Dock *d = docks; d; d = d->next) raise_win(d->win);
    for (Client *c = clients; c; c = c->next)
        if (c->ws == curws && c->fullscreen) raise_win(c->win);
    /* Raise _NET_WM_STATE_ABOVE windows (override_redirect popups like dani-run)
     * above everything else. */
    if (A_NET_WM_STATE_ABOVE != None) {
        Window rwin, parent, *ch = NULL;
        unsigned nch = 0;
        if (XQueryTree(dpy, root, &rwin, &parent, &ch, &nch)) {
            for (unsigned i = 0; i < nch; i++)
                if (ewmh_hasstate(ch[i], A_NET_WM_STATE_ABOVE)) {
                    if (find(ch[i])) raise_win(ch[i]);
                    else XRaiseWindow(dpy, ch[i]);
                }
            if (ch) XFree(ch);
        }
    }
    overview_top();
}
/* T-L2: keep saved floating geometry valid. w/h clamp to [1, 2x screen];
 * position is left free (multi-monitor/offscreen drags are legitimate).
 * Tiled layout math untouched. */
void clamp_float_geom(int *x, int *y, int *w, int *h) {
    int maxw = sw > 0 ? sw * 2 : 4096;
    int maxh = sh > 0 ? sh * 2 : 4096;
    (void)x; (void)y;
    if (*w < 1) *w = 1;
    if (*h < 1) *h = 1;
    if (*w > maxw) *w = maxw;
    if (*h > maxh) *h = maxh;
}
/* Keep a saved float box inside the work area of its monitor, so a window
 * that starts to float does not cover the bar. */
static void fit_float(Client *c) {
    int ax, ay, aw, ah, b = 2 * S(BORDER);
    getarea(c->mon, &ax, &ay, &aw, &ah);
    if (c->fw > aw - b) c->fw = aw - b;
    if (c->fh > ah - b) c->fh = ah - b;
    if (c->fx + c->fw + b > ax + aw) c->fx = ax + aw - c->fw - b;
    if (c->fy + c->fh + b > ay + ah) c->fy = ay + ah - c->fh - b;
    if (c->fx < ax) c->fx = ax;
    if (c->fy < ay) c->fy = ay;
}
/* ICCCM WM_HINTS input gate: NoInput windows keep sel/active but never
 * receive XSetInputFocus. Missing hints or missing InputHint means input. */
int client_wants_input(Window w) {
    XWMHints *h = XGetWMHints(dpy, w);
    int want = 1;
    if (h) {
        if (h->flags & InputHint) want = h->input ? 1 : 0;
        XFree(h);
    }
    return want;
}
/* ICCCM WM_TAKE_FOCUS: notify endorsing clients independently of InputHint.
 * Locally Active clients also receive X input focus; Globally Active clients
 * (InputHint=false) take input themselves. Atoms come from the T-M5A cache
 * (fallback interns once if used before ewmh_init). Timestamp is the last
 * user event (T-M5B). */
static int client_takes_focus(Window w) {
    Atom protos = A_WM_PROTOCOLS != None ? A_WM_PROTOCOLS : XInternAtom(dpy, "WM_PROTOCOLS", False);
    Atom take = A_WM_TAKE_FOCUS != None ? A_WM_TAKE_FOCUS : XInternAtom(dpy, "WM_TAKE_FOCUS", False);
    Atom *list = NULL;
    int n = 0, found = 0;
    if (protos == None || take == None) return 0;
    if (!XGetWMProtocols(dpy, w, &list, &n) || !list) return 0;
    for (int i = 0; i < n; i++)
        if (list[i] == take) { found = 1; break; }
    XFree(list);
    return found;
}
static void send_take_focus(Client *c) {
    Atom protos = A_WM_PROTOCOLS != None ? A_WM_PROTOCOLS : XInternAtom(dpy, "WM_PROTOCOLS", False);
    Atom take = A_WM_TAKE_FOCUS != None ? A_WM_TAKE_FOCUS : XInternAtom(dpy, "WM_TAKE_FOCUS", False);
    XEvent ev;
    if (protos == None || take == None) return;
    memset(&ev, 0, sizeof(ev));
    ev.xclient.type = ClientMessage;
    ev.xclient.window = c->win;
    ev.xclient.message_type = protos;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = (long)take;
    ev.xclient.data.l[1] = (long)wm_time();
    XSendEvent(dpy, c->win, False, NoEventMask, &ev);
}
/* focus_ex: raise=1 restacks floating/fullscreen on top (explicit actions:
 * Mod+click/drag, keys, manage, pager requests, and plain clicks observed
 * via XI2 raw events — see xi2_raw_click in main.c). raise=0 is the
 * hover/sloppy path: auto-raise on Enter would trap a small floating
 * window nested inside a bigger one — crossing the big window raises it
 * over the small one, so the pointer can never reach the small window.
 * Hover therefore never restacks; raise with Mod+click, a plain click
 * (XI2 raw observation: the app still gets the press untouched), or the
 * keyboard. (Core ButtonPress stays blind to plain clicks on purpose:
 * the WM observes them via XI_RawButtonPress instead, so apps never lose
 * a button event.) */
static void focus_ex(Client *c, int raise) {
    if (!c) return;
    sel = c;
    ws_sel[curws] = c;
    if (c->urgent) set_urgent(c, 0);
    if (LAYOUT == L_MONOCLE) arrange(); /* show only sel */
    else {
        for (Client *t = clients; t; t = t->next)
            if (t->ws == curws)
                XSetWindowBorder(dpy, t->win, border_pixel(t));
        drawbar();
    }
    if (raise && (c->floating || c->fullscreen)) {
        trap_errors(dpy);
        raise_win(c->win);
        untrap_errors(dpy);
        keep_docks_on_top();
    }
    if (client_takes_focus(c->win))
        send_take_focus(c);
    if (client_wants_input(c->win)) {
        trap_errors(dpy);
        XSetInputFocus(dpy, c->win, RevertToPointerRoot, wm_time());
        untrap_errors(dpy);
    }
    ewmh_active();
}
void focus(Client *c) {
    focus_ex(c, 1);
}
void focus_noraise(Client *c) {
    focus_ex(c, 0);
}

void focus_step(int dir) {
    Client *first = first_in_ws(curws);
    if (!first) return;
    if (!sel || sel->ws != curws) { focus(first); return; }
    if (dir > 0) {
        /* next in same ws, wrap */
        Client *t = sel->next;
        while (t && t->ws != curws) t = t->next;
        focus(t ? t : first);
    } else {
        Client *prev = NULL;
        for (Client *t = clients; t && t != sel; t = t->next)
            if (t->ws == curws) prev = t;
        if (!prev) { /* wrap to last */
            for (Client *t = clients; t; t = t->next)
                if (t->ws == curws) prev = t;
        }
        focus(prev);
    }
}

void view(int n) {
    /* Old workspace not on screen: no crossfade. */
    int covered = overview_is_open() || overview_committing();
    overview_hide(0);
    if (n < 0 || n >= NWS || n == curws) return;
    ws_sel[curws] = sel;
    int old = curws;
    prevws = old;
    curws = n;
    sel = ws_sel[n] && find(ws_sel[n]->win) && ws_sel[n]->ws == n ? ws_sel[n] : first_in_ws(n);
    if (!covered) animation_workspace_prepare(old, n);
    ewmh_desktops();
    /* Unmap old ws first: fewer transient double-mapped windows and a
     * smaller UnmapNotify burst (H1A ignores it via ws mismatch). */
    for (Client *c = clients; c; c = c->next)
        if (c->ws == old) animation_unmap(c->win, ANIMATION_HIDE_WORKSPACE);
    arrange();  /* maps new workspace's windows */
    if (sel) focus(sel);
    else {
        XSetInputFocus(dpy, root, RevertToPointerRoot, wm_time());
        ewmh_active();
        drawbar();
    }
}

void send_to(int n) {
    int covered = overview_is_open() || overview_committing();
    overview_hide(0);
    if (!sel || n < 0 || n >= NWS || n == curws) return;
    Client *s = sel;
    int old = curws;
    Client *next = NULL; /* focus fallback cho ws cũ */
    for (Client *t = clients; t; t = t->next)
        if (t != s && t->ws == old) { next = t; break; }
    ws_sel[old] = next;
    s->ws = n;
    ws_sel[n] = s;
    ewmh_set_wm_desktop(s);
    prevws = old;
    curws = n;
    sel = s;
    if (!covered) animation_workspace_prepare(old, n);
    ewmh_desktops();
    /* Unmap old ws first, like view(). */
    for (Client *c = clients; c; c = c->next)
        if (c->ws == old) animation_unmap(c->win, ANIMATION_HIDE_WORKSPACE);
    arrange(); /* maps new workspace windows */
    focus(s); /* follow: nhảy theo luôn */
}
/* external pager move: same as send_to but stays on current ws */
void move_to(Client *c, int n) {
    overview_hide(0);
    int old;
    if (!c || n < 0 || n >= NWS || n == c->ws) return;
    old = c->ws;
    if (old >= 0 && old < NWS && ws_sel[old] == c) {
        Client *nx = NULL;
        for (Client *t = clients; t; t = t->next)
            if (t != c && t->ws == old) { nx = t; break; }
        ws_sel[old] = nx;
    }
    c->ws = n;
    if (!ws_sel[n]) ws_sel[n] = c;
    ewmh_set_wm_desktop(c);
    if (old == curws && n != curws) {
        animation_unmap(c->win, ANIMATION_HIDE_WORKSPACE);
        if (sel == c) {
            Client *nx = first_in_ws(curws);
            sel = NULL;
            arrange();
            if (nx) focus(nx);
            else {
                XSetInputFocus(dpy, root, RevertToPointerRoot, wm_time());
                ewmh_active();
                drawbar();
            }
        } else arrange();
    } else if (n == curws) {
        XMapWindow(dpy, c->win);
        arrange();
        focus(c);
    } else arrange();
}

/* Super+Tab: back-and-forth between current and last workspace.
 * view() swaps prevws/curws, so repeated toggles bounce back. */
void ws_toggle(int unused) {
    (void)unused;
    if (prevws < 0 || prevws >= NWS || prevws == curws) return;
    view(prevws);
}

void kill_client_ex(Client *c, Time t) {
    Atom *protos = NULL, del, msgtype;
    int n = 0, i, has_delete = 0;
    XEvent ev;
    if (!c) return;
    del = A_WM_DELETE != None ? A_WM_DELETE : XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    msgtype = A_WM_PROTOCOLS != None ? A_WM_PROTOCOLS : XInternAtom(dpy, "WM_PROTOCOLS", True);
    if (XGetWMProtocols(dpy, c->win, &protos, &n)) {
        for (i = 0; i < n; i++)
            if (protos[i] == del) { has_delete = 1; break; }
    }
    if (protos) XFree(protos);
    if (!has_delete) {
        trap_errors(dpy);
        XKillClient(dpy, c->win);
        untrap_errors(dpy);
        return;
    }
    memset(&ev, 0, sizeof(ev));
    ev.xclient.type = ClientMessage;
    ev.xclient.window = c->win;
    ev.xclient.message_type = msgtype;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = (long)del;
    ev.xclient.data.l[1] = (long)t;
    XSendEvent(dpy, c->win, False, NoEventMask, &ev);
}
/* Compat wrapper: no event timestamp (key/pager paths). Documented
 * fallback to CurrentTime; event-driven callers use kill_client_ex. */
void kill_client(Client *c) {
    kill_client_ex(c, CurrentTime);
}
/* double-kill within 2s force-kills hung windows (L4) */
static Window last_kill_win = None;
static time_t last_kill_time = 0;
void kill_sel(void) {
    if (!sel) return;
    time_t now = time(NULL);
    if (sel->win == last_kill_win && now - last_kill_time <= 2) {
        trap_errors(dpy);
        XKillClient(dpy, sel->win);
        untrap_errors(dpy);
        last_kill_win = None;
        return;
    }
    last_kill_win = sel->win;
    last_kill_time = now;
    kill_client_ex(sel, wm_time()); /* key path: last KeyPress time */
}

void spawn(char **argv) {
    if (!argv || !argv[0]) return;
    pid_t pid = fork();
    if (pid == -1) { perror("daniwm: fork"); return; }
    if (pid == 0) {
        if (dpy) close(ConnectionNumber(dpy));
        setsid();
        signal(SIGCHLD, SIG_DFL);
        execvp(argv[0], (char *const *)argv);
        fprintf(stderr, "daniwm: exec %s failed\n", argv[0]);
        _exit(1);
    }
}

void toggle_floating_sel(void) {
    if (!sel) return;
    sel->floating = !sel->floating;
    if (sel->floating) {
        if (sel->fw <= 0 || sel->fh <= 0) {
            XWindowAttributes wa;
            if (XGetWindowAttributes(dpy, sel->win, &wa)) {
                sel->fx = wa.x; sel->fy = wa.y; sel->fw = wa.width; sel->fh = wa.height;
            }
        }
        fit_float(sel);
        if (sel->fw > 0 && sel->fh > 0)
            XMoveResizeWindow(dpy, sel->win, sel->fx, sel->fy, (unsigned)sel->fw, (unsigned)sel->fh);
        raise_win(sel->win);
        keep_docks_on_top();
    }
    arrange();
    focus(sel);
}

/* zoom (dwm-style): focused tiled window becomes master of its (ws, mon).
 * Already master -> swap with 2nd tiled (toggle). Floating/fullscreen: no-op. */
void zoom(int unused) {
    Client *first = NULL, *second = NULL, *target;
    Client **pp;
    (void)unused;
    if (!sel || sel->floating || sel->fullscreen || sel->ws != curws) return;
    for (Client *c = clients; c; c = c->next) {
        if (c->ws != curws || c->mon != sel->mon || c->floating || c->fullscreen) continue;
        if (!first) first = c;
        else { second = c; break; }
    }
    if (!first || !second) return; /* 0-1 tiled: nothing to swap */
    target = (sel == first) ? second : sel;
    if (target->ws != curws || target->mon != sel->mon ||
        target->floating || target->fullscreen) return;
    if (target == first) return;
    pp = &clients;
    while (*pp && *pp != target) pp = &(*pp)->next;
    if (!*pp) return;
    *pp = target->next; /* unlink */
    pp = &clients;
    while (*pp && *pp != first) pp = &(*pp)->next;
    if (!*pp) { /* first vanished mid-op: re-append to keep list valid */
        pp = &clients;
        while (*pp) pp = &(*pp)->next;
        target->next = NULL;
        *pp = target;
    } else {
        target->next = first;
        *pp = target;
    }
    ewmh_client_list();
    arrange();
    focus(sel);
}

void quit(void) {
    overview_hide(0);
    tray_enable(0); /* un-embed tray icons back to root before disconnect */
    XCloseDisplay(dpy);
    exit(0);
}

/* restart-in-place: replace this process with a fresh daniwm binary without
 * killing clients. Windows stay mapped (reparented to root on disconnect);
 * the new instance re-manages them, restoring workspace via _NET_WM_DESKTOP,
 * fullscreen via _NET_WM_STATE, curws via _NET_CURRENT_DESKTOP, focus via
 * _NET_ACTIVE_WINDOW, and the parked scratchpad via its sticky hint.
 * Floating state and per-workspace layout/mfact reset to defaults. */
void restart(void) {
    overview_hide(0);
    tray_enable(0); /* un-embed tray icons back to root before disconnect */
    XSync(dpy, False);
    if (dpy) XCloseDisplay(dpy);
    /* /proc/self/exe always points at the running file, so a freshly `make`d
     * binary is picked up even when we were started via a relative path. */
    char exe[1024] = "";
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n > 0) { exe[n] = '\0'; execl(exe, exe, (char *)NULL); }
    if (progpath[0]) execl(progpath, progpath, (char *)NULL);
    execlp("daniwm", "daniwm", (char *)NULL);
    fprintf(stderr, "daniwm: restart exec failed: %s\n", strerror(errno));
    _exit(1);
}

/* ---- rules + scratchpad ---- */
static void matchrules(Window w, int *floating, int *ws, int *layout, const Rule **size) {
    XClassHint ch = { 0 };
    char *name = NULL;
    int gotclass = XGetClassHint(dpy, w, &ch);
    if (!XFetchName(dpy, w, &name)) name = NULL; /* Xlib may leave it untouched on failure */
    for (unsigned i = 0; i < nrules; i++) {
        int cm = !rules[i].cls ||
            (gotclass && ((ch.res_class && strstr(ch.res_class, rules[i].cls)) ||
                          (ch.res_name && strstr(ch.res_name, rules[i].cls))));
        int tm = !rules[i].title || (name && strstr(name, rules[i].title));
        if (cm && tm) {
            *floating = rules[i].floating;
            if (rules[i].ws >= 0 && rules[i].ws < NWS) *ws = rules[i].ws;
            if (rules[i].layout >= 0) *layout = rules[i].layout;
            if (rules[i].fw > 0) *size = &rules[i];
        }
    }
    if (ch.res_class) XFree(ch.res_class);
    if (ch.res_name) XFree(ch.res_name);
    if (name) XFree(name);
}

/* Set _NET_WM_WINDOW_OPACITY and _KDE_NET_WM_BLUR_BEHIND_REGION from the
 * opacity/blur rules. A rule replaces an app-set value. With no match, remove
 * only what the WM set, so values on unmatched windows stay. */
void apply_opacity(Client *c) {
    static Atom a_opacity = None, a_blur = None;
    if (a_opacity == None) a_opacity = XInternAtom(dpy, "_NET_WM_WINDOW_OPACITY", False);
    if (a_blur == None) a_blur = XInternAtom(dpy, "_KDE_NET_WM_BLUR_BEHIND_REGION", False);
    XClassHint ch = { 0 };
    int pct = 0, blur = 0;
    if (XGetClassHint(dpy, c->win, &ch)) {
        for (unsigned i = 0; i < noprules; i++)
            if ((ch.res_class && strstr(ch.res_class, oprules[i].cls)) ||
                (ch.res_name && strstr(ch.res_name, oprules[i].cls)))
                pct = oprules[i].pct;
        for (unsigned i = 0; i < nblur && !blur; i++)
            if ((ch.res_class && strstr(ch.res_class, blurcls[i])) ||
                (ch.res_name && strstr(ch.res_name, blurcls[i])))
                blur = 1;
        if (ch.res_class) XFree(ch.res_class);
        if (ch.res_name) XFree(ch.res_name);
    }
    if (pct > 0) {
        unsigned long v = (unsigned long)(0xffffffffULL * (unsigned)pct / 100u);
        XChangeProperty(dpy, c->win, a_opacity, XA_CARDINAL, 32, PropModeReplace,
            (unsigned char *)&v, 1);
        c->opacity_set = 1;
    } else if (c->opacity_set) {
        XDeleteProperty(dpy, c->win, a_opacity);
        c->opacity_set = 0;
    }
    /* empty region = blur the whole window */
    if (blur && !c->blur_set) {
        XChangeProperty(dpy, c->win, a_blur, XA_CARDINAL, 32, PropModeReplace, NULL, 0);
        c->blur_set = 1;
    } else if (!blur && c->blur_set) {
        XDeleteProperty(dpy, c->win, a_blur);
        c->blur_set = 0;
    }
}

/* scratchpad windows always start centered at 2/3 of the work area.
 * At MapRequest time xterm/alacritty still report a tiny placeholder
 * geometry (1x1), so using a.width/a.height here makes the first
 * show tiny while later toggles (k_scratch) force 2/3. */
static int isscratchpad(Window w) {
    XClassHint ch = { 0 };
    char *name = NULL;
    int m = 0;
    if (XGetClassHint(dpy, w, &ch)) {
        m = (ch.res_name && strstr(ch.res_name, "scratchpad")) ||
            (ch.res_class && strstr(ch.res_class, "scratchpad"));
        if (ch.res_name) XFree(ch.res_name);
        if (ch.res_class) XFree(ch.res_class);
        if (m) return 1;
    }
    if (XFetchName(dpy, w, &name)) {
        if (name && strstr(name, "scratchpad")) m = 1;
        if (name) XFree(name);
    }
    return m;
}

/* Border color for c. On 32-bit windows the top byte is alpha, so set it. */
unsigned long border_pixel(const Client *c) {
    unsigned long px = (c == sel) ? BORDER_FOCUS : BORDER_NORMAL;
    return c->argb ? px | 0xff000000UL : px;
}

/* ---- manage ---- */
/* min size == max size: a tile would stretch it */
static int is_fixed_size(Window w) {
    XSizeHints h;
    long got;
    return XGetWMNormalHints(dpy, w, &h, &got) &&
           (h.flags & PMinSize) && (h.flags & PMaxSize) && h.min_width > 0 && h.min_height > 0 &&
           h.min_width == h.max_width && h.min_height == h.max_height;
}
void manage(Window w) {
    overview_hide(0);
    if (w == bar || w == traywin || tray_has(w)) return;
    if (tray_on && tray_is_icon_window(w)) { tray_add(w); return; }
    XWindowAttributes a;
    if (!XGetWindowAttributes(dpy, w, &a) || a.override_redirect) return;
    if (find(w) || find_dock(w)) return;
    if (ewmh_isdock(w)) {
        manage_dock(w);
        return;
    }
    Client *c = calloc(1, sizeof(Client));
    if (!c) return; /* OOM: leave the window unmanaged, WM keeps running */
    c->win = w;
    c->argb = a.depth == 32;
    c->mon = mon_by_pointer();
    Window trans = None;
    int istransient = XGetTransientForHint(dpy, w, &trans);
    Client *parent = istransient ? find(trans) : NULL;
    /* Inherit only a real workspace, never the parked scratchpad sentinel.
     * Explicit rules override inheritance; _NET_WM_DESKTOP overrides rules,
     * as before (also preserves desktop assignment across WM restarts). */
    int rulefloat = -1, rulews = curws, rulelayout = -1;
    const Rule *rulesize = NULL;
    if (parent) {
        if (parent->ws >= 0 && parent->ws < NWS) rulews = parent->ws;
        c->mon = parent->mon;
    }
    matchrules(w, &rulefloat, &rulews, &rulelayout, &rulesize);
    { int d = ewmh_read_desktop(w); if (d >= 0 && d < NWS) rulews = d; }
    c->cfact = 1.0f;
    /* ghost-manage race: the window can die between the probe above and
     * attach() below. Trap this window's X calls (errors get logged, not
     * swallowed) and re-probe before attach; a dead window frees the
     * struct instead of haunting the client list. */
    trap_errors(dpy);
    c->floating = istransient || ewmh_isfloating_type(w) ||
                  (rulefloat < 0 ? is_fixed_size(w) : rulefloat);
    {
        /* Centered float box; a tiled window uses it when it floats later. */
        int ax, ay, aw, ah;
        getarea(c->mon, &ax, &ay, &aw, &ah);
        int fw, fh;
        /* Tiled apps often still have a tiny placeholder size here. */
        int tiny = !c->floating && (a.width < 100 || a.height < 100);
        if (rulesize) {
            fw = rulesize->fwpct ? aw * rulesize->fw / 100 : S(rulesize->fw);
            fh = rulesize->fhpct ? ah * rulesize->fh / 100 : S(rulesize->fh);
        } else if (tiny || isscratchpad(w)) { fw = aw * 2 / 3; fh = ah * 2 / 3; }
        else { fw = a.width > 0 ? a.width : aw / 2; fh = a.height > 0 ? a.height : ah / 2; }
        if (fw > aw) fw = aw; /* a dialog larger than the screen */
        if (fh > ah) fh = ah;
        c->fx = ax + (aw - fw) / 2;
        c->fy = ay + (ah - fh) / 2;
        c->fw = fw;
        c->fh = fh;
        if (c->floating)
            XMoveResizeWindow(dpy, w, c->fx, c->fy, (unsigned)c->fw, (unsigned)c->fh);
    }
    if (ewmh_hasstate(w, A_NET_WM_STATE_FS)) c->fullscreen = 1;
    if (ewmh_hasstate(w, A_NET_WM_STATE_DA)) c->urgent = 1;
    else {
        XWMHints *wmh = XGetWMHints(dpy, w);
        if (wmh) {
            if (wmh->flags & XUrgencyHint) c->urgent = 1;
            XFree(wmh);
        }
    }
    XSelectInput(dpy, w, EnterWindowMask | FocusChangeMask | PropertyChangeMask | StructureNotifyMask);
    grabbuttons(c);
    XSetWindowBorderWidth(dpy, w, (unsigned)S(BORDER));
    apply_opacity(c);
    untrap_errors(dpy);
    { XWindowAttributes re;
      if (!XGetWindowAttributes(dpy, w, &re)) { free(c); return; } }
    attach(c);
    ewmh_set_wm_state(c, NormalState);
    c->ws = rulews;
    if (rulelayout >= 0 && rulelayout <= L_MONOCLE)
        ws_layout[c->ws] = (Layout)rulelayout;
    ewmh_client_list();
    ewmh_set_wm_desktop(c);
    if (c->ws == curws) {
        XMapWindow(dpy, w);
        focus(c);
    }
    arrange();
}

void unmanage(Window w) {
    Client *c = find(w);
    if (!c) return;
    overview_hide(0);
    if (drag.win == w) {
        drag.win = None;
        drag.mode = 0;
        XUngrabPointer(dpy, CurrentTime);
    }
    /* Pick the successor before arranging. In monocle, falling back to
     * the list head AFTER arrange briefly shows the old tile, then swaps
     * it out again. A closing float should reveal/focus the visible tile
     * beneath it, not an unrelated hidden client. */
    Client *next = sel == c ? NULL : sel;
    if (!next && LAYOUT == L_MONOCLE) {
        for (Client *t = clients; t; t = t->next)
            if (t != c && t->ws == curws && t->mon == c->mon &&
                !t->floating && !t->fullscreen && !t->hidden) {
                next = t;
                break;
            }
    }
    if (!next)
        for (Client *t = clients; t; t = t->next)
            if (t != c && t->ws == curws) { next = t; break; }
    detach(c);
    sel = next;
    ws_sel[curws] = next;
    /* window may already be gone (DestroyNotify): trap logs BadWindow */
    trap_errors(dpy);
    ewmh_set_wm_state(c, WithdrawnState);
    XDeleteProperty(dpy, w, A_NET_WM_DESKTOP); /* EWMH: WM removes on withdraw */
    untrap_errors(dpy);
    free(c);
    ewmh_client_list();
    /* focus() already arranges monocle; never expose an interim tile. */
    if (LAYOUT != L_MONOCLE || !sel) arrange();
    if (sel) focus(sel);
    else {
        XSetInputFocus(dpy, root, RevertToPointerRoot, wm_time());
        ewmh_active();
        drawbar();
    }
}
