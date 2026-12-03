#!/usr/bin/env bash

WALLPAPER_FILE="$HOME/.config/daniwm/wallpaper.txt"
DEFAULT_WALLPAPER="$HOME/fedora-config/wallpapers/clay-banks-u27Rrbs9Dwc-unsplash.jpg"

if [ ! -f "$WALLPAPER_FILE" ]; then
    # no saved wallpaper and no default image: nothing to set
    [ -f "$DEFAULT_WALLPAPER" ] || [ $# -gt 0 ] || exit 0
    mkdir -p "$(dirname "$WALLPAPER_FILE")"
    echo "$DEFAULT_WALLPAPER" > "$WALLPAPER_FILE"
fi

if [ "$1" = "--random" ]; then
    # random image from the folder of the current wallpaper, not the current one
    CUR=$(cat "$WALLPAPER_FILE")
    WALLPAPER=$(find "$(dirname "$CUR")" -maxdepth 1 -type f \( -iname '*.jpg' -o -iname '*.jpeg' -o -iname '*.png' \) \
        | grep -vxF -- "$CUR" | shuf -n 1)
    [ -z "$WALLPAPER" ] && exit 1
    echo "$WALLPAPER" > "$WALLPAPER_FILE"
elif [ $# -eq 0 ]; then
    WALLPAPER=$(cat "$WALLPAPER_FILE")
else
    WALLPAPER="$1"
    echo "$WALLPAPER" > "$WALLPAPER_FILE"
fi

if [ -n "$WAYLAND_DISPLAY" ] && command -v swaybg >/dev/null 2>&1; then
    pkill swaybg
    swaybg -i "$WALLPAPER" &
elif command -v feh >/dev/null 2>&1; then
    feh --bg-scale "$WALLPAPER"
else
    echo "No supported wallpaper setter found. Install swaybg or feh." >&2
    exit 1
fi
