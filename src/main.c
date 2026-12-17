// Document reader: mupdf for decoding/rendering, SDL3 for the window.
//
// Pages are laid out top to bottom in one continuous strip. Zoom is absolute:
// 100% shows pages at their real size on a 96 DPI screen, whatever the window
// size, so resizing the window never rescales the page.
//
// Keys:
//   Up/Down, J/K              scroll a little
//   Mouse wheel               scroll the pane under the mouse (WHEEL_STEP_PX per notch)
//   Shift+wheel               scroll sideways (when zoomed in)
//   Touchpad swipe            scroll, a little slower (TOUCHPAD_STEP_PX per notch's worth)
//   + / Ctrl++                zoom in (= / Ctrl+= too)
//   - / Ctrl+-                zoom out
//   Ctrl+0                    reset zoom to 100%
//   Toolbar - [100%] +        zoom out / in; click the box to type a percentage
//   Left-drag                 select text (can span pages); started off the text
//                             (margins, between lines, around the pages), pan instead
//   Double / triple click     select a word / line (drag to extend by words / lines)
//   Click a link              follow it (web links open in the browser)
//   Ctrl+click a link         open where it goes in a new pane to the right
//   Ctrl+Shift+click a link   the same, in a new pane below
//   Alt+Left / Alt+Right      back / forward through jumps, also to the document this pane
//                             showed before one opened in it (like vim's jumplist; also
//                             the mouse's back/forward buttons and the toolbar arrows)
//   M, toolbar anchor         mark this spot: record it in the back/forward history, so
//                             Alt+Left comes back here after reading on
//   Ctrl+C                    copy selected text, lines joined into paragraphs (see copy_text.c)
//   Ctrl+Shift+C              copy selected text line for line, as on the page
//   Right click               menu: copy or search for the selection, open or copy a link,
//                             back / forward, mark, close this pane or the others; on a
//                             document in a folder's tree, or a match in a list of them,
//                             ways to open it (see menu.c)
//   Left/Right, H/L           previous/next page (snaps to the top of it); when the
//                             pages are wider than the pane, scroll sideways instead
//   PageDown/PageUp           scroll by a screenful (also Space / Shift+Space)
//   Home/End                  start/end of document
//   Ctrl+O, Ctrl+T            open a file in a new tab (see open_dialog.c; in a Flatpak,
//                             the system file picker, which takes several files at once:
//                             see file_picker.c); in the dialog,
//                             Shift+Enter opens it in this pane instead, Ctrl+Enter in a
//                             new pane to the right, Ctrl+Shift+Enter in one below
//                             (or click a file, with the same modifiers)
//                             (The palette's "Open folder…" opens a whole folder in one
//                             tab, with its tree on the left: see folder.c)
//   Ctrl+P                    quick open: a recently read file, opened the same ways
//                             (see history.c). In a folder's tab, the folder's documents
//                             come first, and open in this pane (Shift+Enter: a new tab);
//                             Ctrl+F or the checkbox leaves the others out
//   Ctrl+Shift+T              reopen the last closed tab or pane, splits and all (again
//                             for the one before; "Close other panes" comes back at once)
//   Ctrl+Enter                split the pane: the same document in a new pane to the right
//   Ctrl+Shift+Enter          split the pane: a new pane below
//   Click a pane              focus it (keys and the toolbar act on the focused pane)
//   Drag a divider            resize the panes on either side
//   Ctrl+W                    close the pane (with its tab's last pane, the tab;
//                             quits on the last tab)
//   Ctrl+Tab                  previous tab in recently-used order (hold Ctrl,
//                             press Tab again to go further back)
//   Ctrl+PageDown/PageUp      next/previous tab in the tab bar
//   Alt+1 ... Alt+8           go to tab 1 ... 8; Alt+9 goes to the last tab (as in Firefox)
//   Click / middle-click tab  switch to / close it (or click its X)
//   Drag a tab                move it along the tab bar
//   Scrollbars                drag the thumb; click the track to jump there (the
//                             horizontal one shows when the pages are wider than the pane,
//                             the sidebar's when its table of contents doesn't fit)
//   Click page box            type a page number in the toolbar, Enter to go
//   Click book page box       (PDFs) the same with the book's own page numbers;
//                             first tell it which book page this is (see toolbar.c)
//   Ctrl+F, /, search box     search (as you type); Enter/Shift+Enter next/previous
//   Ctrl+Shift+F              search every document in the folder (in a folder's tab) or
//                             every open one, whichever tab or pane it's in: the matches
//                             are listed in a new tab (see find.c). There: Up/Down, Enter
//                             or a click goes to one (Ctrl, Ctrl+Shift: in a split),
//                             Left/Right collapses/expands a document's
//   Ctrl+G / Ctrl+Shift+G     next/previous search match (also F3 / Shift+F3, and
//                             N / Shift+N, and the arrow buttons right of the search box)
//   F12, toolbar button       toggle the table of contents sidebar (per pane)
//   I                         switch the document theme between light and dark (the
//                             toolbar menu also has Auto, the interface theme and the skin;
//                             see theme.c)
//   Drag the sidebar's edge   resize it (one width for all panes)
//   Ctrl+D, toolbar menu      document properties: file, metadata, fonts (see properties.c)
//   Ctrl+R, F5                reload the document from its file (in every pane showing it),
//                             keeping the place; or try again to open one that was missing
//                             at startup (its drive not plugged in, say; see Reader.missing)
//   Ctrl+K                    command palette: search everything there is to do now, with
//                             its shortcut (also Ctrl+Shift+P, :, Alt+X; see palette.c)
//   Ctrl+Q                    quit (tabs, panes and positions are saved; see session.c)
//
// Only one reader runs: launching it again (e.g. double-clicking a file)
// opens the files in the running one instead (see single_instance.c).

#define _DEFAULT_SOURCE // realpath, strcasecmp, dirent: POSIX bits hidden by -std=c23
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <SDL3/SDL.h>
#include <mupdf/fitz.h>
#include <mupdf/pdf.h> // page labels
#include <mupdf/ucdn.h> // UCDN_SCRIPT_HAN

// Coding conventions (C23, handmade style) live in CLAUDE.md.

// SDL3 draws with float rectangles; our layout is in whole pixels.
static SDL_FRect frect(SDL_Rect r) {
    return (SDL_FRect){ (float)r.x, (float)r.y, (float)r.w, (float)r.h };
}
static void draw_texture(SDL_Renderer *renderer, SDL_Texture *texture, SDL_Rect dst) {
    SDL_FRect f = frect(dst);
    SDL_RenderTexture(renderer, texture, nullptr, &f);
}
static void fill_rect(SDL_Renderer *renderer, SDL_Rect r) {
    SDL_FRect f = frect(r);
    SDL_RenderFillRect(renderer, &f);
}

// The key a shortcut is on, as if no modifier were held: Ctrl+Shift+C is
// SDLK_C whether or not this SDL version reports Shift+C as 'C'.
static SDL_Keycode event_key(const SDL_Event *e) {
    return SDL_GetKeyFromScancode(e->key.scancode, SDL_KMOD_NONE, true);
}

// Inside a Flatpak sandbox (this file is in every one).
static bool in_flatpak(void) {
    return access("/.flatpak-info", F_OK) == 0;
}

#include "arena.c"
#include "str.c"
#include "theme.c" // early: page rendering recolors for the dark theme

// The app's identity on the desktop. APP_ID must match the .desktop file's
// name (APP_ID.desktop, installed by install.sh or the Flatpak in flatpak/)
// and is the Flatpak app ID (reverse DNS: the repo is
// github.com/riceissa/kakapo-reader). The command stays kakapo-reader.
constexpr char APP_ID[]   = "io.github.riceissa.kakapo-reader";
constexpr char APP_NAME[] = "Kakapo Reader";
// The version, as in the newest <release> of the metainfo file in flatpak/
// (a test checks they agree). Shown in the About box (about.c).
constexpr char APP_VERSION[] = "0.1.2";
// The commit built from, "<hash>[-dirty] (<date>)": build.sh passes it.
#ifndef KAKAPO_COMMIT
#define KAKAPO_COMMIT "unknown"
#endif

// Layout size used for reflowable formats (EPUB etc). PDFs ignore this.
constexpr float REFLOW_PAGE_W = 450.0f;
constexpr float REFLOW_PAGE_H = 600.0f;
constexpr float REFLOW_EM     = 11.0f;

constexpr float PAGE_GAP_PT    = 8.0f;  // space between pages, in document points
constexpr int   SCROLL_STEP_PX = 60;    // one Up/Down press, in screen pixels
constexpr float WHEEL_STEP_PX  = 80.0f;  // one mouse wheel notch, in logical pixels
constexpr float TOUCHPAD_STEP_PX = 36.0f; // a touchpad swipe of one notch's worth, in logical pixels
constexpr float TEXT_SLACK_PX  = 4.0f;   // how near a line's ends counts as on it, in logical pixels
                                         // (scaled up on HiDPI so it feels the same)
constexpr int   PAGE_CACHE_SLOTS = 8;   // rendered pages kept as textures (more while more are in view)
constexpr int   PAGE_CACHE_MAX   = 64;  // at most, however small the pages are (see render.c)
constexpr int   TOOLTIP_DELAY_MS = 500; // how long the mouse rests on something before its tooltip shows
constexpr int   NOTICE_MS = 2500;       // how long a notice (e.g. the new document theme) stays up

// Screen pixels per point at 100% zoom (on a normal-density display):
// a point is 1/72 inch and desktop "logical" pixels are 1/96 inch.
constexpr float PIXELS_PER_POINT = 96.0f / 72.0f;

// Zoom is a factor relative to PIXELS_PER_POINT (1.0 = 100%). The zoom
// keys and buttons step through these levels; the toolbar's zoom box
// takes any whole percentage from ZOOM_MIN to ZOOM_MAX.
constexpr float ZOOM_LEVELS[] = { 0.25f, 0.33f, 0.5f, 0.67f, 0.75f, 0.8f, 0.9f, 1.0f,
                                  1.1f, 1.25f, 1.5f, 1.75f, 2.0f, 2.5f, 3.0f, 4.0f };
constexpr int   ZOOM_LEVEL_COUNT = sizeof(ZOOM_LEVELS) / sizeof(ZOOM_LEVELS[0]);
constexpr float ZOOM_DEFAULT = 1.0f;
constexpr float ZOOM_MIN     = 0.1f;
constexpr float ZOOM_MAX     = 8.0f;

constexpr int MAX_HIGHLIGHT_QUADS = 2048; // per page

// A rendered page, uploaded to the GPU.
typedef struct {
    int page;           // -1 = empty slot
    SDL_Texture *texture; // nullptr (with page set): the page failed to render
    int w, h;
    float    scale;     // what it was rendered for: the reader's scale
    uint32_t gen;       // and render_gen (the page colors)
    uint64_t last_used; // for LRU eviction
} PageTexture;

// Text search results for one document (see search.c). Hits are in page
// order; each is one or more quads (a match can wrap across lines). Each
// array fills an arena of its own, so it grows in place as the scan finds
// more, and a new search resets them.
typedef struct {
    int   page;
    int   first_quad, quad_count; // into Search.quads
    float y;                      // strip y of the hit's top, for "next after here"
} SearchHit;

constexpr int SEARCH_PENDING_HIT = 3;

typedef struct {
    char query[256];
    bool visible;      // highlights shown (Esc in the search box hides them)
    int  scanned;      // pages searched so far; the scan runs a few pages per frame

    Arena      hit_arena;  // holds hits
    SearchHit *hits;
    int        hit_count;
    Arena      quad_arena; // holds quads
    fz_quad   *quads;
    int        quad_count;

    int   current;     // index into hits, or -1
    int   pending;     // waiting for the scan: +1 next, -1 previous, 2 first at/after pending_y,
                       // SEARCH_PENDING_HIT the pending_nth match of pending_page (search_go_to)
    float pending_y;
    int   pending_page, pending_nth;
    bool    go_to;     // scroll to pending_page's go_to_at
    fz_rect go_to_at;
    bool  jump;        // current changed: scroll to it
    bool  landed;      // landed_y is valid
    float landed_y;    // where the last search jump left the view; if we're
                       // still there, the next one isn't recorded in history
} Search;

// One table of contents entry.
typedef struct {
    char *title;
    int   depth;
    int   parent;  // index of the parent entry, or -1
    int   end;     // index just past this entry's subtree
    int   page;    // destination page, or -1 if it has none
    float y;       // destination as strip y
    bool  open;    // children shown
} OutlineItem;

// What a selection snaps to: single click + drag selects characters,
// double click words, triple click lines.
enum select_mode : int {
    SELECT_CHARS = FZ_SELECT_CHARS,
    SELECT_WORDS = FZ_SELECT_WORDS,
    SELECT_LINES = FZ_SELECT_LINES,
};

// A view position remembered for Back/Forward: a spot in a document. The
// path is interned (see intern_path), so entries copy freely and compare
// by pointer.
constexpr int HISTORY_MAX = 64;
typedef struct {
    const char *path;
    float scroll_y, center_x;
} ViewPos;

// One copy of each path for ViewPos, kept until exit (there's one per
// document opened, so it stays small).
static const char *intern_path(const char *path) {
    static char **paths;
    static int count, cap;
    for (int i = 0; i < count; i++) {
        if (strcmp(paths[i], path) == 0) return paths[i];
    }
    if (count == cap) {
        cap = cap ? 2 * cap : 16;
        paths = realloc(paths, cap * sizeof(*paths));
    }
    return paths[count++] = strdup(path);
}

// A position on a page, in that page's coordinate space (points).
typedef struct {
    int      page;
    fz_point p;
} TextPos;

typedef struct {
    fz_context  *ctx;
    fz_document *doc;
    int page_count;
    char path[PATH_MAX];
    char error[512]; // why reader_open failed

    // A document from the last session that can't be opened now (its
    // drive isn't plugged in, say). doc is nullptr, path is the file and
    // error says why; `spot` is where it was left, as the session file
    // has it, kept to write back as is and to go to once it opens: Ctrl+R
    // or F5 tries again, and so does switching to its tab (see
    // reader_reopen in session.c). Ctrl+W closes it like any other.
    bool missing;
    // Missing only because it isn't needed now: from the last session, or
    // one of several files picked at once (see file_picker.c), and nobody
    // has looked at it yet; or its tab or pane is closed (see
    // reader_put_away). It's opened when its tab is switched to or brought
    // back; if that fails, it's missing like any other.
    bool untried;
    struct {
        int   zoom_pct, page;
        float offset, center_x; // y in the page, center x in the strip (points; negative: the middle)
        bool  sidebar_open;
    } spot;

    // Everything below that lives exactly as long as the document (page
    // arrays, page labels, the table of contents) comes from here, and
    // reader_close frees it in one go. (Not the mupdf objects those arrays
    // point to: mupdf has its own allocator, so those are dropped one by one.)
    Arena arena;

    // Layout, in document points (1/72 inch), computed once on open.
    fz_rect *page_bounds; // [page_count]
    float   *page_top;    // [page_count] y of each page's top edge in the strip
    float    doc_w;       // widest page
    float    doc_h;       // total strip height
    float    max_page_h;  // tallest page

    // View.
    float zoom;     // 1.0 = 100% (see ZOOM_LEVELS)
    float scale;    // screen pixels per point
    float pixel_ratio; // real pixels per logical pixel (2.0 on a typical HiDPI screen)
    float scroll_y; // strip y at the top of the window, in points
    float center_x; // strip x at the horizontal center of the window, in points
    int   max_texture_size; // GPU limit; caps how far we can zoom in

    PageTexture cache[PAGE_CACHE_MAX];
    uint64_t frame;
    // Pages are rendered on a thread of the document's own (render.c).
    struct PageRenderer *render; // nullptr until the first page is wanted
    bool     render_failed;      // couldn't start it: pages render on the main thread
    uint32_t render_gen;         // bumped when the page colors change, which outdates every page
    int      pages_missing;      // pages wanted last frame that aren't rendered yet

    // Extracted text per page, built the first time a page is selected
    // from and kept until exit. [page_count], nullptr = not built yet.
    fz_stext_page **stext;

    // Selection, from where the drag started (anchor) to where the mouse
    // is now (head). Points are in each page's own coordinates and stay
    // exactly where the mouse was; snapping to words/lines (double/triple
    // click) is applied when the selection is used, so dragging after a
    // double click extends it word by word.
    bool    selecting;     // left button held
    bool    has_selection;
    enum select_mode sel_mode;
    TextPos sel_anchor;
    TextPos sel_head;

    Search search;

    // Table of contents (see sidebar.c), flattened in document order and
    // loaded the first time the sidebar shows this tab.
    bool         outline_loaded;
    OutlineItem *outline;
    int          outline_count;
    int         *outline_visible; // indices of rows not hidden by a collapsed parent
    int          outline_visible_count;
    float        outline_scroll;  // first visible row (fractional)
    bool         sidebar_open;    // per document: some want a sidebar, some don't

    // Links per page (see links.c), loaded the first time they're needed.
    fz_link **links;        // [page_count]
    bool     *links_loaded; // [page_count]

    // Book page numbers (PDFs only; see toolbar.c). A PDF may label its
    // own pages ("xii", "1", ...); otherwise the user can say which book
    // page a page is, which sets book_offset: book page = page index + 1 +
    // book_offset. Kept per file in the file history.
    bool   is_pdf;
    char **page_labels;     // [page_count], or nullptr if the PDF has none
    bool   has_book_offset;
    int    book_offset;

    // Back/forward history of jumps (links, table of contents, page box,
    // opening another document here; see links.c). It belongs to the pane,
    // so it stays when the document is replaced.
    ViewPos back[HISTORY_MAX];
    int     back_count;
    ViewPos forward[HISTORY_MAX];
    int     forward_count;

    // A pane with a list of matches from many documents, instead of a
    // document (doc is nullptr): see find.c. What's in its search box is in
    // `search`, as a document's is.
    struct Find *find;
} Reader;

#include "render.c" // pages are rendered on a thread of their own

// The formats the reader opens (the ones the .desktop file lists). MuPDF
// picks a handler by a file's content before its name, so a "PDF" from
// the internet reaches every handler registered: register only these,
// not fz_register_document_handlers' SVG, image, HTML, text, Office and
// gzip ones (security audit F1). As MuPDF's document-all.c declares them.
extern fz_document_handler pdf_document_handler;
extern fz_document_handler xps_document_handler;
extern fz_document_handler cbz_document_handler;
extern fz_document_handler fb2_document_handler;
extern fz_document_handler mobi_document_handler;
extern fz_document_handler epub_document_handler;
#if (FZ_VERSION_MAJOR > 1 || FZ_VERSION_MINOR >= 28) && FZ_ENABLE_MD
#define READER_MARKDOWN 1
extern fz_document_handler md_document_handler;
#endif

static void register_document_handlers(fz_context *ctx) {
    fz_register_document_handler(ctx, &pdf_document_handler);
    fz_register_document_handler(ctx, &xps_document_handler);
    fz_register_document_handler(ctx, &cbz_document_handler);
    fz_register_document_handler(ctx, &fb2_document_handler);
    fz_register_document_handler(ctx, &mobi_document_handler);
    fz_register_document_handler(ctx, &epub_document_handler);
#ifdef READER_MARKDOWN
    fz_register_document_handler(ctx, &md_document_handler); // since MuPDF 1.28
#endif
}

// Kanji are drawn the Japanese way unless the text says it's in another
// language (an EPUB's lang attribute): MuPDF's own choice is the Traditional
// Chinese forms, also for all of the interface, whose text has no language.
// MuPDF asks this hook first for a font for characters the text's own font
// lacks. It asks once per context for all languages but ja, ko, zh-Hans and
// zh-Hant (which get their own fonts anyway) and keeps the answer, so in a
// document mixing plain "zh" and unmarked text the first one seen decides.
static fz_font *load_fallback_font(fz_context *ctx, int script, int language, int serif, int bold, int italic) {
    if (script != UCDN_SCRIPT_HAN) return nullptr; // nullptr: MuPDF's choice
    switch (language) {
    case FZ_LANG_ko:
    case FZ_LANG_zh:
    case FZ_LANG_zh_Hans:
    case FZ_LANG_zh_Hant:
        return nullptr;
    }
    int size = 0, subfont = 0;
    const unsigned char *data = fz_lookup_cjk_font_by_language(ctx, "ja", &size, &subfont);
    if (!data) return nullptr;
    return fz_new_font_from_memory(ctx, nullptr, data, size, subfont, 0);
}

// For every context that draws or lays out text.
static void prefer_japanese_kanji(fz_context *ctx) {
    fz_install_load_system_font_funcs(ctx, nullptr, nullptr, load_fallback_font);
}

// Page i's size. A page that fails to load gets the size of a US Letter
// page. (On its own, out of reader_open's loop: variables changed inside
// a fz_try must be fz_var'd, or an optimized build may lose the change.)
static fz_rect measure_page(fz_context *ctx, fz_document *doc, int i) {
    fz_rect b = { 0, 0, 612, 792 };
    fz_page *page = nullptr;
    fz_var(b);
    fz_var(page);
    fz_try(ctx) {
        page = fz_load_page(ctx, doc, i);
        b = fz_bound_page(ctx, page);
    }
    fz_always(ctx) {
        fz_drop_page(ctx, page);
    }
    fz_catch(ctx) {
        fprintf(stderr, "warning: could not measure page %d: %s\n", i + 1, fz_caught_message(ctx));
        fz_ignore_error(ctx); // reported above; tells mupdf it's handled
    }
    return b;
}

// The session and history files and the single-instance message keep one
// path per line (their readers end a line at \n or \r), so a file name
// with a line break would be read back as lines of its own: another tab,
// another file to open. Such names aren't supported.
static bool path_is_one_line(const char *path) {
    return !strpbrk(path, "\r\n");
}

