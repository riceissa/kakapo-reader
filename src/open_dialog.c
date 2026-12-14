// Ctrl+O / Ctrl+T "open file" overlay. #included from main.c. Inside a
// Flatpak, which can't list folders, Ctrl+O uses the system file picker
// instead (file_picker.c), and this overlay only shows recent files (Ctrl+P,
// quick open).
//
// The file opens in a new tab, unless Enter comes with a modifier: Shift
// opens it in this pane (replacing its document), Ctrl in a new pane to the
// right, Ctrl+Shift in a new pane below (as Ctrl+Enter and Ctrl+Shift+Enter
// split a pane). The blank tab the reader starts with when there's nothing
// to restore takes it whichever way. See open_document in main.c.
//
// The input is a path. Everything up to the last '/' is the folder being
// listed; everything after it is a case-insensitive substring filter on the
// names in that folder. Only folders and files mupdf can open are listed.
// The part of the input that isn't a valid path is drawn in red.
//
// Recent mode (Ctrl+P, "quick open") lists recently read files instead,
// newest first. In a folder's tab it lists every document in the folder
// before them (those read recently first), and has a checkbox to leave the
// others out, off each time it comes up ("Find file in folder…" is the same
// with it on). There Enter opens a document of the folder in this pane and
// Shift+Enter in a new tab, as the tab is for going through the folder; the
// others open as they do elsewhere. The footer says which, for the selected one.
//
// Typing in recent mode filters and ranks: see quick_word_score.
//
// Keys:
//   typing, Backspace, Delete, Left/Right, Home/End   edit the input
//   Ctrl+Backspace                                     delete back to the previous '/'
//   Ctrl+V                                             paste
//   Tab/Down, Shift+Tab/Up                             cycle through matches
//   Enter                                              open the selected match in a new tab (enter it if it's a folder)
//   Shift+Enter                                        the same, in this pane
//   Ctrl+Enter / Ctrl+Shift+Enter                      the same, in a new pane to the right / below
//   Ctrl+P                                             switch between folder and recent files
//   Ctrl+F                                             in a folder's tab: only the folder's documents, or all
//   Esc                                                close
//
// A click on a match is Enter on it, with the same modifiers; a click
// outside the dialog closes it. The wheel scrolls the list. The match under
// the mouse is shaded, but not selected: the selection is the keyboard's,
// and a mouse lying where the dialog comes up doesn't move it. (All as in
// the palette.)

#include <dirent.h>
#include <strings.h>
#include <sys/stat.h>

constexpr int   OPEN_VISIBLE_ROWS = 12;     // matches shown at once
constexpr float OPEN_FONT_PX      = 15.0f;  // logical pixels
constexpr float OPEN_MAX_WIDTH_PX = 900.0f; // logical pixels

typedef struct {
    char name[256];
    bool is_dir;
} DirEntry;

// Where a file picked in the dialog (or the palette) opens.
enum open_where : int {
    OPEN_IN_NEW_TAB,     // Enter
    OPEN_HERE,           // Shift+Enter: replace this pane's document
    OPEN_IN_SPLIT_RIGHT, // Ctrl+Enter
    OPEN_IN_SPLIT_DOWN,  // Ctrl+Shift+Enter
};

static enum open_where open_where_for(SDL_Keymod mod) {
    bool ctrl  = mod & SDL_KMOD_CTRL;
    bool shift = mod & SDL_KMOD_SHIFT;
    if (ctrl) return shift ? OPEN_IN_SPLIT_DOWN : OPEN_IN_SPLIT_RIGHT;
    return shift ? OPEN_HERE : OPEN_IN_NEW_TAB;
}

enum open_action : int {
    OPEN_ACTION_NONE,
    OPEN_ACTION_CLOSE,
    OPEN_ACTION_OPEN_FILE, // path to open is in OpenDialog.result, where OpenDialog.where says
    OPEN_ACTION_TOGGLE_RECENT, // Ctrl+P: the caller switches modes (it has the history)
};

