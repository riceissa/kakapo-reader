// Session file: the open tabs and where each one was scrolled to, saved a
// moment after each change (see save_places in main.c) and on quit, and
// restored on startup. #included from main.c (after the tab code).
//
// Lives at $XDG_STATE_HOME/kakapo-reader/session (default
// ~/.local/state/kakapo-reader/session); a session from before the rename
// (in .../document-reader/) is read if there's no new one yet. Plain text,
// one item per line:
//
//   window <width> <height> <maximized 0/1>  size in logical pixels; when
//                                             maximized, the size to restore to
//   sidebar_width <logical pixels>             same for all tabs
//   folder_width <logical pixels>              of the folder trees; same for all tabs
//   active <tab index>
//   mru <tab index> <tab index> ...        most recently used first
//   tab <pane>                             a tab with one pane
//   tab split <h|v> <ratio> focus=<n>      a tab split into panes
//   folder tree=<0/1> <path>               the next tab is this folder's (see
//                                             folder.c); tree=0: its tree is hidden
//   tab blank                              only after a folder: no document yet
//
// where <pane> is
//
//   <zoom %> <page> <y offset in page, pt> <center x, pt> sidebar=<0/1> <path>
//
// A split tab's line is followed by its pane tree in pre-order: each split
// is a "split <h|v> <ratio>" line followed by its two children, each
// either another split or a "pane <pane>" line. h = one above the other,
// v = side by side; ratio is the first (top or left) child's share.
// focus=<n> is the focused pane, counting from 0 in the order they're
// written.
//
// The path is last so it can contain spaces. sidebar= is optional (older
// session files don't have it). Positions are stored as page +
// offset rather than an absolute scroll so they survive small layout changes.
//
// A file that can't be opened (on a drive that isn't plugged in, say)
// keeps its place as a missing pane (see Reader.missing): its line is
// written back as it was read, until it opens again or is closed. So is
// that of a file not looked at yet since the reader started, or since it
// was picked along with others (see Reader.untried). The center x is -1
// (the middle) for a file that was never read before, as only opening it
// tells how wide it is.
//
// Lists of matches from many documents (find.c) aren't kept: a tab or
// split with one is saved as if it wasn't there.

#include <errno.h>
#include <fcntl.h>

constexpr char SESSION_DIR[]        = "kakapo-reader";
constexpr char SESSION_LEGACY_DIR[] = "document-reader"; // the app's name before

// Fills `out` with the path of `file` in folder `name` under an XDG base
// directory: $<env> (if absolute), else ~/<fallback>. Creates the folder
// if `create`. Also used by settings.c.
static bool xdg_path(const char *env, const char *fallback, const char *name, const char *file,
                     char *out, size_t size, bool create) {
    char dir[PATH_MAX];
    const char *base = getenv(env);
    const char *home = getenv("HOME");
    if (base && base[0] == '/') {
        snprintf(dir, sizeof(dir), "%s", base);
    } else if (home && home[0]) {
        snprintf(dir, sizeof(dir), "%s/%s", home, fallback);
    } else {
        return false;
    }

    if (create) {
        // mkdir -p, one component at a time.
        char partial[PATH_MAX];
        snprintf(partial, sizeof(partial), "%.*s/%s", (int)(PATH_MAX - 64), dir, name);
        for (char *p = partial + 1; ; p++) {
            if (*p == '/' || *p == 0) {
                char c = *p;
                *p = 0;
                if (mkdir(partial, 0755) != 0 && errno != EEXIST) return false;
                *p = c;
                if (c == 0) break;
            }
        }
    }
    int n = snprintf(out, size, "%.*s/%s/%s", (int)(PATH_MAX - 64), dir, name, file);
    return n > 0 && (size_t)n < size;
}

// The text last saved to a file (session, history), so saving the same
// again can be skipped: the reader saves often, and mostly nothing changed.
typedef struct {
    char  *text;
    size_t len;
} SavedText;

