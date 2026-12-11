# Kakapo Reader

A PDF/EPUB reader in C23, using mupdf (`libmupdf-dev`) to decode and render
documents and SDL3 (`libsdl3-dev`) for the window and input. Both come from
the Ubuntu repos.

## Build and run

```sh
./build.sh                                 # optimized (-O2 -g): build/kakapo-reader
./build.sh debug                           # unoptimized (-O0 -g): build/kakapo-reader-debug
./build/kakapo-reader                      # restores the last session (tabs + positions)
./build/kakapo-reader filename.epub        # same, plus this file in a new tab
./test.sh                                  # build and run the tests (see Testing)
```

`./install.sh` installs for the current user (symlink in `~/.local/bin`,
a `.desktop` file, default app for PDF/EPUB); `./install.sh uninstall`
undoes it. `APP_ID` in `src/main.c` (`io.github.riceissa.kakapo-reader`) must match
the `.desktop` file name and the Flatpak app ID in `flatpak/`.

`./flatpak/install.sh` builds the Flatpak (manifest in `flatpak/`; mupdf
is built from source, linked statically) and installs it for the user;
`./flatpak/install.sh uninstall` removes it. Run it with
`flatpak run io.github.riceissa.kakapo-reader`. `./flatpak/bundle.sh`
builds `build/kakapo-reader.flatpak`, a single file to hand out (it
installs by double-click and pulls its runtime from Flathub).

Releases are Flatpak bundles only, made by GitHub Actions
(`.github/workflows/release.yml`): bump `APP_VERSION` and add a
`<release>` to the metainfo file, commit, then push a tag `v<APP_VERSION>`.
It tests and bundles x86_64 and aarch64 with the scripts above and makes
a draft release (with the MuPDF source, for the AGPL) to publish by hand.
The Flatpak and `./install.sh`
share the `.desktop` name, so have only one installed. The sandbox has no
file access: files, and whole folders (the palette's "Open folder…"),
come from the file chooser portal (kept across reboots)
or the file manager (`--file-forwarding`: lent only until logout, then a new
`/run/user/<uid>/doc/<id>` path, which is why history.c also matches the
portal's host path; a session tab left on one comes back missing, and
Ctrl+R opens the file picker in its real folder to choose it again).

The session lives in `$XDG_STATE_HOME/kakapo-reader/session` (default
`~/.local/state/...`). With no session and no file argument, the reader
starts with a blank tab and the Ctrl+O open dialog.

The sample documents are local test files only. Never commit them.

## Workflow

Claude implements and tests a change but doesn't commit it. The user
checks the work first, and Claude commits only once they say so, one
approval per change (an OK to commit one change doesn't cover the next).
Commits of Claude's work have Claude as the author and the user as the
committer: `git commit --author="Claude <model name> <noreply@anthropic.com>"`.

Claude must never edit the file `README.md`; this file is to be edited
only by Issa and potentially other humans.

## Design decisions

- EPUBs (and other reflowable formats) are laid out once at a fixed page
  size (`REFLOW_PAGE_W`/`REFLOW_PAGE_H`) and then treated exactly like a
  PDF, as SumatraPDF does. Don't reflow on window resize or tie font size
  to zoom: the point is that every format behaves the same.
- Act on press, not on release (as John Carmack argues): a click or key
  does its thing on the button-down event, not when the button is let
  go, so the reader feels a frame or more faster. Release events only
  end what a press started (a drag, a selection, a capture). Don't add
  "click = press then release on the same spot" logic for buttons, menu
  entries, tabs and the like. But because act on press can lead to
  accidental actions, we strive to make all actions easy to undo.
  The only real exception to this is clicking on internal links; if
  clicking a link acted on press, then it would not be possible to begin
  selecting linked text starting from the middle of the linked text.

## Style: "handmade"

In the spirit of Casey Muratori / Jonathan Blow / Tsoding:

- Plain C, one translation unit (`src/main.c`; extra files get `#include`d,
  not compiled separately). No build system beyond `build.sh` calling `cc`.
- Few dependencies: mupdf, SDL3, libc. Don't add libraries without asking.
  Licensing: our code is MIT (`LICENSE`); builds are AGPL-3.0-or-later
  because of mupdf (`NOTICE`). A new dependency, or a change to what the
  Flatpak bundles, goes in `NOTICE` and the manifest's license list.
- Only use SDL3 functions available since SDL 3.2.0 (each one's header
  comment says "\since"), so it builds against any SDL3, including the
  Flatpak runtime's (3.2.x in Freedesktop SDK 25.08).
- Plain structs and functions. No object-oriented layering, no abstraction
  without a second user for it. Write straightforward code first and
  restructure once the shape is clear.
- Don't bother freeing memory at exit; the OS reclaims it.

## C23 conventions

From https://abner.page/post/c23-conventions-1/ (part 1 of 3; parts 2 and
3 may add more):

- `bool`/`true`/`false`/`nullptr` are keywords: no `<stdbool.h>`, no `NULL`.
- `constexpr` instead of `#define` for constants.
- Zero-init with `= {}`, never `{0}`. Only `{}` clears a whole union.
  In unions you control, put the largest member first.
- `[[nodiscard]]` on functions whose result must be checked. To
  deliberately ignore one, write `[[maybe_unused]] auto _ = f();` (no
  `UNUSED()` macro, no `#define _`).
- Enums get an explicit underlying type: `enum foo : int { ... }`.

## Testing

```sh
./test.sh              # build build/kakapo-test and run every test (a few seconds)
./test.sh search tab   # only the tests whose names contain "search" or "tab"
./test.sh --list       # list them
./test.sh --flatpak [names...]  # the same inside the Flatpak's SDK
```

`--flatpak` builds and runs the tests against what the Flatpak ships:
the manifest's static MuPDF and the runtime's SDL (3.2.x), compiler and
libc, instead of the system's. It builds the manifest's modules up to
the reader into `build/flatpak-test-app` (sharing `./flatpak/install.sh`'s
cache in `build/flatpak-state`, so MuPDF is only rebuilt when the
manifest changes), then reruns `test.sh` inside it with
`flatpak-builder --run`. Its binary and test folders are in
`build/flatpak-test`. It doesn't use the sandbox, only the libraries.

The tests (`tests/test.c`) run the real reader: `src/main.c` is
`#include`d with its `main` renamed `reader_main`, which runs its real
event loop while a test thread pushes the keys, text, clicks, drags and
wheel turns a user would, then checks the reader's state, the files it
saved and the pixels it drew (see the comment at the top of the file for
how). Each test runs in a process of its own with its own folders under
`build/test/out/<test>`: `XDG_STATE_HOME`, `XDG_CONFIG_HOME`, a short
`XDG_RUNTIME_DIR` in `/tmp`, offscreen video, `READER_THEME=light` and a
fake `xdg-open` that logs links instead of opening them. So tests never
touch the user's session, settings, desktop theme or running reader. A
failed check saves the frame as `fail-<n>.png` next to the test's `log`.

The documents the tests read are made fresh each run by
`tests/make_docs.c` (with mupdf; into `build/test/docs`), never
committed. When a test needs something they don't have (a kind of link,
a page size, some text), add it there.