typedef struct {
    bool active;

    // The input, as UTF-8 bytes. caret is a byte offset.
    char input[PATH_MAX];
    int  input_len;
    int  caret;

    // Listing of the folder part of the input, re-read only when it changes.
    char      listed_dir[PATH_MAX];
    bool      listed_ok;
    Arena     entry_arena; // holds entries, emptied for each listing
    DirEntry *entries;
    int       entry_count;

    // Indices into entries (or recent) that match the filter, and which
    // one is selected. Remade on every change to the input.
    Arena match_arena; // holds matches
    int  *matches;
    int  match_count;
    int  selected;
    bool sel_moved;   // by the user, since the input last changed
    int  list_scroll; // first visible match
    int  hover;       // the match under the mouse, or -1, as last drawn
    float wheel_rest; // see ui_wheel_rows

    int  valid_len;   // bytes of input that form a valid path; the rest is red
    char error[512];  // shown under the list, e.g. when a file fails to open
    char result[PATH_MAX];
    enum open_where where; // how Enter was pressed (or the match clicked) for it

    // Recent mode: a list of paths (copies) instead of a folder listing.
    bool   recent_mode;
    Arena  recent_arena; // holds recent, recent_shown and the paths, emptied when it's remade
    char **recent;
    char **recent_shown; // the path shown and matched: the real one behind a portal path (recent_shown_path)
    int    recent_count;
    bool   in_folder;      // it's for a folder's tab (see folder.c):
    int    folder_count;   //   the first this many of recent are the folder's documents
    bool   only_folder;    //   the checkbox: don't list the others
    bool   folder_listing; //   its documents are still being looked for
    bool   folder_partial; //   the folder has too many files to list them all
    char   folder_name[81];
    bool   box_hover;      //   the mouse is on the checkbox, as last drawn
    char   doc_path[PATH_MAX]; // the document the dialog was opened from, for switching modes

    SDL_Texture *texture;
    int  tex_w, tex_h;
    SDL_Rect ime_box; // the input box and the caret's x in it, in the
    int  ime_caret;   // texture, as last drawn (for the IME: ui_ime_area)
    bool dirty;
} OpenDialog;

static bool path_is_dir(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static const char *history_host(const char *path); // history.c

// The path to show for a recent file: in a Flatpak, a file is opened as
// /run/user/<uid>/doc/<id>/<name>, which says nothing about where it is,
// so the real path behind it (the history has it) if known.
static const char *recent_shown_path(const char *path) {
    const char *host = history_host(path);
    return host ? host : path;
}

// The folder of `path` as a recent files list shows it, with ~ for home.
static void recent_folder(char *out, size_t size, const char *path) {
    const char *home = getenv("HOME");
    size_t home_len = home ? strlen(home) : 0;
    const char *slash = strrchr(path, '/');
    int folder_len = slash ? (int)(slash - path) : 0;
    if (home_len && strncmp(path, home, home_len) == 0 && (path[home_len] == '/' || path[home_len] == 0)) {
        snprintf(out, size, "~%.*s", SDL_max(0, folder_len - (int)home_len), path + home_len);
    } else {
        snprintf(out, size, "%.*s", folder_len, path);
    }
}

static bool contains_ignoring_case(const char *haystack, const char *needle) {
    size_t n = strlen(needle);
    for (const char *h = haystack; *h; h++) {
        if (strncasecmp(h, needle, n) == 0) return true;
    }
    return n == 0;
}

static int compare_entries(const void *a, const void *b) {
    const DirEntry *x = a, *y = b;
    if (x->is_dir != y->is_dir) return x->is_dir ? -1 : 1; // folders first
    return strcasecmp(x->name, y->name);
}

// Read `dir` into d->entries: sub-folders and documents mupdf recognizes.
static void open_dialog_list_dir(OpenDialog *d, const char *dir) {
    snprintf(d->listed_dir, sizeof(d->listed_dir), "%s", dir);
    arena_reset(&d->entry_arena);
    d->entries = arena_append(&d->entry_arena, 0); // grows as entries are appended
    d->entry_count = 0;
    d->listed_ok = false;

    DIR *dp = opendir(dir[0] ? dir : ".");
    if (!dp) return;
    d->listed_ok = true;

    struct dirent *de;
    while ((de = readdir(dp))) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        if (strlen(de->d_name) >= sizeof(d->entries[0].name)) continue;

        char full[PATH_MAX + sizeof(de->d_name)];
        snprintf(full, sizeof(full), "%s%s", dir, de->d_name);
        bool is_dir = path_is_dir(full); // follows symlinks, unlike d_type
        if (!is_dir && !fz_recognize_document(ui.ctx, de->d_name)) continue;

        DirEntry *e = arena_append(&d->entry_arena, sizeof(*e));
        d->entry_count++;
        snprintf(e->name, sizeof(e->name), "%s", de->d_name);
        e->is_dir = is_dir;
    }
    closedir(dp);
    qsort(d->entries, d->entry_count, sizeof(*d->entries), compare_entries);
}

// How well `q` (one word of what's typed, lowercase) matches a document, or
// -1 if it doesn't. Best is at the start of a word in its name, then
// anywhere in its name, then in its path. If it's nowhere as typed, *loose
// is set, and its letters may be the first ones of words in the name or
// (from three letters on) just be in it in order.
static int quick_word_score(Str name, Str path, Str q, bool *loose) {
    int best = 0, len = (int)q.len;
    for (ptrdiff_t i = 0; i + q.len <= name.len; i++) {
        if (!fuzzy_contains((Str){ name.ptr + i, q.len }, q)) continue;
        ptrdiff_t end = i + q.len;
        bool start = fuzzy_word_start(name, i);
        bool whole = start && (end == name.len || !fuzzy_is_alnum((unsigned char)name.ptr[end]));
        best = SDL_max(best, (start ? 4 : 3) * len + whole);
    }
    if (best > 0) return best;
    if (fuzzy_contains(path, q)) return len;
    *loose = true;
    int score = fuzzy_score(name, q);
    if (score >= 0) return score;
    return q.len >= 3 && fuzzy_scattered(name, q) ? 1 : -1;
}