// Open `path` into a zeroed Reader. On failure r->error says why; call
// reader_close to free whatever was allocated.
// Open `path` into a zeroed r. With `like` (an open reader on the same
// file), take its page layout and labels instead of measuring every page
// again: measuring loads each page, and a page with many links (thousands
// in an ebook with linked notes) takes a while to load.
[[nodiscard]] static bool reader_open_like(Reader *r, const char *path, const Reader *like) {
    // Keep an absolute path (for the session file), but don't resolve
    // symlinks: the open dialog should start where the user opened it from.
    char cwd[PATH_MAX];
    if (path[0] != '/' && getcwd(cwd, sizeof(cwd))) {
        snprintf(r->path, sizeof(r->path), "%.*s/%s", (int)(sizeof(cwd) / 2), cwd, path);
    } else {
        snprintf(r->path, sizeof(r->path), "%s", path);
    }
    if (!path_is_one_line(r->path)) {
        snprintf(r->error, sizeof(r->error), "file names with line breaks aren't supported");
        return false;
    }
    r->ctx = fz_new_context(nullptr, render_locks(), FZ_STORE_DEFAULT); // locks: render.c's thread shares it
    if (!r->ctx) {
        snprintf(r->error, sizeof(r->error), "could not create mupdf context");
        return false;
    }
    fz_context *ctx = r->ctx;

    bool ok = true;
    fz_try(ctx) {
        register_document_handlers(ctx);
        prefer_japanese_kanji(ctx);
        r->doc = fz_open_document(ctx, path);
        if (fz_is_document_reflowable(ctx, r->doc)) {
            fz_layout_document(ctx, r->doc, REFLOW_PAGE_W, REFLOW_PAGE_H, REFLOW_EM);
        }
        r->page_count = fz_count_pages(ctx, r->doc);
    }
    fz_catch(ctx) {
        snprintf(r->error, sizeof(r->error), "%s", fz_caught_message(ctx));
        ok = false;
        fz_ignore_error(ctx); // reported above; tells mupdf it's handled
    }
    if (!ok) return false;
    if (r->page_count <= 0) {
        snprintf(r->error, sizeof(r->error), "document has no pages");
        return false;
    }

    Arena *a = &r->arena;
    r->page_bounds  = arena_push(a, r->page_count * sizeof(*r->page_bounds));
    r->page_top     = arena_push(a, r->page_count * sizeof(*r->page_top));
    r->stext        = arena_push(a, r->page_count * sizeof(*r->stext));
    r->links        = arena_push(a, r->page_count * sizeof(*r->links));
    r->links_loaded = arena_push(a, r->page_count * sizeof(*r->links_loaded));

    pdf_document *pdf = pdf_specifics(ctx, r->doc);
    r->is_pdf = pdf != nullptr;
    // Same page count: the same document, unless the file changed under
    // `like` (then this pane takes its layout too, as it takes its pages).
    if (like && like->page_count == r->page_count) {
        memcpy(r->page_bounds, like->page_bounds, r->page_count * sizeof(*r->page_bounds));
        memcpy(r->page_top, like->page_top, r->page_count * sizeof(*r->page_top));
        r->doc_w      = like->doc_w;
        r->doc_h      = like->doc_h;
        r->max_page_h = like->max_page_h;
        if (like->page_labels) {
            r->page_labels = arena_push(a, r->page_count * sizeof(*r->page_labels));
            for (int i = 0; i < r->page_count; i++) {
                if (like->page_labels[i]) r->page_labels[i] = arena_strdup(a, like->page_labels[i]);
            }
        }
    } else {
        // Measure every page so we know where each one sits in the strip.
        float y = 0.0f;
        for (int i = 0; i < r->page_count; i++) {
            fz_rect b = measure_page(ctx, r->doc, i);
            r->page_bounds[i] = b;
            r->page_top[i] = y;
            float w = b.x1 - b.x0;
            float h = b.y1 - b.y0;
            if (w > r->doc_w) r->doc_w = w;
            if (h > r->max_page_h) r->max_page_h = h;
            y += h + PAGE_GAP_PT;
        }
        r->doc_h = y - PAGE_GAP_PT;

        // The PDF's own page labels, if it has any.
        fz_try(ctx) {
            if (pdf && pdf_dict_getp(ctx, pdf_trailer(ctx, pdf), "Root/PageLabels")) {
                r->page_labels = arena_push(a, r->page_count * sizeof(*r->page_labels));
                for (int i = 0; i < r->page_count; i++) {
                    char label[64] = "";
                    pdf_page_label(ctx, pdf, i, label, sizeof(label));
                    r->page_labels[i] = arena_strdup(a, label);
                }
            }
        }
        fz_catch(ctx) {
            fprintf(stderr, "warning: could not read page labels: %s\n", fz_caught_message(ctx));
            fz_ignore_error(ctx); // reported above; tells mupdf it's handled
        }
    }
    r->center_x = r->doc_w / 2.0f;
    r->zoom = ZOOM_DEFAULT;

    for (int i = 0; i < PAGE_CACHE_MAX; i++) r->cache[i].page = -1;
    return true;
}

[[nodiscard]] static bool reader_open(Reader *r, const char *path) {
    return reader_open_like(r, path, nullptr);
}

static float page_height(const Reader *r, int i) {
    return r->page_bounds[i].y1 - r->page_bounds[i].y0;
}

// The page under the top edge of the window.
static int reader_current_page(const Reader *r) {
    int current = 0;
    // A small tolerance so that snapping to a page top counts as being on that page.
    while (current + 1 < r->page_count && r->page_top[current + 1] <= r->scroll_y + 0.5f) current++;
    return current;
}

static void reader_clamp_scroll(Reader *r, int out_w, int out_h) {
    float max_scroll = r->doc_h - (float)out_h / r->scale;
    if (max_scroll < 0.0f) max_scroll = 0.0f;
    if (r->scroll_y > max_scroll) r->scroll_y = max_scroll;
    if (r->scroll_y < 0.0f) r->scroll_y = 0.0f;

    // Horizontally: keep the strip centered if it fits, otherwise don't let
    // the view run off either edge.
    float half_view_w = (float)out_w / r->scale / 2.0f;
    if (2.0f * half_view_w >= r->doc_w) {
        r->center_x = r->doc_w / 2.0f;
    } else {
        if (r->center_x < half_view_w) r->center_x = half_view_w;
        if (r->center_x > r->doc_w - half_view_w) r->center_x = r->doc_w - half_view_w;
    }
}

// Screen pixels per point for the current zoom, limited so no page is bigger
// than the GPU's maximum texture size.
static float reader_compute_scale(const Reader *r) {
    float scale = PIXELS_PER_POINT * r->pixel_ratio * r->zoom;
    float limit = (float)r->max_texture_size;
    if (limit > 0.0f) {
        if (r->doc_w * scale > limit)      scale = limit / r->doc_w;
        if (r->max_page_h * scale > limit) scale = limit / r->max_page_h;
    }
    return scale;
}

static int zoom_percent(float zoom) {
    return (int)SDL_roundf(zoom * 100.0f);
}

static float zoom_from_percent(int percent) {
    return SDL_clamp((float)percent / 100.0f, ZOOM_MIN, ZOOM_MAX);
}

// The next zoom level above (dir > 0) or below (dir < 0) `zoom`, or
// `zoom` itself if there's none that way.
static float zoom_step(float zoom, int dir) {
    int pct = zoom_percent(zoom);
    if (dir > 0) {
        for (int i = 0; i < ZOOM_LEVEL_COUNT; i++) if (zoom_percent(ZOOM_LEVELS[i]) > pct) return ZOOM_LEVELS[i];
    } else {
        for (int i = ZOOM_LEVEL_COUNT - 1; i >= 0; i--) if (zoom_percent(ZOOM_LEVELS[i]) < pct) return ZOOM_LEVELS[i];
    }
    return zoom;
}

// Change zoom, keeping the document point at the middle of the screen fixed.
static void reader_set_zoom(Reader *r, float zoom, int out_h) {
    float center_y = r->scroll_y + (float)out_h / r->scale / 2.0f;
    r->zoom = SDL_clamp(zoom, ZOOM_MIN, ZOOM_MAX);
    r->scale = reader_compute_scale(r);
    // If the GPU can't make pages that big, say how far it did zoom.
    float full = PIXELS_PER_POINT * r->pixel_ratio * r->zoom;
    if (full > 0.0f && r->scale < full * 0.999f) r->zoom = r->scale / (PIXELS_PER_POINT * r->pixel_ratio);
    r->scroll_y = center_y - (float)out_h / r->scale / 2.0f;
    // center_x is already a center, so it carries over as is.
}

// Snap to the top of page `index`. Going past the last page means "the end",
// so pressing Right on the last page never scrolls back up to its top.
static void reader_goto_page(Reader *r, int index) {
    if (index < 0) index = 0;
    if (index > r->page_count - 1) {
        r->scroll_y = r->doc_h; // clamped to the real maximum before drawing
        return;
    }
    r->scroll_y = r->page_top[index];
}

// Drop every rendered page (and any still being rendered).
static void reader_invalidate_cache(Reader *r) {
    render_cancel(r);
    for (int i = 0; i < PAGE_CACHE_MAX; i++) {
        if (r->cache[i].texture) SDL_DestroyTexture(r->cache[i].texture);
        r->cache[i] = (PageTexture){ .page = -1 };
    }
}

// Left edge of page i within the strip. Pages narrower than the widest one
// are centered.
static float page_left(const Reader *r, int i) {
    return (r->doc_w - (r->page_bounds[i].x1 - r->page_bounds[i].x0)) / 2.0f;
}

// Map a point in output pixels to a position on the nearest page, clamped to
// that page's bounds. If `on_page` is given, it's set to whether the point
// was actually over the page (not the gap or the background beside it).
static TextPos reader_hit_test(const Reader *r, float px, float py, int out_w, bool *on_page) {
    float strip_y = r->scroll_y + py / r->scale;
    float strip_x = r->center_x + (px - (float)out_w / 2.0f) / r->scale;

    // First page whose bottom (plus the gap below it) is past the point.
    // Start from the page at the top of the view; walk back for points above
    // the window (dragging upward outside it).
    int i = reader_current_page(r);
    while (i > 0 && r->page_top[i] > strip_y) i--;
    while (i + 1 < r->page_count && r->page_top[i] + page_height(r, i) + PAGE_GAP_PT <= strip_y) i++;

    fz_rect b = r->page_bounds[i];
    fz_point p = {
        .x = strip_x - page_left(r, i) + b.x0,
        .y = strip_y - r->page_top[i]  + b.y0,
    };
    if (on_page) *on_page = p.x >= b.x0 && p.x <= b.x1 && p.y >= b.y0 && p.y <= b.y1;
    p.x = SDL_clamp(p.x, b.x0, b.x1);
    p.y = SDL_clamp(p.y, b.y0, b.y1);
    return (TextPos){ .page = i, .p = p };
}

// Text of page i, extracted on first use. nullptr on failure.
static fz_stext_page *reader_get_stext(Reader *r, int i) {
    if (r->stext[i]) return r->stext[i];
    fz_context *ctx = r->ctx;
    fz_try(ctx) {
        fz_stext_options opts = {};
        r->stext[i] = fz_new_stext_page_from_page_number(ctx, r->doc, i, &opts);
    }
    fz_catch(ctx) {
        fprintf(stderr, "error: could not extract text from page %d: %s\n", i + 1, fz_caught_message(ctx));
        fz_ignore_error(ctx); // reported above; tells mupdf it's handled
    }
    return r->stext[i];
}

// slack widens each line sideways (in points), so just before its first
// letter or after its last still counts.
static bool blocks_have_text_at(fz_stext_block *block, fz_point p, float slack) {
    for (; block; block = block->next) {
        if (block->type == FZ_STEXT_BLOCK_STRUCT) {
            if (block->u.s.down && blocks_have_text_at(block->u.s.down->first_block, p, slack)) return true;
        } else if (block->type == FZ_STEXT_BLOCK_TEXT) {
            fz_rect b = block->bbox;
            if (p.x < b.x0 - slack || p.x > b.x1 + slack || p.y < b.y0 || p.y > b.y1) continue;
            for (fz_stext_line *line = block->u.t.first_line; line; line = line->next) {
                fz_rect l = line->bbox;
                if (p.x >= l.x0 - slack && p.x <= l.x1 + slack && p.y >= l.y0 && p.y <= l.y1) return true;
            }
        }
    }
    return false;
}

// Whether there's a line of text under this position: there a left drag
// selects (and the cursor is an I-beam); elsewhere it pans.
static bool reader_text_at(Reader *r, TextPos pos) {
    fz_stext_page *stext = reader_get_stext(r, pos.page);
    float slack = TEXT_SLACK_PX * r->pixel_ratio / r->scale;
    return stext && blocks_have_text_at(stext->first_block, pos.p, slack);
}

// --- Word snapping -----------------------------------------------------------
//
// mupdf snaps words at spaces, which is fine for languages that use them,
// but Japanese and Chinese don't: a double click would select a whole
// line. For those we do what Firefox does: a "word" is a run of characters
// of the same kind (kanji, hiragana, katakana, punctuation, ...). No
// dictionary needed. This is used for everything from U+2000 up (CJK,
// fullwidth forms, punctuation); Latin, Greek, Cyrillic etc. keep mupdf's
// space-based words.

enum char_kind : int {
    KIND_SPACE,
    KIND_PUNCT,
    KIND_WORD,     // letters, digits, everything else
    KIND_HAN,      // kanji
    KIND_HIRAGANA,
    KIND_KATAKANA,
};

