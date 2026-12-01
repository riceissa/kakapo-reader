#!/bin/sh
# Build build/kakapo-reader.flatpak: one file to hand to people, who install
# it by double-clicking it (GNOME Software, KDE Discover) or with
#   flatpak install --user kakapo-reader.flatpak
# The bundle records Flathub as where its runtime (Freedesktop 25.08) comes
# from, so installing it also offers to fetch the runtime if it's missing.
# A bundle doesn't update itself: send a new one for each new version (and
# add a <release> to the metainfo file first).
#
# Built for this machine's architecture (x86_64 here). Needs flatpak-builder.
# Doesn't touch the installed reader; build state stays in build/flatpak-*.
set -e
cd "$(dirname "$0")/.."

APP_ID=io.github.riceissa.kakapo-reader   # must match APP_ID in src/main.c

./build.sh commit > /dev/null # the manifest copies build/commit
flatpak remote-add --user --if-not-exists flathub https://dl.flathub.org/repo/flathub.flatpakrepo
flatpak-builder --user --force-clean --install-deps-from=flathub \
    --state-dir=build/flatpak-state --repo=build/flatpak-repo \
    build/flatpak-app "flatpak/$APP_ID.yml"
flatpak build-bundle \
    --runtime-repo=https://dl.flathub.org/repo/flathub.flatpakrepo \
    build/flatpak-repo build/kakapo-reader.flatpak "$APP_ID"
ls -lh build/kakapo-reader.flatpak