// Replace the file at path with text, so that a crash or power cut at any
// moment leaves either the old file or the new one, whole: write a temporary
// file, make sure it's on the disk (fsync), rename it over the old one, and
// make sure the rename is on the disk too. `what` names the file in
// warnings. Takes text (from malloc, e.g. open_memstream). If `last` is
// given and it already holds this text, nothing is written.
static void save_text_file(const char *path, char *text, size_t len, SavedText *last, const char *what) {
    if (last && last->text && last->len == len && memcmp(last->text, text, len) == 0) {
        free(text);
        return;
    }
    char tmp[PATH_MAX + 8];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "w");
    if (!f) {
        fprintf(stderr, "warning: could not save %s to '%s': %s\n", what, tmp, strerror(errno));
        free(text);
        return;
    }
    bool ok = fwrite(text, 1, len, f) == len;
    ok = fflush(f) == 0 && ok;
    ok = fsync(fileno(f)) == 0 && ok;
    ok = fclose(f) == 0 && ok;
    if (!ok || rename(tmp, path) != 0) {
        fprintf(stderr, "warning: could not save %s to '%s': %s\n", what, path, strerror(errno));
        remove(tmp);
        free(text);
        return;
    }
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s", path);
    char *slash = strrchr(dir, '/');
    if (slash && slash != dir) {
        *slash = 0;
        int fd = open(dir, O_RDONLY | O_DIRECTORY);
        if (fd >= 0) {
            fsync(fd);
            close(fd);
        }
    }
    if (last) {
        free(last->text);
        *last = (SavedText){ text, len };
    } else {
        free(text);
    }
}

// The session file path in folder `name` under the state directory.
static bool session_path_in(const char *name, char *out, size_t size, bool create) {
    return xdg_path("XDG_STATE_HOME", ".local/state", name, "session", out, size, create);
}

static bool session_path(char *out, size_t size, bool create) {
    return session_path_in(SESSION_DIR, out, size, create);
}

// The session file's text, into arena a: the current one, or else one
// saved under the app's old name. False if there's neither.
[[nodiscard]] static bool session_read(Arena *a, Str *text) {
    char path[PATH_MAX];
    if (session_path_in(SESSION_DIR, path, sizeof(path), false) && str_read_file(a, path, text)) return true;
    return session_path_in(SESSION_LEGACY_DIR, path, sizeof(path), false) && str_read_file(a, path, text);
}

// The window as it should be restored. normal_w/h is the size when not
// maximized (main keeps it up to date, since a maximized window's own size
// is the screen's).
typedef struct {
    int  normal_w, normal_h;
    bool maximized;
    float sidebar_w, tree_w; // of tables of contents and folder trees, logical pixels
} SessionWindow;

// Write the pane tree under p (`tab` for the root). Blank panes are left
// out: a split with only one side left is written as that side.
static void session_write_pane(FILE *f, Pane *p, bool tab, int focus) {
    if (p->split != SPLIT_NONE) {
        bool first = pane_has_doc(p->child[0]), second = pane_has_doc(p->child[1]);
        if (!(first && second)) {
            session_write_pane(f, p->child[first ? 0 : 1], tab, focus);
            return;
        }
        char how = p->split == SPLIT_H ? 'h' : 'v';
        if (tab) fprintf(f, "tab split %c %.4f focus=%d\n", how, p->ratio, focus);
        else     fprintf(f, "split %c %.4f\n", how, p->ratio);
        session_write_pane(f, p->child[0], false, focus);
        session_write_pane(f, p->child[1], false, focus);
        return;
    }
    const Reader *r = p->reader;
    const char *what = tab ? "tab" : "pane";
    if (r->missing) {
        fprintf(f, "%s %d %d %.2f %.2f sidebar=%d %s\n", what, r->spot.zoom_pct, r->spot.page,
                r->spot.offset, r->spot.center_x, r->spot.sidebar_open ? 1 : 0, r->path);
        return;
    }
    int page = reader_current_page(r);
    fprintf(f, "%s %d %d %.2f %.2f sidebar=%d %s\n", what,
            zoom_percent(r->zoom), page,
            r->scroll_y - r->page_top[page], r->center_x, r->sidebar_open ? 1 : 0, r->path);
}