typedef struct {
    int  index; // into recent
    int  score;
    bool loose; // some word only matches loosely (see quick_word_score)
    bool in_folder;
} QuickMatch;

// Best first. The folder's documents go before the others, except that one
// with what's typed in it as typed beats any that only match loosely.
static int compare_quick_matches(const void *a, const void *b) {
    const QuickMatch *x = a, *y = b;
    if (x->loose != y->loose) return x->loose - y->loose;
    if (x->in_folder != y->in_folder) return y->in_folder - x->in_folder;
    if (x->score != y->score) return y->score - x->score;
    return x->index - y->index; // the order they're listed in
}

// Recent mode: the documents that match every word typed, in any order.
static void open_dialog_match_recent(OpenDialog *d) {
    int count = d->in_folder && d->only_folder ? d->folder_count : d->recent_count;
    d->matches = arena_push(&d->match_arena, (size_t)count * sizeof(*d->matches));
    QuickMatch *found = arena_push(&d->match_arena, (size_t)count * sizeof(*found));

    char query[PATH_MAX];
    for (int i = 0; i <= d->input_len; i++) query[i] = fuzzy_lower(d->input[i]);
    for (int i = 0; i < count; i++) {
        const char *shown = d->recent_shown[i];
        const char *slash = strrchr(shown, '/');
        Str name = str_from_cstr(slash ? slash + 1 : shown);
        QuickMatch m = { .index = i, .in_folder = i < d->folder_count };
        // All of the folder's are in the folder: its name finds none of them.
        const char *inside = m.in_folder ? strchr(shown, '/') : nullptr;
        Str path = str_from_cstr(inside ? inside + 1 : shown);

        Str words = str_from_cstr(query);
        for (Str word; m.score >= 0 && (word = str_chop_word(&words)).len > 0; ) {
            int score = quick_word_score(name, path, word, &m.loose);
            m.score = score < 0 ? -1 : m.score + score;
        }
        if (m.score >= 0) found[d->match_count++] = m;
    }
    if (d->match_count > 0) qsort(found, (size_t)d->match_count, sizeof(*found), compare_quick_matches);
    for (int i = 0; i < d->match_count; i++) d->matches[i] = found[i].index;
}

// Recompute the listing, matches and valid/red split after the input changed.
static void open_dialog_refresh(OpenDialog *d) {
    d->dirty = true;
    d->selected = 0;
    d->sel_moved = false;
    d->list_scroll = 0;
    d->match_count = 0;
    d->error[0] = 0;
    arena_reset(&d->match_arena);

    if (d->recent_mode) {
        open_dialog_match_recent(d);
        d->valid_len = (d->match_count > 0 || d->input_len == 0) ? d->input_len : 0;
        return;
    }

    // Walk the folders in the input one '/' at a time; the first one that
    // isn't a folder ends the valid part.
    const char *last_slash = strrchr(d->input, '/');
    int dir_len = last_slash ? (int)(last_slash - d->input) + 1 : 0;
    d->valid_len = 0;
    for (int i = 0; i < dir_len; i++) {
        if (d->input[i] != '/') continue;
        char prefix[PATH_MAX];
        memcpy(prefix, d->input, i + 1);
        prefix[i + 1] = 0;
        if (!path_is_dir(prefix)) return; // red from valid_len onward, no matches
        d->valid_len = i + 1;
    }

    char dir[PATH_MAX];
    memcpy(dir, d->input, dir_len);
    dir[dir_len] = 0;
    if (!d->listed_ok || strcmp(dir, d->listed_dir) != 0) open_dialog_list_dir(d, dir);

    d->matches = arena_push(&d->match_arena, d->entry_count * sizeof(*d->matches));
    const char *query = d->input + dir_len;
    bool show_hidden = query[0] == '.';
    for (int i = 0; i < d->entry_count; i++) {
        const char *name = d->entries[i].name;
        if (name[0] == '.' && !show_hidden) continue;
        if (contains_ignoring_case(name, query)) d->matches[d->match_count++] = i;
    }

    // The filter is valid as long as something matches it.
    if (d->match_count > 0 || query[0] == 0) d->valid_len = d->input_len;
}

static void open_dialog_set_input(OpenDialog *d, const char *s) {
    snprintf(d->input, sizeof(d->input), "%s", s);
    d->input_len = (int)strlen(d->input);
    d->caret = d->input_len;
    open_dialog_refresh(d);
}

