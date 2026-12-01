#!/bin/sh
# ./build.sh         optimized build: build/kakapo-reader (what install.sh installs)
# ./build.sh debug   unoptimized, for stepping through in a debugger:
#                    build/kakapo-reader-debug (the installed reader is untouched)
# ./build.sh commit  just write build/commit (and print it); see below
set -e
cd "$(dirname "$0")"
mkdir -p build

# The commit being built, for the About box: "<hash>[-dirty] (<date>)".
# From git when this is a checkout, and saved in build/commit, which the
# Flatpak's manifest copies into its build (that has no .git; the flatpak
# scripts run "./build.sh commit" first so it's current). "unknown" if
# neither is there.
if hash="$(git describe --always --dirty --abbrev=12 --exclude='*' 2>/dev/null)"; then
    echo "$hash ($(git log -1 --format=%cs))" > build/commit
fi
COMMIT="$(cat build/commit 2>/dev/null || echo unknown)"
if [ "$1" = "commit" ]; then
    echo "$COMMIT"
    exit 0
fi

WARN="-Wall -Wextra -Wno-unused-parameter"
# MUPDF_LIBS: the Flatpak links mupdf statically ("-lmupdf -lmupdf-third").
# CFLAGS/LDFLAGS from the environment are passed on (the Flatpak sets them).
LIBS="$(pkg-config --cflags --libs sdl3) ${MUPDF_LIBS:--lmupdf} -lm $LDFLAGS"

if [ "$1" = "debug" ]; then
    cc -std=c23 -g -O0 $WARN "-DKAKAPO_COMMIT=\"$COMMIT\"" $CFLAGS src/main.c -o build/kakapo-reader-debug $LIBS
else
    # -g too: optimized, but crashes still have readable stack traces.
    cc -std=c23 -g -O2 $WARN "-DKAKAPO_COMMIT=\"$COMMIT\"" $CFLAGS src/main.c -o build/kakapo-reader $LIBS
fi