static enum char_kind char_kind(int c) {
    if (c <= 0x20 || c == 0x3000 || c == 0xA0) return KIND_SPACE;
    if (c == 0x3005 || c == 0x3006 || c == 0x3007 || c == 0x30F6) return KIND_HAN; // 々 〆 〇 ヶ
    if ((c >= 0x4E00 && c <= 0x9FFF) || (c >= 0x3400 && c <= 0x4DBF) ||
        (c >= 0xF900 && c <= 0xFAFF) || (c >= 0x20000 && c <= 0x2FFFF)) return KIND_HAN;
    if (c >= 0x3040 && c <= 0x309F) return KIND_HIRAGANA;
    if (c == 0x30FB) return KIND_PUNCT; // ・ (katakana middle dot)
    if ((c >= 0x30A0 && c <= 0x30FF) || (c >= 0x31F0 && c <= 0x31FF) || (c >= 0xFF66 && c <= 0xFF9F)) return KIND_KATAKANA;
    if (c >= 0x3000 && c <= 0x303F) return KIND_PUNCT; // CJK punctuation: 、。「」 etc.
    if ((c >= 0xFF01 && c <= 0xFF0F) || (c >= 0xFF1A && c <= 0xFF20) || (c >= 0xFF3B && c <= 0xFF40) ||
        (c >= 0xFF5B && c <= 0xFF65)) return KIND_PUNCT; // fullwidth punctuation
    if (c >= 0x2000 && c <= 0x206F) return KIND_PUNCT; // general punctuation: dashes, quotes, …
    if (c < 0x80 && !((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'))) return KIND_PUNCT;
    return KIND_WORD;
}

// The character nearest to a point: its line, and its index in reading
// order (to tell which of two points comes first).
typedef struct {
    fz_stext_line *line;
    fz_stext_char *ch;
    int index;
} CharHit;

static void find_char_in_blocks(fz_stext_block *block, fz_point p, CharHit *best, float *best_d, int *index) {
    for (; block; block = block->next) {
        if (block->type == FZ_STEXT_BLOCK_STRUCT) {
            if (block->u.s.down) find_char_in_blocks(block->u.s.down->first_block, p, best, best_d, index);
            continue;
        }
        if (block->type != FZ_STEXT_BLOCK_TEXT) continue;
        for (fz_stext_line *line = block->u.t.first_line; line; line = line->next) {
            for (fz_stext_char *ch = line->first_char; ch; ch = ch->next, (*index)++) {
                fz_rect r = fz_rect_from_quad(ch->quad);
                float dx = p.x < r.x0 ? r.x0 - p.x : p.x > r.x1 ? p.x - r.x1 : 0.0f;
                float dy = p.y < r.y0 ? r.y0 - p.y : p.y > r.y1 ? p.y - r.y1 : 0.0f;
                float d = dx * dx + dy * dy;
                if (d < *best_d) {
                    *best_d = d;
                    *best = (CharHit){ line, ch, *index };
                }
            }
        }
    }
}

static bool find_char(fz_stext_page *stext, fz_point p, CharHit *hit) {
    float best_d = 1e30f;
    int index = 0;
    *hit = (CharHit){};
    find_char_in_blocks(stext->first_block, p, hit, &best_d, &index);
    return hit->ch != nullptr;
}

// Points just inside a character's start / end, along the text direction,
// which mupdf's selection functions read as "before it" / "after it".
static fz_point char_start_point(const fz_stext_char *ch) {
    fz_quad q = ch->quad;
    return (fz_point){ q.ul.x * 0.375f + q.ll.x * 0.375f + q.ur.x * 0.125f + q.lr.x * 0.125f,
                       q.ul.y * 0.375f + q.ll.y * 0.375f + q.ur.y * 0.125f + q.lr.y * 0.125f };
}
static fz_point char_end_point(const fz_stext_char *ch) {
    fz_quad q = ch->quad;
    return (fz_point){ q.ur.x * 0.375f + q.lr.x * 0.375f + q.ul.x * 0.125f + q.ll.x * 0.125f,
                       q.ur.y * 0.375f + q.lr.y * 0.375f + q.ul.y * 0.125f + q.ll.y * 0.125f };
}

// The word around point p, as start/end points. Returns the index of the
// character under p (for ordering), or -1 if the page has no text.
static int word_at(fz_context *ctx, fz_stext_page *stext, fz_point p, fz_point *start, fz_point *end) {
    CharHit hit;
    if (!find_char(stext, p, &hit)) return -1;

    enum char_kind kind = char_kind(hit.ch->c);
    if (hit.ch->c >= 0x2000) {
        // The run of same-kind characters around the hit, within its line.
        fz_stext_char *run_start = nullptr, *run_end = nullptr;
        bool past_hit = false;
        for (fz_stext_char *ch = hit.line->first_char; ch; ch = ch->next) {
            bool same = char_kind(ch->c) == kind;
            if (!past_hit) {
                if (!same) run_start = nullptr;
                else if (!run_start) run_start = ch;
                if (ch == hit.ch) past_hit = true;
                if (past_hit) run_end = ch;
            } else {
                if (!same) break;
                run_end = ch;
            }
        }
        *start = char_start_point(run_start);
        *end = char_end_point(run_end);
    } else {
        // Spaces delimit words: mupdf knows how.
        *start = *end = p;
        fz_try(ctx) {
            fz_snap_selection(ctx, stext, start, end, FZ_SELECT_WORDS);
        }
        fz_catch(ctx) {
            fz_ignore_error(ctx);
            *start = *end = p;
        }
    }
    return hit.index;
}

// Snap a selection on one page to whole words or lines. snap_a/snap_b say
// whether a and b are the selection's real ends (on the first/last page of
// a multi-page selection only one is; pages in between aren't snapped).
static void reader_snap(Reader *r, int page, fz_point *a, fz_point *b, bool snap_a, bool snap_b) {
    if (r->sel_mode == SELECT_CHARS) return;
    fz_stext_page *stext = reader_get_stext(r, page);
    if (!stext) return;

    if (r->sel_mode == SELECT_LINES) {
        // mupdf orders the points itself; on a page where only one end is
        // the selection's, snap that end's own line.
        fz_point sa = *a, sb = *b;
        if (!(snap_a && snap_b)) { if (snap_a) sb = sa; else sa = sb; }
        fz_try(r->ctx) {
            fz_snap_selection(r->ctx, stext, &sa, &sb, FZ_SELECT_LINES);
        }
        fz_catch(r->ctx) {
            fz_ignore_error(r->ctx);
            return;
        }
        if (snap_a) *a = sa;
        if (snap_b) *b = sb;
        return;
    }

    // Words: snap each end to its own word, then the earlier end's word
    // start and the later end's word end bound the selection.
    fz_point a0, a1, b0, b1;
    int ia = snap_a ? word_at(r->ctx, stext, *a, &a0, &a1) : -1;
    int ib = snap_b ? word_at(r->ctx, stext, *b, &b0, &b1) : -1;
    if (snap_a && snap_b) {
        if (ia < 0 || ib < 0) return;
        if (ia <= ib) { *a = a0; *b = b1; }
        else          { *a = b0; *b = a1; }
    } else if (snap_a && ia >= 0) {
        *a = a0; // first page of a multi-page selection: from its word's start
    } else if (snap_b && ib >= 0) {
        *b = b1; // last page: to its word's end
    }
}

// The part of the selection on page i, as two points for mupdf's selection
// functions. Pages strictly inside a multi-page selection are selected from
// their top-left to their bottom-right corner. Returns false if the
// selection doesn't touch page i.
static bool reader_selection_on_page(Reader *r, int i, fz_point *a, fz_point *b) {
    if (!r->has_selection) return false;
    TextPos first = r->sel_anchor, last = r->sel_head;
    if (first.page > last.page) { TextPos t = first; first = last; last = t; }
    if (i < first.page || i > last.page) return false;

    fz_rect bounds = r->page_bounds[i];
    *a = i == first.page ? first.p : (fz_point){ bounds.x0, bounds.y0 };
    *b = i == last.page  ? last.p  : (fz_point){ bounds.x1, bounds.y1 };

    reader_snap(r, i, a, b, i == first.page, i == last.page);
    return true;
}

// The selection's highlight on page i, as it's drawn.
// Returns the number of quads (0 if the selection isn't on page i).
static int reader_selection_quads(Reader *r, int i, fz_quad *quads, int max) {
    fz_point a, b;
    if (!reader_selection_on_page(r, i, &a, &b)) return 0;
    fz_stext_page *stext = reader_get_stext(r, i);
    if (!stext) return 0;
    return fz_highlight_selection(r->ctx, stext, a, b, quads, max);
}

// Selected text is highlighted per line. In the light document theme, a
// translucent blue goes over it. In the dark one the page runs from
// doc_theme.paper (the background) to doc_theme.ink (the text), as
// theme_recolor_pixmap made it; there the selection remaps that range so
// the background becomes doc_theme.text_selection and the text pure
// white, like selected text in other dark apps. That's out = k * page +
// offset per channel: a multiply (SDL_BLENDMODE_MOD) then an add
// (SDL_BLENDMODE_ADD).
static void reader_draw_selection(Reader *r, SDL_Renderer *renderer, int i, float page_x, float page_y) {
    static fz_quad quads[MAX_HIGHLIGHT_QUADS];
    static SDL_Rect rects[MAX_HIGHLIGHT_QUADS];
    int n = reader_selection_quads(r, i, quads, MAX_HIGHLIGHT_QUADS);

    // Whole pixels, with overlaps trimmed off (lines set tightly can
    // overlap), so no pixel is highlighted twice: the dark theme's remap
    // would brighten it again.
    fz_rect bounds = r->page_bounds[i];
    int count = 0;
    for (int q = 0; q < n; q++) {
        fz_rect qr = fz_rect_from_quad(quads[q]);
        int x0 = (int)SDL_roundf(page_x + (qr.x0 - bounds.x0) * r->scale);
        int y0 = (int)SDL_roundf(page_y + (qr.y0 - bounds.y0) * r->scale);
        int x1 = (int)SDL_roundf(page_x + (qr.x1 - bounds.x0) * r->scale);
        int y1 = (int)SDL_roundf(page_y + (qr.y1 - bounds.y0) * r->scale);
        for (int k = 0; k < count && y0 < y1; k++) {
            SDL_Rect e = rects[k];
            if (x0 >= e.x + e.w || x1 <= e.x || y0 >= e.y + e.h || y1 <= e.y) continue;
            if (y0 >= e.y) y0 = e.y + e.h;  // top overlaps the one above: start below it
            else           y1 = e.y;        // bottom overlaps the one below: stop above it
        }
        if (x1 > x0 && y1 > y0) rects[count++] = (SDL_Rect){ x0, y0, x1 - x0, y1 - y0 };
    }
    if (count == 0) return;
    static SDL_FRect frects[MAX_HIGHLIGHT_QUADS];
    for (int q = 0; q < count; q++) frects[q] = frect(rects[q]);

    uint32_t c = doc_theme.text_selection;
    int sel[3] = { (c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF };
    if (!doc_theme.dark) {
        SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(renderer, sel[0], sel[1], sel[2], doc_theme.text_selection_alpha);
        SDL_RenderFillRects(renderer, frects, count);
    } else {
        // Per channel: paper -> sel and ink -> 255. k can't go over 1 (a
        // multiply only darkens), which just leaves the text a bit short of white.
        int paper[3] = { (doc_theme.paper >> 16) & 0xFF, (doc_theme.paper >> 8) & 0xFF, doc_theme.paper & 0xFF };
        int ink[3]   = { (doc_theme.ink >> 16) & 0xFF,   (doc_theme.ink >> 8) & 0xFF,   doc_theme.ink & 0xFF };
        float k[3];
        int offset[3];
        for (int ch = 0; ch < 3; ch++) {
            k[ch] = ink[ch] > paper[ch] ? SDL_min(1.0f, (float)(255 - sel[ch]) / (float)(ink[ch] - paper[ch])) : 1.0f;
            offset[ch] = SDL_clamp((int)SDL_roundf((float)sel[ch] - k[ch] * (float)paper[ch]), 0, 255);
        }
        SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_MOD);
        SDL_SetRenderDrawColor(renderer, (Uint8)SDL_roundf(k[0] * 255.0f), (Uint8)SDL_roundf(k[1] * 255.0f),
                               (Uint8)SDL_roundf(k[2] * 255.0f), 255);
        SDL_RenderFillRects(renderer, frects, count);
        SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_ADD);
        SDL_SetRenderDrawColor(renderer, offset[0], offset[1], offset[2], 255);
        SDL_RenderFillRects(renderer, frects, count);
    }
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
}

#include "copy_text.c"

// The selected text: with lines joined into paragraphs (see copy_text.c),
// or with raw set, line for line as on the page. Pages are joined with a
// newline. *out is malloc'd, or nullptr if nothing is selected. False if
// mupdf failed (err says why); *out is nullptr then too.
[[nodiscard]] static bool reader_selection_text(Reader *r, bool raw, char **out, char *err, size_t err_size) {
    *out = nullptr;
    if (!r->has_selection) return true;
    int first = SDL_min(r->sel_anchor.page, r->sel_head.page);
    int last  = SDL_max(r->sel_anchor.page, r->sel_head.page);

    fz_context *ctx = r->ctx;
    fz_buffer *buf = nullptr;
    char *text = nullptr;
    bool ok = true;
    fz_var(buf);
    fz_var(text);
    fz_var(ok);
    fz_try(ctx) {
        buf = fz_new_buffer(ctx, 1024);
        for (int i = first; i <= last; i++) {
            fz_point a, b;
            fz_stext_page *stext = reader_get_stext(r, i);
            if (!stext || !reader_selection_on_page(r, i, &a, &b)) continue;
            if (!raw) {
                if (!copy_page_joined(ctx, stext, a, b, buf, err, err_size)) {
                    ok = false;
                    break;
                }
                continue;
            }
            text = fz_copy_selection(ctx, stext, a, b, 0);
            if (buf->len > 0 && buf->data[buf->len - 1] != '\n' && text[0]) fz_append_byte(ctx, buf, '\n');
            fz_append_string(ctx, buf, text);
            fz_free(ctx, text);
            text = nullptr;
        }
        if (ok) *out = strdup(fz_string_from_buffer(ctx, buf));
    }
    fz_always(ctx) {
        fz_free(ctx, text);
        fz_drop_buffer(ctx, buf);
    }
    fz_catch(ctx) {
        snprintf(err, err_size, "%s", fz_caught_message(ctx));
        ok = false;
        fz_ignore_error(ctx); // passed on in err
    }
    return ok;
}

// The selected text, as reader_selection_text gives it, or nullptr if
// nothing is selected or it couldn't be read (that's reported here).
static char *reader_selection_text_or_log(Reader *r, bool raw) {
    char *text;
    char err[256];
    if (!reader_selection_text(r, raw, &text, err, sizeof(err))) {
        fprintf(stderr, "error: could not get the selected text: %s\n", err);
    }
    return text;
}

// Put the selected text on the clipboard (see reader_selection_text).
static void reader_copy_selection(Reader *r, bool raw) {
    char *text = reader_selection_text_or_log(r, raw);
    if (!text) return;
    if (!SDL_SetClipboardText(text)) {
        fprintf(stderr, "error: could not set clipboard: %s\n", SDL_GetError());
    }
    free(text);
}

// Whether pos is on the selection's highlight.
static bool reader_selection_contains(Reader *r, TextPos pos) {
    static fz_quad quads[MAX_HIGHLIGHT_QUADS];
    int n = reader_selection_quads(r, pos.page, quads, MAX_HIGHLIGHT_QUADS);
    for (int q = 0; q < n; q++) {
        if (fz_is_point_inside_quad(pos.p, quads[q])) return true;
    }
    return false;
}

// The top of the selection's first line, as strip y (or the anchor's y if
// nothing is highlighted). A search for the selected text starting here
// finds the selection itself first.
static float reader_selection_top(Reader *r) {
    TextPos first = r->sel_head.page < r->sel_anchor.page ? r->sel_head : r->sel_anchor;
    static fz_quad quads[MAX_HIGHLIGHT_QUADS];
    int n = reader_selection_quads(r, first.page, quads, MAX_HIGHLIGHT_QUADS);
    float top = n > 0 ? fz_rect_from_quad(quads[0]).y0 : first.p.y;
    for (int q = 1; q < n; q++) top = SDL_min(top, fz_rect_from_quad(quads[q]).y0);
    return r->page_top[first.page] + (top - r->page_bounds[first.page].y0);
}

static void search_draw_page(Reader *r, SDL_Renderer *renderer, int i, float page_x, float page_y); // search.c

static void reader_draw(Reader *r, SDL_Renderer *renderer, int out_w, int out_h) {
    r->frame++;
    float view_top = r->scroll_y;
    float view_bottom = r->scroll_y + (float)out_h / r->scale;

    // The pages in view, then the ones just past it each way, so the
    // next scroll finds them ready: the render thread does them in this
    // order (render.c).
    int wanted[PAGE_CACHE_MAX];
    int n = 0;
    int first = -1, last = -1;
    for (int i = reader_current_page(r); i < r->page_count && r->page_top[i] < view_bottom; i++) {
        if (r->page_top[i] + page_height(r, i) < view_top) continue;
        if (n == PAGE_CACHE_MAX - 2) break; // tiny pages: the rest stay blank
        if (first < 0) first = i;
        last = i;
        wanted[n++] = i;
    }
    if (first >= 0) {
        if (last + 1 < r->page_count) wanted[n++] = last + 1;
        if (first > 0)                wanted[n++] = first - 1;
    }
    render_update(r, renderer, wanted, n);

    int visible = first >= 0 ? last - first + 1 : 0;
    for (int k = 0; k < visible; k++) {
        int i = wanted[k];
        SDL_Rect dst = {
            .x = (int)SDL_floorf((float)out_w / 2.0f + (page_left(r, i) - r->center_x) * r->scale),
            .y = (int)SDL_floorf((r->page_top[i] - r->scroll_y) * r->scale),
        };
        PageTexture *t = cache_find(r, i, true);
        if (t && !t->texture) continue; // it failed to render: leave it out
        if (t) {
            dst.w = t->w;
            dst.h = t->h;
        } else {
            // Not rendered at this zoom yet: stretch one from another
            // zoom (or in the old colors) if there is one, else a blank
            // page, until it comes.
            fz_irect b = fz_round_rect(fz_transform_rect(r->page_bounds[i], fz_scale(r->scale, r->scale)));
            dst.w = b.x1 - b.x0;
            dst.h = b.y1 - b.y0;
            t = cache_find(r, i, false);
        }
        if (t) {
            t->last_used = r->frame;
            draw_texture(renderer, t->texture, dst);
        } else {
            uint32_t paper = doc_theme.dark ? doc_theme.paper : 0xFFFFFF;
            SDL_SetRenderDrawColor(renderer, (paper >> 16) & 0xFF, (paper >> 8) & 0xFF, paper & 0xFF, 255);
            fill_rect(renderer, dst);
        }
        search_draw_page(r, renderer, i, (float)dst.x, (float)dst.y);
        reader_draw_selection(r, renderer, i, (float)dst.x, (float)dst.y);
    }
    cache_drop_outdated(r);
}

static void find_free(Reader *r); // find.c, after the tabs
static void find_stop(Reader *r);
static const char *find_label(const Reader *r);
static bool find_start(Reader *r);

// Free everything reader_open allocated (also after a failed open).
static void reader_close(Reader *r) {
    find_free(r);
    render_stop(r); // before the context and document go
    reader_invalidate_cache(r);
    if (r->ctx) { // what came from the document, then the document, then the context
        if (r->stext) {
            for (int i = 0; i < r->page_count; i++) fz_drop_stext_page(r->ctx, r->stext[i]);
        }
        if (r->links) {
            for (int i = 0; i < r->page_count; i++) fz_drop_link(r->ctx, r->links[i]);
        }
        fz_drop_document(r->ctx, r->doc);
        fz_drop_context(r->ctx);
    }
    arena_release(&r->search.hit_arena);
    arena_release(&r->search.quad_arena);
    arena_release(&r->arena);
    *r = (Reader){};
}

// Replace the open document with `path`, keeping the back/forward
// history. The zoom starts at the default, as for any document opened
// (the file history may restore its own). If the new file can't be
// opened, the current one stays and `err` says why.
[[nodiscard]] static bool reader_replace(Reader *r, const char *path, char *err, size_t err_size) {
    Reader fresh = {};
    if (!reader_open(&fresh, path)) {
        snprintf(err, err_size, "could not open: %.480s", fresh.error);
        reader_close(&fresh);
        return false;
    }
    fresh.pixel_ratio      = r->pixel_ratio;
    fresh.max_texture_size = r->max_texture_size;
    memcpy(fresh.back, r->back, sizeof(r->back));
    memcpy(fresh.forward, r->forward, sizeof(r->forward));
    fresh.back_count    = r->back_count;
    fresh.forward_count = r->forward_count;
    reader_close(r);
    *r = fresh;
    return true;
}

// Open r's document again into a zeroed `copy`, at the same spot and with
// the same layout, view settings and back/forward history, and the pages
// r has rendered (for a new split pane).
[[nodiscard]] static bool reader_open_copy(Reader *copy, const Reader *r) {
    if (!reader_open_like(copy, r->path, r)) return false;
    copy->zoom             = r->zoom;
    copy->scale            = r->scale;
    copy->pixel_ratio      = r->pixel_ratio;
    copy->max_texture_size = r->max_texture_size;
    copy->scroll_y         = r->scroll_y;
    copy->center_x         = r->center_x;
    copy->sidebar_open     = r->sidebar_open;
    copy->has_book_offset  = r->has_book_offset;
    copy->book_offset      = r->book_offset;
    memcpy(copy->back, r->back, sizeof(r->back));
    memcpy(copy->forward, r->forward, sizeof(r->forward));
    copy->back_count    = r->back_count;
    copy->forward_count = r->forward_count;
    cache_copy(copy, r);
    return true;
}

// What the book page box shows for page i: the PDF's label for it, the
// book page number from the user's offset, or "" (not known, or before
// book page 1).
static void reader_book_page(const Reader *r, int i, char *out, size_t size) {
    out[0] = 0;
    if (r->page_labels) {
        if (r->page_labels[i]) snprintf(out, size, "%s", r->page_labels[i]);
    } else if (r->has_book_offset && i + 1 + r->book_offset >= 1) {
        snprintf(out, size, "%d", i + 1 + r->book_offset);
    }
}

// The page that is book page `text`, or -1 if there's none.
static int reader_find_book_page(const Reader *r, const char *text) {
    if (r->page_labels) {
        for (int i = 0; i < r->page_count; i++) {
            if (r->page_labels[i] && strcasecmp(r->page_labels[i], text) == 0) return i;
        }
        return -1;
    }
    if (!r->has_book_offset || !text[0]) return -1;
    return SDL_clamp(atoi(text) - 1 - r->book_offset, 0, r->page_count - 1);
}

static void book_offset_changed(const Reader *r); // after the tabs
[[nodiscard]] static bool reader_switch_document(Reader *r, const char *path, char *err, size_t err_size);

#include "ui.c"
#include "fairytale.c"
#include "tropical.c"
#include "fuzzy.c"
#include "open_dialog.c"
#include "tab_bar.c"
#include "scrollbar.c"
#include "search.c"
#include "links.c"
#include "copy_image.c"
#include "toolbar.c"
#include "sidebar.c"
#include "folder.c"
#include "menu.c"
#include "properties.c"
#include "missing.c"

static void history_remember(const Reader *r); // history.c
static void history_save(void);
static void history_restore_book_offset(Reader *r);

// --- Tabs and panes ----------------------------------------------------------
//
// Each tab holds a tree of panes, split like tmux, kitty or vim windows. A
// leaf pane is a whole Reader (document, view and selection); a split
// divides its rectangle between two children, side by side (SPLIT_V,
// Ctrl+Enter) or one above the other (SPLIT_H, Ctrl+Shift+Enter), the
// first child getting `ratio` of the space. A new pane opens the same
// document at the same spot. Dragging a divider moves it.
//
// One pane per tab has focus: keys and the toolbar act on it, and the tab
// is named after its document. Clicking a pane focuses it; the mouse
// wheel scrolls whichever pane is under the mouse. Ctrl+W closes the
// focused pane, and the tab with its last pane.
//
// A tab whose only pane has no document (doc == nullptr) is a folder's,
// before a document is picked in it, or else only exists while the open
// dialog (or the system picker) the reader starts with, when there's
// nothing to restore, is up (tab_is_blank).
//
// mru[] lists tab indices from most to least recently used, for Ctrl+Tab.
// While Ctrl is held, repeated Tabs walk further down it (cycle_pos) without
// reordering it; releasing Ctrl commits the tab landed on.

constexpr int MAX_TABS = 64;
constexpr int TABS_KEEP_PAGES = 4; // tabs that keep their rendered pages while hidden (see tabs_drop_pages)

constexpr float PANE_DIVIDER_PX = 2.0f;   // logical pixels
constexpr float PANE_GRAB_PX    = 4.0f;   // how close to a divider counts as grabbing it
constexpr float PANE_MIN_PX     = 120.0f; // smallest a split or a drag makes a pane

enum split : int {
    SPLIT_NONE, // a leaf
    SPLIT_H,    // children one above the other, first on top
    SPLIT_V,    // children side by side, first on the left
};

typedef struct Pane Pane;
struct Pane {
    Pane      *parent;
    enum split split;
    Pane      *child[2]; // splits
    float      ratio;    // splits: the first child's share of the space
    Reader    *reader;   // leaves (allocated, so it stays put when the tree changes)
    Sidebar    sidebar;  // leaves: the drawn table of contents
    MissingNote note;    // leaves: the drawn note, if its document is missing
    SDL_Rect   rect;     // output pixels, set by pane_layout every frame
};

typedef struct {
    Pane *root;
    Pane *focus; // always a leaf
    Folder *folder; // allocated; or nullptr: not a folder's tab (see folder.c)
} Tab;

static Tab  tabs[MAX_TABS];
static int  tab_count;
static int  active_tab;
static int  mru[MAX_TABS];
static bool tab_cycling;
static int  cycle_pos;

static Pane *pane_new_leaf(Reader *r) {
    Pane *p = calloc(1, sizeof(*p));
    p->reader = r;
    return p;
}

static Pane *pane_first_leaf(Pane *p) {
    while (p->split != SPLIT_NONE) p = p->child[0];
    return p;
}

static Pane *pane_last_leaf(Pane *p) {
    while (p->split != SPLIT_NONE) p = p->child[1];
    return p;
}

// The leaf after p, left to right and top to bottom, or nullptr. With
// pane_first_leaf, walks all of a tab's panes:
//   for (Pane *p = pane_first_leaf(root); p; p = pane_next_leaf(p))
static Pane *pane_next_leaf(Pane *p) {
    for (; p->parent; p = p->parent) {
        if (p == p->parent->child[0]) return pane_first_leaf(p->parent->child[1]);
    }
    return nullptr;
}

static int pane_count(Pane *root) {
    int n = 0;
    for (Pane *p = pane_first_leaf(root); p; p = pane_next_leaf(p)) n++;
    return n;
}

static int pane_divider_width(float pr) {
    return SDL_max(1, (int)SDL_roundf(PANE_DIVIDER_PX * pr));
}

// Give p the rectangle r and divide it among its children.
static void pane_layout(Pane *p, SDL_Rect r, int divider) {
    p->rect = r;
    if (p->split == SPLIT_NONE) return;
    bool v = p->split == SPLIT_V;
    int avail = SDL_max(0, (v ? r.w : r.h) - divider);
    int first = (int)SDL_roundf((float)avail * p->ratio);
    if (v) {
        pane_layout(p->child[0], (SDL_Rect){ r.x, r.y, first, r.h }, divider);
        pane_layout(p->child[1], (SDL_Rect){ r.x + first + divider, r.y, avail - first, r.h }, divider);
    } else {
        pane_layout(p->child[0], (SDL_Rect){ r.x, r.y, r.w, first }, divider);
        pane_layout(p->child[1], (SDL_Rect){ r.x, r.y + first + divider, r.w, avail - first }, divider);
    }
}

static bool point_in_rect(float x, float y, SDL_Rect r) {
    return x >= (float)r.x && x < (float)(r.x + r.w) && y >= (float)r.y && y < (float)(r.y + r.h);
}

// The leaf pane at (x, y), or nullptr (outside, or on a divider).
static Pane *pane_at(Pane *p, float x, float y) {
    if (!point_in_rect(x, y, p->rect)) return nullptr;
    while (p->split != SPLIT_NONE) {
        if      (point_in_rect(x, y, p->child[0]->rect)) p = p->child[0];
        else if (point_in_rect(x, y, p->child[1]->rect)) p = p->child[1];
        else return nullptr;
    }
    return p;
}

// Where p's divider is: its middle, across the split (x for SPLIT_V, y for SPLIT_H).
static float pane_divider_pos(const Pane *p) {
    SDL_Rect a = p->child[0]->rect, b = p->child[1]->rect;
    return p->split == SPLIT_V ? (float)(a.x + a.w + b.x) / 2.0f : (float)(a.y + a.h + b.y) / 2.0f;
}

// The split whose divider is within `grab` of (x, y), or nullptr.
static Pane *pane_divider_at(Pane *p, float x, float y, float grab) {
    while (p->split != SPLIT_NONE && point_in_rect(x, y, p->rect)) {
        float along = p->split == SPLIT_V ? x : y;
        if (SDL_fabsf(along - pane_divider_pos(p)) <= grab) return p;
        p = along < pane_divider_pos(p) ? p->child[0] : p->child[1];
    }
    return nullptr;
}

// Move split p's divider to (x, y), keeping both sides at least min_size.
static void pane_drag_divider(Pane *p, float x, float y, int divider, float min_size) {
    bool v = p->split == SPLIT_V;
    float avail = (float)((v ? p->rect.w : p->rect.h) - divider);
    if (avail <= 0.0f) return;
    float first = (v ? x - (float)p->rect.x : y - (float)p->rect.y) - (float)divider / 2.0f;
    float lo = SDL_min(min_size, avail / 2.0f);
    p->ratio = SDL_clamp(first, lo, avail - lo) / avail;
}

static void pane_draw_dividers(SDL_Renderer *renderer, const Pane *p, const Pane *dragging) {
    if (p->split == SPLIT_NONE) return;
    SDL_Rect a = p->child[0]->rect, b = p->child[1]->rect;
    SDL_Rect d = p->split == SPLIT_V ? (SDL_Rect){ a.x + a.w, p->rect.y, b.x - (a.x + a.w), p->rect.h }
                                     : (SDL_Rect){ p->rect.x, a.y + a.h, p->rect.w, b.y - (a.y + a.h) };
    set_draw_color(renderer, p == dragging ? theme.accent : theme.border);
    fill_rect(renderer, d);
    pane_draw_dividers(renderer, p->child[0], dragging);
    pane_draw_dividers(renderer, p->child[1], dragging);
}

// Where things are inside a leaf pane, in output pixels: the table of
// contents (if open) on the left, then the document, then the scrollbar.
// Under the document, the horizontal scrollbar if the widest page doesn't
// fit across it (that depends only on the width, so taking the strip from
// the height can't change whether it's needed).
typedef struct {
    int      side_w; // 0 when the sidebar is closed
    SDL_Rect view;
    int      sb_x, sb_w;
    int      hb_y, hb_h; // hb_h is 0 when there's no horizontal scrollbar
} PaneGeometry;

static PaneGeometry pane_geometry(const Pane *p, float sidebar_w, float pr) {
    SDL_Rect r = p->rect;
    const Reader *rd = p->reader;
    PaneGeometry g = {};
    g.sb_w   = scrollbar_width(pr);
    g.side_w = rd->sidebar_open ? sidebar_width(sidebar_w, r.w, pr) : 0;
    g.view   = (SDL_Rect){ r.x + g.side_w, r.y, SDL_max(1, r.w - g.sb_w - g.side_w), SDL_max(1, r.h) };
    g.sb_x   = g.view.x + g.view.w;
    // The same test as reader_clamp_scroll's for centering the strip.
    if (rd->doc && rd->scale > 0.0f && (float)g.view.w / rd->scale < rd->doc_w) {
        g.hb_h   = SDL_min(scrollbar_width(pr), g.view.h - 1);
        g.view.h -= g.hb_h;
        g.hb_y   = g.view.y + g.view.h;
    }
    return g;
}

// Free a pane and everything under it.
static void pane_free(Pane *p) {
    if (p->split != SPLIT_NONE) {
        pane_free(p->child[0]);
        pane_free(p->child[1]);
    } else {
        reader_close(p->reader);
        free(p->reader);
        if (p->sidebar.texture) SDL_DestroyTexture(p->sidebar.texture);
        if (p->note.texture) SDL_DestroyTexture(p->note.texture);
    }
    free(p);
}

// Whether r has a document: open, or missing (see Reader.missing). What
// doesn't is blank (the tab the reader starts with when there's nothing
// to open), and isn't kept in the session.
static bool reader_has_doc(const Reader *r) {
    return r->doc || r->missing;
}

static bool pane_has_doc(const Pane *p) {
    if (p->split == SPLIT_NONE) return reader_has_doc(p->reader);
    return pane_has_doc(p->child[0]) || pane_has_doc(p->child[1]);
}

static bool pane_has_find(const Pane *p) {
    if (p->split == SPLIT_NONE) return p->reader->find;
    return pane_has_find(p->child[0]) || pane_has_find(p->child[1]);
}

// The tab the reader starts with when there's nothing to restore: no
// document, and not a folder's or a list of matches either.
static bool tab_is_blank(const Tab *t) {
    return !t->folder && !pane_has_doc(t->root) && !pane_has_find(t->root);
}

// Is `node` (a leaf or a split) in the tree under p?
static bool pane_contains(const Pane *p, const Pane *node) {
    if (p == node) return true;
    return p->split != SPLIT_NONE && (pane_contains(p->child[0], node) || pane_contains(p->child[1], node));
}

// --- Reopening closed tabs and panes (Ctrl+Shift+T) --------------------------
//
// Closing a tab or pane doesn't free it: it goes on the `closed` stack with
// its splits, and Ctrl+Shift+T puts the newest back. Its documents are
// really closed, though: one left open would keep its external drive from
// being removed. What stays is each one's path, place and back/forward
// history (see reader_put_away), to open it again from the file; if that's
// gone by then, it comes back missing. Its position goes into the file
// history too. The oldest is freed once there are CLOSED_MAX. Not kept
// across sessions.
//
// A closed tab comes back where it was in the tab bar. A closed pane comes
// back into its tab's tree: the split it was half of is kept with it (not
// freed), and goes back around `anchor`, the pane (or split) that took that
// split's place. Undoing in order, anchor is always there again, since
// anything closed after it comes back first. Should it be gone anyway, the
// pane comes back as a tab of its own.
//
// "Close other panes" closes one split side at a time, going up; those
// entries have `more` set (except the first), so they come back together.

constexpr int CLOSED_MAX = 20;

typedef struct {
    Pane *gone;      // what was closed: a tab's whole tree, or one side of a split
    Reader *focus;   // the pane to focus when it's back, by its reader (a split
                     // moves the reader down a level: the pane holding it changes)
    int   tab_index; // a tab: where it was in the tab bar
    Folder *folder;  // a tab: its folder, if it has one
    Pane *split;     // a pane: the split it was half of (nullptr for a tab)
    Pane *anchor;    // a pane: what took the split's place
    bool  more;      // undo the entry below this one too
} Closed;

static Closed closed[CLOSED_MAX];
static int    closed_count;

// Close r's document, so that nothing uses its file any more, but keep what
// tab_reopen_missing needs to open it again where it was.
static void reader_put_away(Reader *r) {
    if (!r->doc) return; // blank, missing already, or a list of matches
    int page = reader_current_page(r);
    Reader away = {
        .missing          = true,
        .untried          = true,
        .zoom             = r->zoom,
        .scale            = r->scale,
        .pixel_ratio      = r->pixel_ratio,
        .max_texture_size = r->max_texture_size,
        .back_count       = r->back_count,
        .forward_count    = r->forward_count,
    };
    away.spot.zoom_pct     = zoom_percent(r->zoom);
    away.spot.page         = page;
    away.spot.offset       = r->scroll_y - r->page_top[page];
    away.spot.center_x     = r->center_x;
    away.spot.sidebar_open = r->sidebar_open;
    memcpy(away.path, r->path, sizeof(away.path));
    memcpy(away.back, r->back, sizeof(away.back));
    memcpy(away.forward, r->forward, sizeof(away.forward));
    reader_close(r);
    *r = away;
}

// Put each document's position into the file history (so opening it again
// later comes back there) and close it.
static void pane_put_away(Pane *p) {
    if (p->split != SPLIT_NONE) {
        pane_put_away(p->child[0]);
        pane_put_away(p->child[1]);
        return;
    }
    if (p->reader->doc) history_remember(p->reader);
    find_stop(p->reader);
    reader_put_away(p->reader);
}

static void closed_push(Closed c) {
    pane_put_away(c.gone);
    if (closed_count == CLOSED_MAX) {
        pane_free(closed[0].gone);
        folder_free(closed[0].folder);
        free(closed[0].split);
        memmove(&closed[0], &closed[1], (CLOSED_MAX - 1) * sizeof(closed[0]));
        closed_count--;
        closed[0].more = false; // what it came with is gone
    }
    closed[closed_count++] = c;
}

// Split t's focused pane: a new pane with the same document at the same
// spot goes to its right (SPLIT_V) or below it (SPLIT_H) and gets focus.
// Not for a blank pane, or one too small to share (min_size per side).
// Is there room to split p (as `how`) into two panes of at least min_size?
static bool pane_can_split(const Pane *p, enum split how, int divider, float min_size) {
    int size = how == SPLIT_V ? p->rect.w : p->rect.h;
    return (float)(size - divider) >= 2.0f * min_size;
}

// Split t's focused pane: it stays first (left or top), and `r`
// (allocated; the new pane owns it now) goes in the new one after it,
// which gets focus. The caller checks pane_can_split.
static void tab_split_with(Tab *t, enum split how, Reader *r) {
    // p becomes the split; its reader moves down into the first child.
    Pane *p = t->focus;
    Pane *first = pane_new_leaf(p->reader);
    first->sidebar = p->sidebar;
    Pane *second = pane_new_leaf(r);
    first->parent = second->parent = p;
    first->rect = second->rect = p->rect; // until the next pane_layout
    *p = (Pane){ .parent = p->parent, .split = how, .child = { first, second }, .ratio = 0.5f, .rect = p->rect };
    t->focus = second;
}

// Ctrl+Enter, Ctrl+Shift+Enter: split t's focused pane, the same document
// at the same spot in the new pane (which gets focus).
static bool tab_split(Tab *t, enum split how, int divider, float min_size) {
    Pane *p = t->focus;
    if (!p->reader->doc) return false;
    if (!pane_can_split(p, how, divider, min_size)) {
        fprintf(stderr, "note: pane too small to split\n");
        return false;
    }
    Reader *copy = calloc(1, sizeof(*copy));
    if (!reader_open_copy(copy, p->reader)) {
        fprintf(stderr, "error: could not open '%s' again: %s\n", p->reader->path, copy->error);
        reader_close(copy);
        free(copy);
        return false;
    }
    tab_split_with(t, how, copy);
    return true;
}

// Open internal link l (in t's focused pane) in a new split (as tab_split
// makes) with just the destination there: no sidebar. If the link goes
// nowhere or the pane is too small to split, follow it here.
static void tab_follow_link_in_split(Tab *t, fz_link *l, enum split how, int divider, float min_size) {
    Reader *r = t->focus->reader;
    float y = fz_is_external_link(r->ctx, l->uri) ? -1.0f : reader_link_target(r, l, nullptr);
    if (y >= 0.0f && tab_split(t, how, divider, min_size)) {
        t->focus->reader->sidebar_open = false;
        reader_jump(t->focus->reader, y);
    } else {
        reader_follow_link(r, l);
    }
}

// Close t's focused pane; the pane beside it takes its place (and focus).
// Returns false if it's the tab's only pane: close the tab instead.
static bool tab_close_pane(Tab *t) {
    Pane *p = t->focus, *parent = p->parent;
    if (!parent) return false;
    bool was_first = parent->child[0] == p;
    Pane *sibling = parent->child[was_first ? 1 : 0];

    sibling->parent = parent->parent;
    if (!parent->parent) t->root = sibling;
    else parent->parent->child[parent->parent->child[0] == parent ? 0 : 1] = sibling;
    // parent keeps p as its child and its place in the tree, for reopening.
    closed_push((Closed){ .gone = p, .focus = p->reader, .split = parent, .anchor = sibling });
    history_save();
    // Focus the nearest pane: the one that was next to it.
    t->focus = was_first ? pane_first_leaf(sibling) : pane_last_leaf(sibling);
    return true;
}

// Close all of t's panes but the focused one, which then fills the tab.
static void tab_close_other_panes(Tab *t) {
    Pane *keep = t->focus;
    if (!keep->parent) return;
    // Going up: free the other side of each split, then the split itself
    // (keep takes its place).
    bool first = true;
    while (keep->parent) {
        Pane *parent = keep->parent;
        Pane *other = parent->child[parent->child[0] == keep ? 1 : 0];
        keep->parent = parent->parent;
        if (!parent->parent) t->root = keep;
        else parent->parent->child[parent->parent->child[0] == parent ? 0 : 1] = keep;
        closed_push((Closed){ .gone = other, .focus = keep->reader, .split = parent, .anchor = keep, .more = !first });
        first = false;
    }
    history_save();
}

// Drop the rendered pages of every tab but the visible one and the
// TABS_KEEP_PAGES most recently used, so switching back to a recent tab
// shows its pages at once while GPU memory stays bounded. Pages are only
// ever rendered for the visible tab, so a tab not looked at since the
// reader started (one restored from the session) has none to keep.
static void tabs_drop_pages(void) {
    bool keep[MAX_TABS] = {};
    for (int k = 0; k < SDL_min(tab_count, TABS_KEEP_PAGES); k++) keep[mru[k]] = true;
    keep[active_tab] = true; // while Ctrl+Tab cycles, it can be further down
    for (int i = 0; i < tab_count; i++) {
        if (keep[i]) continue;
        for (Pane *p = pane_first_leaf(tabs[i].root); p; p = pane_next_leaf(p)) {
            reader_invalidate_cache(p->reader);
        }
    }
}

static void mru_touch(int i) {
    int at = 0;
    while (at < tab_count - 1 && mru[at] != i) at++;
    memmove(&mru[1], &mru[0], at * sizeof(mru[0]));
    mru[0] = i;
    tabs_drop_pages();
}

// Make tab i visible without changing the MRU order.
static void tabs_show(int i) {
    if (i == active_tab) return;
    active_tab = i;
    tabs_drop_pages();
}

static void tabs_end_cycle(void) {
    if (!tab_cycling) return;
    tab_cycling = false;
    mru_touch(active_tab);
}

static void tabs_activate(int i) {
    tabs_end_cycle();
    tabs_show(i);
    mru_touch(i);
}

// Append a tab with one pane showing `r` (allocated; the tab owns it now).
// Returns its index, or -1 if there's no room. Doesn't activate it.
static int tabs_add(Reader *r) {
    if (tab_count == MAX_TABS) return -1;
    int i = tab_count++;
    tabs[i].root = tabs[i].focus = pane_new_leaf(r);
    mru[i] = i; // least recently used until activated
    return i;
}

// Append a tab with no document, inheriting view settings from `like`.
// Returns its index, or -1 if there's no room. Doesn't activate it.
static int tabs_add_blank(const Reader *like) {
    if (tab_count == MAX_TABS) return -1;
    Reader *r = calloc(1, sizeof(*r));
    *r = (Reader){
        .zoom             = like->zoom,
        .scale            = like->scale,
        .pixel_ratio      = like->pixel_ratio,
        .max_texture_size = like->max_texture_size,
    };
    return tabs_add(r);
}

// Close tab i and all its panes. If it was active, the tab to its right
// (or else left) becomes active. Leaves tab_count == 0 when closing the
// last tab.
static void tabs_close(int i) {
    tabs_end_cycle();
    // A blank tab (the first dialog cancelled) has nothing to reopen.
    if (!tab_is_blank(&tabs[i])) {
        closed_push((Closed){ .gone = tabs[i].root, .focus = tabs[i].focus->reader, .tab_index = i, .folder = tabs[i].folder });
    } else {
        pane_free(tabs[i].root);
    }
    history_save();
    memmove(&tabs[i], &tabs[i + 1], (tab_count - i - 1) * sizeof(tabs[0]));

    // Drop i from the MRU list and renumber the tabs after it.
    int n = 0;
    for (int k = 0; k < tab_count; k++) {
        if (mru[k] == i) continue;
        mru[n++] = mru[k] > i ? mru[k] - 1 : mru[k];
    }

    tab_count--;
    tabs[tab_count] = (Tab){};
    bool was_active = active_tab == i;
    if (active_tab > i || active_tab == tab_count) active_tab--;
    if (active_tab < 0) active_tab = 0;
    if (was_active && tab_count > 0) mru_touch(active_tab);
}

// Ctrl+Tab: one step further back in recently-used order.
// Move tab `from` to position `to`, shifting the tabs in between over.
static void tabs_move(int from, int to) {
    if (from == to) return;
    Tab moving = tabs[from];
    if (from < to) memmove(&tabs[from], &tabs[from + 1], (to - from) * sizeof(tabs[0]));
    else           memmove(&tabs[to + 1], &tabs[to], (from - to) * sizeof(tabs[0]));
    tabs[to] = moving;

    // Renumber everything that refers to tabs by index.
    for (int k = 0; k < tab_count; k++) {
        int i = mru[k];
        if (i == from)                         mru[k] = to;
        else if (from < to && i > from && i <= to) mru[k] = i - 1;
        else if (to < from && i >= to && i < from) mru[k] = i + 1;
    }
    if (active_tab == from)                                      active_tab = to;
    else if (from < to && active_tab > from && active_tab <= to) active_tab--;
    else if (to < from && active_tab >= to && active_tab < from) active_tab++;
}

static void tabs_cycle(void) {
    if (tab_count < 2) return;
    if (!tab_cycling) {
        tab_cycling = true;
        cycle_pos = 0;
    }
    cycle_pos = (cycle_pos + 1) % tab_count;
    tabs_show(mru[cycle_pos]);
}

// Focus t's pane showing reader r, if it has one.
static void tab_focus_reader(Tab *t, const Reader *r) {
    for (Pane *p = pane_first_leaf(t->root); p; p = pane_next_leaf(p)) {
        if (p->reader == r) t->focus = p;
    }
}

// Put tree `root` back as tab `index` (or the last, if there are fewer
// now), with its folder (or nullptr), focus the pane showing `focus` and
// switch to it. Returns false if there's no room.
static bool tabs_insert(Pane *root, Folder *folder, const Reader *focus, int index) {
    if (tab_count == MAX_TABS) return false;
    int i = tab_count++;
    root->parent = nullptr;
    tabs[i] = (Tab){ .root = root, .focus = pane_first_leaf(root), .folder = folder };
    if (folder) folder->drawn.drawn[0] = 0; // the theme may have changed meanwhile
    tab_focus_reader(&tabs[i], focus);
    mru[i] = i;
    tabs_move(i, SDL_min(index, i));
    tabs_activate(SDL_min(index, i));
    return true;
}

static bool tab_reopen_missing(Tab *t); // below, after session.c and history.c

// Ctrl+Shift+T: reopen the last tab or pane closed (see `closed`), and
// switch to it. A document that can't be opened any more comes back missing. Returns false if there's nothing to reopen (or no room).
static bool tabs_reopen_closed(void) {
    if (closed_count == 0) return false;
    if (!closed[closed_count - 1].split && tab_count == MAX_TABS) return false;
    bool more;
    do {
        Closed c = closed[--closed_count];
        more = c.more;
        for (Pane *p = pane_first_leaf(c.gone); p; p = pane_next_leaf(p)) {
            p->sidebar.drawn[0] = 0; // the theme may have changed meanwhile
        }
        if (!c.split) {
            tabs_insert(c.gone, c.folder, c.focus, c.tab_index);
            continue;
        }
        int t = 0;
        while (t < tab_count && !pane_contains(tabs[t].root, c.anchor)) t++;
        if (t == tab_count) {
            // Its place is gone (shouldn't happen: see above): a tab of its own.
            if (!tabs_insert(c.gone, nullptr, c.focus, tab_count)) { closed[closed_count++] = c; return true; }
            continue;
        }
        // c.split goes back where anchor is now, with anchor and gone as its children.
        Pane *s = c.split, *a = c.anchor;
        s->parent = a->parent;
        if (!a->parent) tabs[t].root = s;
        else a->parent->child[a->parent->child[0] == a ? 0 : 1] = s;
        s->child[s->child[0] == c.gone ? 1 : 0] = a;
        a->parent = s;
        c.gone->parent = s;
        tabs_activate(t);
        tab_focus_reader(&tabs[t], c.focus);
    } while (more && closed_count > 0);
    tab_reopen_missing(&tabs[active_tab]);
    return true;
}

static const char *tab_title(const Reader *r) {
    if (r->find) return find_label(r);
    if (!reader_has_doc(r)) return "New tab";
    const char *slash = strrchr(r->path, '/');
    return slash ? slash + 1 : r->path;
}

// The name in the tab bar and the window title: a missing document says so.
static void tab_label(const Reader *r, char *out, size_t size) {
    snprintf(out, size, "%s%s", r->missing && !r->untried ? "Missing: " : "", tab_title(r));
}

// A tab's name in the tab bar: a folder's has the folder's name first.
static void tab_bar_label(const Tab *t, char *out, size_t size) {
    const Reader *r = t->focus->reader;
    char label[512]; // (as much as any tab has room for)
    tab_label(r, label, sizeof(label));
    if (!t->folder)              snprintf(out, size, "%s", label);
    else if (!reader_has_doc(r)) snprintf(out, size, "%s", folder_name(t->folder));
    else                         snprintf(out, size, "%.255s: %s", folder_name(t->folder), label);
}

#include "session.c"
#include "settings.c"
#include "history.c"

// Saving while the reader runs, so a crash or power cut loses only the last
// few seconds: the session and the places of the open documents are saved
// SAVE_AFTER_MS after the last event (a pause, usually to read), but at least
// every SAVE_AT_LEAST_EVERY_MS while events keep coming (a long scroll).
// Files whose text hasn't changed aren't written (see save_text_file).
constexpr Uint64 SAVE_AFTER_MS          = 2500;
constexpr Uint64 SAVE_AT_LEAST_EVERY_MS = 30000;

static void save_places(SessionWindow win) {
    session_save(win);
    for (int i = 0; i < tab_count; i++) {
        for (Pane *p = pane_first_leaf(tabs[i].root); p; p = pane_next_leaf(p)) history_keep_place(p->reader);
    }
    history_save();
}
#include "palette.c"
#include "about.c"

// Ctrl+R / F5, switching to a tab, and Ctrl+Shift+T: try (again) to open the
// tab's missing documents (see Reader.missing). Returns whether any opened.
static bool tab_reopen_missing(Tab *t) {
    bool any = false;
    for (Pane *p = pane_first_leaf(t->root); p; p = pane_next_leaf(p)) {
        Reader *r = p->reader;
        if (!r->missing) continue;
        bool first = r->untried;
        if (!reader_reopen(r)) {
            fprintf(stderr, "warning: %s '%s': %s\n", first ? "could not open" : "still can't open", r->path, r->error);
            continue;
        }
        history_restore_book_offset(r); // its spot has the position, not this
        if (first) {
            history_remember(r); // only now is it being read
            history_save();
        }
        p->sidebar.drawn[0] = 0;
        any = true;
    }
    return any;
}

// Open `path` in a new tab and switch to it, or just switch to it if it's
// already open (focusing the pane it's in). Returns false (and says why on
// stderr) if it can't be opened.
static bool tabs_open_path(const char *path) {
    Reader fresh = {};
    if (!reader_open(&fresh, path)) {
        fprintf(stderr, "error: could not open '%s': %s\n", path, fresh.error);
        reader_close(&fresh);
        return false;
    }
    for (int i = 0; i < tab_count; i++) {
        for (Pane *p = pane_first_leaf(tabs[i].root); p; p = pane_next_leaf(p)) {
            if ((p->reader->doc || p->reader->untried) && strcmp(p->reader->path, fresh.path) == 0) {
                reader_close(&fresh);
                tabs_activate(i);
                tabs[i].focus = p;
                return true;
            }
        }
    }
    if (tab_count == MAX_TABS) {
        fprintf(stderr, "error: too many tabs to open '%s'\n", path);
        reader_close(&fresh);
        return false;
    }
    printf("opened '%s' (%d pages)\n", fresh.path, fresh.page_count);
    if (tab_count > 0) fresh.max_texture_size = tabs[0].focus->reader->max_texture_size;
    history_restore(&fresh); // back where it was last time, if read before
    Reader *r = malloc(sizeof(*r));
    *r = fresh;
    tabs_activate(tabs_add(r));
    return true;
}

// Replace r's document with `path`, and keep the file history (where the
// old one was left, where the new one was read up to). On failure r is
// unchanged and err says why.
[[nodiscard]] static bool reader_switch_document(Reader *r, const char *path, char *err, size_t err_size) {
    if (r->doc) history_remember(r); // the document being replaced
    if (!reader_replace(r, path, err, err_size)) return false;
    printf("opened '%s' (%d pages)\n", r->path, r->page_count);
    history_restore(r);
    history_save();
    return true;
}

// Open `path` in r (Shift+Enter in the open dialog), replacing its document. That's a
// jump: Back returns to where we were in the old one.
[[nodiscard]] static bool reader_open_here(Reader *r, const char *path, char *err, size_t err_size) {
    bool had_doc = r->doc != nullptr;
    ViewPos before = had_doc ? reader_view_pos(r) : (ViewPos){};
    if (!reader_switch_document(r, path, err, err_size)) return false;
    if (had_doc) reader_remember(r, before);
    return true;
}

// Open `path` (picked in the open dialog, quick open, the palette or the
// system picker) where `where` says, next to the active tab's focused
// pane: in a new tab, in a new pane beside it, or in it. The blank tab the
// reader starts with takes it in any case, and an empty pane in a folder's
// tab if it isn't for a new tab. A list of matches (find.c) isn't replaced:
// a new tab instead.
// The document starts at the default zoom, or where it was last left if
// it was read before. On failure nothing changes and err says why.
[[nodiscard]] static bool open_document(const char *path, enum open_where where, int divider, float min_size,
                                        char *err, size_t err_size) {
    Tab *t = &tabs[active_tab];
    Reader *here = t->focus->reader;
    if (here->find && where == OPEN_HERE) where = OPEN_IN_NEW_TAB;
    if (!here->find && (tab_is_blank(t) || where == OPEN_HERE || (!reader_has_doc(here) && where != OPEN_IN_NEW_TAB))) {
        return reader_open_here(here, path, err, err_size);
    }

    enum split how = where == OPEN_IN_SPLIT_DOWN ? SPLIT_H : SPLIT_V;
    if (where == OPEN_IN_NEW_TAB && tab_count == MAX_TABS) {
        snprintf(err, err_size, "too many tabs to open another");
        return false;
    }
    if (where != OPEN_IN_NEW_TAB && !pane_can_split(t->focus, how, divider, min_size)) {
        snprintf(err, err_size, "this pane is too small to split");
        return false;
    }
    Reader *r = calloc(1, sizeof(*r));
    if (!reader_open(r, path)) {
        snprintf(err, err_size, "could not open: %.480s", r->error);
        reader_close(r);
        free(r);
        return false;
    }
    r->pixel_ratio      = here->pixel_ratio;
    r->max_texture_size = here->max_texture_size;
    printf("opened '%s' (%d pages)\n", r->path, r->page_count);
    history_restore(r);
    history_save();
    if (where == OPEN_IN_NEW_TAB) tabs_activate(tabs_add(r));
    else tab_split_with(t, how, r);
    return true;
}

static int compare_strings(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

// What Ctrl+P lists in reader r's pane: the recently read files. In a
// folder's tab (or nullptr) its documents come first: those read recently,
// newest first, then the rest in the tree's order, as far as they're known
// (see folder_list_start).
static void quick_open_list(OpenDialog *d, const Reader *r, const Folder *folder) {
    static const char *recent[HISTORY_MAX_FILES];
    int recent_count = history_recent(recent, HISTORY_MAX_FILES, r->doc ? r->path : nullptr);
    if (!folder) {
        open_dialog_set_recent(d, recent, nullptr, recent_count);
        return;
    }

    const FolderFiles *files = &folder->files;
    Arena a = {};
    size_t max = (size_t)(recent_count + files->count);
    const char **paths = arena_push(&a, max * sizeof(*paths));
    const char **shown = arena_push(&a, max * sizeof(*shown));
    int count = 0;

    // The folder's documents that are in the history. In a Flatpak, one
    // opened on its own has another portal path than in the folder: it's
    // known by the real one.
    char host[PATH_MAX];
    const char *real_folder = portal_host_path(folder->path, host, sizeof(host)) ? host : folder->path;
    const char **seen = arena_push(&a, (max + 1) * sizeof(*seen)); // sorted, to leave them out of the rest
    for (int i = 0; i < recent_count; i++) {
        const char *inside = path_inside(recent_shown_path(recent[i]), real_folder);
        char path[PATH_MAX], name[PATH_MAX];
        if (!inside || !path_join(path, sizeof(path), folder->path, inside) ||
            !path_join(name, sizeof(name), folder_name(folder), inside)) continue;
        recent[i] = nullptr;
        seen[count]  = paths[count] = arena_strdup(&a, path);
        shown[count] = arena_strdup(&a, name);
        count++;
    }
    int seen_count = count;
    if (r->doc) { // left out, as from the recent files
        const char *inside = path_inside(recent_shown_path(r->path), real_folder);
        char path[PATH_MAX];
        if (inside && path_join(path, sizeof(path), folder->path, inside)) seen[seen_count++] = arena_strdup(&a, path);
    }
    qsort(seen, (size_t)seen_count, sizeof(*seen), compare_strings);

    for (int i = 0; i < files->count; i++) {
        const char **path = (const char **)files->paths.base + i;
        if (bsearch(path, seen, (size_t)seen_count, sizeof(*seen), compare_strings)) continue;
        paths[count] = *path;
        shown[count] = ((const char **)files->shown.base)[i];
        count++;
    }
    int folder_count = count;
    for (int i = 0; i < recent_count; i++) {
        if (!recent[i]) continue;
        paths[count] = recent[i];
        shown[count] = recent_shown_path(recent[i]);
        count++;
    }
    open_dialog_set_recent(d, paths, shown, count);
    arena_release(&a);
    d->folder_count   = folder_count;
    d->folder_partial = files->partial;
    d->folder_listing = !folder->listed;
    snprintf(d->folder_name, sizeof(d->folder_name), "%.80s", folder_name(folder));
}

// Ctrl+P. `only`: with the checkbox on, in a folder's tab.
static void quick_open_begin(OpenDialog *d, const Reader *r, Folder *folder, bool only) {
    quick_open_list(d, r, folder);
    open_dialog_begin_recent(d, r->path, folder != nullptr, only);
    if (folder) folder_list_start(folder); // its files may have changed: quick_open_update then
}

// The list of the folder's documents changed while it's shown.
static void quick_open_update(OpenDialog *d, const Reader *r, const Folder *folder) {
    char selected[PATH_MAX] = "";
    if (d->sel_moved && d->match_count > 0) snprintf(selected, sizeof(selected), "%s", d->recent[d->matches[d->selected]]);
    int scroll = d->list_scroll;
    quick_open_list(d, r, folder);
    open_dialog_recent_changed(d, selected, scroll);
}

// Read r's document from its file again (it changed on disk: a PDF
// being rebuilt, say), keeping the view: the place on the page it was
// on, zoom, sidebar, back/forward, book page numbering and the search.
// On failure (the file is gone, or half written) the open one stays and
// err says why.
[[nodiscard]] static bool reader_reload(Reader *r, char *err, size_t err_size) {
    Reader old = *r; // the view to keep (what it points to goes with the old document)
    int page = reader_current_page(r);
    float offset = r->scroll_y - r->page_top[page];
    char path[PATH_MAX];
    memcpy(path, r->path, sizeof(path));
    if (!reader_replace(r, path, err, err_size)) return false;
    page = SDL_clamp(page, 0, r->page_count - 1);
    r->zoom            = old.zoom;
    r->scale           = reader_compute_scale(r);
    r->scroll_y        = r->page_top[page] + offset; // clamped before drawing
    r->center_x        = old.center_x;
    r->sidebar_open    = old.sidebar_open;
    r->outline_scroll  = old.outline_scroll;
    r->has_book_offset = old.has_book_offset;
    r->book_offset     = old.book_offset;
    if (old.search.query[0]) {
        // Found again in the new text, without jumping to a match.
        search_set_query(r, old.search.query, r->scroll_y);
        r->search.pending = 0;
        r->search.visible = old.search.visible;
    }
    printf("reloaded '%s' (%d pages)\n", r->path, r->page_count);
    return true;
}

// Ctrl+R / F5: reload `path` in every pane showing it, so none is left
// with the old copy. Returns false (err says why) if it couldn't be read;
// then the panes keep what they had (all of them, unless the file
// changed again between two panes).
[[nodiscard]] static bool reload_document(const char *path, char *err, size_t err_size) {
    char wanted[PATH_MAX];
    snprintf(wanted, sizeof(wanted), "%s", path); // `path` is a reader's, which is about to change
    for (int i = 0; i < tab_count; i++) {
        for (Pane *p = pane_first_leaf(tabs[i].root); p; p = pane_next_leaf(p)) {
            Reader *r = p->reader;
            if (!r->doc || strcmp(r->path, wanted) != 0) continue;
            if (!reader_reload(r, err, err_size)) {
                fprintf(stderr, "error: could not reload '%s': %s\n", wanted, err);
                return false;
            }
        }
    }
    return true;
}

// The user set or cleared r's book page numbering: the same document in
// other panes follows, and the file history keeps it.
static void book_offset_changed(const Reader *r) {
    for (int i = 0; i < tab_count; i++) {
        for (Pane *p = pane_first_leaf(tabs[i].root); p; p = pane_next_leaf(p)) {
            Reader *other = p->reader;
            if (other == r || !other->doc || strcmp(other->path, r->path) != 0) continue;
            other->has_book_offset = r->has_book_offset;
            other->book_offset     = r->book_offset;
        }
    }
    history_remember(r);
    history_save();
}

#include "find.c"
#include "single_instance.c"
#include "file_picker.c"

// Whether a wheel event of (dx, dy) notches came from a touchpad. SDL
// doesn't say (Wayland tells it, but SDL 3.2 to 3.4 ignore that), so go
// by the values: a wheel turns in whole notches or, a high-resolution
// one, in 120ths of a notch (Wayland's value120), while a touchpad's
// swipe comes in arbitrary fractions.
static bool wheel_is_touchpad(float dx, float dy) {
    float a = dx * 120.0f, b = dy * 120.0f;
    return SDL_fabsf(a - SDL_roundf(a)) > 0.004f || SDL_fabsf(b - SDL_roundf(b)) > 0.004f;
}

// How wide tab t's folder tree is, in output pixels: 0 if it has none, or
// it's hidden. `width` is the setting, in logical pixels.
static int tab_tree_width(const Tab *t, float width, int out_w, float pr) {
    return t->folder && !t->folder->hidden ? sidebar_width(width, out_w, pr) : 0;
}

// Lay out tab t's panes in `area`: right of its folder tree, if it has one.
// Returns the tree's width.
static int tab_layout(Tab *t, SDL_Rect area, float tree_w, int divider, float pr) {
    int w = tab_tree_width(t, tree_w, area.w, pr);
    pane_layout(t->root, (SDL_Rect){ area.x + w, area.y, SDL_max(1, area.w - w), area.h }, divider);
    return w;
}

int main(int argc, char **argv) {
    // Already running? Hand it our files (and focus) and get out of the way.
    if (single_instance_forward(argc, argv)) return 0;

    // Native Wayland, not X11 through XWayland (no fractional scaling, the
    // wrong cursor theme and size). SDL3 may pick X11 on compositors missing
    // some protocols it likes, so ask. An SDL_VIDEO_DRIVER environment
    // variable still overrides this.
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "wayland,x11");

    // The reader draws what an input method is composing (ui.c's
    // ime_edit), on X11 too, as it must on Wayland; the IME still shows
    // its own candidate list.
    SDL_SetHint(SDL_HINT_IME_IMPLEMENTED_UI, "composition");

    // How the desktop recognizes our window: GNOME matches the app ID to
    // APP_ID.desktop (see install.sh, flatpak/) for the dock icon and name.
    SDL_SetAppMetadata(APP_NAME, nullptr, APP_ID);

    // Before SDL_Init, which starts libdecor (the title bar), and before
    // any threads (it calls setenv).
    theme_cursor_for_title_bar();

    if (!SDL_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "error: SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    printf("video driver: %s\n", SDL_GetCurrentVideoDriver());

    // Become the reader other launches talk to. If another one started at
    // the same moment and won, forward to it instead.
    if (!single_instance_listen()) {
        SDL_Quit();
        return single_instance_forward(argc, argv) ? 0 : 1;
    }
    settings_load();
    theme_update(); // and follow changes: SDL_EVENT_SYSTEM_THEME_CHANGED
    theme_listen();
    FILE_PICKER_EVENT = SDL_RegisterEvents(1);
    RENDER_EVENT = SDL_RegisterEvents(1);
    bool use_picker = file_picker_wanted(); // the system picker instead of the overlay (see file_picker.c)

    // Window size and maximized state come back from the last session.
    SessionWindow win = { .normal_w = 800, .normal_h = 1000, .sidebar_w = SIDEBAR_W_PX, .tree_w = SIDEBAR_W_PX };
    session_load_window(&win);
    SDL_Rect usable;
    if (SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &usable) && usable.w > 0 && usable.h > 0) {
        // The screen may be smaller than when the size was saved.
        win.normal_w = SDL_min(win.normal_w, usable.w);
        win.normal_h = SDL_min(win.normal_h, usable.h);
    }
    // Created hidden so it can be centered first (X11; Wayland places it).
    SDL_WindowFlags window_flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN;
    if (win.maximized) window_flags |= SDL_WINDOW_MAXIMIZED;
    SDL_Window *window = SDL_CreateWindow(APP_NAME, win.normal_w, win.normal_h, window_flags);
    if (!window) {
        fprintf(stderr, "error: SDL_CreateWindow: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetWindowPosition(window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    SDL_ShowWindow(window);

    SDL_Renderer *renderer = SDL_CreateRenderer(window, nullptr);
    if (!renderer) {
        fprintf(stderr, "error: SDL_CreateRenderer: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetRenderVSync(renderer, 1);

    // Text input stays on. Text events are simply ignored unless a text
    // box or the open dialog has focus. Don't toggle it per box:
    // SDL_StopTextInput drops queued text events, which loses keys typed
    // quickly after e.g. Ctrl+G.
    SDL_StartTextInput(window);

    theme_sync_title_bar(theme.dark); // the window (and libdecor's GTK) exists now

    int max_texture_size = (int)SDL_GetNumberProperty(SDL_GetRendererProperties(renderer),
                                                      SDL_PROP_RENDERER_MAX_TEXTURE_SIZE_NUMBER, 0);

    ui_init();
    OpenDialog open_dialog = {};

    // Restore the last session, then open the files given on the command
    // line (the file manager's "Open With" can pass several), each in a new
    // tab, or switch to it if it's already open.
    // Nothing from the session is opened yet: the loop below opens what's in
    // the active tab, and each other tab when it's switched to.
    session_load();
    for (int i = 1; i < argc; i++) tabs_open_path(argv[i]);
    for (int i = 0; i < tab_count; i++) {
        for (Pane *p = pane_first_leaf(tabs[i].root); p; p = pane_next_leaf(p)) {
            p->reader->max_texture_size = max_texture_size;
        }
    }

    // Nothing open: start with a blank tab and the open dialog in the
    // current folder (or the system picker). Esc (Cancel) then closes the
    // tab, which quits.
    if (tab_count == 0) {
        Reader defaults = { .zoom = ZOOM_DEFAULT, .max_texture_size = max_texture_size };
        tabs_activate(tabs_add_blank(&defaults));
        if (use_picker) file_picker_begin(window, "");
        else open_dialog_begin(&open_dialog, "");
    }

    SDL_Cursor *cursor_arrow = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_DEFAULT);
    SDL_Cursor *cursor_ibeam = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_TEXT);
    SDL_Cursor *cursor_resize = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_EW_RESIZE);
    SDL_Cursor *cursor_resize_ns = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_NS_RESIZE);
    SDL_Cursor *cursor_hand = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_POINTER);
    SDL_Cursor *cursor_move = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_MOVE);
    StatusLabel status_label = {};
    StatusLabel tooltip = {};      // under a toolbar box the mouse rests on
    StatusLabel notice = {};       // a short message at the focused pane's top-left (I)
    char notice_text[64] = "";
    Uint64 notice_until = 0;       // shown until then (SDL_GetTicks)
    Uint64 save_after = 0, save_by = 0; // the next save_places (SDL_GetTicks); save_by 0: none due
    bool theme_check = false;      // look at the theme again after these events
    SDL_FRect tip_at = {};         // what the mouse is on that has a tooltip (w = 0: nothing)
    Uint64 tip_since = 0;          // since when; the tooltip shows TOOLTIP_DELAY_MS later
    fz_link *described_link = nullptr; // link whose description is in link_text
    enum split described_split = SPLIT_NONE; // and the split a click would make then
    char link_text[1024] = "";
    fz_link *pressed_link = nullptr;   // link under a left button press, followed on release
    SDL_Cursor *cursor_shown = nullptr;
    TabBar tab_bar = { .dirty = true, .hover_close = -1 };
    bool side_dragging = false;       // dragging the focused pane's sidebar edge to resize it
    Pane *divider_dragging = nullptr; // split whose divider is being dragged
    int   tab_drag = -1;              // tab being dragged along the tab bar (pressed on), or -1
    Toolbar toolbar = {};
    Menu menu = { .hover = -1 };
    Properties props = {};