static void open_dialog_begin(OpenDialog *d, const char *current_doc_path) {
    ui_init();
    if (current_doc_path != d->doc_path) snprintf(d->doc_path, sizeof(d->doc_path), "%s", current_doc_path);
    d->recent_mode = false;
    d->in_folder = false;

    // Start in the current document's folder. Only the folder is resolved
    // (to get an absolute path without "..") so that opening a symlinked
    // file starts in the folder it was opened from, not where it points.
    char dir[PATH_MAX] = ".";
    const char *slash = strrchr(current_doc_path, '/');
    if (slash) {
        int n = (int)(slash - current_doc_path);
        if (n == 0) n = 1; // "/file.pdf"
        snprintf(dir, sizeof(dir), "%.*s", n, current_doc_path);
    }
    char resolved[PATH_MAX];
    if (!realpath(dir, resolved)) snprintf(resolved, sizeof(resolved), "%s", dir);
    size_t len = strlen(resolved);
    if (len + 1 < sizeof(resolved) && (len == 0 || resolved[len - 1] != '/')) {
        resolved[len] = '/';
        resolved[len + 1] = 0;
    }

    d->listed_ok = false; // the folder may have changed since last time
    open_dialog_set_input(d, resolved);
    d->active = true;
}

// Recent mode lists `paths` (copied), shown as `shown` says, or if that's
// nullptr as recent files are.
static void open_dialog_set_recent(OpenDialog *d, const char **paths, const char **shown, int count) {
    arena_reset(&d->recent_arena);
    d->recent = arena_push(&d->recent_arena, count * sizeof(*d->recent));
    d->recent_shown = arena_push(&d->recent_arena, count * sizeof(*d->recent_shown));
    for (int i = 0; i < count; i++) {
        d->recent[i] = arena_strdup(&d->recent_arena, paths[i]);
        d->recent_shown[i] = arena_strdup(&d->recent_arena, shown ? shown[i] : recent_shown_path(paths[i]));
    }
    d->recent_count = count;
    d->folder_count = 0;
}

// Open (or switch to) recent mode, with nothing typed. The caller sets what
// it lists first, and the folder_... fields if in_folder.
static void open_dialog_begin_recent(OpenDialog *d, const char *current_doc_path, bool in_folder, bool only_folder) {
    ui_init();
    if (current_doc_path != d->doc_path) snprintf(d->doc_path, sizeof(d->doc_path), "%s", current_doc_path);
    d->recent_mode = true;
    d->in_folder   = in_folder;
    d->only_folder = only_folder;
    open_dialog_set_input(d, "");
    d->active = true;
}

// What recent mode lists was just set again while it's open: show that,
// with the same file selected if the user had moved to one (else the first).
static void open_dialog_recent_changed(OpenDialog *d, const char *selected, int scroll) {
    open_dialog_refresh(d);
    d->list_scroll = SDL_clamp(scroll, 0, SDL_max(0, d->match_count - OPEN_VISIBLE_ROWS));
    for (int i = 0; selected[0] && i < d->match_count; i++) {
        if (strcmp(d->recent[d->matches[i]], selected) != 0) continue;
        d->selected = i;
        d->sel_moved = true;
        d->list_scroll = SDL_clamp(d->list_scroll, SDL_max(0, i - OPEN_VISIBLE_ROWS + 1), i);
    }
}

static void open_dialog_toggle_only_folder(OpenDialog *d) {
    d->only_folder = !d->only_folder;
    open_dialog_refresh(d);
}

static void open_dialog_end(OpenDialog *d) {
    d->active = false;
}

static void open_dialog_insert(OpenDialog *d, const char *s) {
    int n = 0;
    while (s[n] && s[n] != '\n' && s[n] != '\r') n++; // paste: first line only
    if (n == 0 || d->input_len + n >= (int)sizeof(d->input)) return;
    memmove(d->input + d->caret + n, d->input + d->caret, d->input_len - d->caret + 1);
    memcpy(d->input + d->caret, s, n);
    d->input_len += n;
    d->caret += n;
    open_dialog_refresh(d);
}

static void open_dialog_delete_range(OpenDialog *d, int from, int to) {
    if (from >= to) return;
    memmove(d->input + from, d->input + to, d->input_len - to + 1);
    d->input_len -= to - from;
    d->caret = from;
    open_dialog_refresh(d);
}

// Byte offset of the previous/next UTF-8 code point from `i`.
static int utf8_prev(const char *s, int i) {
    if (i > 0) i--;
    while (i > 0 && (s[i] & 0xC0) == 0x80) i--;
    return i;
}
static int utf8_next(const char *s, int len, int i) {
    if (i < len) i++;
    while (i < len && (s[i] & 0xC0) == 0x80) i++;
    return i;
}

static void open_dialog_move_selection(OpenDialog *d, int delta) {
    if (d->match_count == 0) return;
    d->selected = (d->selected + delta + d->match_count) % d->match_count;
    d->sel_moved = true;
    if (d->selected < d->list_scroll) d->list_scroll = d->selected;
    if (d->selected >= d->list_scroll + OPEN_VISIBLE_ROWS) d->list_scroll = d->selected - OPEN_VISIBLE_ROWS + 1;
    d->dirty = true;
}

