#!/bin/sh
# ./test.sh              build the tests and run them all
# ./test.sh search tab   only the tests whose names contain "search" or "tab"
# ./test.sh --list       list the tests
# See tests/test.c. Nothing here touches your own session, settings or
# running reader: each test has its own folders under build/test/out.
set -e
cd "$(dirname "$0")"
mkdir -p build

WARN="-Wall -Wextra -Wno-unused-parameter -Wno-unused-function -Wno-format-truncation"
LIBS="$(pkg-config --cflags --libs sdl3) ${MUPDF_LIBS:--lmupdf} -lm $LDFLAGS"
cc -std=c23 -g -O1 $WARN $CFLAGS tests/test.c -o build/kakapo-test $LIBS
exec ./build/kakapo-test "$@"
