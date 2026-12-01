#!/bin/sh
# Build the Flatpak and install it for the current user.
#
#   ./flatpak/install.sh            build and install (first time: fetches the
#                                   Freedesktop 25.08 runtime and SDK from Flathub)
#   ./flatpak/install.sh uninstall  remove it again
#
# Needs flatpak-builder. Build state stays in build/ (build/flatpak-*).
# Don't also have ./install.sh's native install: both use the same .desktop
# name, and the native one in ~/.local/share/applications wins.
set -e
cd "$(dirname "$0")/.."

APP_ID=io.github.riceissa.kakapo-reader   # must match APP_ID in src/main.c

if [ "$1" = "uninstall" ]; then
    flatpak uninstall --user -y "$APP_ID"
    exit 0
fi

./build.sh commit > /dev/null # the manifest copies build/commit
flatpak remote-add --user --if-not-exists flathub https://dl.flathub.org/repo/flathub.flatpakrepo
flatpak-builder --user --install --force-clean --install-deps-from=flathub \
    --state-dir=build/flatpak-state build/flatpak-app "flatpak/$APP_ID.yml"
echo "installed: run with  flatpak run $APP_ID [file...]"