static void open_dialog_scroll(OpenDialog *d, float dy) {
    int max_scroll = SDL_max(0, d->match_count - OPEN_VISIBLE_ROWS);
    d->list_scroll = SDL_clamp(d->list_scroll + ui_wheel_rows(&d->wheel_rest, dy), 0, max_scroll);
    d->dirty = true;
}

// Whether the selected file is one of the folder's, in a folder's tab: then
// Enter opens it in this pane, and Shift+Enter in a new tab.
static bool open_dialog_on_folder_file(const OpenDialog *d) {
    if (!d->in_folder) return false;
    return d->match_count == 0 || d->matches[d->selected] < d->folder_count;
}

// Enter with `mod` held: open the selected file, or move into the selected
// folder. With no matches, try the input itself as a file.
[[nodiscard]] static enum open_action open_dialog_accept(OpenDialog *d, SDL_Keymod mod) {
    d->where = open_where_for(mod);
    if (open_dialog_on_folder_file(d)) {
        if (d->where == OPEN_IN_NEW_TAB) d->where = OPEN_HERE;
        else if (d->where == OPEN_HERE)  d->where = OPEN_IN_NEW_TAB;
    }
    if (d->recent_mode) {
        if (d->match_count == 0) return OPEN_ACTION_NONE;
        snprintf(d->result, sizeof(d->result), "%s", d->recent[d->matches[d->selected]]);
        return OPEN_ACTION_OPEN_FILE;
    }
    if (d->match_count == 0) {
        if (d->input_len > 0 && !path_is_dir(d->input)) {
            snprintf(d->result, sizeof(d->result), "%s", d->input);
            return OPEN_ACTION_OPEN_FILE;
        }
        return OPEN_ACTION_NONE;
    }

    const DirEntry *e = &d->entries[d->matches[d->selected]];
    char path[sizeof(d->listed_dir) + sizeof(e->name) + 1];
    snprintf(path, sizeof(path), "%s%s%s", d->listed_dir, e->name, e->is_dir ? "/" : "");
    if (strlen(path) >= sizeof(d->result)) {
        snprintf(d->error, sizeof(d->error), "path too long");
        d->dirty = true;
        return OPEN_ACTION_NONE;
    }
    if (e->is_dir) {
        open_dialog_set_input(d, path);
        return OPEN_ACTION_NONE;
    }
    memcpy(d->result, path, strlen(path) + 1);
    return OPEN_ACTION_OPEN_FILE;
}

typedef struct {
    SDL_Rect panel; // output pixels
    float pad, size, row_h;
    float list_y;   // the first match's top, from the panel's top
    float box_y;    // in a folder's tab, the checkbox's row's, else 0
} OpenDialogLayout;

static OpenDialogLayout open_dialog_layout(bool in_folder, int out_w, int out_h, float pr) {
    OpenDialogLayout l = {};
    l.size   = OPEN_FONT_PX * pr;
    l.row_h  = SDL_roundf(l.size * 1.6f);
    l.pad    = SDL_roundf(10.0f * pr);
    l.list_y = l.pad + l.row_h + l.pad * 0.5f; // below the input row
    int w = (int)SDL_min((float)out_w - 2.0f * l.pad, OPEN_MAX_WIDTH_PX * pr);
    // Input row, the list, the checkbox's row if it has one, and a footer
    // row for errors / "n of m".
    float list_end = l.list_y + OPEN_VISIBLE_ROWS * l.row_h;
    if (in_folder) l.box_y = list_end + SDL_roundf(l.pad * 0.5f);
    int h = (int)((in_folder ? l.box_y + l.row_h : list_end) + l.row_h + l.pad);
    l.panel = (SDL_Rect){ (out_w - w) / 2, (int)SDL_max(l.pad, out_h * 0.08f), w, h };
    return l;
}

// The index in d->matches of the one at (x, y), or -1.
static int open_dialog_match_at(const OpenDialog *d, OpenDialogLayout l, float x, float y) {
    x -= (float)l.panel.x;
    y -= (float)l.panel.y + l.list_y;
    if (x < 0.0f || x >= (float)l.panel.w || y < 0.0f) return -1;
    int row = (int)(y / l.row_h);
    if (row >= OPEN_VISIBLE_ROWS) return -1;
    int i = d->list_scroll + row;
    return i < d->match_count ? i : -1;
}

// Whether (x, y) is on the checkbox's row.
static bool open_dialog_on_box(OpenDialogLayout l, float x, float y) {
    x -= (float)l.panel.x + l.pad;
    y -= (float)l.panel.y + l.box_y;
    return l.box_y > 0.0f && x >= 0.0f && x < (float)l.panel.w - 2.0f * l.pad && y >= 0.0f && y < l.row_h;
}

