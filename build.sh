#!/bin/sh
# ./build.sh         optimized build: build/kakapo-reader (what install.sh installs)
# ./build.sh debug   unoptimized, for stepping through in a debugger:
#                    build/kakapo-reader-debug (the installed reader is untouched)
set -e
cd "$(dirname "$0")"
mkdir -p build

WARN="-Wall -Wextra -Wno-unused-parameter"
# MUPDF_LIBS: the Flatpak links mupdf statically ("-lmupdf -lmupdf-third").
# CFLAGS/LDFLAGS from the environment are passed on (the Flatpak sets them).
LIBS="$(pkg-config --cflags --libs sdl3) ${MUPDF_LIBS:--lmupdf} -lm $LDFLAGS"

if [ "$1" = "debug" ]; then
    cc -std=c23 -g -O0 $WARN $CFLAGS src/main.c -o build/kakapo-reader-debug $LIBS
else
    # -g too: optimized, but crashes still have readable stack traces.
    cc -std=c23 -g -O2 $WARN $CFLAGS src/main.c -o build/kakapo-reader $LIBS
fi
