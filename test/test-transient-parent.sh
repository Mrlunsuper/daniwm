#!/bin/sh
set -eu
. "$(dirname "$0")/find_display.sh"   # stubs on PATH
exec python3 "$(dirname "$0")/test-transient-parent.py"