// Handle a key, text or a mouse button going down.
[[nodiscard]] static enum open_action open_dialog_handle_event(OpenDialog *d, const SDL_Event *e, int out_w, int out_h,
                                                               float pr) {
    if (e->type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
        OpenDialogLayout l = open_dialog_layout(d->in_folder, out_w, out_h, pr);
        float x = e->button.x * pr, y = e->button.y * pr;
        if (e->button.button == SDL_BUTTON_LEFT && open_dialog_on_box(l, x, y)) {
            open_dialog_toggle_only_folder(d); // each press, however fast
            return OPEN_ACTION_NONE;
        }
        // The second press of a double click does nothing: the first may
        // have gone into a folder, and there's another match there now.
        if (e->button.clicks % 2 == 0) return OPEN_ACTION_NONE;
        if (!SDL_PointInRect(&(SDL_Point){ (int)x, (int)y }, &l.panel)) return OPEN_ACTION_CLOSE;
        int i = e->button.button == SDL_BUTTON_LEFT ? open_dialog_match_at(d, l, x, y) : -1;
        if (i < 0) return OPEN_ACTION_NONE;
        d->sel_moved = true;
        d->selected = i; // (if it can't be opened, the dialog stays, with this one selected)
        d->dirty = true;
        return open_dialog_accept(d, SDL_GetModState());
    }
    if (e->type == SDL_EVENT_TEXT_INPUT) {
        open_dialog_insert(d, e->text.text);
        return OPEN_ACTION_NONE;
    }
    if (e->type != SDL_EVENT_KEY_DOWN) return OPEN_ACTION_NONE;

    SDL_Keymod mod = e->key.mod;
    bool ctrl  = mod & SDL_KMOD_CTRL;
    bool shift = mod & SDL_KMOD_SHIFT;
    switch (event_key(e)) {
    case SDLK_ESCAPE: return OPEN_ACTION_CLOSE;
    case SDLK_RETURN: case SDLK_KP_ENTER:
        return open_dialog_accept(d, mod);
    case SDLK_TAB:  open_dialog_move_selection(d, shift ? -1 : 1); break;
    case SDLK_DOWN: open_dialog_move_selection(d, 1); break;
    case SDLK_UP:   open_dialog_move_selection(d, -1); break;
    case SDLK_LEFT:  d->caret = utf8_prev(d->input, d->caret); d->dirty = true; break;
    case SDLK_RIGHT: d->caret = utf8_next(d->input, d->input_len, d->caret); d->dirty = true; break;
    case SDLK_HOME:  d->caret = 0; d->dirty = true; break;
    case SDLK_END:   d->caret = d->input_len; d->dirty = true; break;
    case SDLK_DELETE:
        open_dialog_delete_range(d, d->caret, utf8_next(d->input, d->input_len, d->caret));
        break;
    case SDLK_BACKSPACE:
        if (ctrl) {
            // Delete back to just after the previous '/' (skipping one
            // directly before the caret, so repeated presses go up a level).
            int i = d->caret;
            if (i > 0 && d->input[i - 1] == '/') i--;
            while (i > 0 && d->input[i - 1] != '/') i--;
            open_dialog_delete_range(d, i, d->caret);
        } else {
            open_dialog_delete_range(d, utf8_prev(d->input, d->caret), d->caret);
        }
        break;
    case SDLK_V:
        if (ctrl) {
            char *clip = SDL_GetClipboardText();
            if (clip) open_dialog_insert(d, clip);
            SDL_free(clip);
        }
        break;
    case SDLK_P:
        if (ctrl && !shift) return OPEN_ACTION_TOGGLE_RECENT;
        break;
    case SDLK_F:
        if (ctrl && !shift && d->in_folder) open_dialog_toggle_only_folder(d);
        break;
    }
    return OPEN_ACTION_NONE;
}

// --- Drawing ----------------------------------------------------------------
//
// The whole panel is drawn into one pixmap (see ui.c) and uploaded as a
// texture, only when something changed.

// Draw the input's bytes from..to at x (baseline y): the part that names
// files that exist normal, the rest red. Returns the x after it.
static float open_dialog_draw_input(fz_device *dev, const OpenDialog *d, int from, int to, float x, float y, float size) {
    int valid = SDL_clamp(d->valid_len, from, to);
    x = ui_draw_text(dev, d->input + from, valid - from, x, y, size, theme.text);
    return ui_draw_text(dev, d->input + valid, to - valid, x, y, size, theme.invalid);
}

// What the footer says the keys do. Each is spelled out in full: "Shift:
// this pane" reads as if pressing Shift alone did it.
static const char *open_dialog_hint(const OpenDialog *d) {
    return open_dialog_on_folder_file(d)
        ? "Enter: this pane   Shift+Enter: new tab   Ctrl+Enter: split right   Ctrl+Shift+Enter: split down"
        : "Enter: new tab   Shift+Enter: this pane   Ctrl+Enter: split right   Ctrl+Shift+Enter: split down";
}

