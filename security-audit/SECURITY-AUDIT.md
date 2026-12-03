# Kakapo Reader security audit

Audited: commit `6bdf141` (2026-12-01). Auditor: Claude Fable 5.2. Findings only; nothing in the repo was changed.

**Threat model.** You open a hostile PDF/EPUB/other file. The attacker wants code execution, file access, or data sent off the machine. Day-to-day use is the Flatpak; the native build is for development.

**Bottom line.** I found no way for a document to run commands through Kakapo's own code. Link handling, the one place Kakapo launches a program, is allowlisted correctly. The real exposure is MuPDF itself (a large C parser), and the report's most important items are about shrinking how much of MuPDF a file can reach (F1, F4) and what a compromised reader could then touch (F3). There is one confirmed memory-safety bug in Kakapo's code (F2).

## What was done, and what wasn't

- Read all of `src/` (about 9,700 lines), tracing every value that comes from a document, a file name, the session/history files or the single-instance socket.
- Checked every `fz_try` block for the usual MuPDF mistakes: locals changed inside a try without `fz_var`, `return`/`goto` inside a try (none found), MuPDF calls outside any try.
- Ran the full test suite under ASan + UBSan (built in a scratch folder). 83 of 84 pass. The one failure is a bug in the test harness, not the reader (see Notes).
- Wrote hostile files by hand and ran the reader on them offscreen: absurd page counts and page sizes, other formats renamed `.pdf`, links with `file:`, `/Launch`, very long and odd URLs.
- Inspected the built binaries (`build/flatpak-app/files/bin/kakapo-reader`, `build/kakapo-reader`) for hardening, and the installed Flatpak's permissions.
- Read the relevant parts of the MuPDF 1.28.7 source the Flatpak builds, to confirm how its build switches and error handling behave.

Not done:

- No fuzzing, only hand-made files.
- No CVE triage of MuPDF 1.28.7 (Flatpak) or Ubuntu's 1.27.0 (native), as agreed: MuPDF was treated as a black box.
- ASan cannot see inside the system `libmupdf.so` (it isn't instrumented), so misuse of MuPDF objects only shows up when it crashes. F2 needed a trick to surface for that reason (see F2).
- Local-attacker scope got a light pass only (F10).

## Summary

| # | Severity | Finding | Status | Fixed? |
|---|----------|---------|--------|--------|
| F1 | High (exposure) | Any file, whatever its extension, reaches every MuPDF parser | Confirmed | Yes (`b264b5b`): only PDF, XPS, CBZ, FB2, MOBI, EPUB and Markdown are registered; the extension check is not done (an attacker names the file too) |
| F2 | Medium | Use-after-free when a document is closed after its links were loaded | Confirmed | Yes (`0c398ee`) |
| F3 | Medium (containment) | The Flatpak keeps read-write access to every document ever opened | Confirmed | Won't fix: the portal doesn't allow it (see F3) |
| F4 | Medium (hardening) | The Flatpak's MuPDF is built with everything on, including MuJS | Confirmed | Yes (`f785117`): MuJS, extract, Office, text and OCR/ODT output left out; the optional runtime items are not done |
| F5 | Low | `fz_try` hygiene: one missing `fz_var`, partial state after a throw, uncaught throws | By code reading | Partly: a and b fixed (`26754d6`); c open |
| F6 | Low | External links: opened without asking, `mailto:` parameters, inherited file descriptors | Partly confirmed | No |
| F7 | Low | Denial of service: no render abort, no memory cap, crash loop through session restore | By code reading | No |
| F8 | Low | File names with a newline inject lines into the session and history files | Confirmed | Yes (`17913d7`) |
| F9 | Info | Build flags: native build relies on distro defaults; Flatpak binary lacks the CET marker | Confirmed | No |
| F10 | Info (local) | Single-instance socket falls back to a predictable path in `/tmp` | By code reading | No |
| N1 | Not security | Test harness: `context_menu_at` returns a `Menu` pointing into a dead stack frame (see Notes) | Confirmed | No |
| N2 | Not security | Crash releasing a pan after switching tabs, e.g. Ctrl+T (see Notes) | Confirmed | Yes (`740451d`) |

---

## F1. Any file reaches every MuPDF parser (High, exposure)

`reader_open` registers all of MuPDF's document handlers and lets MuPDF pick one (`src/main.c:362-363`):

```c
fz_register_document_handlers(ctx);
r->doc = fz_open_document(ctx, path);
```

MuPDF picks by content, not only by extension. Confirmed with the system MuPDF 1.27 and in the reader itself:

| File (all named `*.pdf`) | Opened as |
|---|---|
| HTML text | `HTML5` (reflowed) |
| SVG text | `SVG` |
| a PNG | `Image` |
| a zip with `[Content_Types].xml` | reached the Office (docx/xlsx/pptx) handler |

So a "PDF from the internet" can be parsed by any of 14 handlers: PDF, XPS, SVG, CBZ, image, FB2, HTML, XHTML, Markdown, MOBI, text, Office, EPUB, gzip. It also reaches every standalone image decoder. The less-used handlers get far less scrutiny than the PDF one.

**Direction.**
- Register only the handlers you want (`fz_register_document_handler(ctx, &pdf_document_handler)` and so on, declared `extern` as MuPDF's `source/fitz/document-all.c` does). This covers the native build too, which uses Ubuntu's everything-on library.
- Do the same for `ui.ctx` (`src/ui.c:24`), which decides what the open dialog lists. Note the Fairytale skin draws its pictures through the SVG handler on `ui.ctx` (`src/fairytale.c:29`), so SVG must stay registered there, but need not be on document contexts.
- Consider refusing a file whose detected format doesn't match its extension.
- `src/file_picker.c:56` offers `svg;xhtml;html;htm` in the picker; drop whatever you decide not to support.

## F2. Use-after-free on document close (Medium, confirmed)

`reader_close` (`src/main.c:1008-1024`) frees the MuPDF context and then uses it:

```c
fz_drop_document(r->ctx, r->doc);
fz_drop_context(r->ctx);              // ctx is freed here
...
if (r->ctx && r->links) {
    for (int i = 0; i < r->page_count; i++) fz_drop_link(r->ctx, r->links[i]);   // uses freed ctx
}
```

`fz_drop_link` reads lock and allocator function pointers out of the freed context, and the links themselves belong to the document that was just dropped. It triggers whenever a page's links were loaded (the mouse passed over a page that has links) and the document is then closed through `reader_close`: Ctrl+O / Ctrl+P / Back into another file, a failed open, or a closed tab falling off the 20-entry reopen stack.

It passes today by luck: nothing reuses the freed block in between, so the stale pointers still work. That depends on the allocator, not on the code.

**Reproduce.** Add this to a scratch copy of `tests/test.c`, build with `-fsanitize=address`, and run with `ASAN_OPTIONS=detect_leaks=0:max_free_fill_size=4194304:free_fill_byte=65` (ASan then overwrites freed memory, so the stale read crashes even inside uninstrumented MuPDF):

```c
TEST(audit_close_with_links_loaded) {
    launch(doc("sample.pdf"));
    SDL_FPoint link = text_point(0, "go to page seven");
    mouse_move(link.x, link.y);            // loads page 0's links
    ctrl(SDL_SCANCODE_O);
    type("book.epub");
    key(SDL_SCANCODE_RETURN, 0);           // reader_replace -> reader_close(old)
    CHECK_STR(tab_name(0), "book.epub");
}
```

Result: `SEGV ... in fz_drop_link` ← `reader_close main.c:1018` ← `reader_replace main.c:1044`, with `rdi = 0x4141414141414141`.

**Direction.** Drop links (and stext pages) before the document, and the document before the context. For a regression test that fails without the fix, the tests need freed memory poisoned: either the ASan options above, or a test-only `fz_alloc_context` that scribbles on free.

Exploitability is low (the attacker doesn't control what lands in the freed block before it's read), but it is undefined behaviour on a path every user hits.

## F3. The Flatpak keeps read-write access to every opened document (Medium, containment)

The sandbox has no file access, which is good. But each file opened through the portal is granted to the app **read-write** and the grant persists. On this machine `flatpak documents` shows 7 documents granted to the reader, all `read write`.

So if a hostile file does take over the reader inside the sandbox, it can rewrite every document you have opened before (corrupt them, or plant an exploit in a PDF you later send to someone). A reader never needs write access.

**Direction.** Have the reader give up `write` on each document after opening it (the Documents portal's `RevokePermissions`, which an app may call for itself; `theme.c` already talks to D-Bus through `dlopen`). I haven't tested that call, so verify it with `flatpak documents` afterwards. Pruning old grants would also help.

**Follow-up (2026-12-01): not possible from inside the app.** Tried against the installed Flatpak (xdg-desktop-portal 1.21.1, Flatpak 1.16.6): calling `RevokePermissions` from inside the sandbox on the reader's own app ID fails with `NotAllowed: Not enough permissions` for `write`, `grant-permissions` or both. The sandbox could still write to the file afterwards. This is deliberate in the portal: `portal_revoke_permissions` (`document-portal/document-portal.c`) refuses whenever the target app ID is the caller's (`strcmp (app_id, target_app_id) == 0`), even if the caller holds `grant-permissions`. The other routes are closed too:

- The file chooser's `OpenFile` takes no option from the app for a read-only grant. Only the dialog backend's reply can clear `writable`.
- `flatpak run --file-forwarding` always grants `read` and `write` (`forward_file` in `common/flatpak-run.c`). `@@u` changes only the path format.
- Deleting old grants needs the `delete` permission, which the reader doesn't have. It would also stop history from reopening files after a reboot.

The grants from the file chooser also carry `grant-permissions`, so a compromised reader could pass these files on to other Flatpak apps as well.

What remains is host-side: a user can list grants with `flatpak documents` and drop one with `flatpak document-unexport --doc-id <id>`. A lasting fix would need the portal to let an app drop its own permissions, or let `OpenFile` ask for read-only.

The rest of the sandbox is tight: no network, no filesystem, no session-bus names beyond the portals. Remaining grants are `--device=dri` (GPU drivers are kernel attack surface; needed for accelerated rendering), `--share=ipc` and `--socket=fallback-x11` (only matter on an X11 session, where X11 offers no isolation between apps).

## F4. The Flatpak's MuPDF is built with everything on (Medium, hardening)

The manifest builds MuPDF with defaults (`flatpak/io.github.riceissa.kakapo-reader.yml:30`):

```
make ... build=release HAVE_X11=no HAVE_GLUT=no prefix=/app install-libs
```

**JavaScript: not reachable today.** MuPDF only runs PDF JavaScript after `pdf_enable_js()`, and the reader never calls it (no JS, form or annotation-event API is used anywhere in `src/`). But the MuJS interpreter is compiled and linked in, so that guarantee rests on nobody adding one call later.

Also compiled in and unneeded by a reader: `extract` (DOCX output; it is why the Flatpak binary imports `system()`), the Office, text and gzip handlers, and the OCR/ODT/DOCX output code.

**Direction.** MuPDF 1.28.7's `Makerules` supports:

- `mujs=no` (sets `-DFZ_ENABLE_JS=0` and skips MuJS)
- `extract=no`
- `XCFLAGS="-DFZ_ENABLE_OFFICE=0 -DFZ_ENABLE_TXT=0 -DFZ_ENABLE_OCR_OUTPUT=0 -DFZ_ENABLE_ODT_OUTPUT=0 ..."` for the rest (the `FZ_ENABLE_*` list is in `include/mupdf/fitz/config.h`)

Keep `svg` while the Fairytale skin uses it. Per CLAUDE.md, removing MuJS/extract means updating `NOTICE` and the manifest's licence list. Run `./test.sh --flatpak` after.

Optional, at runtime:
- `fz_disable_icc(ctx)` takes lcms2's ICC-profile parser out of reach, at some cost in colour accuracy.
- A custom `fz_alloc_context` with a ceiling bounds decompression bombs (see F7).

Already right: no system-font loader installed, no accelerator cache files, and the tarball is pinned by sha256.

## F5. `fz_try` hygiene (Low)

**a. Missing `fz_var` in `copy_page_joined`** (`src/copy_text.c:279-330`). `pl` is changed inside the try (`collect_lines` reallocs `pl.items`) and read in `fz_always` (`fz_free(ctx, pl.items)`), without `fz_var(pl)`. After a throw its value is indeterminate. If the compiler kept an old `pl.items` in a register, the always block frees a pointer `realloc` already freed: a double free. It needs a throw during Ctrl+C on a page of more than 256 lines, so it is hard to hit on purpose. Every other try block I checked has its `fz_var`s.

**b. Half-built outline after a throw** (`src/sidebar.c:52-114`). If anything throws inside `outline_append`, `outline_count` already counts entries whose `.end` is still 0. `outline_update_visible` then does `i = r->outline[i].end` on a collapsed entry, goes back to 0, and loops forever, writing past `outline_visible` until it hits the end of the arena's committed memory and crashes. With MuPDF 1.28.7 I could not find a document that throws there (the loader resolves the same links first, so a bad link fails before `outline_append` runs), so this is latent. Direction: reset `outline_count` to 0 in the catch.

**c. MuPDF calls outside any try.** An uncaught `fz_throw` makes MuPDF print "aborting process from uncaught error!" and call `exit(1)`; the session isn't saved. `ui_text_width`, `ui_ellipsize` and `ui_draw_text` are called outside a try with document strings (link URLs, page labels) from `status_label_draw` (`src/links.c:228-229`), `status_label_width`, `toolbar_layout`, `menu_rect` and the top of `toolbar_render`. In practice these only throw on out-of-memory.

## F6. External links (Low)

The core is right, and confirmed by test: only `http://`, `https://` and `mailto:` reach `xdg-open` (`src/links.c:82-102`). `file:` links, `/Launch` actions (MuPDF turns `/Launch /F (/bin/sh)` into `file:///bin/sh`) and other schemes are refused. The URL is passed as a single `execlp` argument, so there is no shell and no option injection.

Smaller points:

- **No confirmation.** One click opens the URL. A document can cover a whole page with a link, so any click on that page (including one meant to start panning) opens the attacker's page in your browser. The URL does show on hover.
- **`mailto:` parameters** pass through untouched. Some mail clients have honoured `mailto:?attach=/path/to/file`, which pre-attaches a local file to a draft. Consider refusing `mailto:` URLs with an `attach` parameter, or stripping everything after `?`.
- **Inherited file descriptors** (confirmed, native build). `xdg-open` inherits a read-only descriptor for every open document, because MuPDF opens files without close-on-exec, and whatever it launches may inherit them too. In the Flatpak `xdg-open` is just the portal client, so this doesn't matter there. Direction: close descriptors above 2 in the child before `execlp` (`close_range`).

## F7. Denial of service (Low)

A hostile file can't do worse than hang or kill the reader here, but:

- **No abort.** Rendering, text extraction and search run on the main thread with no `fz_cookie`. A page built to take minutes freezes every tab.
- **No memory ceiling.** Contexts use the default allocator; a decompression bomb is limited only by the machine. Page textures can be up to the GPU's maximum size, eight cached per pane.
- **Crash loop through the session.** The session reopens every document at its last position. If one crashes or hangs MuPDF there, the reader does so on every start until `~/.local/state/kakapo-reader/session` (or the Flatpak's copy) is deleted by hand. Direction: mark "restoring" before the restore and clear it after; if the mark is still there on the next start, skip the restore or ask.
- **Quadratic loops over document text** in `copy_text.c` (`line_size`, `typical_left`): a line of 100,000 characters makes Ctrl+C take very long.

MuPDF itself rejected the cheap tricks I tried: a lying `/Count`, a page tree reusing one node for 10^8 pages ("Invalid number of pages"), and NaN or 1e30 page sizes (clamped).

## F8. Newlines in file names (Low)

The session and history files are one record per line with the path written raw (`src/session.c:117`, `src/history.c:161`). A file name containing a newline (possible from an archive; browsers strip them) injects lines of its own, for example a `tab ...` line that makes the next start open another local file. The effect is limited to opening a file in the reader, so the impact is small. The same applies to the single-instance protocol (`open <path>\n`). Direction: refuse or escape paths containing `\n`.

## F9. Build flags (Info)

**Flatpak binary: good.** It inherits the Freedesktop SDK's flags (`-D_FORTIFY_SOURCE=3 -fstack-protector-strong -fstack-clash-protection -fcf-protection`), and MuPDF's Makefile picks them up too (about 2,470 stack-protector checks in the binary). It is PIE, full RELRO (`BIND_NOW`), non-executable stack.

- It lacks the IBT/SHSTK (CET) marker the native build has, most likely because some of MuPDF's embedded-resource objects don't carry it. Low value today; `-Wl,-z,cet-report=warning` would show which objects.

**Native build: fine on Ubuntu, by accident.** `build.sh` passes no hardening flags; PIE, stack protector, FORTIFY, RELRO and CET all come from Ubuntu's compiler defaults. On another distro they may be missing. Direction: state them in `build.sh` (`-D_FORTIFY_SOURCE=3 -fstack-protector-strong -fstack-clash-protection -fcf-protection -fPIE -pie -Wl,-z,relro,-z,now`); `-ftrivial-auto-var-init=zero` is a cheap extra.

**The native build has no sandbox at all.** A MuPDF exploit there runs with your full account. For untrusted files use the Flatpak; if the native build should ever be trusted with them, Landlock (no write, read only the opened files) plus a seccomp filter is the direction.

**Testing gap.** The tests can't detect memory errors inside MuPDF (see F2). A sanitizer mode for `test.sh`, ideally against a MuPDF built with `build=sanitize` in the `--flatpak` path, would catch this class.

## F10. Single-instance socket (Info, local attacker)

Normally the socket is in `$XDG_RUNTIME_DIR` (mode 0700), which is fine. Without that variable, or if the path is too long, it falls back to `/tmp/io.github.riceissa.kakapo-reader-<uid>.sock` (`src/single_instance.c:41`). Another local user can create that path first; your launches would then hand them the paths you open and never show a window. Also, the listener reads one client at a time with no timeout, so a client that connects and stays silent blocks later launches. Neither is reachable from a document.

---

## Checked and found sound

- Every fixed-size buffer fed by document data (outline titles, link URLs, metadata, page labels, font names, selected text, file names) is written with bounded `snprintf` or length-checked copies. I found no overflow.
- Array indices derived from documents are checked or clamped: link and outline target pages, session and history page numbers, search hits, palette and open-dialog selections.
- Arena sizes: `page_count * sizeof` can't overflow (64-bit), and MuPDF bounds the page count by the number of objects in the file.
- No `return` or `goto` inside any `fz_try`. The `break`s in `copy_page_joined` are at try level, which MuPDF allows.
- Session, history and settings parsers clamp what they read and bound recursion (split depth 32, 64 tabs).
- Text input paths (search box, page boxes, open dialog, palette, paste) are length-checked.
- `dlopen` calls use fixed sonames; nothing loads a path taken from a document or the environment.
- HTML/EPUB content can't pull in files outside its own folder (MuPDF refused `../` and absolute image paths in my test), and MuPDF does no network access.

## Notes (not security)

- **Test harness bug** (the one ASan failure): `context_menu_at` in `tests/test.c:764-772` returns a `Menu` by value whose row label points at `search_label` inside the dead stack frame; `menu_rect` then reads it. The reader itself keeps one long-lived `Menu`, so only the test is affected.
- **Possible null dereference, not verified:** `panning` isn't cleared in the "switched tabs" block (`src/main.c:2942-2960`). Holding the left button on a margin, pressing Ctrl+T, then releasing looks like it calls `reader_hit_test` on the blank tab's reader, whose `page_bounds` is null.
