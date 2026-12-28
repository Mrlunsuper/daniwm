# daniwm — minimal X11 tiling WM

Tiling + monocle, bar with sysmon, 5 workspaces by default (1–10 configurable), gaps, EWMH, multi-monitor (Xinerama), rules, scratchpad, autostart, system tray. Sources in `src/` (12 modules).

## Three-finger swipe: workspace switching and overview (opt-in)

Enable `swipe_enabled = 1` to use three-finger gestures (default `0` below).
Left goes to the next workspace, right to the previous; up shows the overview
and down hides it without committing a pending selection. While the overview
is open, left/right change only its pending selection; Enter/click commits and
Esc cancels. Repeated up/down are idempotent. Super+O also toggles the overview.
Actions occur only once on a completed, uncancelled, exactly-three-finger gesture.
Short, ambiguous and wrong-finger gestures do nothing. The dominant axis must
meet the threshold and total perpendicular travel must be at most half its net
distance. Meaningful dominant-axis reversal rejects the stroke; minor-axis
reversal alone does not (for either horizontal or vertical gestures).
Disabled by default:

```ini
swipe_enabled = 0
swipe_threshold = 80
swipe_wrap = 0
swipe_reverse = 0
swipe_debug = 0
```

### Opt-in diagnostics (not a runtime fix)

Set `swipe_debug = 1` manually in your config only when investigating missing
swipes; default `0` is silent. Stderr normally goes to `~/.xsession-errors`
(depending on how the X session is launched). Logs contain XI support/selection
status, one Begin and one final decision/reset per gesture, device/source IDs,
finger count, aggregate deltas, threshold, rejection reason and workspace target
(including clamping). Repeated overlapping Begins and Updates are not logged.
No application contents or key events are recorded. Reload, drag and
hierarchy/device changes have distinct reset reasons. A successful selection
without Begin logs can help distinguish lack of delivery from classifier rejection;
it does not by itself establish the runtime cause. XI swipe ownership is exclusive,
so do not run a second swipe observer alongside the WM.

Deployment is **manual**, not performed by the test suite: build with `make daniwm`,
then copy the binary to a temporary file in the same directory as the installed
binary and rename it over the installed binary (for example, if your actual
installed path is `~/.local/bin/daniwm`:
`cp ./daniwm ~/.local/bin/daniwm.new && mv ~/.local/bin/daniwm.new ~/.local/bin/daniwm`).
Use your actual installed path, then press **Super+Ctrl+R** to restart. Enable or
disable the debug scalar yourself and reload/restart as appropriate. These logs
are diagnostic instrumentation, **not a claim that the missing horizontal swipe
bug is fixed**; no live reproduction is required by the offline checks.

`swipe_threshold` is a finite number in 1..10000 (default 80), measured in
accumulated XI gesture delta units, not guaranteed physical pixels. Invalid
values are rejected. `swipe_wrap` permits crossing the first/last workspace;
`swipe_reverse` swaps left/right only; up/down remain show/hide. Reload cancels any in-flight gesture before
loading settings and reconfigures delivery after workspace arrays are rebuilt.

With `animation_workspace_style = slide` and dani-comp, a left/right swipe
follows the fingers:

- After about 10 units of horizontal travel, the WM switches the workspace.
  Focus and input move to the new workspace at this time.
- The two workspaces then move with the fingers. About 400 units of travel move
  a full screen width.
- Lift the fingers past `swipe_threshold` to stay on the new workspace.
- Lift them before the threshold, or move back at the end, to go back. The
  slide returns from where it is.
- The normal swipe checks still apply. A wrong finger count, a cancel or a
  diagonal stroke also goes back.
- If dani-comp gets no update for 2 seconds, it finishes the slide.

Some switches cannot slide: a fullscreen window, more than 8 windows, an open
overview, or no workspace on that side. Then the normal swipe rules above
apply. There is no stretch at the first or last workspace.

XI2.4 headers/server support and actual touchpad gesture delivery are required;
compilation and offline tests do not establish physical delivery. Some apps
(for example Qt6 apps such as Telegram) select swipe events on their own windows
and would take them before root. So, when swipe is enabled, the WM also sets an
async passive swipe grab on root. Apps then get no 3- or 4-finger swipes. The XI
API has no finger-count filter, and the WM does not replay input. Run
`make check-swipe` for its offline tests.
Passive grabs in the separate diagnostic may intercept non-three-
finger swipes too: the XI API has no finger-count grab filter, and rejecting them
in the classifier cannot restore input to applications. Keep this opt-in off
unless delivery and application-input behavior have been verified on an approved
setup. No live-display or hardware verification is claimed here.

### Phase 0 diagnostic reference (preserved)

The following describes the original standalone Phase 0 probe, not the current
Phase 1 WM feature; its evidence requirements and limitations still apply.

**Ở Phase 0 chưa triển khai chuyển workspace hay overview.** Công cụ bên dưới chỉ thu thập
bằng chứng XI2.4; không được nối vào WM/compositor, startup hoặc installation.
Không đổi focus/workspace, map cửa sổ ứng dụng hay replay core button.

Build và kiểm tra offline (không mở display, không cần quyền truy cập touchpad):

```sh
make test/xi2-gesture-probe
make check-xi2-probe
./test/xi2-gesture-probe --build-info
./test/xi2-gesture-probe --self-test
```

Probe bắt buộc `--display NAME`, không tự dùng `$DISPLAY`. Exit code: 0 thành
công, 1 lỗi kết nối/protocol, 2 sai tham số, 3 không hỗ trợ. Header cũ build nhánh
unsupported; header mới nhưng server thiếu XI2.4 cũng báo unsupported. Offline
suite kiểm tra riêng nhánh unsupported, mask **5 byte** bao phủ swipe end (32),
và decoder cancellation bằng dữ liệu giả; không chứng minh giao thức/hardware.

**Chỉ sau khi được chấp thuận riêng cho display/setup thử nghiệm** mới chạy các
lệnh sau (thay `:PRIVATE` bằng display cô lập đã xác nhận, không phải phiên đang
sử dụng). Đây không phải sự cho phép chạy probe trên phiên thật:

