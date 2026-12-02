#!/bin/sh
# Install the macOS-style LightDM greeter skin. Run with sudo.
set -e
cd "$(dirname "$0")"
[ "$(id -u)" = 0 ] || { echo "Run with sudo"; exit 1; }

CONF=/etc/lightdm/lightdm-gtk-greeter.conf
BAK="$CONF.$(date +%Y%m%d-%H%M%S).bak"
cp "$CONF" "$BAK"
echo "Backup: $BAK"

rm -rf /usr/share/themes/daniwm-macos
cp -r daniwm-macos /usr/share/themes/daniwm-macos
install -m 644 daniwm-login.png /usr/share/backgrounds/daniwm-login.png
install -m 644 lightdm-gtk-greeter.conf "$CONF"
chmod -R a+rX /usr/share/themes/daniwm-macos
echo "Done. Rollback: sudo cp $BAK $CONF"