// Recent mode: what an empty input says.
static void open_dialog_placeholder(const OpenDialog *d, char *out, size_t size) {
    if (!d->in_folder) {
        snprintf(out, size, "Recent files (type to filter, Ctrl+P for folders)");
        return;
    }
    snprintf(out, size, "%s in %s%s (type to filter)", d->folder_partial ? "Some of the files (there are too many)" : "Files",
             d->folder_name, d->only_folder ? "" : ", then recent files");
}

// The checkbox for only_folder, in the row at (x, y).
static void open_dialog_draw_box(fz_device *dev, const OpenDialog *d, float x, float y, float row_h, float size, float pr) {
    float side = SDL_roundf(13.0f * pr), top = y + SDL_roundf((row_h - side) * 0.5f);
    fz_point frame[] = { { x, top }, { x + side, top }, { x + side, top + side }, { x, top + side }, { x, top } };
    ui_stroke(dev, frame, SDL_arraysize(frame), SDL_max(1.0f, 1.25f * pr), d->only_folder ? theme.accent : theme.dim);
    if (d->only_folder) {
        fz_point check[] = { { x + side * 0.22f, top + side * 0.52f }, { x + side * 0.43f, top + side * 0.73f },
                             { x + side * 0.79f, top + side * 0.28f } };
        ui_stroke(dev, check, SDL_arraysize(check), 1.75f * pr, theme.accent);
    }
    float base = y + row_h * 0.5f + size * 0.35f, gap = SDL_roundf(8.0f * pr);
    float end = ui_draw_text(dev, "Only show documents in this folder", -1, x + side + gap, base, size, theme.text);
    ui_draw_text(dev, "Ctrl+F", -1, end + gap * 1.5f, base, size * 0.85f, theme.dim);
}

