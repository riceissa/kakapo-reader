# Kakapo Reader

A PDF/EPUB reader in C23, using mupdf (`libmupdf-dev`) to decode and render
documents and SDL3 (`libsdl3-dev`) for the window and input. Both come from
the Ubuntu repos.

## Build and run

```sh
./build.sh                                 # optimized (-O2 -g): build/kakapo-reader
./build.sh debug                           # unoptimized (-O0 -g): build/kakapo-reader-debug
./build/kakapo-reader                      # restores the last session (tabs + positions)
./build/kakapo-reader how-to-wake-up.epub  # same, plus this file in a new tab
```

`./install.sh` installs for the current user (symlink in `~/.local/bin`,
a `.desktop` file, default app for PDF/EPUB); `./install.sh uninstall`
undoes it. `APP_ID` in `src/main.c` (`io.github.riceissa.kakapo-reader`) must match
the `.desktop` file name and the Flatpak app ID in `flatpak/`.

`./flatpak/install.sh` builds the Flatpak (manifest in `flatpak/`; mupdf
is built from source, linked statically) and installs it for the user;
`./flatpak/install.sh uninstall` removes it. Run it with
`flatpak run io.github.riceissa.kakapo-reader`. It and `./install.sh`
share the `.desktop` name, so have only one installed. The sandbox has no
file access: files come from the file chooser portal (kept across reboots)
or the file manager (`--file-forwarding`: a new `/run/user/<uid>/doc/<id>`
path after each logout, which is why history.c also matches the portal's
host path).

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

## Design decisions

- EPUBs (and other reflowable formats) are laid out once at a fixed page
  size (`REFLOW_PAGE_W`/`REFLOW_PAGE_H`) and then treated exactly like a
  PDF, as SumatraPDF does. Don't reflow on window resize or tie font size
  to zoom: the point is that every format behaves the same.

## Style: "handmade"

In the spirit of Casey Muratori / Jonathan Blow / Tsoding:

- Plain C, one translation unit (`src/main.c`; extra files get `#include`d,
  not compiled separately). No build system beyond `build.sh` calling `cc`.
- Few dependencies: mupdf, SDL3, libc. Don't add libraries without asking.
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

Changes need checking without a visible window. Write a throwaway harness
in the scratchpad (not the repo) that `#include`s `src/main.c` with
`#define main reader_main` and drives it with:

- `SDL_VIDEO_DRIVER=offscreen`
- `SDL_CreateSoftwareRenderer` on an `SDL_Surface`
- `fz_save_pixmap_as_png` to save screenshots you can inspect.

To test the real event loop (tabs, dialogs, session), run `reader_main`
on the main thread and push `SDL_EVENT_KEY_DOWN`/`SDL_EVENT_TEXT_INPUT`
events with `SDL_PushEvent` from a second thread. Key events need a
`scancode`: shortcuts are read from it (`event_key`). Always set
`XDG_STATE_HOME` and `XDG_CONFIG_HOME` to scratch folders so tests never
overwrite the user's real session and settings files, and `XDG_RUNTIME_DIR` to a short scratch folder (e.g.
`build/test-run`; a socket path must fit in 108 bytes) so a test reader
never hands its files to the user's running reader (single instance, see
single_instance.c).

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
