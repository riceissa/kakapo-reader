// File history: where you were in every document you've read, so reopening
// one (double click, Ctrl+O, Ctrl+P, the command line) comes back at the
// same page, zoom and sidebar state, like SumatraPDF. Also the list behind
// Ctrl+P (quick open: recent files). #included from main.c, after session.c.
//
// Lives next to the session, at $XDG_STATE_HOME/kakapo-reader/history.
// Plain text, one line per file, most recent first:
//
//   file <last opened, unix time in ms> <zoom %> <page> <y offset in page, pt> <center x, pt> sidebar=<0/1> [book=<n>] <path>
//
// book=<n> is there if the user numbered the book's pages (see toolbar.c):
// book page = PDF page + n.
//
// In a Flatpak, files come through the document portal as
// /run/user/<uid>/doc/<id>/<name>, and the ones the file manager hands over
// get a new <id> after every logout (flatpak run --file-forwarding adds
// them to the portal for the session only; the file chooser's stay). So
// such a file line is followed by
//
//   host <the file's real path, outside the sandbox>
//
// (from the portal's xattr), and a file is found by that as well: reopened
// under a new <id>, it comes back where it was, and its entry takes the new
// path (the old one is dead). A tab left on such a file at logout can't be
// reopened by the reader on its own (the sandbox can't see the real file):
// it's kept as a missing one whose note names the real path, and Ctrl+R
// opens the picker there to choose the file again (file_picker_regrant).
//
// Before the files come the folders opened with the palette's "Open
// folder…", most recent first, at most HISTORY_MAX_FOLDERS of them:
//
//   folder <path>
//
// The palette lists them: in a Flatpak, the file chooser's access to a
// folder lasts, so it needn't be asked for again.
//
// Updated when a document is closed (tab closed, replaced by another, quit)
// and when one is opened, and the places of open documents a moment after
// each change (see save_places in main.c). Tabs restored from the session use the session's
// positions, which are newer. Keeps the HISTORY_MAX_FILES most recent.

#include <sys/xattr.h>
#include <time.h>

constexpr int HISTORY_MAX_FILES = 1000;
constexpr int HISTORY_MAX_FOLDERS = 10;

typedef struct {
    char   *path;
    char   *host;        // the real path behind a document portal path, or nullptr
    int64_t last_opened; // unix time, milliseconds (seconds tie too easily)
    int     zoom_pct;
    int     page;
    float   offset, center_x;
    bool    sidebar_open;
    bool    has_book_offset;
    int     book_offset;
} HistoryEntry;

static HistoryEntry *history;
static int  history_count, history_cap;
static bool history_loaded;

static char *history_folders[HISTORY_MAX_FOLDERS]; // most recent first; no '/' at the end
static int   history_folder_count;

static bool history_path(char *out, size_t size, bool create) {
    char session[PATH_MAX];
    if (!session_path(session, sizeof(session), create)) return false;
    char *slash = strrchr(session, '/');
    if (!slash) return false;
    *slash = 0;
    int n = snprintf(out, size, "%s/history", session);
    return n > 0 && (size_t)n < size;
}

// The real path of a file the document portal handed us (a Flatpak gets
// /run/user/<uid>/doc/<id>/<name>), into `out`. False for other files.
static bool portal_host_path(const char *path, char *out, size_t size) {
    ssize_t n = getxattr(path, "user.document-portal.host-path", out, size - 1);
    if (n <= 0) return false;
    out[n] = 0;
    return out[0] == '/' && path_is_one_line(out); // it goes on a line of its own
}

static HistoryEntry *history_find_path(const char *path) {
    for (int i = 0; i < history_count; i++) {
        if (strcmp(history[i].path, path) == 0) return &history[i];
    }
    return nullptr;
}

// The entry for path: the same path, or else the same file behind a
// document portal path.
static HistoryEntry *history_find(const char *path) {
    HistoryEntry *h = history_find_path(path);
    if (h) return h;
    char host[PATH_MAX];
    if (!portal_host_path(path, host, sizeof(host))) return nullptr;
    for (int i = 0; i < history_count; i++) {
        if (history[i].host && strcmp(history[i].host, host) == 0) return &history[i];
    }
    return nullptr;
}