static void session_save(SessionWindow win) {
    static SavedText saved;
    char path[PATH_MAX];
    if (!session_path(path, sizeof(path), true)) {
        fprintf(stderr, "warning: no place to save the session (HOME not set?)\n");
        return;
    }
    char  *text = nullptr;
    size_t len  = 0;
    FILE *f = open_memstream(&text, &len);
    if (!f) return;

    // Blank tabs (an open dialog still up at quit) and those with just a
    // list of matches aren't saved, so number the saved tabs separately.
    int saved_index[MAX_TABS];
    int count = 0;
    for (int i = 0; i < tab_count; i++) saved_index[i] = tabs[i].folder || pane_has_doc(tabs[i].root) ? count++ : -1;

    fprintf(f, "# kakapo-reader session\n");
    fprintf(f, "window %d %d %d\n", win.normal_w, win.normal_h, win.maximized ? 1 : 0);
    fprintf(f, "sidebar_width %d\n", (int)SDL_roundf(win.sidebar_w));
    fprintf(f, "folder_width %d\n", (int)SDL_roundf(win.tree_w));
    if (count > 0 && saved_index[active_tab] >= 0) fprintf(f, "active %d\n", saved_index[active_tab]);
    fprintf(f, "mru");
    for (int k = 0; k < tab_count; k++) {
        if (saved_index[mru[k]] >= 0) fprintf(f, " %d", saved_index[mru[k]]);
    }
    fprintf(f, "\n");
    for (int i = 0; i < tab_count; i++) {
        if (saved_index[i] < 0) continue;
        const Folder *folder = tabs[i].folder;
        if (folder) fprintf(f, "folder tree=%d %s\n", folder->hidden ? 0 : 1, folder->path);
        if (!pane_has_doc(tabs[i].root)) {
            fprintf(f, "tab blank\n");
            continue;
        }
        // The focused pane's number among the panes that get written.
        int focus = 0;
        for (Pane *p = pane_first_leaf(tabs[i].root); p && p != tabs[i].focus; p = pane_next_leaf(p)) {
            if (reader_has_doc(p->reader)) focus++;
        }
        session_write_pane(f, tabs[i].root, true, focus);
    }
    if (fclose(f) != 0) {
        free(text);
        return;
    }
    save_text_file(path, text, len, &saved, "session");
}

// Read just the window and sidebar lines (needed before the window is
// created; the tabs are opened afterwards by session_load). Leaves `win` as
// is for lines that aren't there.
static void session_load_window(SessionWindow *win) {
    Arena scratch = {};
    Str text;
    if (!session_read(&scratch, &text)) return;
    while (text.len > 0) {
        Str line = str_chop_line(&text);
        int w, h, maximized, sidebar_w, tree_w;
        if (str_chop_prefix(&line, S("window ")) && str_chop_int(&line, &w) && str_chop_int(&line, &h) &&
            str_chop_int(&line, &maximized)) {
            // Guard against a corrupt or hand-edited file making a useless window.
            win->normal_w  = SDL_clamp(w, 200, 16384);
            win->normal_h  = SDL_clamp(h, 200, 16384);
            win->maximized = maximized != 0;
        } else if (str_chop_prefix(&line, S("sidebar_width ")) && str_chop_int(&line, &sidebar_w)) {
            win->sidebar_w = SDL_clamp((float)sidebar_w, SIDEBAR_MIN_W_PX, 4096.0f);
        } else if (str_chop_prefix(&line, S("folder_width ")) && str_chop_int(&line, &tree_w)) {
            win->tree_w = SDL_clamp((float)tree_w, SIDEBAR_MIN_W_PX, 4096.0f);
        }
    }
    arena_release(&scratch);
}