Every change gets tests: a new feature gets a `TEST(...)` in
`tests/test.c` (and an entry in `TESTS` at the bottom), a bug fix a test
that fails without the fix. Run `./test.sh` before handing work over.

To look around by hand (a screenshot of some state, say), write a
throwaway test in the scratchpad rather than the repo, or temporarily
call `screenshot("name")` in a test. Running `./build/kakapo-reader` by
hand for testing needs the same care the tests take: set
`XDG_STATE_HOME`, `XDG_CONFIG_HOME` and `XDG_RUNTIME_DIR` to scratch
folders, and `SDL_VIDEO_DRIVER=offscreen`.

To test inside the Flatpak: `flatpak run --env=SDL_VIDEO_DRIVER=offscreen
--file-forwarding io.github.riceissa.kakapo-reader @@ file.pdf @@`. Its
state is in `~/.var/app/io.github.riceissa.kakapo-reader/` (delete it
afterwards). Stop it by the PID from `flatpak ps --columns=child-pid,application`
(that's bwrap; `kill -TERM` its child, the reader, so it saves). Never
`pkill` by name: that hits the user's own reader too.

The interface and document themes are each Auto, Light or Dark (saved in
`$XDG_CONFIG_HOME/kakapo-reader/settings`); Auto follows GNOME's
`color-scheme` (via SDL and the Settings portal). Never change that
setting from a test (it changes the user's desktop). Use
`READER_THEME=dark|light` to stand in for it. To test live switching,
change `READER_THEME` and push `SDL_EVENT_SYSTEM_THEME_CHANGED`.