static void open_dialog_render(OpenDialog *d, SDL_Renderer *renderer, OpenDialogLayout l, float pr) {
    fz_context *ctx = ui.ctx;
    int w = l.panel.w, h = l.panel.h;
    float size = l.size, row_h = l.row_h, pad = l.pad, list_y = l.list_y;
    float text_dy = row_h * 0.5f + size * 0.35f; // baseline offset within a row

    fz_pixmap *pix = nullptr;
    fz_device *dev = nullptr;
    fz_var(pix);
    fz_var(dev);
    fz_try(ctx) {
        pix = fz_new_pixmap(ctx, fz_device_rgb(ctx), w, h, nullptr, 0);

        // Frame, background, input box.
        int border = SDL_max(1, (int)pr);
        pixmap_fill_rect(pix, 0, 0, w, h, theme.border);
        pixmap_fill_rect(pix, border, border, w - 2 * border, h - 2 * border, theme.panel);
        float input_x = pad, input_y = pad, input_w = (float)w - 2 * pad;
        pixmap_fill_rect(pix, (int)input_x, (int)input_y, (int)input_w, (int)row_h, theme.field);

        // Scroll the input sideways if the caret would be past the right edge.
        float text_x0 = input_x + pad * 0.6f;
        float avail   = input_w - pad * 1.2f;
        // (What an input method is composing goes in at the caret, and
        // the caret is at the IME's cursor in it.)
        float caret_w = ui_text_width(d->input, d->caret, size) + ui_text_width(ime_edit.text, ime_edit.cursor, size);
        float shift   = caret_w > avail ? caret_w - avail : 0.0f;
        float caret_x = text_x0 + caret_w - shift;
        pixmap_fill_rect(pix, (int)caret_x, (int)(input_y + row_h * 0.2f), SDL_max(1, (int)pr), (int)(row_h * 0.6f), theme.text);
        d->ime_box = (SDL_Rect){ (int)input_x, (int)input_y, (int)input_w, (int)row_h };
        d->ime_caret = (int)(caret_x - input_x);

        // The rows under the mouse and selected.
        if (d->hover >= 0) {
            pixmap_fill_rect(pix, (int)pad, (int)(list_y + (d->hover - d->list_scroll) * row_h), (int)input_w, (int)row_h,
                             ui_hover_color());
        }
        if (d->box_hover) pixmap_fill_rect(pix, (int)pad, (int)l.box_y, (int)input_w, (int)row_h, ui_hover_color());
        int sel_row = d->selected - d->list_scroll;
        if (d->match_count > 0 && sel_row >= 0 && sel_row < OPEN_VISIBLE_ROWS) {
            pixmap_fill_rect(pix, (int)pad, (int)(list_y + sel_row * row_h), (int)input_w, (int)row_h, theme.selected);
        }

        dev = fz_new_draw_device(ctx, fz_identity, pix);

        // Input: valid part normal, the rest red.
        float x = open_dialog_draw_input(dev, d, 0, d->caret, text_x0 - shift, input_y + text_dy, size);
        if (ui_ime_composing()) {
            x = ui_draw_ime_edit(dev, x, input_y + text_dy, size, pr);
        }
        open_dialog_draw_input(dev, d, d->caret, d->input_len, x, input_y + text_dy, size);
        if (d->recent_mode && d->input_len == 0 && !ui_ime_composing()) {
            char placeholder[200];
            open_dialog_placeholder(d, placeholder, sizeof(placeholder));
            ui_draw_text(dev, placeholder, -1, text_x0 + pad * 0.4f,
                         input_y + text_dy, size, theme.dim);
        }

        // Matches.
        float y = list_y;
        for (int row = 0; row < OPEN_VISIBLE_ROWS && d->list_scroll + row < d->match_count; row++) {
            if (d->recent_mode) {
                // File name, then its folder dimmed (with ~ for the home folder).
                const char *path = d->recent_shown[d->matches[d->list_scroll + row]];
                const char *slash = strrchr(path, '/');
                const char *name = slash ? slash + 1 : path;
                char folder[PATH_MAX];
                recent_folder(folder, sizeof(folder), path);
                float nx = ui_draw_text(dev, name, -1, pad * 1.6f, y + text_dy, size, theme.text);
                char shown[PATH_MAX];
                ui_ellipsize(shown, sizeof(shown), folder, (float)w - pad * 2.0f - (nx + pad), size * 0.9f);
                ui_draw_text(dev, shown, -1, nx + pad, y + text_dy, size * 0.9f, theme.dim);
            } else {
                const DirEntry *e = &d->entries[d->matches[d->list_scroll + row]];
                float nx = ui_draw_text(dev, e->name, -1, pad * 1.6f, y + text_dy, size, e->is_dir ? theme.accent : theme.text);
                if (e->is_dir) ui_draw_text(dev, "/", 1, nx, y + text_dy, size, theme.accent);
            }
            y += row_h;
        }
        if (d->match_count == 0 && d->valid_len == d->input_len && !(d->in_folder && d->folder_listing)) {
            const char *empty = d->recent_mode && !d->in_folder ? "no recent files yet" : "no documents here";
            ui_draw_text(dev, empty, -1, pad * 1.6f, y + text_dy, size, theme.dim);
            y += row_h;
        }

        if (d->in_folder) open_dialog_draw_box(dev, d, pad * 1.6f, l.box_y, row_h, size, pr);

        // Footer: position in the list, or an error; on the right, where
        // Enter opens the file (if there's room for it).
        y = (float)h - pad - row_h;
        float footer_end = pad * 1.6f;
        if (d->error[0]) {
            footer_end = ui_draw_text(dev, d->error, -1, pad * 1.6f, y + text_dy, size, theme.invalid);
        } else if (d->in_folder && d->folder_listing) {
            footer_end = ui_draw_text(dev, "Looking through the folder…", -1, pad * 1.6f, y + text_dy, size, theme.dim);
        } else if (d->match_count > OPEN_VISIBLE_ROWS) {
            char info[64];
            snprintf(info, sizeof(info), "%d of %d", d->selected + 1, d->match_count);
            footer_end = ui_draw_text(dev, info, -1, pad * 1.6f, y + text_dy, size, theme.dim);
        }
        const char *hint = open_dialog_hint(d);
        float hint_size = size * 0.85f;
        float hint_x = (float)w - pad * 1.6f - ui_text_width(hint, -1, hint_size);
        if (hint_x > footer_end + pad * 2.0f) ui_draw_text(dev, hint, -1, hint_x, y + text_dy, hint_size, theme.dim);

        fz_close_device(ctx, dev);

        ui_upload(renderer, pix, &d->texture, &d->tex_w, &d->tex_h);
    }
    fz_always(ctx) {
        fz_drop_device(ctx, dev);
        fz_drop_pixmap(ctx, pix);
    }
    fz_catch(ctx) {
        fprintf(stderr, "error: could not draw open dialog: %s\n", fz_caught_message(ctx));
        fz_ignore_error(ctx); // reported above; tells mupdf it's handled
    }
}

// The mouse is at (mx, my), negative if not over the window.
static void open_dialog_draw(OpenDialog *d, SDL_Renderer *renderer, int out_w, int out_h, float mx, float my, float pr) {
    // Dim the document behind the panel.
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, theme.dark ? 120 : 70);
    SDL_RenderFillRect(renderer, nullptr);
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);

    OpenDialogLayout l = open_dialog_layout(d->in_folder, out_w, out_h, pr);
    SDL_Rect dst = l.panel;
    if (dst.w < 1 || dst.h < 1) return;

    int hover = open_dialog_match_at(d, l, mx, my);
    if (d->hover != hover) d->dirty = true;
    d->hover = hover;
    bool box_hover = open_dialog_on_box(l, mx, my);
    if (d->box_hover != box_hover) d->dirty = true;
    d->box_hover = box_hover;
    if (d->dirty || !d->texture || d->tex_w != dst.w || d->tex_h != dst.h) {
        open_dialog_render(d, renderer, l, pr);
        d->dirty = false;
    }
    if (!d->texture) return;

    draw_texture(renderer, d->texture, dst);
    ui_ime_area((SDL_Rect){ dst.x + d->ime_box.x, dst.y + d->ime_box.y, d->ime_box.w, d->ime_box.h }, d->ime_caret);
}
