The audit is done and the report is at `SECURITY-AUDIT.md` in the repo root, uncommitted; nothing else in the repo was touched.

I found no way for a document to run commands through Kakapo's own code. The one place Kakapo launches a program is link handling, and it holds up: only `http`, `https` and `mailto` reach `xdg-open`, while `file:` links and PDF `/Launch` actions are refused. The real risk is a bug inside MuPDF, so the top findings are about how much of MuPDF a file can reach and what a compromised reader could then touch.

The four findings that matter most:

1. **Any file reaches every MuPDF parser (high exposure).** MuPDF picks the parser by content, not extension. Files named `.pdf` containing HTML, SVG or a PNG all opened in the reader as those formats, and a zip reached the Office handler. A "PDF" can therefore hit any of 14 parsers, most of them far less scrutinised than the PDF one.
2. **Use-after-free on document close (medium, confirmed).** `reader_close` in `src/main.c` frees the MuPDF context and then drops the page links with it. It triggers whenever the mouse has passed over a page with links and the document is then replaced or closed. It works today only because nothing reuses the freed memory in between.
3. **The Flatpak keeps read-write access to every document you've opened (medium).** The sandbox is otherwise tight (no network, no filesystem), but `flatpak documents` shows all 7 of the reader's grants on this machine as `read write`, and they persist. A compromised reader could rewrite any of those files.
4. **The Flatpak's MuPDF is built with everything on (medium hardening).** PDF JavaScript cannot run today, because the reader never calls `pdf_enable_js`. But MuJS is still compiled in, along with DOCX export and Office parsing. The report lists the build switches that remove them (`mujs=no`, `extract=no`, and `FZ_ENABLE_*` flags).

The remaining six are low or informational:

- **`fz_try` hygiene:** one missing `fz_var`, a half-built table of contents after a throw, and uncaught throws that exit the reader.
- **Links:** a click opens the URL with no confirmation, and `mailto:` parameters pass through untouched.
- **Denial of service:** no render abort or memory cap, and a crash loop if a bad document is in the saved session.
- **File names:** a newline in a file name injects lines into the session and history files.
- **Build flags:** the Flatpak binary is properly hardened; the native build is only hardened because of Ubuntu's compiler defaults.
- **Single-instance socket:** it falls back to a predictable `/tmp` path when `XDG_RUNTIME_DIR` is unset (local attacker only).

Limits of the audit:

- **No fuzzing.** I used hand-made hostile files only.
- **No MuPDF CVE check**, as agreed.
- **The sanitizer run is blind inside MuPDF.** The system `libmupdf.so` isn't instrumented, so the use-after-free only surfaced once I made ASan overwrite freed memory. The existing tests will not catch this class of bug; the report suggests a sanitizer mode for `test.sh`.
- **Three items are from code reading, not reproduced:** the missing `fz_var`, the table-of-contents loop, and a possible null dereference when releasing a pan after Ctrl+T.

The suite under ASan passed 83 of 84. The one failure is a bug in the test harness (`context_menu_at` in `tests/test.c`), not the reader.

The reproducer for the use-after-free is inline in the report. The other hostile test files were generated in the session scratchpad and are not kept, but the report describes each one.
