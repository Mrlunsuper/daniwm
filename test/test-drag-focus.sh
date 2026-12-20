#!/bin/bash
# test-drag-focus.sh - hover focus must follow a drag into another window.
# Real case: select text in A, drag the pointer into B, release. X reports
# the crossing into B only on release, with mode NotifyUngrab. The WM must
# follow it, or keys stay in A while the pointer (and scroll) is in B.
set -u
TDIR=$(dirname "$0")
. "$TDIR/find_display.sh"
export DISPLAY=$D
H=$(mktemp -d)

fail=0
assert() { local desc=$1; shift; if [ "$@" ]; then echo "PASS: $desc"; else echo "FAIL: $desc"; fail=1; fi; }
active() { xprop -root _NET_ACTIVE_WINDOW 2>/dev/null | sed -n 's/.*# *\(0x[0-9a-f]*\).*/\1/p'; }
xfocus() { printf '0x%x\n' "$(xdotool getwindowfocus)"; }
norm() { printf '0x%x\n' "$1"; }
center() { eval "$(xdotool getwindowgeometry --shell "$1")"; echo "$((X + WIDTH/2)) $((Y + HEIGHT/2))"; }

# kill only real pids: "kill 0" would signal the whole process group.
cleanup() {
    for p in $WM $XVFB; do [ "$p" -gt 0 ] 2>/dev/null && kill "$p" 2>/dev/null; done
    rm -rf "$H"
}
trap 'cleanup' EXIT INT TERM
WM=0; XVFB=0

Xvfb $D -screen 0 1280x800x24 & XVFB=$!
sleep 1
HOME=$H "${WM_BIN:-$TDIR/../daniwm}" & WM=$!
sleep 1

xdotool key super+Return; sleep 1.5
xdotool key super+Return; sleep 1.5
mapfile -t W < <(xdotool search --onlyvisible --class xterm)
A=${W[0]:-}; B=${W[1]:-}
[ -n "$A" ] && [ -n "$B" ] || { echo "FAIL: need two xterms"; exit 1; }

xdotool mousemove $(center "$B"); sleep 0.5
xdotool mousemove $(center "$A"); sleep 0.5
assert "A focused by hover" "$(active)" = "$(norm "$A")"

# hold button 1 in A, drag into B, release
xdotool mousedown 1; sleep 0.2
xdotool mousemove $(center "$B"); sleep 0.3
xdotool mouseup 1; sleep 0.5
assert "drag into B moves sel to B" "$(active)" = "$(norm "$B")"
assert "drag into B moves X input focus to B" "$(xfocus)" = "$(norm "$B")"

[ $fail -eq 0 ] && echo "RESULT: PASS" || echo "RESULT: FAIL"
exit $fail
