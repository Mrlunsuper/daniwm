#!/bin/sh
# find_display.sh — source this to get a free Xvfb display number in $D
# Usage: . "$(dirname "$0")/find_display.sh"
# Sets:  D  (e.g. ":107") and puts test/stubs first on PATH, so a test WM
#        cannot change the DISPLAY of the real session or the real volume.
find_free_display() {
    for n in $(seq 50 199); do
        [ -f "/tmp/.X${n}-lock" ] && continue
        [ -S "/tmp/.X11-unix/X${n}" ] && continue
        echo ":${n}"
        return 0
    done
    echo ":99"
}
D=$(find_free_display)
PATH=$(cd "$(dirname "$0")" && pwd)/stubs:$PATH
export PATH
