#pragma once
#include "state.h"
#include <stdint.h>

typedef struct { const char *name; void (*fn)(int); } KeyAction;

extern const KeyAction actions[];
extern const unsigned nactions;

extern Key *keys;
extern unsigned nkeys;

void k_vol_up(int unused);
void k_vol_down(int unused);
void k_vol_mute(int unused);
void k_vol_delta(int delta);

void grabkeys(void);
void add_default_keys(void);
void keys_reset(void);
void push_key_fn(KeySym ks, unsigned int mod, void (*fn)(int), int arg);
void k_reload(int unused);
void animation_settings_publish(void);
void animation_unmap(Window window, unsigned reason);
void animation_workspace_prepare(int old, int new);
int animation_workspace_can_prepare(int old, int new);
/* Sequence of the last PREPARE sent; 0 when the last switch was instant. */
extern uint32_t animation_workspace_sequence;
void animation_workspace_track(uint32_t sequence, int phase, int dir, double p);
void animation_monitor_epoch_bump(void);
void animation_overview_role(Window overlay);
void compositor_start(void);
void k_exec(int idx);
int push_exec_cmd(char **argv);