```sh
# Capability: chỉ query; không select events, không grab.
./test/xi2-gesture-probe --display :PRIVATE --mode capabilities
# Observation: chỉ sau khi được duyệt tương tác; giới hạn 1..60 giây (mặc định 10).
./test/xi2-gesture-probe --display :PRIVATE --mode observe --seconds 10
# Passive-grab: opt-in KHÁC, cần chấp thuận riêng về ảnh hưởng input.
./test/xi2-gesture-probe --display :PRIVATE --mode grab --allow-passive-grab --seconds 10
```

Không tự cài dependencies, đọc raw device, chạy daemon hay thử live input không
người giám sát. Server cô lập có thể kiểm tra protocol nhưng chỉ chứng minh swipe
vật lý nếu có đường đưa sự kiện touchpad thật vào setup được chấp thuận.

Log gồm version negotiated, device/use/attachment/enabled/name, class/source,
gesture max touches nếu có. `use`/`attachment` là giá trị XI device/master-slave.
Header, version XI2.4 và gesture class **không** chứng minh sự kiện thật đến WM.
Event log gồm begin/update/end, time, device/source, detail, delta và unaccelerated
delta, flags/cancelled, root/event/child và effective modifiers. Không diễn giải
`detail` hay dấu delta thành số ngón/hướng cho đến khi đã đối chiếu thao tác thật.

Observation trên root **không** chứng minh passive grab trên root hoạt động qua
cửa sổ ứng dụng, cũng không bảo đảm input ứng dụng được giữ nguyên. Grab thử từng
master pointer đang enabled trên default root, async cho cả hai thiết bị,
`owner_events=False`, `XIAnyModifier`; log request status, per-modifier status và
X errors. API **không có finger-count filter**: grab có thể chặn cả swipe không
phải ba ngón. Bỏ qua chúng ở classifier sau này không giải quyết interception.
Probe kết thúc theo deadline hoặc SIGINT/SIGTERM, ungrab/deselect rồi đóng kết nối;
đóng kết nối cũng giải phóng resource thuộc probe. Không có synchronous freeze
hay replay. Lỗi mất kết nối do Xlib kết thúc tiến trình; server thu hồi grabs.

### Evidence gate trước mọi feature implementation

Ghi riêng kết quả capability, observation và passive-grab; đừng suy diễn từ nhau:

- Chuỗi **vật lý** begin → updates → end cho cả bốn hướng, đối chiếu số ngón,
  `detail`, dấu/đơn vị delta, cancellation và IDs nguồn/master.
- Root delivery qua child application windows, modifiers giữ/thả, competing
  grabs, cancellation; ghi rõ master/root/setup và request/per-modifier status.
- So sánh hành vi ứng dụng khi probe tắt/bật: click, drag, scroll, keyboard,
  focus, swipe sai số ngón; grab không được nuốt input thông thường.
- Kiểm tra deadline, SIGINT/SIGTERM và input sau cleanup; lỗi grab có thu hồi
  toàn bộ grab của probe. Đây là runtime checks, không phải offline PASS.
- Không có private server/hardware setup được duyệt: ghi **SKIP/BLOCKED**, không
  tuyên bố đạt. Hiện physical delivery và input-preserving passive grab chưa xác minh.

Chỉ khi gate đạt mới xem xét classifier ba ngón (một action trên completed,
above-threshold, uncancelled swipe; reject short/ambiguous/wrong-finger), trái/tiếp,
phải/trước qua `view()`, lên/show và xuống/hide idempotent. Overview/keyboard toggle,
selection, bounded cached previews và regressions giữ focus/fullscreen/scratchpad/
restart đều còn hoãn; không map app ẩn để chụp, không finger-follow animation hay
cam kết thumbnail ẩn luôn live. Các lựa chọn kiến trúc chưa chốt cần duyệt riêng.

## Workspace overview

The overview shows one rounded card per workspace over a dimmed copy of the screen. Each card has the workspace number and name, a `Current` marker on the current workspace, and one line per window: a colored class tag (for example `WCVF`) and the window title. A title that is too long ends with `…`. When a workspace has more windows than fit, the last line shows `+N more`. There are no window previews, so the overview needs no compositor and does no capture work.

`Super+o` opens/toggles a workspace grid on the pointer monitor. Arrow keys or the mouse pointer change only the pending selection; Enter or a workspace click commits it. A click on a window line commits its workspace, then focuses the still-managed client after checking its XID and workspace. Escape cancels without changing the original workspace or focus. Opening/browsing never maps hidden clients or focuses applications. Show/hide are idempotent; external workspace changes, client lifecycle changes, reload and monitor geometry changes close the overlay.

Actions: `overview_show`, `overview_hide`, `overview_toggle`. Configurations with explicit `bind` entries replace defaults, so an existing live config needs `bind = mod+o:overview_toggle`; this repository's example includes it. No installed configuration is changed automatically. With `swipe_enabled = 1`, three-finger up/down show/hide this UI and left/right move its pending selection without switching the physical workspace. `make check-overview` runs isolated controller tests and a private Xvfb check.

### Exposé (current workspace)

The action `expose_toggle` shows the windows of the current workspace in a centered panel, like the macOS app switcher. The screen behind the panel is dimmed. Each window is a colored tile with a short label (for example `WCVF` or `ST` for `SaveTo`) and its class name below. The panel shows the workspace name on top and the title of the selected window at the bottom. The focused window is selected first. Arrow keys or the mouse pointer move the selection. Enter or a click focuses the window. Escape or `Super+w` closes the panel. There is no default key. Add it to your config:

```ini
bind+ = mod+w:expose_toggle
```

## Build

```sh
make            # build ./daniwm (strict warnings, fortified)
make check      # build + run all headless suites (needs Xvfb, xterm, xdotool)
sudo make install   # -> /usr/local/bin + xsessions entry + share/daniwm/*.example
                    #    + user config into ~/.config/daniwm/ (never overwrites)
make install-user   # only copy config + autostart.sh + run.config to ~/.config/daniwm/ (no overwrite)
```

`make install` never overwrites `~/.config/daniwm/config` / `autostart.sh` / `run.config` —
existing files are kept. With `DESTDIR` set (packaging) the user-config step is
skipped; examples land in `$(PREFIX)/share/daniwm/config.example` +
`run.config.example` + `autostart.sh.example` for manual copy.

The sample `config` uses a macOS dark look. It overrides some built-in defaults:

- Bar: `bar_h = 32`, `font = Noto Sans:size=9` (icons still come from the Nerd Font fallback).
- Colors: `bar_bg = 1C1C1E`, `bar_fg = F5F5F7`, `bar_acc = 0A84FF`, `bar_urgent = FF453A`.
- Left side: `bar_show_title = 1`, `bar_show_tasks = 0` (focused window title, no task buttons).
- Right side: `bar_sep_str =` (empty, spaces only), `clock_fmt = %a %d %b  %H:%M`.
- Windows: `border = 1`, `border_focus = 0A84FF`, `gap_outer = 12`, `gap_inner = 12`.

To get the task buttons back, set `bar_show_tasks = 1` and reload with Super+Shift+r.

Requires X11 + Xinerama + Xrandr + Xft headers (`libX11-devel libXinerama-devel libXrandr-devel libXft-devel` on Fedora).
`dani-comp` additionally needs Composite/Damage/Render/Fixes (`libXcomposite-devel libXdamage-devel libXrender-devel libXfixes-devel` — usually preinstalled with libX11-devel).

## Run

```sh
Xephyr :1 & DISPLAY=:1 ./daniwm
# real session: exec ~/daniwm/daniwm  (in ~/.xinitrc)
```

## Keys (Super = Mod4)

| Key | Action |
|---|---|
| Super+j / k | focus next / prev |
| Super+z | zoom: focused window → master (master → swap with 2nd) |
| Super+Tab | toggle previous workspace |
| Super+t / m | tiling / monocle |
| Super+Space | toggle tile/monocle |
| Super+Enter / p | terminal / dani-run (drun) |
| Super+q | kill window |
| Super+h / l | master size -/+ |
| Super+u / i | nmaster -/+ |
| Super+g, Super+-/= | gaps toggle / shrink / grow |
| Super+b | bar toggle |
| Super+1..9,0 | view workspace (up to `workspaces`) |
| Super+Shift+1..9,0 | move window to workspace (follow) |
| Super+Shift+Space | float toggle |
| Super+f | fullscreen toggle (EWMH) |
| Super+s | scratchpad toggle |
| Super+Shift+r | reload config file |
| Super+Ctrl+r | restart WM in place (clients kept, see below) |
| Super+Left drag | move window — tiled: drop onto another tile swaps them (bspwm-style, target highlighted with a thicker border); drop elsewhere floats, cross-monitor drop re-tiles |
| Super+Right drag | resize window (tiling: horizontal = `mfact`, vertical = `cfact` height weight, stays tiled; floating: resizes window geometry) |
| Super+Ctrl+h/j/k/l | move window — tiled: swap with the neighbour (h/l = stack↔master, j/k = up/down in column); floating: 20px (repeat = smooth) |
| Super+Ctrl+Shift+h/l | resize floating width -/+20px (repeat = smooth) |
| Super+Ctrl+Shift+k/j | resize floating height -/+20px (repeat = smooth) |
| Super+Shift+p | power menu (dani-run --power) |
| Super+Shift+e | quit |

Bar click on `1..N` switches workspace (active = pill + bright text, occupied = bright + dot, urgent = rose).
Task buttons (one per window on this workspace, Awesome-style): left-click focuses,
middle-click closes. Urgent windows glow in the urgent color.
Scroll over workspaces = prev/next ws (wraps), scroll elsewhere = volume up/down, left-click on the volume module = mute toggle
(middle/right-click anywhere on the bar also mutes)

Pointer focus & stacking: hover (sloppy) focuses — moving the pointer over a window
activates it without restacking (a small floating window nested inside a big one stays
reachable). Plain clicks never get stolen from apps: the WM observes them via XI2 raw
events, so a click on a floating window brings it to the front (click-to-raise) while
the app still receives every button event (press and release) untouched. `Super+click`
still does move/resize drags, and `Super+j/k` cycle focus with raise.
(backend auto: `amixer` → `wpctl` → `pactl`; laptop `XF86Audio*` keys work out of the box).
Bar text is UTF-8 via Xft with per-glyph fallback (Vietnamese, symbols).
Bar right side: Nerd Font icons + values (`CPU MEM BAT VOL DD/MM HH:MM`, custom `·` separators; falls back to `C/M/B/V` letters without a Nerd Font; low battery/MUTE/CPU≥80%/MEM≥80% in the urgent color; battery/volume hidden if unavailable, volume cached 2s; battery/volume icons change with level/charge/mute; layout shows a tile/monocle icon + window count, no brackets)

## Features

- **EWMH**: `_NET_SUPPORTED/CLIENT_LIST/ACTIVE_WINDOW`, `_NET_WM_PID` (WM PID on the
  supporting window, also advertised in `_NET_SUPPORTED`), fullscreen (`_NET_WM_STATE`), window-type float (dialog/utility/toolbar/splash/menu/dropdown/popup/tooltip/notification/combo/dnd + modal), dock handling (`_NET_WM_WINDOW_TYPE_DOCK`), EWMH struts (`_NET_WM_STRUT` / `_NET_WM_STRUT_PARTIAL` / `_NET_WORKAREA`) for external bars/docks (Polybar, Tint2, Lemonbar, etc.), `_NET_ACTIVE/CLOSE_WINDOW` requests, workspaces (`_NET_NUMBER_OF_DESKTOPS` / `_NET_CURRENT_DESKTOP` / `_NET_WM_DESKTOP` / `_NET_DESKTOP_NAMES`, incl. pager `view` + `move_to` requests). EWMH client messages are trust-based per spec: any client may request close/move/focus for any window (pagers and `wmctrl` rely on this), so daniwm honors them without sender checks.