static void history_load(void) {
    if (history_loaded) return;
    history_loaded = true;
    char path[PATH_MAX];
    if (!history_path(path, sizeof(path), true)) return;
    Arena scratch = {};
    Str text;
    if (!str_read_file(&scratch, path, &text)) return; // no history yet

    bool last_kept = false; // a "host" line belongs to the file line before it
    while (text.len > 0) {
        Str line = str_chop_line(&text);
        Str host = line;
        if (str_chop_prefix(&host, S("host ")) && str_starts_with(host, S("/"))) {
            if (last_kept && !history[history_count - 1].host) history[history_count - 1].host = str_dup(host);
            continue;
        }
        last_kept = false;
        if (str_chop_prefix(&line, S("folder "))) {
            line = str_trim_left(line);
            if (line.len > 0 && history_folder_count < HISTORY_MAX_FOLDERS) {
                history_folders[history_folder_count++] = str_dup(line);
            }
            continue;
        }
        int64_t last;
        int zoom_pct, page, sidebar, book = 0;
        float offset, center_x;
        if (!str_chop_prefix(&line, S("file ")) || !str_chop_int64(&line, &last) || !str_chop_int(&line, &zoom_pct) ||
            !str_chop_int(&line, &page) || !str_chop_float(&line, &offset) || !str_chop_float(&line, &center_x)) {
            continue; // comment, blank or damaged line
        }
        line = str_trim_left(line);
        if (!str_chop_prefix(&line, S("sidebar=")) || !str_chop_int(&line, &sidebar)) continue;
        line = str_trim_left(line);
        bool has_book = str_chop_prefix(&line, S("book="));
        if (has_book && !str_chop_int(&line, &book)) continue;
        Str file = str_trim_left(line); // the rest of the line (it may have spaces)
        if (file.len == 0) continue;
        char *file_c = str_dup(file);
        if (history_find_path(file_c)) { // keep the first (most recent)
            free(file_c);
            continue;
        }
        if (history_count == history_cap) {
            history_cap = history_cap ? history_cap * 2 : 256;
            history = realloc(history, history_cap * sizeof(*history));
        }
        history[history_count++] = (HistoryEntry){
            .path = file_c, .last_opened = last, .zoom_pct = zoom_pct, .page = page,
            .offset = offset, .center_x = center_x, .sidebar_open = sidebar != 0,
            .has_book_offset = has_book, .book_offset = book,
        };
        last_kept = true;
    }
    arena_release(&scratch);
}

// The real path behind document portal path `path`, as recorded while it
// was open, or nullptr. For a portal path that's gone (see the missing
// note and file_picker_regrant), whose real path can't be read anymore.
// Belongs to the history.
static const char *history_host(const char *path) {
    history_load();
    const HistoryEntry *h = history_find_path(path);
    return h ? h->host : nullptr;
}

static int compare_history(const void *a, const void *b) {
    const HistoryEntry *x = a, *y = b;
    return (x->last_opened < y->last_opened) - (x->last_opened > y->last_opened); // newest first
}

static void history_save(void) {
    if (!history_loaded) return; // nothing changed
    static SavedText saved;
    char path[PATH_MAX];
    if (!history_path(path, sizeof(path), true)) return;

    qsort(history, history_count, sizeof(*history), compare_history);
    if (history_count > HISTORY_MAX_FILES) {
        for (int i = HISTORY_MAX_FILES; i < history_count; i++) {
            free(history[i].path);
            free(history[i].host);
        }
        history_count = HISTORY_MAX_FILES;
    }

    char  *text = nullptr;
    size_t len  = 0;
    FILE *f = open_memstream(&text, &len);
    if (!f) return;
    fprintf(f, "# kakapo-reader file history, most recent first\n");
    for (int i = 0; i < history_folder_count; i++) fprintf(f, "folder %s\n", history_folders[i]);
    for (int i = 0; i < history_count; i++) {
        const HistoryEntry *h = &history[i];
        char book[32] = "";
        if (h->has_book_offset) snprintf(book, sizeof(book), "book=%d ", h->book_offset);
        fprintf(f, "file %lld %d %d %.2f %.2f sidebar=%d %s%s\n", (long long)h->last_opened, h->zoom_pct, h->page,
                h->offset, h->center_x, h->sidebar_open ? 1 : 0, book, h->path);
        if (h->host) fprintf(f, "host %s\n", h->host);
    }
    if (fclose(f) != 0) {
        free(text);
        return;
    }
    save_text_file(path, text, len, &saved, "history");
}