    char shown_title[PATH_MAX + 64] = ""; // what the window title shows
    bool  sb_dragging = false;  // dragging the focused pane's scrollbar thumb
    ViewPos sb_start = {};      // where the view was when the scrollbar was grabbed
    float sb_grab = 0.0f;       // where on the thumb it was grabbed (output pixels from its top)
    bool  hb_dragging = false;  // dragging the focused pane's horizontal scrollbar thumb
    float hb_grab = 0.0f;       // where on that thumb it was grabbed (output pixels from its left)
    bool  side_sb_dragging = false; // dragging the focused pane's sidebar scrollbar thumb
    float side_sb_grab = 0.0f;      // where on that thumb it was grabbed (output pixels from its top)
    bool  tree_dragging = false;    // dragging the edge of the tab's folder tree to resize it
    bool  tree_sb_dragging = false; // dragging its scrollbar thumb
    float tree_sb_grab = 0.0f;      // where on that thumb it was grabbed (output pixels from its top)
    bool  find_sb_dragging = false; // dragging the scrollbar thumb of the focused pane's list of matches
    float find_sb_grab = 0.0f;      // where on that thumb it was grabbed (output pixels from its top)
    StatusLabel pick_note = {};     // in a folder's tab with no document yet
    bool  panning = false;      // left button held after a press off the text: the page follows the mouse
    bool  pan_moved = false;    // and it has moved since (otherwise the release is a click)
    float pan_x = 0.0f, pan_y = 0.0f; // where the mouse was last frame (output pixels)
    Pane *reopen_tried = nullptr; // the tab missing documents were last tried for
    bool running = true;
    while (running && tab_count > 0) {
        Tab *tab = &tabs[active_tab];
        // Switched to another tab (or just started): open its documents that
        // haven't been yet (see Reader.untried), and try its missing ones
        // again, in case their drive has been plugged in since.
        if (tab->root != reopen_tried) {
            reopen_tried = tab->root;
            if (tab_reopen_missing(tab)) tab_bar.dirty = true;
            if (tab->folder) folder_rescan(tab->folder); // it may have changed meanwhile
        }

        // Output size is in real pixels (differs from window size on HiDPI).
        int out_w, out_h, window_w, window_h;
        SDL_GetRenderOutputSize(renderer, &out_w, &out_h);
        SDL_GetWindowSize(window, &window_w, &window_h);

        // Remember the un-maximized size, to save with the session.
        SDL_WindowFlags flags = SDL_GetWindowFlags(window);
        win.maximized = flags & SDL_WINDOW_MAXIMIZED;
        if (!(flags & (SDL_WINDOW_MAXIMIZED | SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MINIMIZED)) && window_w > 0) {
            win.normal_w = window_w;
            win.normal_h = window_h;
        }
        float pixel_ratio = window_w > 0 ? (float)out_w / (float)window_w : 1.0f;

        // Top to bottom: tab bar, toolbar, then the panes, right of the
        // folder tree if the tab has one (tree_w wide). Each pane is its
        // sidebar (if open), document view and scrollbar side by side (see
        // pane_geometry). bar_h is where the panes start.
        int tab_h   = tab_bar_height(pixel_ratio);
        int bar_h   = tab_h + toolbar_height(pixel_ratio);
        int divider = pane_divider_width(pixel_ratio);
        SDL_Rect panes_area = { 0, bar_h, out_w, SDL_max(1, out_h - bar_h) };
        int tree_w = tab_layout(tab, panes_area, win.tree_w, divider, pixel_ratio);
        ToolbarLayout tl = toolbar_layout(out_w, (float)tab_h, pixel_ratio, tab->focus->reader->page_count,
                                          tab->focus->reader->is_pdf);
        float edge_grab    = SDL_roundf(SIDEBAR_EDGE_GRAB_PX * pixel_ratio);
        float divider_grab = SDL_roundf(PANE_GRAB_PX * pixel_ratio);
        float pane_min     = PANE_MIN_PX * pixel_ratio;

        // Dragging a divider: it follows the mouse.
        float mouse_x, mouse_y;
        SDL_GetMouseState(&mouse_x, &mouse_y);
        float abs_mx = mouse_x * pixel_ratio;
        float abs_my = mouse_y * pixel_ratio;
        if (divider_dragging) {
            pane_drag_divider(divider_dragging, abs_mx, abs_my, divider, pane_min);
            tree_w = tab_layout(tab, panes_area, win.tree_w, divider, pixel_ratio);
        }
        // Dragging the folder tree's edge or scrollbar: the same.
        Folder *folder = tab->folder;
        if (tree_dragging) {
            win.tree_w = sidebar_clamp_width(abs_mx / pixel_ratio, window_w);
            tree_w = tab_layout(tab, panes_area, win.tree_w, divider, pixel_ratio);
        }
        if (tree_sb_dragging && tree_w > 0) {
            SDL_FRect strip;
            ScrollbarGeometry g = list_scrollbar(folder->scroll, folder->visible_count, 0, bar_h, tree_w, panes_area.h,
                                                 pixel_ratio, &strip);
            if (g.scrollable) folder->scroll = scrollbar_scroll_at(g, abs_my - tree_sb_grab);
        }
        if (folder && folder_update(folder, tab->focus->reader->path, (float)panes_area.h, pixel_ratio) &&
            open_dialog.active && open_dialog.in_folder) quick_open_update(&open_dialog, tab->focus->reader, folder);
        // Dragging a tab: once the mouse is over another tab's place, the
        // dragged tab moves there (and the ones in between shift over).
        if (tab_drag >= 0) {
            float tab_w = tab_width(out_w, pixel_ratio, tab_count);
            int to = SDL_clamp((int)SDL_floorf(abs_mx / tab_w), 0, tab_count - 1);
            if (to != tab_drag) {
                tabs_move(tab_drag, to);
                tab_drag = to;
                tab_bar.dirty = true;
                tab = &tabs[active_tab];
            }
        }

        bool scanning = false; // a search is running in some pane: keep frames coming
        for (Pane *p = pane_first_leaf(tab->root); p; p = pane_next_leaf(p)) {
            Reader *r = p->reader;
            r->pixel_ratio = pixel_ratio;
            // Scale depends only on zoom and pixel density, not window
            // size. Zoom keys set r->scale themselves; this catches moving
            // to a screen with a different density.
            r->scale = reader_compute_scale(r);
            PaneGeometry g = pane_geometry(p, win.sidebar_w, pixel_ratio);

            // Search a few more pages if a search is running, and scroll to
            // a newly found current match.
            search_step(r);
            scanning = scanning || search_scanning(r);
            if (r->search.jump || r->search.go_to) {
                // Record where the search started from (but not each match
                // stepped through: only if we've moved since the last one).
                Search *s = &r->search;
                s->jump = false;
                ViewPos before = reader_view_pos(r);
                bool moved_away = !s->landed || SDL_fabsf(r->scroll_y - s->landed_y) > 0.5f;
                search_scroll_to_current(r, g.view.w, g.view.h);
                s->go_to = false;
                reader_clamp_scroll(r, g.view.w, g.view.h);
                if (moved_away && !view_pos_equal(before, reader_view_pos(r))) reader_remember(r, before);
                s->landed = true;
                s->landed_y = r->scroll_y;
            }
            if (r->doc) reader_clamp_scroll(r, g.view.w, g.view.h);
            if (r->find) find_update(r->find, p->rect, pixel_ratio);
        }

        Pane   *focus  = tab->focus;
        Reader *reader = focus->reader;
        PaneGeometry fg = pane_geometry(focus, win.sidebar_w, pixel_ratio);

        // Resizing the sidebar: its right edge follows the mouse.
        if (side_dragging) {
            win.sidebar_w = sidebar_clamp_width((abs_mx - (float)focus->rect.x) / pixel_ratio,
                                                (int)((float)focus->rect.w / pixel_ratio));
            fg = pane_geometry(focus, win.sidebar_w, pixel_ratio);
        }

        // While dragging, the selection and scrollbar follow the mouse every
        // frame (so scrolling mid-drag extends a selection). Both belong to
        // the focused pane: the press that started them focused it.
        if (reader->selecting) {
            reader->sel_head = reader_hit_test(reader, abs_mx - (float)fg.view.x, abs_my - (float)fg.view.y,
                                               fg.view.w, nullptr);
        }
        if (sb_dragging) {
            ScrollbarGeometry g = scrollbar_geometry(reader, (float)fg.view.y, (float)fg.view.h, pixel_ratio);
            scrollbar_drag_to(reader, g, abs_my - sb_grab);
            reader_clamp_scroll(reader, fg.view.w, fg.view.h);
        }
        if (hb_dragging) {
            ScrollbarGeometry g = hscrollbar_geometry(reader, (float)fg.view.x, (float)fg.view.w, pixel_ratio);
            hscrollbar_drag_to(reader, g, abs_mx - hb_grab);
            reader_clamp_scroll(reader, fg.view.w, fg.view.h);
        }
        if (side_sb_dragging) {
            int side_h = SDL_max(1, focus->rect.h);
            SDL_FRect strip;
            ScrollbarGeometry g = sidebar_scrollbar(reader, focus->rect.x, fg.view.y, fg.side_w, side_h, pixel_ratio, &strip);
            if (g.scrollable) reader->outline_scroll = scrollbar_scroll_at(g, abs_my - side_sb_grab);
            sidebar_clamp_scroll(reader, (float)side_h, pixel_ratio);
        }
        if (find_sb_dragging && reader->find) {
            SDL_FRect strip;
            ScrollbarGeometry g = find_scrollbar(reader->find, focus->rect, pixel_ratio, &strip);
            if (g.scrollable) reader->find->scroll = scrollbar_scroll_at(g, abs_my - find_sb_grab);
            find_update(reader->find, focus->rect, pixel_ratio);
        }
        if (panning && (abs_mx != pan_x || abs_my != pan_y)) {
            reader->center_x -= (abs_mx - pan_x) / reader->scale;
            reader->scroll_y -= (abs_my - pan_y) / reader->scale;
            reader_clamp_scroll(reader, fg.view.w, fg.view.h);
            pan_x = abs_mx;
            pan_y = abs_my;
            pan_moved = true;
        }

        // What the mouse is over, unless a drag owns it: a divider, or a
        // pane and the part of it (sidebar, its edge, view, scrollbars).
        bool dragging = reader->selecting || panning || sb_dragging || hb_dragging || side_sb_dragging || side_dragging ||
                        find_sb_dragging || tree_sb_dragging || tree_dragging || divider_dragging || tab_drag >= 0;
        bool mouse_free = !dragging && !open_dialog.active && !props.active && !menu.open && !palette.open;
        // The folder tree's edge and scrollbar go before the pane's beside it.
        bool over_tree_edge = false, over_tree_thumb = false;
        if (mouse_free && tree_w > 0 && abs_my >= (float)bar_h) {
            SDL_FRect strip;
            ScrollbarGeometry g = list_scrollbar(folder->scroll, folder->visible_count, 0, bar_h, tree_w, panes_area.h,
                                                 pixel_ratio, &strip);
            bool over_bar = g.scrollable && point_in_frect(abs_mx, abs_my, strip);
            over_tree_thumb = over_bar && abs_my >= g.thumb_pos && abs_my < g.thumb_pos + g.thumb_len;
            over_tree_edge = !over_bar && SDL_fabsf(abs_mx - (float)tree_w) <= edge_grab;
        }
        Pane *hover_divider = mouse_free && !over_tree_edge ? pane_divider_at(tab->root, abs_mx, abs_my, divider_grab) : nullptr;
        Pane *hover = mouse_free && !hover_divider && !over_tree_edge ? pane_at(tab->root, abs_mx, abs_my) : nullptr;
        PaneGeometry hg = hover ? pane_geometry(hover, win.sidebar_w, pixel_ratio) : (PaneGeometry){};
        bool over_scrollbar = hover && abs_mx >= (float)hg.sb_x && abs_my < (float)(hg.view.y + hg.view.h);
        bool over_hbar = hover && hg.hb_h > 0 && abs_my >= (float)hg.hb_y &&
                         abs_mx >= (float)hg.view.x && abs_mx < (float)hg.sb_x;
        // The sidebar's scrollbar (when it has one) sits against its edge;
        // the edge can still be grabbed on the divider and right of it.
        bool over_side_bar = false, over_side_thumb = false;
        if (hover && hg.side_w > 0) {
            SDL_FRect strip;
            ScrollbarGeometry g = sidebar_scrollbar(hover->reader, hover->rect.x, hg.view.y, hg.side_w,
                                                    SDL_max(1, hover->rect.h), pixel_ratio, &strip);
            over_side_bar = g.scrollable && point_in_frect(abs_mx, abs_my, strip);
            over_side_thumb = over_side_bar && abs_my >= g.thumb_pos && abs_my < g.thumb_pos + g.thumb_len;
        }
        bool over_side_edge = hover && hg.side_w > 0 && !over_side_bar &&
                              SDL_fabsf(abs_mx - (float)(hover->rect.x + hg.side_w)) <= edge_grab;
        bool over_thumb = false;
        if (over_scrollbar && hover->reader->doc) {
            ScrollbarGeometry g = scrollbar_geometry(hover->reader, (float)hg.view.y, (float)hg.view.h, pixel_ratio);
            over_thumb = abs_my >= g.thumb_pos && abs_my < g.thumb_pos + g.thumb_len;
        }
        bool over_hthumb = false;
        if (over_hbar && hover->reader->doc) {
            ScrollbarGeometry g = hscrollbar_geometry(hover->reader, (float)hg.view.x, (float)hg.view.w, pixel_ratio);
            over_hthumb = abs_mx >= g.thumb_pos && abs_mx < g.thumb_pos + g.thumb_len;
        }

        // In a list of matches: its scrollbar, or a row.
        bool over_match = false, over_find_thumb = false;
        if (hover && hover->reader->find) {
            SDL_FRect strip;
            ScrollbarGeometry g = find_scrollbar(hover->reader->find, hover->rect, pixel_ratio, &strip);
            bool over_bar = g.scrollable && point_in_frect(abs_mx, abs_my, strip);
            over_find_thumb = over_bar && abs_my >= g.thumb_pos && abs_my < g.thumb_pos + g.thumb_len;
            over_match = !over_bar && find_row_at(hover->reader->find, hover->rect, abs_my, pixel_ratio) >= 0;
        }

        bool over_text = false;
        fz_link *hover_link = nullptr;
        if (hover && hover->reader->doc && !over_side_edge && point_in_rect(abs_mx, abs_my, hg.view)) {
            bool over_page = false;
            TextPos pos = reader_hit_test(hover->reader, abs_mx - (float)hg.view.x, abs_my - (float)hg.view.y,
                                          hg.view.w, &over_page);
            if (over_page) {
                hover_link = reader_link_at(hover->reader, pos);
                over_text = reader_text_at(hover->reader, pos);
            }
        }
        // Holding Ctrl (and Shift) changes what a click does: say so.
        SDL_Keymod mods = SDL_GetModState();
        enum split link_split = !(mods & SDL_KMOD_CTRL) ? SPLIT_NONE : (mods & SDL_KMOD_SHIFT) ? SPLIT_H : SPLIT_V;
        if (hover_link != described_link || link_split != described_split) {
            described_link = hover_link;
            described_split = link_split;
            if (hover_link) {
                const char *note = link_split == SPLIT_V ? "  (open in vertical split)"
                                 : link_split == SPLIT_H ? "  (open in horizontal split)" : "";
                link_description(hover->reader, hover_link, note, link_text, sizeof(link_text));
            }
        }
        // Buttons that light up under the mouse: tab close buttons, and
        // previous / next match.
        bool buttons_live = mouse_free && SDL_GetMouseFocus() == window;
        bool on_close = false;
        int over_tab = buttons_live && abs_my < (float)tab_h
                     ? tab_bar_hit(out_w, pixel_ratio, tab_count, abs_mx, abs_my, &on_close) : -1;
        int hover_close = on_close ? over_tab : -1;
        if (hover_close != tab_bar.hover_close) {
            tab_bar.hover_close = hover_close;
            tab_bar.dirty = true;
        }
        // Tooltips: what's under the mouse, if it has one. Boxes being
        // typed in don't.
        const char *tip_text = nullptr;
        SDL_FRect tip_under = {};
        if (buttons_live) {
            typedef struct { SDL_FRect at; const char *text; } Tip;
            Tip tips[16];
            int n = 0;
            tips[n++] = (Tip){ tl.sidebar_button, "Table of contents (F12)" };
            // Back / forward say which document they go to, if it's another one.
            static char back_tip[PATH_MAX + 64], forward_tip[PATH_MAX + 64];
            for (int k = 0; k < 2; k++) {
                const ViewPos *to = reader_history_peek(reader, k == 0 ? -1 : +1);
                char *buf = k == 0 ? back_tip : forward_tip;
                const char *what = k == 0 ? "Back" : "Forward", *key = k == 0 ? "Alt+Left" : "Alt+Right";
                if (to && strcmp(to->path, reader->path) != 0) {
                    const char *slash = strrchr(to->path, '/');
                    snprintf(buf, sizeof(back_tip), "%s to %s (%s)", what, slash ? slash + 1 : to->path, key);
                } else {
                    snprintf(buf, sizeof(back_tip), "%s (%s)", what, key);
                }
                tips[n++] = (Tip){ k == 0 ? tl.back : tl.forward, buf };
            }
            tips[n++] = (Tip){ tl.menu_button, "Menu" };
            if (hover_close >= 0) {
                tips[n++] = (Tip){ tab_close_rect(out_w, pixel_ratio, tab_count, hover_close), "Close tab (or middle-click it)" };
            }
            if (reader->doc) {
                if (reader->is_pdf && toolbar.focus != TOOLBAR_FIELD_BOOK) {
                    tips[n++] = (Tip){ tl.book_box, reader->page_labels    ? "Book page (the PDF's page labels)"
                                                  : reader->has_book_offset ? "Book page (Enter on an empty box forgets the numbering)"
                                                  : "Book page: type the page number printed on this page" };
                }
                tips[n++] = (Tip){ tl.mark, "Mark this spot for Back (M)" };
                if (toolbar.focus != TOOLBAR_FIELD_PAGE) tips[n++] = (Tip){ tl.page_box, reader->is_pdf ? "PDF page" : "Page" };
                tips[n++] = (Tip){ tl.zoom_out, "Zoom out (-, Ctrl+-)" };
                if (toolbar.focus != TOOLBAR_FIELD_ZOOM) tips[n++] = (Tip){ tl.zoom_box, "Zoom (Ctrl+0 for 100%)" };
                tips[n++] = (Tip){ tl.zoom_in, "Zoom in (+, Ctrl++)" };
                tips[n++] = (Tip){ tl.search_prev, "Previous match (Shift+Enter, Ctrl+Shift+G)" };
                tips[n++] = (Tip){ tl.search_next, "Next match (Enter, Ctrl+G)" };
            }
            for (int k = 0; k < n; k++) {
                if (point_in_frect(abs_mx, abs_my, tips[k].at)) { tip_text = tips[k].text; tip_under = tips[k].at; break; }
            }
        }
        // Moving onto another one starts its delay over.
        if (tip_under.x != tip_at.x || tip_under.y != tip_at.y || (tip_text != nullptr) != (tip_at.w > 0.0f)) {
            tip_at = tip_text ? tip_under : (SDL_FRect){};
            tip_since = SDL_GetTicks();
        }
        Uint64 tip_age = SDL_GetTicks() - tip_since;
        bool show_tip = tip_text && tip_age >= TOOLTIP_DELAY_MS;

        toolbar.hover = !buttons_live                          ? TOOLBAR_BUTTON_NONE
                      : point_in_frect(abs_mx, abs_my, tl.menu_button) ? TOOLBAR_BUTTON_MENU
                      : point_in_frect(abs_mx, abs_my, tl.back)    && reader_history_peek(reader, -1) ? TOOLBAR_BUTTON_BACK
                      : point_in_frect(abs_mx, abs_my, tl.forward) && reader_history_peek(reader, +1) ? TOOLBAR_BUTTON_FORWARD
                      : !reader->doc                                   ? TOOLBAR_BUTTON_NONE
                      : point_in_frect(abs_mx, abs_my, tl.mark)        ? TOOLBAR_BUTTON_MARK
                      : point_in_frect(abs_mx, abs_my, tl.search_prev) ? TOOLBAR_BUTTON_PREV
                      : point_in_frect(abs_mx, abs_my, tl.search_next) ? TOOLBAR_BUTTON_NEXT
                      : point_in_frect(abs_mx, abs_my, tl.zoom_out)    ? TOOLBAR_BUTTON_ZOOM_OUT
                      : point_in_frect(abs_mx, abs_my, tl.zoom_in)     ? TOOLBAR_BUTTON_ZOOM_IN
                      : TOOLBAR_BUTTON_NONE;

        SDL_FRect menu_at = menu_rect(&menu, tl.menu_button, out_w, out_h, pixel_ratio);
        menu.hover = menu.open ? menu_item_at(&menu, menu_at, pixel_ratio, abs_mx, abs_my) : MENU_NONE;
        toolbar.menu_open = menu.open && menu.for_toolbar;

        // Fonts for the properties overlay, a few pages at a time.
        props_step(&props);
        scanning = scanning || props_scanning(&props);

        bool over_field = reader->doc && !open_dialog.active && !props.active && !palette.open &&
                          (point_in_frect(abs_mx, abs_my, tl.book_box) || point_in_frect(abs_mx, abs_my, tl.page_box) ||
                           point_in_frect(abs_mx, abs_my, tl.zoom_box) ||
                           point_in_frect(abs_mx, abs_my, tl.search_box));
        over_field = over_field || (reader->find && mouse_free && point_in_frect(abs_mx, abs_my, tl.search_box));
        const Pane *divider_shown = divider_dragging ? divider_dragging : hover_divider;
        SDL_Cursor *want = (over_side_edge || side_dragging || over_tree_edge || tree_dragging) ? cursor_resize
                         : divider_shown ? (divider_shown->split == SPLIT_V ? cursor_resize : cursor_resize_ns)
                         : panning ? cursor_move
                         : hover_link || over_match ? cursor_hand
                         : (over_text || over_field || reader->selecting) ? cursor_ibeam : cursor_arrow;
        if (want && want != cursor_shown) {
            SDL_SetCursor(want);
            cursor_shown = want;
        }

        // The window title follows the focused pane. Just the name: the page
        // and zoom are in the toolbar.
        char title[PATH_MAX + 64];
        if (reader->doc) {
            snprintf(title, sizeof(title), "%s", tab_title(reader));
        } else if (reader->missing) {
            tab_label(reader, title, sizeof(title));
        } else {
            tab_bar_label(tab, title, sizeof(title)); // a folder's name
        }
        if (strcmp(title, shown_title) != 0) {
            memcpy(shown_title, title, sizeof(title));
            SDL_SetWindowTitle(window, title);
        }

        set_draw_color(renderer, theme.window_bg);
        SDL_RenderClear(renderer);
        bool split = tab->root->split != SPLIT_NONE;
        for (Pane *p = pane_first_leaf(tab->root); p; p = pane_next_leaf(p)) {
            Reader *r = p->reader;
            PaneGeometry g = pane_geometry(p, win.sidebar_w, pixel_ratio);
            if (r->doc) {
                SDL_SetRenderViewport(renderer, &g.view);
                reader_draw(r, renderer, g.view.w, g.view.h);
                SDL_SetRenderViewport(renderer, nullptr);
                ScrollbarGeometry sg = scrollbar_geometry(r, (float)g.view.y, (float)g.view.h, pixel_ratio);
                scrollbar_draw(renderer, sg, false, (float)g.sb_x, (float)g.sb_w, pixel_ratio,
                               p == hover && over_thumb, p == focus && sb_dragging);
                if (g.hb_h > 0) {
                    ScrollbarGeometry hg = hscrollbar_geometry(r, (float)g.view.x, (float)g.view.w, pixel_ratio);
                    scrollbar_draw(renderer, hg, true, (float)g.hb_y, (float)g.hb_h, pixel_ratio,
                                   p == hover && over_hthumb, p == focus && hb_dragging);
                    // The corner where the two bars meet.
                    set_draw_color(renderer, theme.scroll_track);
                    fill_rect(renderer, (SDL_Rect){ g.sb_x, g.hb_y, g.sb_w, g.hb_h });
                }
            } else if (r->missing) {
                missing_note_draw(&p->note, renderer, r, p->rect, pixel_ratio);
            } else if (r->find) {
                find_draw(r->find, renderer, p->rect, pixel_ratio, p == hover && over_find_thumb, p == focus && find_sb_dragging);
            }
            if (g.side_w > 0) {
                sidebar_draw(&p->sidebar, renderer, r, p->rect.x, g.view.y, g.side_w, SDL_max(1, p->rect.h), pixel_ratio,
                             p == focus && side_dragging, p == hover && over_side_thumb, p == focus && side_sb_dragging);
            }
            if (split && p == focus) {
                // Which pane has focus: a line across its top, like the active tab's.
                SDL_Rect mark = { p->rect.x, p->rect.y, p->rect.w, 2 * SDL_max(1, (int)pixel_ratio) };
                set_draw_color(renderer, theme.accent);
                fill_rect(renderer, mark);
            }
        }
        pane_draw_dividers(renderer, tab->root, divider_dragging);
        if (tree_w > 0) {
            folder_draw(folder, renderer, reader->path, 0, bar_h, tree_w, panes_area.h, pixel_ratio,
                        tree_dragging, over_tree_thumb, tree_sb_dragging);
        }
        if (folder && !reader_has_doc(reader)) {
            const char *text = "Click a document in the folder to open it here";
            int max_w = SDL_max(1, fg.view.w), w = status_label_width(text, max_w, pixel_ratio);
            status_label_draw(&pick_note, renderer, text, fg.view.x + SDL_max(0, (fg.view.w - w) / 2),
                              fg.view.y + fg.view.h / 3, max_w, pixel_ratio);
        }
        {
            static char labels[MAX_TABS][PATH_MAX];
            const char *titles[MAX_TABS];
            for (int i = 0; i < tab_count; i++) {
                tab_bar_label(&tabs[i], labels[i], sizeof(labels[i]));
                titles[i] = labels[i];
            }
            tab_bar_draw(&tab_bar, renderer, out_w, pixel_ratio, titles, tab_count, active_tab);
        }
        ime_area.set = false; // until the focused text box (if any) is drawn
        toolbar_draw(&toolbar, renderer, out_w, tab_h, pixel_ratio, reader, reader->sidebar_open);
        if (hover_link) {
            int pad = (int)SDL_roundf(6.0f * pixel_ratio);
            status_label_draw(&status_label, renderer, link_text, hg.view.x + pad, hg.view.y + hg.view.h - pad,
                              hg.view.w - 2 * pad, pixel_ratio);
        }
        if (show_tip) {
            // Under the thing, starting at its left edge, but kept inside
            // the window (the search buttons are at its right edge).
            int pad = (int)SDL_roundf(8.0f * pixel_ratio);
            int w = status_label_width(tip_text, out_w - 2 * pad, pixel_ratio);
            int x = SDL_max(pad, SDL_min((int)tip_under.x, out_w - pad - w));
            int bottom = (int)(tip_under.y + tip_under.h) + (int)SDL_roundf(26.0f * pixel_ratio);
            status_label_draw(&tooltip, renderer, tip_text, x, bottom, out_w - x - pad, pixel_ratio);
        }
        Uint64 now = SDL_GetTicks();
        if (now < notice_until) {
            PaneGeometry g = pane_geometry(focus, win.sidebar_w, pixel_ratio);
            int pad = (int)SDL_roundf(8.0f * pixel_ratio);
            int bottom = g.view.y + pad + (int)SDL_roundf(22.0f * pixel_ratio); // status_label_draw's height
            status_label_draw(&notice, renderer, notice_text, g.view.x + pad, bottom, g.view.w - 2 * pad, pixel_ratio);
        }
        if (menu.open) menu_draw(&menu, renderer, menu_at, pixel_ratio);
        if (props.active) props_draw(&props, renderer, out_w, out_h, pixel_ratio);
        bool mouse_here = SDL_GetMouseFocus() == window;
        float list_mx = mouse_here ? abs_mx : -1.0f, list_my = mouse_here ? abs_my : -1.0f;
        if (open_dialog.active) open_dialog_draw(&open_dialog, renderer, out_w, out_h, list_mx, list_my, pixel_ratio);
        if (palette.open) palette_draw(&palette, renderer, palette_layout(&palette, out_w, bar_h, pixel_ratio),
                                       list_mx, list_my, pixel_ratio);
        goose_flight_draw(renderer, out_w, out_h, pixel_ratio); // over everything
        ui_ime_sync(window, pixel_ratio);
        SDL_RenderPresent(renderer);

        // Block until something happens; a document viewer has no reason to
        // spin. Holding a key scrolls continuously via the OS key repeat.
        // The exception is a running search, which needs frames to progress.
        SDL_Event e;
        // And a tooltip about to show, or a notice about to go, needs a
        // frame when its time comes.
        Sint64 wake_ms = -1;
        if (tip_text && !show_tip) wake_ms = (Sint64)(TOOLTIP_DELAY_MS - tip_age) + 1;
        if (now < notice_until) {
            Sint64 left = (Sint64)(notice_until - now) + 1;
            wake_ms = wake_ms < 0 ? left : SDL_min(wake_ms, left);
        }
        if (goose_flight.active) wake_ms = wake_ms < 0 ? GOOSE_FRAME_MS : SDL_min(wake_ms, GOOSE_FRAME_MS);
        // A save that's due (see SAVE_AFTER_MS), or a wake-up for it.
        if (save_by) {
            Uint64 due = SDL_min(save_after, save_by);
            if (now >= due) {
                save_places(win);
                save_by = 0;
            } else {
                Sint64 left = (Sint64)(due - now) + 1;
                wake_ms = wake_ms < 0 ? left : SDL_min(wake_ms, left);
            }
        }
        bool have_event = scanning ? SDL_PollEvent(&e)
                        : wake_ms >= 0 ? SDL_WaitEventTimeout(&e, (Sint32)wake_ms)
                        : wait_event(&e);
        // Anything may have changed what's saved: put the save off until
        // things settle. So may a search that's running (it moves to its
        // first match when it finds it).
        if (have_event || scanning) {
            Uint64 t = SDL_GetTicks();
            save_after = t + SAVE_AFTER_MS;
            if (!save_by) save_by = t + SAVE_AT_LEAST_EVERY_MS;
        }
        if (have_event) do {
            if (tab_count == 0) break;
            // An earlier event may have switched tabs, focus or split a pane.
            tab = &tabs[active_tab];
            tree_w = tab_layout(tab, panes_area, win.tree_w, divider, pixel_ratio);
            folder = tab->folder;
            focus  = tab->focus;
            reader = focus->reader;
            fg = pane_geometry(focus, win.sidebar_w, pixel_ratio);
            tl = toolbar_layout(out_w, (float)tab_h, pixel_ratio, reader->page_count, reader->is_pdf);
            int tabs_before = tab_count, active_before = active_tab;
            const Reader *reader_before = reader;
            const fz_document *doc_before = reader->doc;
            int panes_before = pane_count(tab->root);
            float step   = (float)SCROLL_STEP_PX / reader->scale;
            float screen = 0.9f * (float)fg.view.h / reader->scale;
            enum command cmd = CMD_NONE; // a command to run (see below), from a key or the palette
            static char tree_file[PATH_MAX]; // CMD_OPEN_TREE_FILE: the document to open,
            enum open_where tree_where = OPEN_HERE; // and where
            enum open_where match_where = OPEN_HERE; // CMD_OPEN_MATCH: the same (OPEN_HERE: as a click does)
            bool edit_search = false; // start typing in the search box, once this event is done with

            // Releasing Ctrl ends a Ctrl+Tab cycle on the tab it landed on.
            if ((e.type == SDL_EVENT_KEY_UP && (event_key(&e) == SDLK_LCTRL || event_key(&e) == SDLK_RCTRL) &&
                 !(SDL_GetModState() & SDL_KMOD_CTRL)) ||
                e.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
                tabs_end_cycle();
            }

            // While the open dialog or the properties are up, they get all
            // keyboard input (and the dialog all clicks); while a toolbar
            // box has focus, it gets everything but Ctrl shortcuts (which leave the box and then
            // work as usual). A key closes the menu (Esc does nothing else).
            bool consumed = false;
            bool box_focused = palette.open || open_dialog.active || toolbar.focus != TOOLBAR_FIELD_NONE;
            if (e.type == SDL_EVENT_TEXT_EDITING) {
                // An input method composing text: shown in the focused box
                // (if any) until it's committed as a TEXT_INPUT.
                ui_ime_edit(e.edit.text, e.edit.start);
                palette.dirty = open_dialog.dirty = true; // the toolbar sees it changed itself
                consumed = true;
            } else if (e.type == SDL_EVENT_TEXT_INPUT || e.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
                ime_edit = (typeof(ime_edit)){}; // committed (or gone): no longer composing
            } else if (e.type == SDL_EVENT_KEY_DOWN && ui_ime_composing() && box_focused) {
                // While composing, keys are the IME's (Enter converts, Esc
                // cancels), even if they come through: not the box's.
                consumed = true;
            }
            if (!consumed && menu.open && e.type == SDL_EVENT_KEY_DOWN) {
                menu.open = false;
                consumed = event_key(&e) == SDLK_ESCAPE;
            }
            if (consumed) {
                // done
            } else if (palette.open && (e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_TEXT_INPUT)) {
                consumed = true;
                switch (palette_handle_event(&palette, &e)) {
                case PALETTE_ACTION_NONE: break;
                case PALETTE_ACTION_CLOSE: palette_end(&palette); break;
                case PALETTE_ACTION_RUN:
                    palette_end(&palette);
                    cmd = palette.result.cmd;
                    break;
                }
            } else if (props.active && (e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_TEXT_INPUT)) {
                consumed = true;
                if (!props_handle_key(&props, &e, out_w, out_h, pixel_ratio)) props_end(&props);
            } else if (open_dialog.active && (e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_TEXT_INPUT ||
                                              e.type == SDL_EVENT_MOUSE_BUTTON_DOWN)) {
                consumed = true;
                switch (open_dialog_handle_event(&open_dialog, &e, out_w, out_h, pixel_ratio)) {
                case OPEN_ACTION_NONE: break;
                case OPEN_ACTION_CLOSE:
                    // Esc quits from the blank tab started with, but a
                    // click beside the dialog is too easily made to: it
                    // has no document to go back to, so the dialog stays.
                    if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && tab_is_blank(tab)) break;
                    open_dialog_end(&open_dialog);
                    if (tab_is_blank(tab)) tabs_close(active_tab); // the blank tab started with: quit
                    break;
                case OPEN_ACTION_TOGGLE_RECENT:
                    if (!open_dialog.recent_mode) {
                        quick_open_begin(&open_dialog, reader, folder, false);
                    } else if (use_picker) {
                        // Ctrl+P back from recent files: the system picker takes over.
                        open_dialog_end(&open_dialog);
                        file_picker_begin(window, open_dialog.doc_path);
                    } else {
                        open_dialog_begin(&open_dialog, open_dialog.doc_path);
                    }
                    break;
                case OPEN_ACTION_OPEN_FILE:
                    if (open_document(open_dialog.result, open_dialog.where, divider, pane_min,
                                      open_dialog.error, sizeof(open_dialog.error))) {
                        described_link = nullptr; // the old document's links may be gone
                        open_dialog_end(&open_dialog);
                        tab_bar.dirty = true;
                    } else {
                        open_dialog.dirty = true; // show the error
                    }
                    break;
                }
            } else if (toolbar.focus != TOOLBAR_FIELD_NONE && (e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_TEXT_INPUT)) {
                consumed = toolbar_handle_event(&toolbar, reader, &e, fg.view.h);
                if (reader->find) tab_bar.dirty = true; // a search started: its tab is named after it
            }
            if (!consumed) switch (e.type) {
            case SDL_EVENT_QUIT: running = false; break;
            default:
                if (e.type == SINGLE_INSTANCE_EVENT) {
                    // Files from another launch. Get any open dialog out of
                    // the way first (with the blank tab, if it's the one
                    // the reader started with).
                    char *msg = e.user.data1;
                    if (strstr(msg, "open ") && open_dialog.active) {
                        open_dialog_end(&open_dialog);
                        if (tab_is_blank(tab)) tabs_close(active_tab);
                    }
                    single_instance_handle(window, msg);
                    free(msg);
                    tab_bar.dirty = true;
                }
                if (e.type == FILE_PICKER_EVENT) {
                    if (file_picker_handle(window, e.user.data1, divider, pane_min)) described_link = nullptr; // the old document's links may be gone
                    tab_bar.dirty = true;
                }
                break;
            case SDL_EVENT_WINDOW_FOCUS_GAINED:
                if (folder) folder_rescan(folder); // files may have come or gone meanwhile
                break;
            case SDL_EVENT_SYSTEM_THEME_CHANGED: theme_check = true; break;
            case SDL_EVENT_TEXT_INPUT:
                // Text no box took: / searches, as in vim and Firefox; :
                // opens the palette, as vim's command line. By the text, not
                // the key: key events don't have Shift applied (Shift+; is
                // SDLK_SEMICOLON), and the text is right on every layout
                // (/ is Shift+7 on German keyboards).
                if (strcmp(e.text.text, "/") == 0 && (reader->doc || reader->find)) cmd = CMD_FIND;
                if (strcmp(e.text.text, ":") == 0) cmd = CMD_PALETTE;
                break;
            case SDL_EVENT_MOUSE_WHEEL: {
                // The wheel's direction is the desktop's to choose: with
                // natural scrolling on (GNOME's default for touchpads) the
                // compositor sends the turn reversed and marks it FLIPPED,
                // so the content follows the fingers. Don't undo that.
                if (palette.open) {
                    palette_scroll(&palette, e.wheel.y);
                    break;
                }
                if (open_dialog.active) {
                    open_dialog_scroll(&open_dialog, e.wheel.y);
                    break;
                }
                if (props.active) {
                    float dy = e.wheel.y;
                    props_scroll(&props, -dy * 3.0f, props_layout(&props, out_w, out_h, pixel_ratio).rows);
                    break;
                }
                // Scrolls the pane under the mouse, focused or not.
                float wx, wy;
                SDL_GetMouseState(&wx, &wy);
                float px = wx * pixel_ratio, py = wy * pixel_ratio;
                if (px < (float)tree_w && py >= (float)bar_h) {
                    folder->scroll = list_clamp_scroll(folder->scroll - e.wheel.y * 3.0f, folder->visible_count,
                                                       (float)panes_area.h, pixel_ratio);
                    break;
                }
                Pane *p = pane_at(tab->root, px, py);
                if (!p) p = focus;
                Reader *r = p->reader;
                if (r->find) r->find->scroll -= e.wheel.y * 3.0f; // (clamped by find_update)
                if (!r->doc) break;
                PaneGeometry g = pane_geometry(p, win.sidebar_w, pixel_ratio);
                if (px < (float)(p->rect.x + g.side_w) && py >= (float)bar_h) {
                    float dy = e.wheel.y;
                    sidebar_scroll(r, -dy * 3.0f, (float)SDL_max(1, p->rect.h), pixel_ratio);
                    break;
                }
                // Fractional notches come from touchpads and hi-res wheels.
                float dx = e.wheel.x;
                float dy = e.wheel.y;
                bool touchpad = wheel_is_touchpad(dx, dy);
                float wheel_step = (touchpad ? TOUCHPAD_STEP_PX : WHEEL_STEP_PX) * pixel_ratio / r->scale;
                // Shift turns a vertical wheel sideways (some desktops already do this for us).
                if ((SDL_GetModState() & SDL_KMOD_SHIFT) && dy != 0.0f) { dx = -dy; dy = 0.0f; }
                r->center_x += dx * wheel_step;
                r->scroll_y -= dy * wheel_step;
            } break;
            case SDL_EVENT_MOUSE_BUTTON_DOWN: {
                float bx = (float)e.button.x * pixel_ratio;
                float by = (float)e.button.y * pixel_ratio;
                pressed_link = nullptr;

                // The palette: a click on an entry runs it, one anywhere
                // else closes it.
                if (palette.open) {
                    PaletteLayout pl = palette_layout(&palette, out_w, bar_h, pixel_ratio);
                    int i = e.button.button == SDL_BUTTON_LEFT ? palette_match_at(&palette, pl, bx, by) : -1;
                    if (i >= 0) {
                        palette_pick(&palette, i, SDL_GetModState());
                        palette_end(&palette);
                        cmd = palette.result.cmd;
                    } else if (!point_in_frect(bx, by, pl.panel)) {
                        palette_end(&palette);
                    }
                    break;
                }

                // The properties overlay: a click outside closes it.
                if (props.active) {
                    if (!point_in_rect(bx, by, props_layout(&props, out_w, out_h, pixel_ratio).panel)) props_end(&props);
                    break;
                }
                // The open menu: a left click runs an entry. A click
                // anywhere else (the menu button too) closes it; a right
                // click there goes on to open the right-click menu, if
                // it's on a document.
                if (menu.open) {
                    bool on_menu = point_in_frect(bx, by, menu_at);
                    enum menu_item item = menu_item_at(&menu, menu_at, pixel_ratio, bx, by);
                    // A heading, separator or dimmed entry leaves it open.
                    if (on_menu && (e.button.button != SDL_BUTTON_LEFT || !menu_item_enabled(&menu, item))) break;
                    menu.open = false;
                    if (!on_menu && e.button.button != SDL_BUTTON_RIGHT) break;
                    if (on_menu) {
                        // The right-click menu's entries act on the pane it was
                        // opened in (focused by the right click), if it still
                        // shows that document.
                        if (item >= MENU_COPY_CLEAN && (menu.reader != reader || reader->doc != menu.doc)) break;
                        // Entries that are commands set `cmd`, run below.
                        switch (item) {
                        case MENU_PROPERTIES: cmd = CMD_PROPERTIES; break;
                        case MENU_ABOUT:      cmd = CMD_ABOUT; break;
                        case MENU_UI_AUTO: case MENU_UI_LIGHT: case MENU_UI_DARK:
                            cmd = (enum command)(CMD_UI_THEME_AUTO + (item - MENU_UI_AUTO));
                            break;
                        case MENU_DOC_AUTO: case MENU_DOC_LIGHT: case MENU_DOC_DARK:
                            cmd = (enum command)(CMD_DOC_THEME_AUTO + (item - MENU_DOC_AUTO));
                            break;
                        case MENU_SKIN_DEFAULT: case MENU_SKIN_FAIRYTALE: case MENU_SKIN_TROPICAL:
                            cmd = (enum command)(CMD_SKIN_DEFAULT + (item - MENU_SKIN_DEFAULT));
                            break;
                        case MENU_FILE_OPEN: case MENU_FILE_TAB: case MENU_FILE_SPLIT_V: case MENU_FILE_SPLIT_H:
                            cmd = CMD_OPEN_TREE_FILE;
                            snprintf(tree_file, sizeof(tree_file), "%s", menu.file);
                            tree_where = item == MENU_FILE_OPEN    ? OPEN_HERE
                                       : item == MENU_FILE_TAB     ? OPEN_IN_NEW_TAB
                                       : item == MENU_FILE_SPLIT_V ? OPEN_IN_SPLIT_RIGHT : OPEN_IN_SPLIT_DOWN;
                            break;
                        case MENU_MATCH_OPEN: case MENU_MATCH_TAB: case MENU_MATCH_SPLIT_V: case MENU_MATCH_SPLIT_H:
                            cmd = CMD_OPEN_MATCH;
                            match_where = item == MENU_MATCH_OPEN    ? OPEN_HERE
                                        : item == MENU_MATCH_TAB     ? OPEN_IN_NEW_TAB
                                        : item == MENU_MATCH_SPLIT_V ? OPEN_IN_SPLIT_RIGHT : OPEN_IN_SPLIT_DOWN;
                            break;
                        case MENU_COPY_CLEAN: cmd = CMD_COPY; break;
                        case MENU_COPY_RAW:   cmd = CMD_COPY_RAW; break;
                        case MENU_SEARCH_SELECTION: {
                            // The selection on one line, in the search box,
                            // starting from the selection itself: Enter goes
                            // on to the next match.
                            char *text = reader_selection_text_or_log(reader, false);
                            if (!text) break;
                            char q[sizeof(reader->search.query)];
                            int n = 0;
                            bool space = false;
                            for (const char *c = text; *c; ) {
                                int rune;
                                int len = fz_chartorune(&rune, c);
                                c += len;
                                if (rune == ' ' || rune == '\n' || rune == '\t' || rune == '\r') { space = n > 0; continue; }
                                if (n + space + len >= (int)sizeof(q)) break;
                                if (space) q[n++] = ' ';
                                space = false;
                                memcpy(q + n, c - len, (size_t)len);
                                n += len;
                            }
                            q[n] = 0;
                            free(text);
                            toolbar_begin_search_edit(&toolbar, reader);
                            search_set_query(reader, q, reader_selection_top(reader));
                            toolbar.replace_on_type = true; // typing starts a new search
                        } break;
                        case MENU_LINK_OPEN: reader_follow_link(reader, menu.link); break;
                        case MENU_LINK_SPLIT_V: case MENU_LINK_SPLIT_H:
                            tab_follow_link_in_split(tab, menu.link, item == MENU_LINK_SPLIT_H ? SPLIT_H : SPLIT_V,
                                                     divider, pane_min);
                            break;
                        case MENU_LINK_COPY:
                            if (!SDL_SetClipboardText(menu.link->uri)) {
                                fprintf(stderr, "error: could not set clipboard: %s\n", SDL_GetError());
                            }
                            break;
                        case MENU_IMAGE_COPY:        reader_copy_image(reader, menu.image_at); break;
                        case MENU_BACK:              cmd = CMD_BACK; break;
                        case MENU_FORWARD:           cmd = CMD_FORWARD; break;
                        case MENU_MARK:              cmd = CMD_MARK; break;
                        case MENU_PANE_CLOSE:        cmd = CMD_CLOSE_PANE; break; // (only in a split: never the tab)
                        case MENU_PANE_CLOSE_OTHERS: cmd = CMD_CLOSE_OTHER_PANES; break;
                        default: break;
                        }
                        break;
                    }
                }

                // Mouse back/forward buttons.
                if (e.button.button == SDL_BUTTON_X1 || e.button.button == SDL_BUTTON_X2) {
                    cmd = e.button.button == SDL_BUTTON_X1 ? CMD_BACK : CMD_FORWARD;
                    break;
                }

                // Clicking a toolbar box focuses it; clicking anywhere else
                // leaves whichever box had focus (except the search box's
                // own buttons, which keep it, like Ctrl+G does).
                bool on_book_box   = point_in_frect(bx, by, tl.book_box);
                bool on_page_box   = point_in_frect(bx, by, tl.page_box);
                bool on_zoom_box   = point_in_frect(bx, by, tl.zoom_box);
                bool on_search_box = point_in_frect(bx, by, tl.search_box);
                bool on_prev       = point_in_frect(bx, by, tl.search_prev);
                bool on_next       = point_in_frect(bx, by, tl.search_next);
                bool on_zoom_out   = point_in_frect(bx, by, tl.zoom_out);
                bool on_zoom_in    = point_in_frect(bx, by, tl.zoom_in);
                if ((!on_book_box && toolbar.focus == TOOLBAR_FIELD_BOOK) ||
                    (!on_page_box && toolbar.focus == TOOLBAR_FIELD_PAGE) ||
                    (!on_zoom_box && toolbar.focus == TOOLBAR_FIELD_ZOOM) ||
                    (!on_search_box && !on_prev && !on_next && toolbar.focus == TOOLBAR_FIELD_SEARCH)) {
                    toolbar_end_edit(&toolbar);
                }

                if (by >= (float)tab_h && by < (float)bar_h) {
                    // Toolbar.
                    if (e.button.button != SDL_BUTTON_LEFT) break;
                    if (point_in_frect(bx, by, tl.sidebar_button)) { cmd = CMD_SIDEBAR; break; }
                    if (point_in_frect(bx, by, tl.menu_button)) { menu_open_toolbar(&menu, reader->doc != nullptr); break; }
                    if (reader->find && on_search_box) toolbar_begin_search_edit(&toolbar, reader);
                    if (!reader->doc) break;
                    if (point_in_frect(bx, by, tl.back))    { cmd = CMD_BACK; break; }
                    if (point_in_frect(bx, by, tl.forward)) { cmd = CMD_FORWARD; break; }
                    if (point_in_frect(bx, by, tl.mark))    { cmd = CMD_MARK; break; }
                    if (on_prev || on_next) {
                        cmd = on_prev ? CMD_FIND_PREV : CMD_FIND_NEXT;
                        toolbar.replace_on_type = false; // the box keeps focus; typing adds to the query
                        break;
                    }
                    if (on_zoom_out || on_zoom_in) {
                        cmd = on_zoom_in ? CMD_ZOOM_IN : CMD_ZOOM_OUT;
                        break;
                    }
                    char text[64];
                    if (on_book_box && toolbar.focus != TOOLBAR_FIELD_BOOK) {
                        reader_book_page(reader, reader_current_page(reader), text, sizeof(text));
                        toolbar_begin_number_edit(&toolbar, TOOLBAR_FIELD_BOOK, text);
                    }
                    if (on_page_box && toolbar.focus != TOOLBAR_FIELD_PAGE) {
                        snprintf(text, sizeof(text), "%d", reader_current_page(reader) + 1);
                        toolbar_begin_number_edit(&toolbar, TOOLBAR_FIELD_PAGE, text);
                    }
                    if (on_zoom_box && toolbar.focus != TOOLBAR_FIELD_ZOOM) {
                        snprintf(text, sizeof(text), "%d", zoom_percent(reader->zoom));
                        toolbar_begin_number_edit(&toolbar, TOOLBAR_FIELD_ZOOM, text);
                    }
                    if (on_search_box && toolbar.focus != TOOLBAR_FIELD_SEARCH) {
                        toolbar_begin_search_edit(&toolbar, reader);
                    }
                    break;
                }
                if (by < (float)tab_h) {
                    // Tab bar: left click switches; middle click, or a left
                    // click on its X, closes.
                    bool on_x = false;
                    int hit = tab_bar_hit(out_w, pixel_ratio, tab_count, bx, by, &on_x);
                    if (hit < 0) break;
                    if (e.button.button == SDL_BUTTON_LEFT && !on_x) {
                        tabs_activate(hit);
                        tab_drag = hit; // and maybe drag it somewhere else
                        SDL_CaptureMouse(true);
                    }
                    if (e.button.button == SDL_BUTTON_MIDDLE || (e.button.button == SDL_BUTTON_LEFT && on_x)) {
                        tabs_close(hit);
                        if (tab_count == 0) running = false; // closing the last tab quits
                    }
                    break;
                }

                // The folder tree: its scrollbar and edge as a sidebar's
                // (below), then its rows.
                if (tree_w > 0) {
                    SDL_FRect strip;
                    ScrollbarGeometry g = list_scrollbar(folder->scroll, folder->visible_count, 0, bar_h, tree_w,
                                                         panes_area.h, pixel_ratio, &strip);
                    bool on_bar = g.scrollable && point_in_frect(bx, by, strip);
                    bool on_edge = !on_bar && SDL_fabsf(bx - (float)tree_w) <= edge_grab;
                    if (on_bar && e.button.button == SDL_BUTTON_LEFT) {
                        bool on_thumb = by >= g.thumb_pos && by < g.thumb_pos + g.thumb_len;
                        tree_sb_grab = on_thumb ? by - g.thumb_pos : g.thumb_len / 2.0f;
                        if (!on_thumb) folder->scroll = scrollbar_scroll_at(g, by - tree_sb_grab);
                        tree_sb_dragging = true;
                        SDL_CaptureMouse(true);
                        break;
                    }
                    if (on_edge && e.button.button == SDL_BUTTON_LEFT) {
                        tree_dragging = true;
                        SDL_CaptureMouse(true);
                        break;
                    }
                    if (bx < (float)tree_w) {
                        bool left = e.button.button == SDL_BUTTON_LEFT, right = e.button.button == SDL_BUTTON_RIGHT;
                        TreeNode *node = (left || right) && !on_bar
                                       ? folder_node_at(folder, by - (float)bar_h, pixel_ratio) : nullptr;
                        if (!node || !folder_node_path(folder, node, tree_file, sizeof(tree_file))) break;
                        if (node->is_dir) {
                            if (left) folder_toggle(folder, node);
                            break;
                        }
                        bool is_here = reader->doc && strcmp(reader->path, tree_file) == 0;
                        if (right) {
                            bool shown = reader_has_doc(reader); // (with nothing to split from, it would open here)
                            menu_open_file(&menu, bx, by, tree_file, !is_here, tab_count < MAX_TABS,
                                           shown && pane_can_split(focus, SPLIT_V, divider, pane_min),
                                           shown && pane_can_split(focus, SPLIT_H, divider, pane_min));
                            break;
                        }
                        SDL_Keymod mod = SDL_GetModState();
                        tree_where = (mod & SDL_KMOD_CTRL) ? open_where_for(mod) : OPEN_HERE;
                        if (tree_where != OPEN_HERE || !is_here) cmd = CMD_OPEN_TREE_FILE;
                        break;
                    }
                }

                // Panes from here on. A divider: drag it.
                Pane *d = pane_divider_at(tab->root, bx, by, divider_grab);
                if (d) {
                    if (e.button.button == SDL_BUTTON_LEFT) {
                        divider_dragging = d;
                        SDL_CaptureMouse(true); // keep dragging if the mouse leaves the window
                    }
                    break;
                }
                // Clicking a pane focuses it, and the click still does what
                // it would there (select text, follow a link, ...).
                Pane *p = pane_at(tab->root, bx, by);
                if (!p) break;
                if (p != focus) {
                    tab->focus = focus = p;
                    reader = p->reader;
                    fg = pane_geometry(p, win.sidebar_w, pixel_ratio);
                    tab_bar.dirty = true;
                }

                // A list of matches: its scrollbar, as the folder tree's, and
                // its rows. A heading collapses or expands, a match is gone to.
                if (reader->find) {
                    Find *find = reader->find;
                    bool left = e.button.button == SDL_BUTTON_LEFT, right = e.button.button == SDL_BUTTON_RIGHT;
                    SDL_FRect strip;
                    ScrollbarGeometry g = find_scrollbar(find, p->rect, pixel_ratio, &strip);
                    if (g.scrollable && point_in_frect(bx, by, strip)) {
                        if (!left) break;
                        bool on_thumb = by >= g.thumb_pos && by < g.thumb_pos + g.thumb_len;
                        find_sb_grab = on_thumb ? by - g.thumb_pos : g.thumb_len / 2.0f;
                        if (!on_thumb) find->scroll = scrollbar_scroll_at(g, by - find_sb_grab);
                        find_sb_dragging = true;
                        SDL_CaptureMouse(true);
                        break;
                    }
                    int row = left || right ? find_row_at(find, p->rect, by, pixel_ratio) : -1;
                    if (row < 0) break;
                    find_select_row(find, row, p->rect, pixel_ratio);
                    SDL_Keymod mod = SDL_GetModState();
                    if (right) {
                        const char *path;
                        FindHit hit;
                        if (!find_selected(find, &path, &hit)) break;
                        int to_tab;
                        Pane *to_pane;
                        enum find_dest dest = find_destination(find, path, &to_tab, &to_pane);
                        menu_open_match(&menu, bx, by, dest == FIND_DEST_OPEN   ? "Go to where it's open"
                                                     : dest == FIND_DEST_FOLDER ? "Open in the folder's tab" : nullptr,
                                        tab_count < MAX_TABS, pane_can_split(p, SPLIT_V, divider, pane_min),
                                        pane_can_split(p, SPLIT_H, divider, pane_min));
                    } else if (find->sel_hit < 0) {
                        find_collapse(find, !find->job->docs[find->sel_doc].collapsed);
                    } else {
                        cmd = CMD_OPEN_MATCH;
                        match_where = (mod & SDL_KMOD_CTRL) ? open_where_for(mod) : OPEN_HERE;
                    }
                    break;
                }

                float side_edge = (float)(p->rect.x + fg.side_w);
                SDL_FRect side_strip = {};
                ScrollbarGeometry side_bar = {};
                if (fg.side_w > 0) {
                    side_bar = sidebar_scrollbar(reader, p->rect.x, fg.view.y, fg.side_w, SDL_max(1, p->rect.h),
                                                 pixel_ratio, &side_strip);
                }
                if (side_bar.scrollable && point_in_frect(bx, by, side_strip)) {
                    // The sidebar's scrollbar: as the document's (below).
                    if (e.button.button != SDL_BUTTON_LEFT) break;
                    bool on_thumb = by >= side_bar.thumb_pos && by < side_bar.thumb_pos + side_bar.thumb_len;
                    side_sb_grab = on_thumb ? by - side_bar.thumb_pos : side_bar.thumb_len / 2.0f;
                    if (!on_thumb) {
                        reader->outline_scroll = scrollbar_scroll_at(side_bar, by - side_sb_grab);
                        sidebar_clamp_scroll(reader, (float)SDL_max(1, p->rect.h), pixel_ratio);
                    }
                    side_sb_dragging = true;
                    SDL_CaptureMouse(true);
                    break;
                }
                if (fg.side_w > 0 && SDL_fabsf(bx - side_edge) <= edge_grab && e.button.button == SDL_BUTTON_LEFT) {
                    side_dragging = true;
                    SDL_CaptureMouse(true); // keep resizing if the mouse leaves the window
                    break;
                }
                if (bx < side_edge) {
                    // Sidebar: jump to an entry or expand/collapse it.
                    if (e.button.button == SDL_BUTTON_LEFT && reader->doc) {
                        sidebar_click(reader, bx - (float)p->rect.x, by - (float)fg.view.y, (float)SDL_max(1, p->rect.h), pixel_ratio);
                    }
                    break;
                }
                if (fg.hb_h > 0 && by >= (float)fg.hb_y) {
                    // Horizontal scrollbar (or the corner right of it, which
                    // does nothing): as the vertical one below.
                    if (e.button.button != SDL_BUTTON_LEFT || !reader->doc || bx >= (float)fg.sb_x) break;
                    ScrollbarGeometry g = hscrollbar_geometry(reader, (float)fg.view.x, (float)fg.view.w, pixel_ratio);
                    if (!g.scrollable) break;
                    bool on_thumb = bx >= g.thumb_pos && bx < g.thumb_pos + g.thumb_len;
                    hb_grab = on_thumb ? bx - g.thumb_pos : g.thumb_len / 2.0f;
                    if (!on_thumb) hscrollbar_drag_to(reader, g, bx - hb_grab);
                    hb_dragging = true;
                    SDL_CaptureMouse(true);
                    break;
                }
                if (bx >= (float)fg.sb_x) {
                    // Scrollbar: grab the thumb where it was clicked, or, on the
                    // track, jump so the thumb is centered on the click. Either
                    // way the button now drags the thumb until released.
                    if (e.button.button != SDL_BUTTON_LEFT || !reader->doc) break;
                    ScrollbarGeometry g = scrollbar_geometry(reader, (float)fg.view.y, (float)fg.view.h, pixel_ratio);
                    if (!g.scrollable) break;
                    bool on_thumb = by >= g.thumb_pos && by < g.thumb_pos + g.thumb_len;
                    sb_start = reader_view_pos(reader); // recorded on release if we went far
                    sb_grab = on_thumb ? by - g.thumb_pos : g.thumb_len / 2.0f;
                    if (!on_thumb) scrollbar_drag_to(reader, g, by - sb_grab);
                    sb_dragging = true;
                    SDL_CaptureMouse(true);
                    break;
                }
                if (e.button.button == SDL_BUTTON_RIGHT && reader->doc && !reader->selecting && !panning) {
                    // The right-click menu (see menu.c). Outside the
                    // selection, the selection goes first, as in a browser.
                    bool on_page = false;
                    TextPos pos = reader_hit_test(reader, bx - (float)fg.view.x, by - (float)fg.view.y, fg.view.w, &on_page);
                    if (reader->has_selection && !(on_page && reader_selection_contains(reader, pos))) {
                        reader->has_selection = false;
                    }
                    char *selected = reader_selection_text_or_log(reader, false);
                    if (selected && !selected[0]) { free(selected); selected = nullptr; }
                    fz_link *link = on_page ? reader_link_at(reader, pos) : nullptr;
                    bool image = on_page && reader_has_image_at(reader, pos);
                    menu_open_context(&menu, bx, by, reader, selected, link, image ? &pos : nullptr,
                                      tab->root->split != SPLIT_NONE);
                    free(selected);
                    break;
                }
                if (e.button.button == SDL_BUTTON_LEFT && reader->doc) {
                    bool on_page = false;
                    TextPos pos = reader_hit_test(reader, bx - (float)fg.view.x, by - (float)fg.view.y, fg.view.w, &on_page);
                    // A link is followed on release if the mouse didn't move.
                    if (on_page && e.button.clicks == 1) pressed_link = reader_link_at(reader, pos);
                    // Off the text (a margin, between lines, beside or
                    // between the pages), a drag pans instead of selecting.
                    if (!on_page || !reader_text_at(reader, pos)) {
                        panning = true;
                        pan_moved = false;
                        pan_x = bx;
                        pan_y = by;
                        SDL_CaptureMouse(true); // keep panning if dragged outside the window
                        break;
                    }
                    // On text: select. Double click: words; triple (or
                    // more): lines.
                    enum select_mode mode = e.button.clicks >= 3 ? SELECT_LINES
                                          : e.button.clicks == 2 ? SELECT_WORDS : SELECT_CHARS;
                    reader->sel_mode = mode;
                    reader->sel_anchor = pos;
                    reader->sel_head = pos;
                    reader->selecting = true;
                    reader->has_selection = true;
                    SDL_CaptureMouse(true); // keep getting motion if dragged outside the window
                }
            } break;
            case SDL_EVENT_MOUSE_BUTTON_UP:
                if (e.button.button == SDL_BUTTON_LEFT && tab_drag >= 0) {
                    tab_drag = -1;
                    SDL_CaptureMouse(false);
                }
                if (e.button.button == SDL_BUTTON_LEFT && divider_dragging) {
                    divider_dragging = nullptr;
                    SDL_CaptureMouse(false);
                }
                if (e.button.button == SDL_BUTTON_LEFT && side_dragging) {
                    side_dragging = false;
                    SDL_CaptureMouse(false);
                }
                if (e.button.button == SDL_BUTTON_LEFT && (tree_dragging || tree_sb_dragging)) {
                    tree_dragging = tree_sb_dragging = false;
                    SDL_CaptureMouse(false);
                }
                if (e.button.button == SDL_BUTTON_LEFT && find_sb_dragging) {
                    find_sb_dragging = false;
                    SDL_CaptureMouse(false);
                }
                if (e.button.button == SDL_BUTTON_LEFT && side_sb_dragging) {
                    side_sb_dragging = false;
                    SDL_CaptureMouse(false);
                }
                if (e.button.button == SDL_BUTTON_LEFT && hb_dragging) {
                    hb_dragging = false;
                    SDL_CaptureMouse(false);
                }
                if (e.button.button == SDL_BUTTON_LEFT && sb_dragging) {
                    sb_dragging = false;
                    SDL_CaptureMouse(false);
                    // A scrollbar move of more than half a screen counts as a jump.
                    if (SDL_fabsf(reader->scroll_y - sb_start.scroll_y) > 0.5f * (float)fg.view.h / reader->scale) {
                        reader_remember(reader, sb_start);
                    }
                }
                // A click without a drag on the page just clears the
                // selection (but a double/triple click on text selects
                // even without one), and follows a link if it's on one.
                bool clicked = false;
                TextPos up_pos = {};
                if (e.button.button == SDL_BUTTON_LEFT && (reader->selecting || panning)) {
                    up_pos = reader_hit_test(reader, (float)e.button.x * pixel_ratio - (float)fg.view.x,
                                             (float)e.button.y * pixel_ratio - (float)fg.view.y, fg.view.w, nullptr);
                    SDL_CaptureMouse(false);
                }
                if (e.button.button == SDL_BUTTON_LEFT && panning) {
                    panning = false;
                    clicked = !pan_moved;
                }
                if (e.button.button == SDL_BUTTON_LEFT && reader->selecting) {
                    reader->sel_head = up_pos;
                    reader->selecting = false;
                    clicked = reader->sel_mode == SELECT_CHARS &&
                              reader->sel_anchor.page == reader->sel_head.page &&
                              reader->sel_anchor.p.x == reader->sel_head.p.x &&
                              reader->sel_anchor.p.y == reader->sel_head.p.y;
                }
                if (clicked) {
                    reader->has_selection = false;
                    if (pressed_link && reader_link_at(reader, up_pos) == pressed_link) {
                        // Ctrl+click: its destination in a new pane to the
                        // right (Ctrl+Shift: below).
                        SDL_Keymod mod = SDL_GetModState();
                        if (mod & SDL_KMOD_CTRL) {
                            tab_follow_link_in_split(tab, pressed_link, (mod & SDL_KMOD_SHIFT) ? SPLIT_H : SPLIT_V,
                                                     divider, pane_min);
                        } else {
                            reader_follow_link(reader, pressed_link);
                        }
                    }
                }
                pressed_link = nullptr;
                break;
            case SDL_EVENT_KEY_DOWN: {
                SDL_Keycode key = event_key(&e);
                // Keys that are commands (see palette.c) set `cmd`, run below.
                if (e.key.mod & SDL_KMOD_CTRL) {
                    bool shift = e.key.mod & SDL_KMOD_SHIFT;
                    switch (key) {
                    case SDLK_Q: cmd = CMD_QUIT; break;
                    case SDLK_C: cmd = shift ? CMD_COPY_RAW : CMD_COPY; break;
                    case SDLK_O: cmd = CMD_OPEN; break;
                    case SDLK_G: cmd = shift ? CMD_FIND_PREV : CMD_FIND_NEXT; break;
                    case SDLK_F: cmd = !shift || reader->find ? CMD_FIND : folder ? CMD_SEARCH_FOLDER : CMD_SEARCH_OPEN; break;
                    case SDLK_D: cmd = CMD_PROPERTIES; break;
                    case SDLK_R: cmd = CMD_RELOAD; break;
                    case SDLK_T: cmd = shift ? CMD_REOPEN_CLOSED : CMD_NEW_TAB; break;
                    case SDLK_K: cmd = CMD_PALETTE; break;
                    case SDLK_P: cmd = shift ? CMD_PALETTE : CMD_QUICK_OPEN; break; // as in VS Code
                    // Split: Ctrl+Enter to the right, Ctrl+Shift+Enter below.
                    // In a list of matches: the selected one, in the new pane.
                    case SDLK_RETURN: case SDLK_KP_ENTER:
                        cmd = reader->find ? CMD_OPEN_MATCH : shift ? CMD_SPLIT_DOWN : CMD_SPLIT_RIGHT;
                        match_where = shift ? OPEN_IN_SPLIT_DOWN : OPEN_IN_SPLIT_RIGHT;
                        break;
                    case SDLK_W:        cmd = CMD_CLOSE_PANE; break;
                    case SDLK_TAB:      if (!shift) tabs_cycle(); break;
                    case SDLK_PAGEDOWN: cmd = CMD_NEXT_TAB; break;
                    case SDLK_PAGEUP:   cmd = CMD_PREV_TAB; break;
                    // Ctrl++ is Ctrl+Shift+= on most layouts, which arrives as SDLK_EQUALS.
                    case SDLK_EQUALS: case SDLK_PLUS: case SDLK_KP_PLUS: cmd = CMD_ZOOM_IN; break;
                    case SDLK_MINUS: case SDLK_KP_MINUS:                 cmd = CMD_ZOOM_OUT; break;
                    case SDLK_0: case SDLK_KP_0:                         cmd = CMD_ZOOM_RESET; break;
                    }
                    break;
                }
                if (e.key.mod & SDL_KMOD_ALT) {
                    // Alt+1..8: that tab; Alt+9: the last tab, as in Firefox. By
                    // scancode, so the digit row works where digits need Shift (AZERTY).
                    SDL_Scancode sc = e.key.scancode;
                    if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_9) {
                        int t = sc == SDL_SCANCODE_9 ? tab_count - 1 : (int)(sc - SDL_SCANCODE_1);
                        if (t < tab_count) tabs_activate(t);
                    }
                    // Back / forward through jumps, like a browser.
                    if (key == SDLK_LEFT)  cmd = CMD_BACK;
                    if (key == SDLK_RIGHT) cmd = CMD_FORWARD;
                    if (key == SDLK_X)     cmd = CMD_PALETTE; // as Emacs's M-x
                    break;
                }
                if (reader->find) {
                    // A list of matches: move in it, collapse and expand, go to one.
                    Find *find = reader->find;
                    int row = find_selected_row(find), move = 0;
                    int page = SDL_max(1, sidebar_rows_fit((float)find_list_rect(focus->rect, pixel_ratio).h, pixel_ratio) - 1);
                    bool is_list_key = true;
                    switch (key) {
                    case SDLK_DOWN: case SDLK_J: move = 1; break;
                    case SDLK_UP:   case SDLK_K: move = -1; break;
                    case SDLK_PAGEDOWN: move = page; break;
                    case SDLK_PAGEUP:   move = -page; break;
                    case SDLK_SPACE: move = (e.key.mod & SDL_KMOD_SHIFT) ? -page : page; break;
                    case SDLK_HOME: move = -row; break;
                    case SDLK_END:  move = find->row_count; break;
                    case SDLK_LEFT:  case SDLK_H: find_collapse(find, true); break;
                    case SDLK_RIGHT: case SDLK_L: if (find->sel_hit < 0) find_collapse(find, false); break;
                    case SDLK_RETURN: case SDLK_KP_ENTER: if (row >= 0) cmd = CMD_OPEN_MATCH; break;
                    default: is_list_key = false; break; // the rest are as anywhere
                    }
                    if (move != 0) find_select_row(find, row + move, focus->rect, pixel_ratio);
                    if (is_list_key) break;
                }
                switch (key) {
                case SDLK_F3: cmd = (e.key.mod & SDL_KMOD_SHIFT) ? CMD_FIND_PREV : CMD_FIND_NEXT; break;
                case SDLK_F5: cmd = CMD_RELOAD; break;
                case SDLK_F12: cmd = CMD_SIDEBAR; break;
                case SDLK_I: cmd = CMD_DOC_THEME_TOGGLE; break;
                // Zoom without Ctrl too. + is Shift+= on most layouts (SDLK_EQUALS).
                case SDLK_EQUALS: case SDLK_PLUS: case SDLK_KP_PLUS:
                    if (reader->doc) cmd = CMD_ZOOM_IN;
                    break;
                case SDLK_MINUS: case SDLK_KP_MINUS:
                    if (reader->doc) cmd = CMD_ZOOM_OUT;
                    break;
                // J/K and H/L are vim's Down/Up and Left/Right; N / Shift+N
                // are next / previous match.
                case SDLK_DOWN: case SDLK_J: reader->scroll_y += step; break;
                case SDLK_UP:   case SDLK_K: reader->scroll_y -= step; break;
                case SDLK_N: cmd = (e.key.mod & SDL_KMOD_SHIFT) ? CMD_FIND_PREV : CMD_FIND_NEXT; break;
                case SDLK_PAGEDOWN: reader->scroll_y += screen; break;
                case SDLK_PAGEUP:   reader->scroll_y -= screen; break;
                case SDLK_SPACE: reader->scroll_y += (e.key.mod & SDL_KMOD_SHIFT) ? -screen : screen; break;
                // Sideways when the pages are wider than the pane (the
                // horizontal scrollbar is showing), otherwise by page.
                case SDLK_RIGHT: case SDLK_L:
                    if (fg.hb_h > 0) reader->center_x += step;
                    else cmd = CMD_NEXT_PAGE;
                    break;
                case SDLK_LEFT: case SDLK_H:
                    if (fg.hb_h > 0) reader->center_x -= step;
                    else cmd = CMD_PREV_PAGE;
                    break;
                case SDLK_M: cmd = CMD_MARK; break;
                case SDLK_HOME: cmd = CMD_FIRST_PAGE; break;
                case SDLK_END:  cmd = CMD_LAST_PAGE; break;
                }
            } break;
            }

