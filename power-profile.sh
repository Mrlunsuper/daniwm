#!/usr/bin/env bash
# Cycle the power profile: power-saver -> balanced -> performance.
# Talks to tuned-ppd over D-Bus, so no sudo is needed. Bound to
# mod+ctrl+p in the daniwm config.
#   power-profile.sh            switch to the next profile
#   power-profile.sh <profile>  switch to that profile
set -u
dest=org.freedesktop.UPower.PowerProfiles
path=/org/freedesktop/UPower/PowerProfiles

current="$(busctl get-property "$dest" "$path" "$dest" ActiveProfile 2>/dev/null | cut -d'"' -f2)"
if [ -z "$current" ]; then
    notify-send -u critical "Power profile" "tuned-ppd is not running"
    exit 1
fi

if [ $# -gt 0 ]; then
    next="$1"
else
    case "$current" in
        power-saver) next=balanced ;;
        balanced) next=performance ;;
        *) next=power-saver ;;
    esac
fi

if ! err="$(busctl set-property "$dest" "$path" "$dest" ActiveProfile s "$next" 2>&1)"; then
    notify-send -u critical "Power profile" "Could not switch to $next: $err"
    exit 1
fi

case "$next" in
    power-saver) icon=battery-low ;;
    performance) icon=power-profile-performance ;;
    *) icon=battery-good ;;
esac
# The fixed id makes each notification replace the previous one.
notify-send -r 9917 -i "$icon" "Power profile" "$next"