// Try again to open missing reader r's document (see Reader.missing), and
// go where it was left, with its back/forward history. If it still can't be opened, r stays missing and
// r->error says why.
[[nodiscard]] static bool reader_reopen(Reader *r) {
    Reader fresh = {};
    r->untried = false;
    if (!reader_open(&fresh, r->path)) {
        memcpy(r->error, fresh.error, sizeof(r->error));
        reader_close(&fresh);
        return false;
    }
    int page = SDL_clamp(r->spot.page, 0, fresh.page_count - 1);
    fresh.zoom             = zoom_from_percent(r->spot.zoom_pct);
    fresh.scroll_y         = fresh.page_top[page] + r->spot.offset;
    if (r->spot.center_x >= 0.0f) fresh.center_x = r->spot.center_x; // else the middle, as opened
    fresh.sidebar_open     = r->spot.sidebar_open;
    fresh.pixel_ratio      = r->pixel_ratio;
    fresh.max_texture_size = r->max_texture_size;
    fresh.scale            = reader_compute_scale(&fresh);
    memcpy(fresh.back, r->back, sizeof(r->back));
    memcpy(fresh.forward, r->forward, sizeof(r->forward));
    fresh.back_count    = r->back_count;
    fresh.forward_count = r->forward_count;
    reader_close(r);
    *r = fresh;
    printf("reopened '%s' (%d pages)\n", r->path, r->page_count);
    return true;
}

// Make one pane from its fields ("<zoom %> <page> ... <path>"). Its file
// isn't opened until its tab is shown (see Reader.untried), but if it's
// plainly not there, the pane is a missing one from the start (with a
// warning), so its tab says so. nullptr for a line that makes no sense.
static Pane *session_read_pane(Str fields) {
    Str rest = fields;
    int zoom_pct, page;
    float offset, center_x;
    if (!str_chop_int(&rest, &zoom_pct) || !str_chop_int(&rest, &page) || !str_chop_float(&rest, &offset) ||
        !str_chop_float(&rest, &center_x)) {
        fprintf(stderr, "warning: bad pane in session file: " STR_FMT "\n", STR_ARG(fields));
        return nullptr;
    }
    rest = str_trim_left(rest);
    int sidebar_open = 0;
    if (str_chop_prefix(&rest, S("sidebar=")) && !str_chop_int(&rest, &sidebar_open)) {
        fprintf(stderr, "warning: bad pane in session file: " STR_FMT "\n", STR_ARG(fields));
        return nullptr;
    }
    Str doc_path = str_trim_left(rest); // the rest of the line (it may have spaces)

    Reader *r = calloc(1, sizeof(*r));
    snprintf(r->path, sizeof(r->path), STR_FMT, STR_ARG(doc_path));
    r->missing = r->untried = true; // until it opens
    r->spot.zoom_pct     = zoom_percent(zoom_from_percent(zoom_pct));
    r->spot.page         = SDL_max(page, 0);
    r->spot.offset       = offset;
    r->spot.center_x     = center_x;
    r->spot.sidebar_open = sidebar_open != 0;
    r->zoom = zoom_from_percent(zoom_pct); // (the toolbar and keys work on it meanwhile)
    if (access(r->path, R_OK) != 0) {
        r->untried = false;
        snprintf(r->error, sizeof(r->error), "%s", strerror(errno));
        fprintf(stderr, "warning: could not reopen '%s' (kept as missing): %s\n", r->path, r->error);
    }
    return pane_new_leaf(r);
}

// Read a split ("<h|v> <ratio>", the rest of its line) and its two
// children from the lines that follow. Panes whose line is damaged drop
// out; a split left with one child is just that child, and with none,
// nullptr.
static Pane *session_read_split(Str *text, Str fields, int depth) {
    Str rest = fields;
    Str how = str_chop_word(&rest);
    float ratio;
    if (!(str_eq(how, S("h")) || str_eq(how, S("v"))) || !str_chop_float(&rest, &ratio) || depth > 32) {
        fprintf(stderr, "warning: bad split in session file: " STR_FMT "\n", STR_ARG(fields));
        return nullptr;
    }
    Pane *child[2] = {};
    for (int k = 0; k < 2 && text->len > 0; k++) {
        Str line = str_chop_line(text);
        if      (str_chop_prefix(&line, S("split "))) child[k] = session_read_split(text, line, depth + 1);
        else if (str_chop_prefix(&line, S("pane ")))  child[k] = session_read_pane(line);
        else fprintf(stderr, "warning: expected a pane in session file: " STR_FMT "\n", STR_ARG(line));
    }
    if (!child[0] || !child[1]) return child[0] ? child[0] : child[1];

    Pane *p = calloc(1, sizeof(*p));
    p->split = how.ptr[0] == 'h' ? SPLIT_H : SPLIT_V;
    p->ratio = SDL_clamp(ratio, 0.05f, 0.95f);
    p->child[0] = child[0];
    p->child[1] = child[1];
    child[0]->parent = child[1]->parent = p;
    return p;
}