            // Run the command a key, the palette, a menu or a toolbar
            // button asked for, in the focused pane. Each of those only
            // says which; how it's done is here, once.
            switch (cmd) {
            case CMD_NONE: break;
            case CMD_PALETTE:
                toolbar_end_edit(&toolbar);
                palette_begin(&palette, reader, folder, tab->root->split != SPLIT_NONE, tab_count, fg.hb_h > 0);
                // Alt+X's text event, if the desktop sends one, isn't typed into it.
                if (e.type == SDL_EVENT_KEY_DOWN && event_key(&e) == SDLK_X) palette.skip_text = "x";
                break;
            case CMD_QUIT: running = false; break;
            case CMD_COPY:     reader_copy_selection(reader, false); break;
            case CMD_COPY_RAW: reader_copy_selection(reader, true); break;
            case CMD_OPEN: case CMD_NEW_TAB: // the same: the file opens in a new tab unless Enter says otherwise
                if (use_picker) file_picker_begin(window, reader->path);
                else open_dialog_begin(&open_dialog, reader->path);
                break;
            case CMD_OPEN_FOLDER: file_picker_begin_folder(window, reader->path); break;
            case CMD_OPEN_RECENT_FOLDER: tabs_open_folder(window, palette.result.path); break;
            case CMD_FIND_IN_FOLDER: if (folder) quick_open_begin(&open_dialog, reader, folder, true); break;
            case CMD_OPEN_TREE_FILE: {
                char err[512] = "";
                if (open_document(tree_file, tree_where, divider, pane_min, err, sizeof(err))) {
                    toolbar.drawn[0] = 0; // its key has the document's address, which may be reused
                    described_link = nullptr;
                    tab_bar.dirty = true;
                } else {
                    fprintf(stderr, "error: could not open '%s': %s\n", tree_file, err);
                    snprintf(notice_text, sizeof(notice_text), "Could not open %.45s", strrchr(tree_file, '/') + 1);
                    notice_until = SDL_GetTicks() + NOTICE_MS;
                }
            } break;
            case CMD_SEARCH_FOLDER: case CMD_SEARCH_OPEN: {
                if (cmd == CMD_SEARCH_FOLDER && !folder) break;
                int i = find_add_tab(reader, cmd == CMD_SEARCH_FOLDER ? folder->path : "");
                if (i < 0) {
                    snprintf(notice_text, sizeof(notice_text), "Too many tabs to open another");
                    notice_until = SDL_GetTicks() + NOTICE_MS;
                    break;
                }
                tabs_activate(i);
                edit_search = true;
            } break;
            case CMD_OPEN_MATCH: {
                const char *path;
                FindHit hit;
                if (!reader->find || !find_selected(reader->find, &path, &hit)) break;
                char err[512] = "";
                if (find_open_selected(reader, match_where, divider, pane_min, err, sizeof(err))) {
                    toolbar.drawn[0] = 0; // its key has the document's address, which may be reused
                    described_link = nullptr;
                    tab_bar.dirty = true;
                } else {
                    fprintf(stderr, "error: could not open '%s': %s\n", path, err);
                    snprintf(notice_text, sizeof(notice_text), "Could not open %.45s", strrchr(path, '/') + 1);
                    notice_until = SDL_GetTicks() + NOTICE_MS;
                }
            } break;
            case CMD_FOLDER_TREE: if (folder) folder->hidden = !folder->hidden; break;
            case CMD_QUICK_OPEN: quick_open_begin(&open_dialog, reader, folder, false); break;
            case CMD_OPEN_RECENT_FILE: {
                char err[512] = "";
                if (open_document(palette.result.path, palette.where, divider, pane_min, err, sizeof(err))) {
                    described_link = nullptr; // the old document's links may be gone
                    tab_bar.dirty = true;
                } else {
                    fprintf(stderr, "error: could not open '%s': %s\n", palette.result.path, err);
                    snprintf(notice_text, sizeof(notice_text), "Could not open %.45s", palette.result.name);
                    notice_until = SDL_GetTicks() + NOTICE_MS;
                }
            } break;
            case CMD_FIND:      if (reader->doc || reader->find) toolbar_begin_search_edit(&toolbar, reader); break;
            case CMD_FIND_NEXT: case CMD_FIND_PREV: {
                int dir = cmd == CMD_FIND_NEXT ? 1 : -1;
                if (reader->find) find_step(reader->find, dir, focus->rect, pixel_ratio);
                else search_move(reader, dir);
            } break;
            case CMD_PROPERTIES: if (reader->doc) props_begin(&props, reader); break;
            case CMD_ABOUT:      about_begin(&props, renderer); break;
            case CMD_RELOAD:
                if (reader->find) {
                    find_again(reader);
                } else if (reader->doc) {
                    char err[512] = "";
                    bool ok = reload_document(reader->path, err, sizeof(err));
                    toolbar.drawn[0] = 0; // its key has the document's address, which may be reused
                    described_link = nullptr;
                    if (ok) snprintf(notice_text, sizeof(notice_text), "Reloaded %.50s", tab_title(reader));
                    else    snprintf(notice_text, sizeof(notice_text), "Could not reload %.44s", tab_title(reader));
                    notice_until = SDL_GetTicks() + NOTICE_MS;
                } else if (tab_reopen_missing(tab)) {
                    // The whole tab: a drive plugged in brings back all of its panes.
                    described_link = nullptr;
                    tab_bar.dirty = true;
                } else if (reader->missing && history_host(reader->path)) {
                    // Lent until logout: choose it again (see file_picker_regrant).
                    file_picker_regrant(window, reader, history_host(reader->path));
                } else if (reader->missing) {
                    snprintf(notice_text, sizeof(notice_text), "Still can't open %.40s", tab_title(reader));
                    notice_until = SDL_GetTicks() + NOTICE_MS;
                }
                break;
            case CMD_REOPEN_CLOSED:
                if (!tabs_reopen_closed()) {
                    snprintf(notice_text, sizeof(notice_text), closed_count > 0 ? "Too many tabs to reopen one"
                                                                                : "Nothing closed to reopen");
                    notice_until = SDL_GetTicks() + NOTICE_MS;
                }
                break;
            case CMD_SPLIT_RIGHT: tab_split(tab, SPLIT_V, divider, pane_min); break;
            case CMD_SPLIT_DOWN:  tab_split(tab, SPLIT_H, divider, pane_min); break;
            case CMD_CLOSE_PANE: // with the tab's last pane, the tab; with the last tab, quit
                if (tab_close_pane(tab)) break;
                [[fallthrough]];
            case CMD_CLOSE_TAB:
                tabs_close(active_tab);
                if (tab_count == 0) running = false;
                break;
            case CMD_CLOSE_OTHER_PANES: tab_close_other_panes(tab); break;
            case CMD_NEXT_TAB: tabs_activate((active_tab + 1) % tab_count); break;
            case CMD_PREV_TAB: tabs_activate((active_tab - 1 + tab_count) % tab_count); break;
            case CMD_LAST_USED_TAB: tabs_cycle(); tabs_end_cycle(); break;
            case CMD_ZOOM_IN:    reader_set_zoom(reader, zoom_step(reader->zoom, +1), fg.view.h); break;
            case CMD_ZOOM_OUT:   reader_set_zoom(reader, zoom_step(reader->zoom, -1), fg.view.h); break;
            case CMD_ZOOM_RESET: reader_set_zoom(reader, ZOOM_DEFAULT, fg.view.h); break;
            case CMD_BACK:    if (reader->doc) reader_history_go(reader, -1); break;
            case CMD_FORWARD: if (reader->doc) reader_history_go(reader, +1); break;
            case CMD_MARK:
                if (!reader->doc) break;
                reader_mark(reader);
                snprintf(notice_text, sizeof(notice_text), "Marked: Back (Alt+Left) returns here");
                notice_until = SDL_GetTicks() + NOTICE_MS;
                break;
            case CMD_FIRST_PAGE: reader_jump(reader, 0.0f); break;
            case CMD_LAST_PAGE:  reader_jump(reader, SDL_max(0.0f, reader->doc_h - (float)fg.view.h / reader->scale)); break;
            case CMD_NEXT_PAGE:  if (reader->doc) reader_goto_page(reader, reader_current_page(reader) + 1); break;
            case CMD_PREV_PAGE:  if (reader->doc) reader_goto_page(reader, reader_current_page(reader) - 1); break;
            case CMD_GOTO_PAGE: {
                if (!reader->doc) break;
                char text[32];
                snprintf(text, sizeof(text), "%d", reader_current_page(reader) + 1);
                toolbar_begin_number_edit(&toolbar, TOOLBAR_FIELD_PAGE, text);
            } break;
            case CMD_GOTO_PAGE_N:
                if (reader->doc) reader_jump(reader, reader->page_top[SDL_clamp(palette.result.page, 0, reader->page_count - 1)]);
                break;
            case CMD_SIDEBAR: if (!reader->find) reader->sidebar_open = !reader->sidebar_open; break;
            case CMD_DOC_THEME_TOGGLE: case CMD_DOC_THEME_AUTO: case CMD_DOC_THEME_LIGHT: case CMD_DOC_THEME_DARK:
                // I: light <-> dark (from Auto, the opposite of what it shows).
                theme_doc_mode = cmd != CMD_DOC_THEME_TOGGLE ? (enum theme_mode)(cmd - CMD_DOC_THEME_AUTO)
                               : doc_theme.dark ? THEME_MODE_LIGHT : THEME_MODE_DARK;
                settings_save();
                theme_check = true;
                if (cmd == CMD_DOC_THEME_TOGGLE) { // (the others say what they set)
                    snprintf(notice_text, sizeof(notice_text), "Document theme: %s",
                             theme_doc_mode == THEME_MODE_DARK ? "Dark" : "Light");
                    notice_until = SDL_GetTicks() + NOTICE_MS;
                }
                break;
            case CMD_UI_THEME_AUTO: case CMD_UI_THEME_LIGHT: case CMD_UI_THEME_DARK:
                theme_ui_mode = (enum theme_mode)(cmd - CMD_UI_THEME_AUTO);
                settings_save();
                theme_check = true;
                break;
            case CMD_SKIN_DEFAULT: case CMD_SKIN_FAIRYTALE: case CMD_SKIN_TROPICAL:
                theme_skin = (enum skin)(cmd - CMD_SKIN_DEFAULT);
                settings_save();
                theme_check = true;
                break;
            case CMD_HONK: goose_flight_start(); break;
            case CMD_COUNT: break;
            }