- **Monitors**: per-monitor tiling via Xinerama (fallback: whole screen); new windows go to the pointer monitor; bar lives on monitor 0; workspaces are global; per-monitor strut margins computed automatically. RandR hotplug: replug/reconfigure outputs re-tiles live, no restart.
- **Rules**: config `rule` lines match class/title substring → float / send to ws (default: scratchpad, Gimp, mpv float).
- **Scratchpad**: `Super+s` toggles `xterm -name scratchpad` (2/3 centered float; first press spawns it). A custom `scratch =` command must produce a window with `scratchpad` in its class/name (e.g. `xterm -name scratchpad`, `alacritty --class scratchpad`); otherwise toggle keeps spawning instead of toggling.
- **Autostart**: runs `~/.config/daniwm/autostart.sh` if executable.
- **Compositor** (`dani-comp`): soft 7-layer shadows, optional opening fade,
  inactive dim and application `_NET_WM_WINDOW_OPACITY`. It yields to an existing
  `_NET_WM_CM_Sn` owner. `compositor = 1` starts it at WM startup with shadows,
  no dim and WM-controlled motion (off by default). The `compositor` action
  toggles only a compatible dani-comp on this display, never a foreign owner or
  every dani-comp process. Standalone `dani-comp [--no-shadow] [--no-fade]
  [--dim 0.5..1] [--fade-ms 0..1000] [--reduce-motion]` keeps its defaults:
  fade 160 ms, dim 0.92. XPresent is optional, with copy fallback; hardware
  pacing is not guaranteed. Tests use private Xvfb displays.
- **Launcher** (`dani-run`, a rofi replacement): `dani-run` = vertical fuzzy drun list
  (scans `/usr/share/applications` + `~/.local/share/applications`, wraps `Terminal=true`
  in `${TERMINAL:-alacritty} -e`, fuzzy sort + history at `~/.cache/dani-run/history`, and
  shows each app's real icon from the icon theme — PNG via cairo when available, Nerd
  glyph/first-letter fallback otherwise; `drun_icons = 0` turns the icons off);
  `dani-run --fav` = favorite-app icon grid (filterable); `dani-run --power` =
  power-menu grid (reuses the fav UI); `dani-run --calc` = calculator
  (`+ - * / % ^`, parens, `sqrt/sin/cos/tan/exp/abs/ln/log`, `pi`/`e`;
  `Enter` copies the result to clipboard + prints to stdout); `dani-run --translate`
  (`Super+Shift+t`) = translate with `dani-ai --translate`: selected text fills the
  input, `Ctrl+V` pastes, `Enter` translates (Vietnamese → English, others →
  Vietnamese), `Enter` again copies the result + prints it to stdout. The last
  selected text is translated each time the window opens (one API call), even if
  it is old: `Ctrl+U` clears it. Long text scrolls (arrows, `PgUp`/`PgDn`, `Home`/`End`,
  wheel). Text over 16 KB is cut, and the footer says so. Config at `~/.config/daniwm/run.config`
  (symlinked to the repo, `app = icon;name;cmd`, `power = ...`, empty icon → first
  letter; `cols`/`lines`/`font`; the first `app`/`power` line clears defaults). Keys:
  `↑↓←→`/`Ctrl+hjkl` to move, `Enter` to run
  (unmatched drun input runs as a command), `Esc` or a click outside to quit, mouse scroll = prev/next.
  Note this repo's own config uses a full `bind =` list (e.g. `mod+d` = menu,
  `mod+Shift+q` = kill) + `bind+` to add (`mod+a` = fav,
  `mod+Shift+p` = power) without losing existing keys.
- **Restart**: `Super+Ctrl+r` (action `restart`) execs a fresh binary over the
  running process — all clients survive, keeping workspace (`_NET_WM_DESKTOP`),
  fullscreen, current desktop, focus, and the parked scratchpad. Floating state
  and per-workspace layout/`mfact`/`nmaster` reset to defaults.
  External watchers can detect a re-exec via the `_DANIWM_HEARTBEAT` root stamp
  (PID is kept across exec, and the X server may recycle window IDs).

## Opening and closing animation (Phases 1A/1B, opt-in)

```ini
compositor = 0
animations = 0
reduce_motion = 0
animation_open_ms = 140
animation_close_ms = 100
animation_workspace_ms = 0
animation_overview_ms = 0
animation_workspace_style = fade
animation_window_style = fade
corner_radius = 0
comp_vsync = 1
```

Set `compositor = 1` and `animations = 1` to enable opening/remap fade-in and
close/withdraw fade-out with WM-managed dani-comp. Durations are independent
integers in **0..1000 ms**; invalid values are rejected with diagnostics.
`compositor = 0`, `animations = 0`, or `reduce_motion = 1` makes all WM-controlled
effects instant; duration `0` disables the corresponding effect.
Monocle/scratchpad hiding and return remain instant. Layout movement is
available as an explicitly opt-in **best-effort** compositor effect via
`animation_layout_ms`: the WM commits each final geometry once and dani-comp
moves an already-painted opaque, unshaped depth-24 picture with Render. Input is
not delayed or intercepted, so X can deliver a click/hover to the final geometry
while the picture is still between positions; this known visual/input mismatch is
accepted by the best-effort policy. Set it to `0` to keep layout changes instant.
Docks, fullscreen, direct mouse drag/resize, ARGB/translucent/shaped clients and
override-redirect windows stay instant; unsupported or stale pictures fall back
instantly. A drag that starts while a picture still moves shows that picture
until its movement ends. Focus, input routing, geometry state, workspace state and application
opacity properties are otherwise unchanged.

`animation_window_style = bounce` (default `fade`) adds a scale pop to the
opening and closing effects: an opening window grows from 85% to 100%, and a
closing window shrinks to 85% while it fades. Shaped windows only fade. Blur behind a window is off while it scales.
The pop needs a longer duration to show, for example `animation_open_ms = 280`
and `animation_close_ms = 200`.

Workspace switches are instant by default. Set `animation_workspace_ms`
(integer **0..400 ms**, default 0) for an opt-in crossfade: dani-comp keeps the
already-painted images of the outgoing windows and fades them out above the new
workspace. The WM sends one PREPARE message before the switch and never waits for
the compositor. Input, focus and the real window state change at once, so a click
in the first part of the fade goes to the new workspace while the old image is
still the stronger one (at most about half the duration, so about 200 ms). The cap
of 400 ms keeps this short. Docks and override-redirect windows stay on top. The
switch stays instant when a fullscreen client is on the old or the new workspace,
when more than 8 windows leave, when the overview is open, and when anything is
not ready (dani-comp falls back instantly). An external pager move of one window
is also instant.

Set `animation_workspace_style = slide` (default `fade`) to slide instead of
crossfade: the old windows move out and the new windows move in across the full
screen width, with no fade. A switch to a higher workspace number comes in from
the right. A switch from an empty workspace also slides. A window that stays on
screen (`send_to`) does not move. About 300 ms is a good duration for a slide.