// Bring back the tabs from the last session, without opening their files
// (see session_read_pane).
static void session_load(void) {
    Arena scratch = {};
    Str text;
    if (!session_read(&scratch, &text)) return; // first run

    int saved_active = 0;
    int saved_mru[MAX_TABS], saved_mru_count = 0;
    int new_index[MAX_TABS]; // saved tab number -> index in tabs[], or -1
    int saved_tabs = 0;
    Folder *folder = nullptr; // of the next tab

    while (text.len > 0) {
        Str line = str_chop_line(&text);
        if (str_chop_prefix(&line, S("active "))) {
            if (!str_chop_int(&line, &saved_active)) saved_active = 0;
        } else if (str_chop_prefix(&line, S("mru"))) {
            int value;
            while (saved_mru_count < MAX_TABS && str_chop_int(&line, &value)) saved_mru[saved_mru_count++] = value;
        } else if (str_chop_prefix(&line, S("folder "))) {
            int tree = 1;
            line = str_trim_left(line);
            if (str_chop_prefix(&line, S("tree=")) && !str_chop_int(&line, &tree)) continue;
            line = str_trim_left(line); // the path is the rest of the line (it may have spaces)
            if (line.len == 0 || line.len >= PATH_MAX) continue;
            char *folder_path = str_dup(line);
            folder_free(folder);
            folder = folder_new(folder_path);
            folder->hidden = tree == 0;
            free(folder_path);
        } else if (saved_tabs < MAX_TABS && str_chop_prefix(&line, S("tab "))) {
            int idx = saved_tabs++;
            new_index[idx] = -1;
            Pane *root = nullptr;
            int focus = 0;
            if (str_chop_prefix(&line, S("split "))) {
                // "<h|v> <ratio> focus=<n>": the split reads the first two.
                for (Str rest = line, word; (word = str_chop_word(&rest)).len > 0; ) {
                    if (str_chop_prefix(&word, S("focus=")) && !str_to_int(word, &focus)) focus = 0;
                }
                root = session_read_split(&text, line, 0);
            } else if (folder && str_eq(line, S("blank"))) {
                Reader *r = calloc(1, sizeof(*r));
                r->zoom = ZOOM_DEFAULT;
                root = pane_new_leaf(r);
            } else {
                root = session_read_pane(line);
            }
            if (!root) {
                folder_free(folder);
                folder = nullptr;
                continue;
            }
            int i = tab_count++;
            tabs[i] = (Tab){ .root = root, .focus = pane_first_leaf(root), .folder = folder };
            folder = nullptr;
            for (int k = 0; k < focus && pane_next_leaf(tabs[i].focus); k++) tabs[i].focus = pane_next_leaf(tabs[i].focus);
            new_index[idx] = i;
        }
    }
    arena_release(&scratch);
    folder_free(folder); // with no tab after it
    if (tab_count == 0) return;

    // Rebuild the MRU order from the saved one, skipping tabs that didn't
    // reopen and appending any the file didn't mention.
    int n = 0;
    bool listed[MAX_TABS] = {};
    for (int k = 0; k < saved_mru_count; k++) {
        int s = saved_mru[k];
        if (s < 0 || s >= saved_tabs || new_index[s] < 0 || listed[new_index[s]]) continue;
        listed[new_index[s]] = true;
        mru[n++] = new_index[s];
    }
    for (int i = 0; i < tab_count; i++) {
        if (!listed[i]) mru[n++] = i;
    }

    bool active_ok = saved_active >= 0 && saved_active < saved_tabs && new_index[saved_active] >= 0;
    active_tab = active_ok ? new_index[saved_active] : mru[0];
    mru_touch(active_tab);
}