            // Switched tabs, split or closed a pane, or the pane got another
            // document: drags and edits in progress belonged to what was
            // there (and may be gone).
            if (tab_count > 0 && (tab_count != tabs_before || active_tab != active_before ||
                                  pane_count(tabs[active_tab].root) != panes_before ||
                                  (tabs[active_tab].focus->reader == reader_before && reader_before->doc != doc_before))) {
                tab_bar.dirty = true;
                for (int i = 0; i < tab_count; i++) {
                    for (Pane *p = pane_first_leaf(tabs[i].root); p; p = pane_next_leaf(p)) p->reader->selecting = false;
                }
                if (tab_count != tabs_before) tab_drag = -1; // the dragged tab may be gone
                if (tab_drag < 0) SDL_CaptureMouse(false); // (pressing a tab to drag switches to it)
                sb_dragging = false;
                hb_dragging = false;
                side_sb_dragging = false;
                find_sb_dragging = false;
                side_dragging = false;
                tree_sb_dragging = false;
                tree_dragging = false;
                panning = false;
                divider_dragging = nullptr;
                toolbar_end_edit(&toolbar);
                toolbar.drawn[0] = 0; // its key has the document's address, which may be reused
                pressed_link = nullptr;
                described_link = nullptr;
                if (!menu.for_toolbar) menu.open = false; // it was about what was there
                palette_end(&palette); // so was this
            }
            if (edit_search) toolbar_begin_search_edit(&toolbar, tabs[active_tab].focus->reader);
        } while (SDL_PollEvent(&e));

        // A theme setting or the desktop's preference changed: whatever was
        // drawn ahead of time is in the old colors.
        if (theme_check) {
            theme_check = false;
            ThemeChange c = theme_update();
            if (c.ui) {
                theme_sync_title_bar(theme.dark);
                // libdecor repaints the title bar when the title changes,
                // so change it; the real title is set again next frame.
                SDL_SetWindowTitle(window, "");
                shown_title[0] = 0;
                tab_bar.dirty = true;
                toolbar.drawn[0] = 0;
                menu.drawn[0] = 0;
                props.dirty = true;
                open_dialog.dirty = true;
                palette.dirty = true;
            }
            for (int i = 0; i < tab_count; i++) {
                if (c.ui && tabs[i].folder) tabs[i].folder->drawn.drawn[0] = 0;
                for (Pane *p = pane_first_leaf(tabs[i].root); p; p = pane_next_leaf(p)) {
                    if (c.doc) p->reader->render_gen++; // shown in the old colors until redone
                    if (c.ui) p->sidebar.drawn[0] = 0;
                }
            }
        }
    }

    find_quit();
    folder_quit();
    single_instance_stop(); // new launches start their own reader from now on
    session_save(win);
    for (int i = 0; i < tab_count; i++) {
        for (Pane *p = pane_first_leaf(tabs[i].root); p; p = pane_next_leaf(p)) history_remember(p->reader);
    }
    history_save();

    // The OS reclaims everything on exit; only drop the docs/contexts so mupdf
    // can flush anything it cares about.
    for (int i = 0; i < tab_count; i++) {
        for (Pane *p = pane_first_leaf(tabs[i].root); p; p = pane_next_leaf(p)) {
            if (p->reader->ctx) {
                fz_drop_document(p->reader->ctx, p->reader->doc);
                fz_drop_context(p->reader->ctx);
            }
        }
    }
    SDL_Quit();
    return 0;
}
