#!/bin/sh
# run-all.sh - run every daniwm headless suite under Xvfb, aggregate results.
# Usage: ./test/run-all.sh  (or: make check)
set -u
TDIR=$(dirname "$0")
. "$TDIR/find_display.sh"   # stubs on PATH for every suite
fail=0
for t in verify test-config test-kill test-mouse test-workspaces test-strut test-randr test-tray test-restart test-tasklist test-comp test-comp-present test-nested-float test-overlap-focus test-click-delivery test-click-raise-float test-focus-steal test-drag-focus test-ghost-unmap test-wm-state test-focus-model test-noinput test-takefocus test-remap-steal test-xerr test-direct-state test-urgency test-ws-storm test-kill-stamp test-clamp-float test-reload-hidden test-supported test-focus-time test-click-focus test-restart-withdrawn test-fs-offws test-vol-hang test-gap-cap test-rename-stuck test-tiled-restack test-scratch-focus test-transient-parent test-run; do
    echo "=== $t ==="
    out=$(mktemp)
    "$TDIR/$t.sh" >"$out" 2>&1
    rc=$?
    grep -E "PASS|FAIL|ok:|RESULT" "$out" | grep -vE "xkbcomp" || true
    rm -f "$out"
    if [ $rc -ne 0 ]; then echo "FAIL (suite): $t"; fail=1; else echo "ok: $t"; fi
done
if [ $fail -ne 0 ]; then echo "RESULT: FAIL"; else echo "RESULT: ALL PASS"; fi
exit $fail