// Folder `path` (no '/' at the end) was just opened: it goes first.
static void history_remember_folder(const char *path) {
    if (!path_is_one_line(path)) return; // it would be lines of its own
    history_load();
    int at = 0;
    while (at < history_folder_count && strcmp(history_folders[at], path) != 0) at++;
    char *entry;
    if (at < history_folder_count) {
        entry = history_folders[at];
    } else {
        entry = strdup(path);
        if (history_folder_count < HISTORY_MAX_FOLDERS) history_folder_count++;
        else free(history_folders[--at]); // the oldest makes room
    }
    memmove(&history_folders[1], &history_folders[0], at * sizeof(history_folders[0]));
    history_folders[0] = entry;
}

// Copy where r is in its document into h.
static void history_set_place(HistoryEntry *h, const Reader *r) {
    int page = reader_current_page(r);
    h->zoom_pct     = zoom_percent(r->zoom);
    h->page         = page;
    h->offset       = r->scroll_y - r->page_top[page];
    h->center_x     = r->center_x;
    h->sidebar_open = r->sidebar_open;
    h->has_book_offset = r->has_book_offset;
    h->book_offset     = r->book_offset;
}

// Record where we are in r's document (and that it was just open).
static void history_remember(const Reader *r) {
    if (!r->doc) return;
    history_load();
    HistoryEntry *h = history_find(r->path);
    if (!h) {
        if (history_count == history_cap) {
            history_cap = history_cap ? history_cap * 2 : 256;
            history = realloc(history, history_cap * sizeof(*history));
        }
        h = &history[history_count++];
        *h = (HistoryEntry){ .path = strdup(r->path) };
    } else if (strcmp(h->path, r->path) != 0) {
        free(h->path); // found by its real path: the portal path changed
        h->path = strdup(r->path);
    }
    char host[PATH_MAX];
    free(h->host);
    h->host = portal_host_path(r->path, host, sizeof(host)) ? strdup(host) : nullptr;
    struct timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    h->last_opened = (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
    history_set_place(h, r);
}

// Note where r is in its document, for a save while it's still open: unlike
// history_remember, this leaves its last-opened time alone (it isn't being
// opened or closed), so an unchanged place is an unchanged history.
static void history_keep_place(const Reader *r) {
    if (!r->doc) return;
    history_load();
    HistoryEntry *h = history_find_path(r->path);
    if (h) history_set_place(h, r);
    else history_remember(r);
}

// Just the book page numbering, for documents reopened from the session
// (which has their positions).
static void history_restore_book_offset(Reader *r) {
    if (!r->doc) return;
    history_load();
    const HistoryEntry *h = history_find(r->path);
    if (!h) return;
    r->has_book_offset = h->has_book_offset;
    r->book_offset     = h->book_offset;
}

// A document was just opened: put it back where it was last time, if it's
// been read before. Then note that it's open now.
static void history_restore(Reader *r) {
    if (!r->doc) return;
    history_load();
    const HistoryEntry *h = history_find(r->path);
    if (h) {
        r->zoom         = zoom_from_percent(h->zoom_pct);
        int page        = SDL_clamp(h->page, 0, r->page_count - 1);
        r->scroll_y     = r->page_top[page] + h->offset;
        r->center_x     = h->center_x;
        r->sidebar_open = h->sidebar_open;
        r->has_book_offset = h->has_book_offset;
        r->book_offset     = h->book_offset;
    }
    history_remember(r);
}

// Make blank reader r stand for `path` without opening it yet (see
// Reader.untried), to be opened where it was last time, if it's been read
// before.
static void reader_set_untried(Reader *r, const char *path) {
    snprintf(r->path, sizeof(r->path), "%s", path);
    r->missing = r->untried = true;
    r->spot.zoom_pct = zoom_percent(ZOOM_DEFAULT);
    r->spot.center_x = -1.0f;
    history_load();
    const HistoryEntry *h = history_find(path);
    if (h) {
        r->spot.zoom_pct     = h->zoom_pct;
        r->spot.page         = h->page;
        r->spot.offset       = h->offset;
        r->spot.center_x     = h->center_x;
        r->spot.sidebar_open = h->sidebar_open;
    }
    r->zoom = zoom_from_percent(r->spot.zoom_pct);
}

// Up to `max` recently opened files that still exist, newest first, minus
// `exclude` (the document already in this tab). The strings belong to the
// history.
static int history_recent(const char **out, int max, const char *exclude) {
    history_load();
    qsort(history, history_count, sizeof(*history), compare_history);
    int n = 0;
    for (int i = 0; i < history_count && n < max; i++) {
        if (exclude && strcmp(history[i].path, exclude) == 0) continue;
        struct stat st;
        if (stat(history[i].path, &st) == 0 && S_ISREG(st.st_mode)) out[n++] = history[i].path;
    }
    return n;
}