The overview is instant by default. Set `animation_overview_ms` (integer
**0..250 ms**, default 0) for an opt-in fade: dani-comp fades the overview in
and out, and the WM moves the selection highlight smoothly between cards. The
keyboard grab, Escape, commit and the selection work as before and are never
delayed. A click in the first part of the fade-in can already open a card that
is still faint, and a click during the fade-out goes to the window below. When
you open a card, the overview fades out over the new workspace. Menus and other
override-redirect windows stay instant. The highlight runs without a compositor
too; it needs `animations = 1` and `reduce_motion = 0`.

`reload_config` updates the running opted-in compositor without restarting it.
Changing motion settings snaps live fades to final opacity, removes closing
images, and affects subsequent events; re-enabling does not restart existing fades. Reload does not
start/stop a compositor: after changing `compositor`, use the explicit toggle
or next WM startup. The existing frame loop sleeps after fades finish (normal
shape/GC maintenance remains). Animation does not implicitly start a compositor.

Standalone CLI settings are **not** overridden by WM reload. To opt a manually
launched dani-comp into WM control, add `--wm-settings`; this replaces its fade
policy with valid WM settings and fails instant if the settings/WM disappear.
`--reduce-motion` is always a hard override. Keep `compositor = 1` when using
WM-controlled fades even if autostart starts the process. Do not run a second
compositor (including the example autostart's `fastcompmgr`) at the same time;
an existing owner is left alone. Without `--wm-settings`, existing standalone
fade defaults and flags remain authoritative. Standalone closing defaults to
**off** (`--close-ms 0`); use `--close-ms 100` to opt in on an unmanaged display.
Closing under a WM requires `--wm-settings` and compatible daniwm hide reasons;
standalone instances with a detected WM conservatively skip closing effects.

Close images transfer already-painted compositor pixmap/Picture references;
there is no capture request or wait in the WM. A missing, invalid, oversized, or
unpainted image closes instantly. At most **8 images / 32 MiB pixel payload** are
retained for at most **1 second**, with earlier cleanup on completion, remap,
workspace change, settings changes, errors, or compositor teardown. No hidden app
is mapped or queried to obtain a close image; images are never saved to disk.

Private versioned settings retain the five-word opening contract and add a
three-word closing property; ordered five-word hide notifications distinguish
WM hiding from close/withdraw. They are scoped to the supporting WM window,
not a capture/geometry protocol or a security boundary between clients sharing
the same X server. Deadlines reuse the compositor loop, not a WM timer/thread.
`make check-animation` covers
headless math/config checks; `make check-animation-xvfb check-animation-wm`
covers renderer, cancellation, pacing and WM reload checks on private displays.
`make check-layout-animation` covers best-effort layout movement on a private display.
`make check-workspace-animation` covers the workspace crossfade (copy and Present) on a private display.
`make check-overview-animation` covers the overview fade and highlight (copy and Present) on a private display.
No installed configuration is modified automatically.

## Config
`~/.config/daniwm/config` (`$XDG_CONFIG_HOME/daniwm/config` if set), `key = value`, `#` comment.
Missing file → defaults. Bad line → stderr + ignored, WM keeps running.

Scalars: `mod` (super|alt|ctrl), `border`, `border_focus/border_normal`,
`bar_bg/bar_fg/bar_acc/bar_dim` (hex, `#` optional), `bar_h`, `ws_w`,
`scale` (0.5–3.0, default 1.0 — HiDPI multiplier for WM chrome only:
`bar_h`/`ws_w`/`border`/`gap_outer`/`gap_inner`/float-step/drag-deadzone
plus bar font `size=`; fractional ok, e.g. `scale = 1.5`; reload applies live),
`bar_on/gaps_on` (1/true/yes/on), `compositor` (0 default, opt-in startup),
`animations` (0 default), `reduce_motion` (0 default), `animation_open_ms`
(integer 0..1000, default 140), `animation_close_ms` (integer 0..1000, default 100),
`animation_layout_ms` (integer 0..1000, default 0; best-effort movement duration),
`animation_workspace_ms` (integer 0..400, default 0; workspace crossfade or slide duration),
`animation_workspace_style` (`fade`|`slide`, default `fade`),
`animation_window_style` (`fade`|`bounce`, default `fade`; opening and closing effect),
`animation_overview_ms` (integer 0..250, default 0; overview fade and highlight duration),
`corner_radius` (integer 0..24, default 0; rounded window corners in dani-comp, reload applies live),
`comp_vsync` (1 default; 0 = dani-comp skips XPresent vblank sync for lower input latency, may tear; applies when dani-comp starts).
Shadow/dim are standalone compositor flags,
not WM scalar keys; standalone fade defaults to 160 ms.
`focus` (`hover`| `click`|`both`, default `hover` — hover-to-focus vs click-to-focus), `tray` (system tray on/off, default on),
`gap_outer/gap_inner`, `mfact` (0.1–0.9),
`nmaster`, `workspaces` (1–10, default 5),
`ws_names` (positional `Web Code Chat`, indexed `1:Web 2:Code`, quotes keep
spaces: `"My Web"`; per-ws override `ws_name_N = Foo`, N = 1–10; empty =
number fallback; bar cells auto-grow, reload applies live, published via
`_NET_DESKTOP_NAMES`),
`bar_ws_pad` (0–32, default 12 — text inset each side inside a named ws cell),
`ws_icon_N` (N = 1–10 — Nerd Font glyph shown before the ws name/number on the
bar; hidden if the font lacks it; EWMH names stay plain for pagers),
`font` (fontconfig pattern, e.g. `monospace:size=11`, `JetBrainsMono Nerd Font Mono:size=10`;
default `monospace:size=10`, fallbacks built in: Nerd Fonts for icons, then
the best installed font that has the character; without a Nerd Font the sysmon falls back to `C/M/B/V` letters),
`bar_ws_style` (`pill` default | `underline` | `block` = old full-height fill),
`bar_gap` (0–8, default 3 — spaces around the separator between right-side modules),
`bar_sep_str` (default `·` — right-module separator, empty = spaces only),
`bar_modules` (default `cpu mem bat vol clock` — order + visibility, delete a name to hide),
`clock_fmt` (strftime, default `%d/%m %H:%M` — e.g. `%H:%M` minimal),
`bar_show_title` / `bar_show_layout` (1/0 — left title, layout icon + count),
`bar_show_tasks` (1/0, default 1 — Awesome-style clickable task buttons;
replaces the lone title when on; overflow collapses into a `+N` chip),
`bar_task_w` (0–512, default 0 = auto equal-share; e.g. `160` = buttons at
most 160px wide, left-aligned, clicks past them are no-ops; buttons shrink to
fit before any task is hidden),
`bar_task_pad` (0–32, default 6 — text inset inside each task button),
`bar_ws_task_gap` (0–64, default 12 — dead px between the ws/layout block and
the tasklist;
clicks there are no-ops, so a wider value stops ws/task mis-clicks),
`bar_radius` (-1..32, default -1 = capsule h/2; `0` = square, e.g. `4` = slightly rounded chips),
`bar_border` (cạnh có viền: `top,bottom,left,right` | `all` | `none`, default `bottom`),
`bar_border_w` (0–8 px, default 1, không nhân `scale`), `bar_border_color` (màu viền; bỏ trống = theo `bar_sep`),
`bar_alpha` (0–100, default 100 — độ đục của nền bar; chip, chữ, icon vẫn đục; cần compositor (dani-comp); đổi giữa 100 và <100 phải restart daniwm, đổi số khi đã <100 thì reload là được; icon tray giữ nền đục),
`bar_blur` (on/off, default off — dani-comp blur phía sau bar; chỉ thấy khi `bar_alpha` < 100),
`bar_status_bg` (on/off, default on — nền viên thuốc sau cụm module phải cpu/mem/bat/vol/clock; `off` = không nền, không lề trong),
`wallpaper_colors` (1/0, default 0 — lấy toàn bộ màu bar + border từ wallpaper do feh/nitrogen đặt (`_XROOTPMAP_ID`); đè mọi màu trong config trừ `bar_urgent` và `bar_border_color`; tự đổi khi đổi wallpaper; không đọc được wallpaper thì dùng màu config; `dani-run` cũng lấy `bar_bg/fg/acc/dim` này qua property `_DANIWM_PALETTE` trên root, áp dụng khi mở lần sau),
`wallpaper_keep` (danh sách key màu, cách bằng dấu cách hoặc phẩy — các màu này giữ giá trị config khi `wallpaper_colors = 1`, vd `wallpaper_keep = bar_bg bar_clock_icon`; nhận: `bar_bg bar_fg bar_acc bar_dim border_focus border_normal bar_ws_active bar_ws_active_text bar_ws_occ bar_ws_empty bar_mode bar_title bar_sys bar_sep bar_task_active bar_task_active_text bar_task_text bar_cpu_icon bar_mem_icon bar_bat_icon bar_vol_icon bar_clock_icon`; tên sai thì báo lỗi lúc đọc config),
`bar_task_style` (`follow` default = theo `bar_ws_style` | `pill` | `underline` | `block` | `none` = chỉ màu chữ),
`bar_task_active` (nền task đang focus — pill/block/underline; bỏ trống = theo ws active / pill mờ),
`bar_task_active_text` (chữ task đang focus), `bar_task_text` (alias `bar_task_normal` — chữ task thường; urgent vẫn dùng `bar_urgent`),
`bar_pad_l` (0–32, default 0 — left inset before the workspace block;
workspace clicks are remapped so the padding is a no-op),
`bar_pad_r` (0–32, default 8 — right margin after clock/tray; tray icons align to it),
`ico_cpu/ico_mem/ico_bat/ico_vol/ico_mute/ico_clk` (custom icon glyph, e.g. `ico_cpu = C`
for plain letters, empty = no icon; defaults = Nerd Font icons with automatic ASCII
fallback — `ico_clk` falls back to nothing, preserving the old clock look),
vertical padding: text/icons are always vertically centered, so top/bottom air is just
`bar_h` (taller bar = more air; tray icons stay `bar_h-10`, capped at 22px),
`term/menu/scratch` (commands split with `wordexp`, quotes work),
`desktop_click` (command for a right click on the empty desktop or a gap, e.g.
`desktop_click = dani-run --fav`; unset = no action),
`rename_cmd` (shell cmd for `ws_rename`, default `rofi -dmenu -i -p rename`;
current name on stdin, stdout = new name; env `$DANIWM_WS_CUR`/`$DANIWM_WS_NUM`
available, e.g. `rename_cmd = rofi -dmenu -p "rename ws$DANIWM_WS_NUM"`).

Bar colors: base `bar_bg/bar_fg/bar_acc/bar_dim` cover everything; optional
per-component overrides fall back to those when unset:
`bar_ws_active` (underline — or box in `block` mode — of current ws), `bar_ws_active_text` (label on it),
`bar_ws_occ` (occupied ws label), `bar_ws_empty`, `bar_urgent` (urgent ws + low battery + MUTE),
`bar_sep` (separators + bottom border), `bar_mode` (window count),
`bar_title` (left window title with `…` fallback when crowded, default dim so status wins), `bar_sys` (sysmon values, default bright; icons use the accent color),
`bar_cpu_icon/bar_mem_icon/bar_bat_icon/bar_vol_icon/bar_clock_icon` (per-module icon color,
default `bar_acc`). The status modules sit in one rounded capsule; the active `pill`
workspace shows its label in `bar_acc`.

System tray: XEmbed (`_NET_SYSTEM_TRAY_Sn`) on the bar's right edge — `nm-applet --indicator`/
`volumeicon`/`cbatticon` dock automatically; a gap separates the tray
from the status capsule; clicking the tray area
never leaks into workspace view; an ownerless selection is re-acquired automatically
(e.g. after a standalone tray exits); `tray = 0` disables (reload applies live);
`tray_size` (0 hoặc 8–64, default 0 = tự tính từ `bar_h`, tối đa 22 — cỡ icon tray), `tray_gap` (0–32, default 6 — khoảng cách giữa các icon tray, reload applies live).
Classic XEmbed only — StatusNotifier/AppIndicator apps need `snixembed` bridge.

```ini
workspaces = 3
rule = Gimp:*:float:*
bind = mod+3:ws3
```

`rule = class:title:float:ws[:layout[:size]]` (`*` = any, float = `float`|`tile`, ws 1-based, ≤ `workspaces`; optional layout = `tile`|`monocle`; optional size for floating windows = `WxH` in pixels, such as `1000x650`, or a percent of the work area, such as `60%x70%`. Without size, the window keeps the size that the app asks for).
A window whose minimum size equals its maximum size floats, unless a rule matches it.
`opacity = class:pct` sets `_NET_WM_WINDOW_OPACITY` (1..100) on windows whose class or instance contains `class`. The last match wins. Reload applies it to open windows. A rule replaces a value that the app set. If you remove the rule and reload, the property is deleted. It needs `compositor = 1`.
`blur = class` blurs what is behind matching windows (sets `_KDE_NET_WM_BLUR_BEHIND_REGION`; apps that set it themselves are blurred too). `blur_strength = 1..4` (default 3). Both need `compositor = 1`, and the window must be translucent to show the blur. Fullscreen, shaped, dock and overview windows are never blurred.
`bind = mod+key:action` (modifiers `mod/super/alt/ctrl/shift` + X keysym;
actions: `focus_next/prev`, `zoom`, `ws_toggle`, `kill`, `tile/monocle/toggle`, `spawn_term/menu`,
`mfact_dec/inc` (0.025 steps), `nmaster_dec/inc`, `gap/gap_dec/gap_inc`, `bar`,
`move_left/right/up/down` (tiled: swap position in the layout; floating: move 20px),
`resize_w_dec/inc`, `resize_h_dec/inc`,
`vol_up/vol_down/vol_mute` (`amixer set Master 1%+/1%-/toggle`),
`wsN` (view), `mvN` (move + follow), `float`, `fullscreen`, `scratch`,
`ws_rename` (prompt đổi tên ws đang xem qua `rename_cmd`; Esc giữ tên cũ,
Enter trống xóa về số; WM không freeze lúc gõ),
`reload_config`, `restart`, `compositor` (toggle dani-comp), `quit`).
First `rule`/`bind` line replaces the built-in defaults (default binds are
generated for the configured `workspaces`: `1..9,0`).
Missing `wsN`/`mvN` binds are auto-filled with the same convention
(so raising `workspaces` never leaves a ws unreachable), unless their
combo is already taken by one of your binds.
Reload keeps live per-workspace `mfact`/`nmaster` (config values are startup
defaults); shrinking `workspaces` folds extra workspaces into the last one.

## AI agent (`dani-ai`, BYOK, Python stdlib)

Agent code nho trong terminal, dung API OpenAI-compatible (OpenAI, DeepSeek,
OpenRouter, local server...). Agent doc/sua file va chay lenh trong thu muc
hien tai. Mot file Python, khong can cai them gi.

```sh
dani-ai                  # mo agent trong thu muc hien tai
dani-ai "cau hoi"        # hoi mot lan roi thoat
cat log | dani-ai "tom tat"   # stdin duoc them vao prompt
dani-ai -c               # mo lai phien gan nhat cua thu muc nay
dani-ai -m MODEL         # doi model cho lan chay nay
dani-ai --yolo           # khong hoi xac nhan (can than)
dani-ai --translate "hi" # chi dich roi thoat (Viet -> Anh, khac -> Viet)
echo text | dani-ai --translate
```

Phim tat: `Super+Shift+a` mo agent o `$HOME`. Go `/cd DIR` de chon du an.

### Cau hinh

Tao `~/.config/dani-ai/config.json` va `chmod 600`:

```json
{
  "api_key": "sk-...",
  "base": "https://api.deepseek.com/v1",
  "model": "deepseek-chat",
  "extra": {"temperature": 0.2}
}
```

- `extra` duoc gop vao moi request (vi du `max_tokens`,
  `max_completion_tokens`, `temperature`). Dung khi provider can tham so rieng.
- `context` (mac dinh `128000`): so token ma model nhan duoc. Khi phien dung
  hon 80% so nay, dani-ai tu tom tat cac tin nhan cu. Neu API bao loi qua dai,
  dani-ai tu giam so nay cho phien do.
- Env ghi de file: `DANI_AI_API_KEY`, `DANI_AI_API_BASE`, `DANI_AI_MODEL`.
  Flag `-m`/`--base` ghi de env.
- Can file config vi WM mo terminal khong co env cua shell.
- `~/.config/dani-ai/system.md`: huong dan rieng cua ban, them sau prompt
  co san (mau: `ai.system.example`).
- `AGENTS.md`: quy tac rieng cua du an, cung duoc them vao. Trong git repo,
  dani-ai doc moi `AGENTS.md` tu goc repo den thu muc lam viec. Khi agent vao
  mot du an khac o ben duoi thu muc lam viec, `AGENTS.md` cua du an do duoc
  doc luc ay (hien dong `also read ...`).
- Prompt cung co ten nhanh git luc bat dau phien.
- File cu `~/.config/daniwm/ai.*` khong con duoc doc. Ban co the xoa tay.

### Trong REPL

- Enter de gui. Paste nhieu dong duoc giu nguyen (bracketed paste). Cuoi dong
  go `\` de xuong dong. `/edit` mo `$EDITOR` de viet prompt dai.
- Ctrl+C khi model dang tra loi hoac lenh dang chay: huy luot do, khong thoat.
  Ctrl+D hoac `/quit` de thoat.
- Lenh: `/model` (chon tu danh sach API, hoac `/model TEN`), `/cd DIR`,
  `/clear`, `/compact` (tom tat phien ngay de bot token), `/resume`, `/auto`, `/edit`, `/paste`, `/help`.

### Gui anh

- Copy anh (vi du chup man hinh), roi bam `Ctrl+V` trong prompt: dong co them
  chu `[image]`. Khi bam Enter, anh trong clipboard duoc gui cung cau hoi.
- `/paste`: dinh kem anh trong clipboard ngay luc go lenh. Anh di cung cau hoi
  tiep theo. Dung cach nay de gui nhieu anh khac nhau trong mot cau hoi.
- Can `xclip` (X11) hoac `wl-paste` (Wayland). Ho tro PNG, JPEG, WebP, GIF,
  toi da 20 MB.
- Model phai doc duoc anh (vision). Neu khong, API bao loi. Khi luot co anh
  bi loi, anh khong duoc giu lai trong phien (text van giu). Paste lai de thu
  lai.
- Moi luot sau trong phien gui lai tat ca anh cu, nen ton them token.
  `/compact` bo anh cu khoi phan gui len model.
- Sau khi hoi ve anh, go `/clear` truoc khi doi sang model khong doc duoc anh.
  Neu khong, moi luot sau deu bao loi API.
- Anh duoc luu trong file phien (base64), nen file phien co the lon.

### Tools va xac nhan

| Tool | Hoi xac nhan? |
|---|---|
| `read_file`, `glob`, `grep` | Khong |
| `write_file`, `edit_file` | Co, hien diff mau truoc |
| `bash` | Co |
| custom tool | Chi khi manifest co `"confirm": true` |

- Phim tra loi: `y` dong y, `n` tu choi, `a` luon dong y trong phien nay.
  Voi `bash`, `a` ap dung cho lenh dau tien (vi du moi lenh `make ...`), va chi
  trong thu muc hien tai cua `bash`. Sau `cd`, dani-ai hoi lai.
  Lenh co `;`, `&`, `|`, `$`, `>`... chi duoc nho dung nguyen lenh do.
- Tu choi mot tool se dung luot, de ban noi cho agent biet phai lam gi.
- `/auto` bat/tat tu dong dong y. Ghi file ngoai thu muc lam viec van hoi.
  `--yolo` khong hoi gi ca.
- Khong co sandbox: `bash` va custom tool chay voi quyen cua ban.

Danh sach lenh `bash` (tuy chon) trong `config.json`:

```json
"bash": {"mode": "exclude", "commands": ["rm", "sudo", "git push"]}
"bash": {"mode": "include", "commands": ["make", "git status", "ls"]}
```

- `exclude`: moi lenh chay khong can hoi, tru lenh trong danh sach (van hoi).
- `include`: chi lenh trong danh sach chay khong can hoi, lenh khac van hoi.
- Mot muc khop cac chu dau: `git status` khop `git status -s`, khong khop `git push`.
  `/bin/rm`, `\rm`, `"rm"` va `FOO=1 rm` deu khop `rm`.
- Lenh ghep (`&&`, `||`, `;`, `|`, `&`) duoc tach va kiem tra tung phan.
- Luon hoi: lenh co `$(...)`, backtick, `<(...)`, hoac bat dau bang lenh co the
  chay lenh khac (`sh`, `bash`, `eval`, `xargs`, `find`, `env`, `sudo`, `python`...).
- Day khong phai sandbox: `exclude` van co the bi lach qua (vi du qua mot script).
- Mau day du: `ai.config.example.json` (exclude cac lenh nguy hiem: xoa file,
  o dia, quyen, process, git push/reset, cai package, mang).
- `grep` dung `rg` neu co (nhanh, theo `.gitignore`), khong thi dung Python.
- `bash` nho thu muc: sau `cd src`, cac lenh va duong dan tuong doi tiep theo
  bat dau tu `src` (dong lenh hien `[in src]`). `cd` ra ngoai thu muc lam viec
  khong duoc nho. Custom tool luon chay o thu muc lam viec.
- `bash`: timeout 120 s (toi da 600 s), output dai bi cat giua.
  Khi het gio hoac Ctrl+C, ca process group bi kill.

### Custom tools

Dat manifest `<ten>.json` vao `~/.config/dani-ai/tools/`:

```json
{
  "name": "my_tool",
  "description": "What the tool does, for the model",
  "command": ["python3", "{manifest_dir}/my_tool.py"],
  "parameters": {"type": "object", "properties": {"q": {"type": "string"}}},
  "timeout": 30,
  "output_limit": 65536,
  "confirm": false
}
```

- dani-ai gui arguments la JSON vao stdin, va gui stdout cho model.
- `{manifest_dir}` duoc thay bang thu muc chua manifest.
- Env `DANI_TOOL_ROOT` = thu muc lam viec. `DANI_AI_API_KEY` khong duoc
  truyen cho tool.

Tool mau (`make install-user` copy vao `~/.config/dani-ai/tools/`):

- `btc_market`: du lieu cong khai Binance USD-M futures (ticker 24h, klines,
  funding, open interest, long/short). Chi doc, khong can key, khong dat lenh.
- `xauusd_market`: quote va OHLCV tu Yahoo Finance **GC=F (COMEX gold
  futures)**. Day **khong phai XAUUSD spot**: gia co the tre va chenh basis.

### Phien chat va bao mat

- Moi luot duoc luu vao `~/.local/state/dani-ai/sessions/` (thu muc `0700`,
  file `0600`, plaintext). Phien gan voi thu muc lam viec.
- File phien luon giu du moi tin nhan. Ban tom tat chi thay cho phan gui len model.
- Khong theo redirect, de API key khong bi gui sang host khac.
- Ky tu dieu khien (escape sequence) tu model va tool bi loc khi hien thi.
- Loi 429/500/502/503/504 duoc thu lai toi da 2 lan.
- Test: `make check-ai` (mock server, khong can key that).
- Do chat luong: `./test/eval-ai.py --runs 3` cho model that lam 8 bai nho trong
  sandbox `bwrap` (khong mang, khong thay `/home`) va cham diem. Lenh nay dung API key cua ban va ton token.
  `--ai FILE` do mot ban dani-ai khac, de so sanh truoc va sau khi sua.

## Verify (headless, works from Wayland)

Needs `xorg-x11-server-Xvfb` (or unpack its rpm userspace-side if no sudo).

```sh
./test/verify.sh     # one suite
./test/run-all.sh    # all suites: verify config kill mouse workspaces strut randr tray
#                    # restart tasklist comp nested-float click-delivery click-raise-float
#                    # focus-steal ghost-unmap wm-state focus-model noinput takefocus
#                    # remap-steal xerr direct-state urgency ws-storm kill-stamp
#                    # clamp-float reload-hidden supported
```

Dựng Xvfb 1280x800, spawn 3 xterm qua `Super+Return`, assert geometry bằng
`xdotool` (master 14,38,681x744; stack x=707; monocle 14,38,1248x744;
fullscreen 0,0,1280x800), đi qua gaps/ws/move-fullscreen/scratchpad,
chụp từng bước vào `test/shots/`. 18/18 PASS.
