#pragma once
#include "types.h"

Client *find(Window w);
int     ws_occupied(int n);
Client *first_in_ws(int n);
int     count_tiled(void);
void    attach(Client *c);
void    detach(Client *c);
void    swap_order(Client *a, Client *b); /* swap tiling positions (bspwm swap-drag) */
void    manage(Window w);
void    apply_opacity(Client *c); /* opacity and blur rules */
void    unmanage(Window w);
void    focus(Client *c);
unsigned long border_pixel(const Client *c); /* focus/normal color, opaque on ARGB windows */
void    focus_noraise(Client *c); /* hover/sloppy path: focus without restack */
int     client_wants_input(Window w); /* WM_HINTS InputHint gate */
void    clamp_float_geom(int *x, int *y, int *w, int *h); /* T-L2 */
void    focus_step(int dir);
void    view(int n);
void    send_to(int n);
void    move_to(Client *c, int n);
void    kill_sel(void);
void    kill_client(Client *c); /* compat: CurrentTime fallback */
void    kill_client_ex(Client *c, Time t); /* event-driven: real timestamp */
void    spawn(char **argv);
void    toggle_floating_sel(void);
void    zoom(int n);
void    ws_toggle(int n);
void    keep_docks_on_top(void);
void    popup_add(Window w); /* override-redirect window mapped */
void    popup_del(Window w);
void    raise_win(Window w); /* raise a managed window, but under popups */
void    quit(void);
void    restart(void); /* exec fresh binary, clients survive (restart-in-place) */
