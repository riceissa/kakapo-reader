// Command palette: Ctrl+K (also Ctrl+Shift+P, as in VS Code; :, as in
// vim; Alt+X, as in Emacs). #included from main.c (after history.c).
//
// A box at the top of the window lists what can be done right now, each
// with its shortcut: commands that can't run now (zoom with no document,
// Back with nowhere to go back to, ...) aren't listed. Type to narrow the
// list down; Enter runs the selected entry. main.c runs it with the
// same code as the keys, menus and toolbar buttons that do the same.
//
// Matching is fuzzy: the letters typed must appear in order, each one
// either at the start of a word or right after the one before, so "zi"
// finds "Zoom in" and "clp" "Close pane". Failing that, the words typed
// may come in any order ("zoom reset", "pane close"). Each
// command also has other words people may know it by (`also`: "bookmark"
// and "save location" find "Mark this spot"); when one of those is what
// matched, it's shown dimmed after the name. A plain substring anywhere
// matches too, ranked last.
//
// With a number typed (alone, or after something like "page" or "go
// to"), the first entry is "Go to page N". After the commands come the
// folders opened with "Open folder…" (picking one opens it again, or
// switches to its tab: tabs_open_folder), then the recently read files, matched by name (or anywhere in the path), which
// open as Quick open's (Ctrl+P) do: in a new tab, or with Shift+Enter in
// this pane, Ctrl+Enter in a new pane to the right, Ctrl+Shift+Enter below.
//
// With nothing typed, the commands run from the palette most recently
// come first (remembered until the reader quits).
//
// Keys:
//   typing, Backspace, Delete, Left/Right, Home/End   edit the query
//   Ctrl+Backspace                                     delete the last word
//   Ctrl+V                                             paste
//   Down/Up, Tab/Shift+Tab, Ctrl+N/Ctrl+P             select the next/previous entry
//   PageDown/PageUp                                    by a screenful
//   Enter                                              run the selected entry
//   Shift/Ctrl/Ctrl+Shift+Enter                        a recent file: open it in this pane / a split
//   Esc, Ctrl+K, Ctrl+Shift+P, Alt+X                   close
// A click on an entry runs it (as Enter with the same modifiers); a click
// outside the palette closes it. The wheel scrolls the list. The entry under
// the mouse is shaded, but not selected: that's only for the keys.

constexpr int   PALETTE_VISIBLE_ROWS = 12;     // entries shown at once
constexpr float PALETTE_FONT_PX      = 14.0f;  // logical pixels
constexpr float PALETTE_MAX_WIDTH_PX = 640.0f; // logical pixels
constexpr int   PALETTE_MAX_RECENT   = 200;    // recent files listed

enum command : int {
    CMD_NONE,
    CMD_PALETTE,
    CMD_OPEN, CMD_OPEN_FOLDER, CMD_QUICK_OPEN, CMD_NEW_TAB,
    CMD_FIND_IN_FOLDER, CMD_FOLDER_TREE, // in a folder's tab
    CMD_SEARCH_FOLDER, CMD_SEARCH_OPEN, // many documents at once (find.c); Ctrl+Shift+F
    CMD_OPEN_MATCH, // the selected one in a list of them: not in the palette (see main's match_where)
    CMD_OPEN_TREE_FILE, // the tree's: not in the palette (see main's tree_file)
    CMD_CLOSE_PANE, // Ctrl+W: the pane, or with its tab's last pane the tab, or with the last tab, quit
    CMD_CLOSE_OTHER_PANES, CMD_CLOSE_TAB, CMD_REOPEN_CLOSED,
    CMD_SPLIT_RIGHT, CMD_SPLIT_DOWN,
    CMD_NEXT_TAB, CMD_PREV_TAB, CMD_LAST_USED_TAB,
    CMD_ZOOM_IN, CMD_ZOOM_OUT, CMD_ZOOM_RESET,
    CMD_FIND, CMD_FIND_NEXT, CMD_FIND_PREV,
    CMD_BACK, CMD_FORWARD, CMD_MARK,
    CMD_FIRST_PAGE, CMD_LAST_PAGE, CMD_NEXT_PAGE, CMD_PREV_PAGE, CMD_GOTO_PAGE,
    CMD_SIDEBAR, CMD_PROPERTIES,
    CMD_RELOAD, // Ctrl+R, F5
    CMD_COPY, CMD_COPY_RAW,
    CMD_DOC_THEME_TOGGLE, // I
    CMD_DOC_THEME_AUTO, CMD_DOC_THEME_LIGHT, CMD_DOC_THEME_DARK, // in theme_mode order
    CMD_UI_THEME_AUTO,  CMD_UI_THEME_LIGHT,  CMD_UI_THEME_DARK,  // same
    CMD_SKIN_DEFAULT, CMD_SKIN_FAIRYTALE, CMD_SKIN_TROPICAL, // in enum skin order
    CMD_ABOUT,
    CMD_HONK, // hidden: see palette_refresh
    CMD_QUIT,
    // Palette entries that carry an argument.
    CMD_GOTO_PAGE_N,   // PaletteItem.page
    CMD_OPEN_RECENT_FILE, // PaletteItem.path
    CMD_OPEN_RECENT_FOLDER, // same
    CMD_COUNT,
};

// Names, shortcuts and other words for the commands. Some names and
// shortcuts depend on the moment; palette_begin picks those.
typedef struct {
    const char *name;
    const char *keys;
    const char *also; // comma-separated
} CommandInfo;

static const CommandInfo COMMANDS[CMD_COUNT] = {
    [CMD_OPEN]              = { "Open file…",           "Ctrl+O",
                                "load, browse, choose file, document, pdf, epub" },
    [CMD_OPEN_FOLDER]       = { "Open folder…",         "",
                                "browse folder, choose folder, directory, library, give access, allow folder, add folder" },
    [CMD_FIND_IN_FOLDER]    = { "Find file in folder…", "",
                                "open file in folder, go to file, list files, all files" },
    [CMD_SEARCH_FOLDER]     = { "Search folder…",       "Ctrl+Shift+F",
                                "find in folder, find in files, grep, full text search, search all files, search every document, search directory" },
    [CMD_SEARCH_OPEN]       = { "Search all open documents…", "",
                                "find in all tabs, search tabs, search everywhere, find in open files, search all files, grep, full text search" },
    [CMD_FOLDER_TREE]       = { "Folder tree",          "",
                                "folder sidebar, file tree, files, explorer, toggle folder, show files, hide files" },
    [CMD_OPEN_RECENT_FOLDER] = { "",                    "",
                                "open folder, browse folder, directory" },
    [CMD_QUICK_OPEN]        = { "Quick open…",          "Ctrl+P",
                                "open recent file, history, recently read, previous files, reopen, go to file" },
    [CMD_NEW_TAB]           = { "New tab",              "Ctrl+T",
                                "open in new tab, add tab, another document" },
    [CMD_CLOSE_PANE]        = { "Close pane",           "Ctrl+W",
                                "close split, unsplit, close view, remove pane" },
    [CMD_CLOSE_OTHER_PANES] = { "Close other panes",    "",
                                "only this pane, unsplit, single pane, maximize pane, keep this pane" },
    [CMD_CLOSE_TAB]         = { "Close tab",            "",
                                "close document, close file, remove tab" },
    [CMD_RELOAD]            = { "Reload document",      "Ctrl+R, F5",
                                "refresh, read again, changed on disk, rebuilt, missing file, retry, drive, plugged in, reopen" },
    [CMD_REOPEN_CLOSED]     = { "Reopen closed tab",    "Ctrl+Shift+T",
                                "undo close, restore tab, restore pane, closed split, bring back, recently closed" },
    [CMD_SPLIT_RIGHT]       = { "Split right",          "Ctrl+Enter",
                                "split vertically, side by side, new pane, two panes, compare, duplicate view" },
    [CMD_SPLIT_DOWN]        = { "Split down",           "Ctrl+Shift+Enter",
                                "split horizontally, below, new pane, two panes, compare, duplicate view" },
    [CMD_NEXT_TAB]          = { "Next tab",             "Ctrl+PageDown",
                                "switch tab, tab to the right, following tab" },
    [CMD_PREV_TAB]          = { "Previous tab",         "Ctrl+PageUp",
                                "switch tab, tab to the left" },
    [CMD_LAST_USED_TAB]     = { "Last used tab",        "Ctrl+Tab",
                                "switch tab, recent tab, switch back, alternate tab, toggle tab" },
    [CMD_ZOOM_IN]           = { "Zoom in",              "+, Ctrl++",
                                "magnify, bigger, larger, enlarge, increase size, text size" },
    [CMD_ZOOM_OUT]          = { "Zoom out",             "-, Ctrl+-",
                                "smaller, shrink, reduce, decrease size, text size" },
    [CMD_ZOOM_RESET]        = { "Reset zoom to 100%",   "Ctrl+0",
                                "actual size, original size, normal size, default zoom, unzoom" },
    [CMD_FIND]              = { "Find in document",     "Ctrl+F, /",
                                "search, look for, look up, text" },
    [CMD_FIND_NEXT]         = { "Next match",           "Ctrl+G, N",
                                "find next, search again, next result, next hit, next occurrence" },
    [CMD_FIND_PREV]         = { "Previous match",       "Ctrl+Shift+G, Shift+N",
                                "find previous, previous result, previous hit, previous occurrence" },
    [CMD_BACK]              = { "Back",                 "Alt+Left",
                                "go back, previous location, return, undo jump, jump back, history" },
    [CMD_FORWARD]           = { "Forward",              "Alt+Right",
                                "go forward, next location, redo jump, history" },
    [CMD_MARK]              = { "Mark this spot",       "M",
                                "save location, save position, save place, remember place, bookmark, set mark, anchor" },
    [CMD_FIRST_PAGE]        = { "Go to first page",     "Home",
                                "beginning, start, top, cover" },
    [CMD_LAST_PAGE]         = { "Go to last page",      "End",
                                "end, bottom, finish" },
    [CMD_NEXT_PAGE]         = { "Next page",            "",
                                "page forward, turn page, following page" },
    [CMD_PREV_PAGE]         = { "Previous page",        "",
                                "page back, turn page back" },
    [CMD_GOTO_PAGE]         = { "Go to page…",          "",
                                "jump to page, page number, skip to page" },
    [CMD_SIDEBAR]           = { "Table of contents",    "F12",
                                "outline, contents, chapters, sections, sidebar, navigation, toc, index" },
    [CMD_PROPERTIES]        = { "Document properties",  "Ctrl+D",
                                "info, information, metadata, details, fonts, author, title, file size" },
    [CMD_COPY]              = { "Copy",                 "Ctrl+C",
                                "copy selection, copy text, clipboard, copy clean text" },
    [CMD_COPY_RAW]          = { "Copy raw text",        "Ctrl+Shift+C",
                                "copy selection, clipboard, copy lines, copy as is" },
    [CMD_DOC_THEME_AUTO]    = { "Document theme: Auto", "",
                                "follow system, system theme, colors, paper, page color" },
    [CMD_DOC_THEME_LIGHT]   = { "Document theme: Light","",
                                "light mode, day mode, white pages, colors, paper, page color" },
    [CMD_DOC_THEME_DARK]    = { "Document theme: Dark", "",
                                "dark mode, night mode, black pages, invert colors, colors, paper, page color" },
    [CMD_UI_THEME_AUTO]     = { "Interface theme: Auto","",
                                "follow system, system theme, appearance, colors" },
    [CMD_UI_THEME_LIGHT]    = { "Interface theme: Light","",
                                "light mode, day mode, appearance, colors" },
    [CMD_UI_THEME_DARK]     = { "Interface theme: Dark","",
                                "dark mode, night mode, appearance, colors" },
    [CMD_SKIN_DEFAULT]      = { "Skin: Default",        "",
                                "appearance, look, style, theme, plain, normal, standard, gray, grey" },
    [CMD_SKIN_FAIRYTALE]    = { "Skin: Fairytale",      "",
                                "appearance, look, style, theme, pink, cream, cute, girly, pretty, clouds, rainbow, kawaii" },
    [CMD_SKIN_TROPICAL]     = { "Skin: Tropical",       "",
                                "appearance, look, style, theme, green, jungle, river, palm trees, penguins, alligators, sunshine, sunset, beach, summer" },
    [CMD_ABOUT]             = { "About Kakapo Reader",  "",
                                "version, commit, build, flatpak, native, info, information, credits, license, bug report" },
    [CMD_HONK]              = { "Honk!",                "", "" },
    [CMD_QUIT]              = { "Quit",                 "Ctrl+Q",
                                "exit, close window, close app, leave" },
};

typedef struct {
    enum command cmd;
    const char  *name;
    const char  *keys; // shortcut, dimmed on the right; for a recent file or folder, the folder it's in
    const char  *also;
    const char  *path;  // CMD_OPEN_RECENT_FILE, CMD_OPEN_RECENT_FOLDER
    const char  *shown; // and the path shown for it (recent_shown_path)
    int          page; // CMD_GOTO_PAGE_N: 0-based
} PaletteItem;

typedef struct {
    int item;
    int score;
    Str         why;  // the other word that matched (in the item's `also`), or {}
} PaletteMatch;

constexpr int PALETTE_MAX_ITEMS = CMD_COUNT + HISTORY_MAX_FOLDERS + PALETTE_MAX_RECENT + 1;

typedef struct {
    bool open;

    char query[256]; // UTF-8; caret is a byte offset
    int  query_len;
    int  caret;
    const char *skip_text; // the text event of the key that opened it (Alt+X's "x"), not to be typed

    // What can be done now (made by palette_begin), and which of it
    // matches the query, best first.
    PaletteItem  items[PALETTE_MAX_ITEMS];
    int          item_count;  // the fixed ones; a "Go to page N" may follow
    int          page_count;  // of the document (0: none), for "Go to page N"
    char         goto_name[64];
    PaletteMatch matches[PALETTE_MAX_ITEMS];
    int          match_count;
    int          selected;
    int          list_scroll; // first visible match
    int          hover;       // the match under the mouse, or -1, as last drawn
    float        wheel_rest;  // see ui_wheel_rows
    Arena        arena;       // recent files' paths and folders

    PaletteItem result; // what Enter or a click picked
    enum open_where where; // for a recent file: how Enter was pressed (or it was clicked)

    SDL_Texture *texture;
    int  tex_w, tex_h;
    bool dirty;
    SDL_Rect ime_box; // the query box and the caret's x in it, in the
    int  ime_caret;   // texture, as last drawn (for the IME: ui_ime_area)
} Palette;

static Palette palette;

// Commands run from the palette, most recent first (this run only).
static enum command palette_used[CMD_COUNT];
static int palette_used_count;

// --- Matching ------------------------------------------------------------------

static bool fuzzy_is_alnum(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c >= 0x80;
}

static bool fuzzy_word_start(Str s, ptrdiff_t i) {
    if (i == 0) return true;
    unsigned char a = (unsigned char)s.ptr[i - 1], b = (unsigned char)s.ptr[i];
    if (!fuzzy_is_alnum(a) && fuzzy_is_alnum(b)) return true;
    if (a >= 'a' && a <= 'z' && b >= 'A' && b <= 'Z') return true; // camelCase
    if (!(a >= '0' && a <= '9') && b >= '0' && b <= '9') return true;
    return false;
}

static char fuzzy_lower(char c) {
    return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
}

// Whether q (lowercase) is anywhere in s, ignoring case.
static bool fuzzy_contains(Str s, Str q) {
    for (ptrdiff_t i = 0; i + q.len <= s.len; i++) {
        ptrdiff_t k = 0;
        while (k < q.len && fuzzy_lower(s.ptr[i + k]) == q.ptr[k]) k++;
        if (k == q.len) return true;
    }
    return false;
}

// How well `q` (lowercase, no spaces) matches `s`, or -1 if it doesn't. Each letter of q must be found in s in order, at
// the start of a word or right after the letter before it. Runs of
// letters score more than letters scattered over words, and starting at
// the very start of s more than anywhere else. If that fails, q anywhere
// in s scores 1.
static int fuzzy_score(Str s, Str q) {
    if (q.len == 0) return 0;
    if (q.len > s.len || s.len > 255) return -1;
    int m = (int)q.len, n = (int)s.len;

    // prev[j]: the best score with the previous letter of q at s[j] (-1: can't).
    int buf[2][256];
    int *prev = buf[0], *cur = buf[1];
    for (int k = 0; k < m; k++) {
        int best_before = -1; // best of prev[0 .. j-1]
        for (int j = 0; j < n; j++) {
            cur[j] = -1;
            if (fuzzy_lower(s.ptr[j]) == q.ptr[k]) {
                bool start = fuzzy_word_start(s, j);
                if (k == 0) {
                    if (start) cur[j] = j == 0 ? 3 : 2;
                } else {
                    if (j > 0 && prev[j - 1] >= 0) cur[j] = prev[j - 1] + 3;
                    if (start && best_before >= 0) cur[j] = SDL_max(cur[j], best_before + 2);
                }
            }
            if (k > 0) best_before = SDL_max(best_before, prev[j]);
        }
        int *t = prev; prev = cur; cur = t;
    }
    int best = -1;
    for (int j = 0; j < n; j++) best = SDL_max(best, prev[j]);
    if (best >= 0) return best;
    return fuzzy_contains(s, q) ? 1 : -1;
}

// The query as fuzzy_score wants it: lowercase, spaces dropped.
static void palette_squeeze(char *out, size_t size, Str s) {
    size_t n = 0;
    for (ptrdiff_t i = 0; i < s.len && n + 1 < size; i++) {
        if (str_is_space(s.ptr[i])) continue;
        out[n++] = fuzzy_lower(s.ptr[i]);
    }
    out[n] = 0;
}

// The query, ready for matching: q is all of it squeezed (see
// palette_squeeze); words are its words, each squeezed.
typedef struct {
    char q[256];
    char words[8][64];
    int  word_count;
} PaletteQuery;

static PaletteQuery palette_query(Str s) {
    PaletteQuery pq = {};
    palette_squeeze(pq.q, sizeof(pq.q), s);
    for (Str word; pq.word_count < 8 && (word = str_chop_word(&s)).len > 0; ) {
        palette_squeeze(pq.words[pq.word_count++], sizeof(pq.words[0]), word);
    }
    return pq;
}

// How well the query matches s: all of it in order
// (fuzzy_score), or else each of its words somewhere, in any order
// ("zoom reset" for "Reset zoom"), which scores less. -1: no match.
static int palette_text_score(Str s, const PaletteQuery *pq) {
    int score = fuzzy_score(s, str_from_cstr(pq->q));
    if (score >= 0 || pq->word_count < 2) return score;
    score = 0;
    for (int k = 0; k < pq->word_count; k++) {
        int w = fuzzy_score(s, str_from_cstr(pq->words[k]));
        if (w < 0) return -1;
        score += w;
    }
    return score / 2;
}

// The best score of the query against item: its name (preferred), its
// other words, and for a recent file or folder the whole path.
static PaletteMatch palette_score(const PaletteItem *it, const PaletteQuery *pq) {
    PaletteMatch best = { .score = -1 };
    int s = palette_text_score(str_from_cstr(it->name), pq);
    if (s >= 0) best.score = s + 2;
    if (it->path && best.score < 0 && (fuzzy_contains(str_from_cstr(it->shown), str_from_cstr(pq->q)) ||
                                       fuzzy_contains(str_from_cstr(it->path), str_from_cstr(pq->q)))) {
        best.score = 1;
    }
    for (Str also = it->also ? str_from_cstr(it->also) : (Str){}; also.len > 0; ) {
        Str w = str_trim_left(str_chop_by_delim(&also, ','));
        if (w.len == 0) continue;
        int sc = palette_text_score(w, pq);
        if (sc > best.score) best = (PaletteMatch){ .score = sc, .why = w };
    }
    return best;
}

// "42", "p 42", "page 42", "go to 42": the page number, or 0.
static int palette_page_number(Str q) {
    while (q.len > 0 && q.ptr[q.len - 1] == ' ') q.len--;
    ptrdiff_t start = q.len;
    while (start > 0 && q.ptr[start - 1] >= '0' && q.ptr[start - 1] <= '9') start--;
    int n;
    if (start == q.len || q.len - start > 9 || !str_to_int((Str){ q.ptr + start, q.len - start }, &n)) return 0;
    char before[256];
    palette_squeeze(before, sizeof(before), (Str){ q.ptr, start });
    if (before[0] && fuzzy_score(S("go to page"), str_from_cstr(before)) < 2) return 0;
    return n;
}

// Remake the matches after the query changed.
static void palette_refresh(Palette *p) {
    p->dirty = true;
    p->selected = 0;
    p->list_scroll = 0;
    p->match_count = 0;

    Str query = { p->query, p->query_len };
    PaletteQuery pq = palette_query(query);

    int n = palette_page_number(query);
    if (p->page_count > 0 && n >= 1 && n <= p->page_count) {
        snprintf(p->goto_name, sizeof(p->goto_name), "Go to page %d", n);
        PaletteItem *it = &p->items[p->item_count];
        *it = (PaletteItem){ .cmd = CMD_GOTO_PAGE_N, .name = p->goto_name, .keys = "", .page = n - 1 };
        p->matches[p->match_count++] = (PaletteMatch){ .item = p->item_count, .score = 1000 };
    }

    // A secret, in the Fairytale skin: "honk" or "goose" (that word alone)
    // calls the goose (fairytale.c). It takes the slot "Go to page N" would.
    if (theme.skin == SKIN_FAIRYTALE &&
        (strcmp(pq.q, "honk") == 0 || strcmp(pq.q, "honk!") == 0 || strcmp(pq.q, "goose") == 0)) {
        p->items[p->item_count] = (PaletteItem){ .cmd = CMD_HONK, .name = COMMANDS[CMD_HONK].name, .keys = "" };
        p->matches[p->match_count++] = (PaletteMatch){ .item = p->item_count, .score = 1000 };
    }

    for (int i = 0; i < p->item_count; i++) {
        PaletteMatch m = pq.q[0] ? palette_score(&p->items[i], &pq) : (PaletteMatch){ .score = 0 };
        if (m.score < 0) continue;
        m.item = i;
        // Better first; equal ones keep the items' order (insertion sort is stable).
        int at = p->match_count++;
        while (at > 0 && p->matches[at - 1].score < m.score) {
            p->matches[at] = p->matches[at - 1];
            at--;
        }
        p->matches[at] = m;
    }
}

// --- Opening, editing, picking ---------------------------------------------------

static void palette_add(Palette *p, enum command cmd, const char *name, const char *keys) {
    if (p->item_count >= PALETTE_MAX_ITEMS - 1) return; // one left for "Go to page N"
    p->items[p->item_count++] = (PaletteItem){
        .cmd  = cmd,
        .name = name ? name : COMMANDS[cmd].name,
        .keys = keys ? keys : COMMANDS[cmd].keys,
        .also = COMMANDS[cmd].also,
    };
}

// Open the palette with what can be done now in reader r's pane: folder is
// its tab's (or nullptr), split
// (r's tab has other panes), tab_n (how many there are), hbar (r's pages
// are wider than the pane: Left/Right scroll sideways instead of paging).
static void palette_begin(Palette *p, const Reader *r, const Folder *folder, bool split, int tab_n, bool hbar) {
    ui_init();
    p->item_count = 0;
    bool doc = r->doc != nullptr;

    // What's possible, in the order they're listed. `used` marks those
    // to go first instead.
    enum command list[CMD_COUNT];
    int n = 0;
    list[n++] = CMD_OPEN;
    list[n++] = CMD_OPEN_FOLDER;
    list[n++] = CMD_QUICK_OPEN;
    if (folder) {
        list[n++] = CMD_SEARCH_FOLDER;
        list[n++] = CMD_FIND_IN_FOLDER;
        list[n++] = CMD_FOLDER_TREE;
    }
    bool any_open = false;
    for (int i = 0; i < tab_count; i++) any_open = any_open || pane_has_doc(tabs[i].root);
    if (any_open) list[n++] = CMD_SEARCH_OPEN;
    if (r->find) {
        list[n++] = CMD_FIND;
        list[n++] = CMD_RELOAD;
    }
    if (doc) {
        list[n++] = CMD_FIND;
        if (search_active(r) && (r->search.hit_count > 0 || search_scanning(r))) {
            list[n++] = CMD_FIND_NEXT;
            list[n++] = CMD_FIND_PREV;
        }
        list[n++] = CMD_GOTO_PAGE;
        list[n++] = CMD_FIRST_PAGE;
        list[n++] = CMD_LAST_PAGE;
        list[n++] = CMD_NEXT_PAGE;
        list[n++] = CMD_PREV_PAGE;
        if (reader_history_peek(r, -1)) list[n++] = CMD_BACK;
        if (reader_history_peek(r, +1)) list[n++] = CMD_FORWARD;
        list[n++] = CMD_MARK;
        if (zoom_step(r->zoom, +1) != r->zoom) list[n++] = CMD_ZOOM_IN;
        if (zoom_step(r->zoom, -1) != r->zoom) list[n++] = CMD_ZOOM_OUT;
        if (zoom_percent(r->zoom) != zoom_percent(ZOOM_DEFAULT)) list[n++] = CMD_ZOOM_RESET;
        if (r->has_selection) {
            list[n++] = CMD_COPY;
            list[n++] = CMD_COPY_RAW;
        }
        list[n++] = CMD_SIDEBAR;
        list[n++] = CMD_PROPERTIES;
        list[n++] = CMD_RELOAD;
        list[n++] = CMD_SPLIT_RIGHT;
        list[n++] = CMD_SPLIT_DOWN;
    }
    if (r->missing) list[n++] = CMD_RELOAD;
    if (split) {
        list[n++] = CMD_CLOSE_PANE;
        list[n++] = CMD_CLOSE_OTHER_PANES;
    }
    list[n++] = CMD_NEW_TAB;
    list[n++] = CMD_CLOSE_TAB;
    if (closed_count > 0) list[n++] = CMD_REOPEN_CLOSED;
    if (tab_n > 1) {
        list[n++] = CMD_NEXT_TAB;
        list[n++] = CMD_PREV_TAB;
        list[n++] = CMD_LAST_USED_TAB;
    }
    // The theme choices other than the current ones.
    for (int k = 0; k < 3; k++) {
        if ((enum theme_mode)k != theme_doc_mode) list[n++] = (enum command)(CMD_DOC_THEME_AUTO + k);
    }
    for (int k = 0; k < 3; k++) {
        if ((enum theme_mode)k != theme_ui_mode) list[n++] = (enum command)(CMD_UI_THEME_AUTO + k);
    }
    for (int k = 0; k < SKIN_COUNT; k++) {
        if ((enum skin)k != theme_skin) list[n++] = (enum command)(CMD_SKIN_DEFAULT + k);
    }
    list[n++] = CMD_ABOUT;
    list[n++] = CMD_QUIT;

    // Recently used first, then the rest in order.
    bool possible[CMD_COUNT] = {}, listed[CMD_COUNT] = {};
    for (int i = 0; i < n; i++) possible[list[i]] = true;
    enum command order[CMD_COUNT];
    int count = 0;
    for (int k = 0; k < palette_used_count; k++) {
        if (!possible[palette_used[k]]) continue;
        order[count++] = palette_used[k];
        listed[palette_used[k]] = true;
    }
    for (int i = 0; i < n; i++) {
        if (!listed[list[i]]) order[count++] = list[i];
    }

    // The theme the I key would switch the document to.
    enum command i_theme = doc_theme.dark ? CMD_DOC_THEME_LIGHT : CMD_DOC_THEME_DARK;
    for (int i = 0; i < count; i++) {
        enum command c = order[i];
        const char *name = nullptr, *keys = nullptr;
        if (c == CMD_SIDEBAR) name = r->sidebar_open ? "Hide table of contents" : "Show table of contents";
        if (c == CMD_SEARCH_OPEN && !folder) keys = "Ctrl+Shift+F";
        if (c == CMD_FIND && r->find)   name = "Search for something else";
        if (c == CMD_RELOAD && r->find) name = "Search again";
        if (c == CMD_FOLDER_TREE) name = folder->hidden ? "Show folder tree" : "Hide folder tree";
        if (c == CMD_CLOSE_TAB && !split) keys = "Ctrl+W";
        if (c == i_theme) keys = "I";
        if (c == CMD_NEXT_PAGE) keys = hbar ? "" : "Right, L";
        if (c == CMD_PREV_PAGE) keys = hbar ? "" : "Left, H";
        palette_add(p, c, name, keys);
    }

    // Folders opened before that are still there: name, and the folder
    // it's in dimmed (with ~ for home; the real one for a document portal
    // path).
    arena_reset(&p->arena);
    history_load();
    for (int i = 0; i < history_folder_count; i++) {
        if (!path_is_dir(history_folders[i]) || p->item_count >= PALETTE_MAX_ITEMS - 1) continue;
        char host[PATH_MAX], name[PATH_MAX + 1], folder[PATH_MAX];
        const char *path  = arena_strdup(&p->arena, history_folders[i]);
        const char *shown = portal_host_path(path, host, sizeof(host)) ? arena_strdup(&p->arena, host) : path;
        const char *slash = strrchr(shown, '/');
        snprintf(name, sizeof(name), "%s/", slash ? slash + 1 : shown);
        recent_folder(folder, sizeof(folder), shown);
        p->items[p->item_count++] = (PaletteItem){
            .cmd   = CMD_OPEN_RECENT_FOLDER,
            .name  = arena_strdup(&p->arena, name),
            .keys  = arena_strdup(&p->arena, folder),
            .also  = COMMANDS[CMD_OPEN_RECENT_FOLDER].also,
            .path  = path,
            .shown = shown,
        };
    }

    // Recent files, the same way.
    static const char *recent[PALETTE_MAX_RECENT];
    int nr = history_recent(recent, PALETTE_MAX_RECENT, doc ? r->path : nullptr);
    for (int i = 0; i < nr; i++) {
        const char *path  = arena_strdup(&p->arena, recent[i]);
        const char *shown = arena_strdup(&p->arena, recent_shown_path(recent[i]));
        const char *slash = strrchr(shown, '/');
        char folder[PATH_MAX];
        recent_folder(folder, sizeof(folder), shown);
        if (p->item_count >= PALETTE_MAX_ITEMS - 1) break;
        p->items[p->item_count++] = (PaletteItem){
            .cmd   = CMD_OPEN_RECENT_FILE,
            .name  = slash ? slash + 1 : shown,
            .keys  = arena_strdup(&p->arena, folder),
            .path  = path,
            .shown = shown,
        };
    }

    p->page_count = doc ? r->page_count : 0;
    p->query[0] = 0;
    p->query_len = 0;
    p->caret = 0;
    p->skip_text = nullptr;
    palette_refresh(p);
    p->open = true;
}

static void palette_end(Palette *p) {
    p->open = false;
}

// The entry at match index `i` was picked, with `mod` held: remember it in
// p->result.
static void palette_pick(Palette *p, int i, SDL_Keymod mod) {
    p->result = p->items[p->matches[i].item];
    p->where  = open_where_for(mod);
    enum command c = p->result.cmd;
    if (c == CMD_GOTO_PAGE_N || c == CMD_OPEN_RECENT_FILE || c == CMD_OPEN_RECENT_FOLDER || c == CMD_HONK) return; // (keep the secret)
    // Remember it as used most recently (each command is in the list once).
    int at = 0;
    while (at < palette_used_count && palette_used[at] != c) at++;
    if (at == palette_used_count) palette_used_count++;
    memmove(&palette_used[1], &palette_used[0], at * sizeof(palette_used[0]));
    palette_used[0] = c;
}

static void palette_insert(Palette *p, const char *s) {
    int n = 0;
    while (s[n] && s[n] != '\n' && s[n] != '\r') n++; // paste: first line only
    if (n == 0 || p->query_len + n >= (int)sizeof(p->query)) return;
    memmove(p->query + p->caret + n, p->query + p->caret, p->query_len - p->caret + 1);
    memcpy(p->query + p->caret, s, n);
    p->query_len += n;
    p->caret += n;
    palette_refresh(p);
}

static void palette_delete_range(Palette *p, int from, int to) {
    if (from >= to) return;
    memmove(p->query + from, p->query + to, p->query_len - to + 1);
    p->query_len -= to - from;
    p->caret = from;
    palette_refresh(p);
}

static void palette_select(Palette *p, int i) {
    if (p->match_count == 0) return;
    p->selected = SDL_clamp(i, 0, p->match_count - 1);
    if (p->selected < p->list_scroll) p->list_scroll = p->selected;
    if (p->selected >= p->list_scroll + PALETTE_VISIBLE_ROWS) p->list_scroll = p->selected - PALETTE_VISIBLE_ROWS + 1;
    p->dirty = true;
}

// Up/Down wrap around; PageUp/PageDown stop at the ends.
static void palette_move(Palette *p, int delta) {
    if (p->match_count == 0) return;
    palette_select(p, (p->selected + delta + p->match_count) % p->match_count);
}

static void palette_scroll(Palette *p, float dy) {
    int max_scroll = SDL_max(0, p->match_count - PALETTE_VISIBLE_ROWS);
    p->list_scroll = SDL_clamp(p->list_scroll + ui_wheel_rows(&p->wheel_rest, dy), 0, max_scroll);
    p->dirty = true;
}

enum palette_action : int {
    PALETTE_ACTION_NONE,
    PALETTE_ACTION_CLOSE,
    PALETTE_ACTION_RUN, // run p->result
};

[[nodiscard]] static enum palette_action palette_handle_event(Palette *p, const SDL_Event *e) {
    const char *skip = p->skip_text;
    p->skip_text = nullptr;
    if (e->type == SDL_EVENT_TEXT_INPUT) {
        if (!(skip && strcmp(e->text.text, skip) == 0)) palette_insert(p, e->text.text);
        return PALETTE_ACTION_NONE;
    }
    if (e->type != SDL_EVENT_KEY_DOWN) return PALETTE_ACTION_NONE;

    SDL_Keymod mod = e->key.mod;
    bool ctrl  = mod & SDL_KMOD_CTRL;
    bool shift = mod & SDL_KMOD_SHIFT;
    bool alt   = mod & SDL_KMOD_ALT;
    SDL_Keycode key = event_key(e);
    if (alt) return key == SDLK_X ? PALETTE_ACTION_CLOSE : PALETTE_ACTION_NONE;
    if (ctrl) {
        switch (key) {
        case SDLK_K: return PALETTE_ACTION_CLOSE;
        case SDLK_RETURN: case SDLK_KP_ENTER: // open a recent file in a split; nothing else takes Ctrl
            if (p->match_count == 0 || p->items[p->matches[p->selected].item].cmd != CMD_OPEN_RECENT_FILE) break;
            palette_pick(p, p->selected, mod);
            return PALETTE_ACTION_RUN;
        case SDLK_P: if (shift) return PALETTE_ACTION_CLOSE; palette_move(p, -1); break;
        case SDLK_N: palette_move(p, 1); break;
        case SDLK_V: {
            char *clip = SDL_GetClipboardText();
            if (clip) palette_insert(p, clip);
            SDL_free(clip);
        } break;
        case SDLK_BACKSPACE: {
            // The word before the caret (and the spaces after it).
            int i = p->caret;
            while (i > 0 && p->query[i - 1] == ' ') i--;
            while (i > 0 && p->query[i - 1] != ' ') i--;
            palette_delete_range(p, i, p->caret);
        } break;
        }
        return PALETTE_ACTION_NONE;
    }
    switch (key) {
    case SDLK_ESCAPE: return PALETTE_ACTION_CLOSE;
    case SDLK_RETURN: case SDLK_KP_ENTER:
        if (p->match_count == 0) return PALETTE_ACTION_NONE;
        palette_pick(p, p->selected, mod);
        return PALETTE_ACTION_RUN;
    case SDLK_TAB:      palette_move(p, shift ? -1 : 1); break;
    case SDLK_DOWN:     palette_move(p, 1); break;
    case SDLK_UP:       palette_move(p, -1); break;
    case SDLK_PAGEDOWN: palette_select(p, p->selected + PALETTE_VISIBLE_ROWS); break;
    case SDLK_PAGEUP:   palette_select(p, p->selected - PALETTE_VISIBLE_ROWS); break;
    case SDLK_LEFT:  p->caret = utf8_prev(p->query, p->caret); p->dirty = true; break;
    case SDLK_RIGHT: p->caret = utf8_next(p->query, p->query_len, p->caret); p->dirty = true; break;
    case SDLK_HOME:  p->caret = 0; p->dirty = true; break;
    case SDLK_END:   p->caret = p->query_len; p->dirty = true; break;
    case SDLK_DELETE:    palette_delete_range(p, p->caret, utf8_next(p->query, p->query_len, p->caret)); break;
    case SDLK_BACKSPACE: palette_delete_range(p, utf8_prev(p->query, p->caret), p->caret); break;
    }
    return PALETTE_ACTION_NONE;
}

// --- Layout and drawing ------------------------------------------------------------
//
// Drawn into one pixmap (see ui.c) and uploaded as a texture, only when
// something changed.

typedef struct {
    SDL_FRect panel;  // output pixels
    float pad, size, row_h;
    float list_y;     // the first entry's top, from the panel's top
    int   rows;       // entries shown
} PaletteLayout;

// Centered under the toolbar, whose bottom is at `top`; as tall as the
// entries shown need.
static PaletteLayout palette_layout(const Palette *p, int out_w, int top, float pr) {
    PaletteLayout l = {};
    l.size  = PALETTE_FONT_PX * pr;
    l.row_h = SDL_roundf(l.size * 1.9f);
    l.pad   = SDL_roundf(8.0f * pr);
    l.rows  = SDL_max(1, SDL_min(p->match_count, PALETTE_VISIBLE_ROWS)); // 1: "no matches"
    float w = SDL_floorf(SDL_min((float)out_w - 2.0f * l.pad, PALETTE_MAX_WIDTH_PX * pr));
    l.list_y = l.pad + l.row_h + l.pad;
    float h = l.list_y + (float)l.rows * l.row_h + l.pad;
    l.panel = (SDL_FRect){ SDL_floorf(((float)out_w - w) / 2.0f), (float)top + l.pad, w, h };
    return l;
}

// The match index of the entry at (x, y), or -1.
static int palette_match_at(const Palette *p, PaletteLayout l, float x, float y) {
    if (!point_in_frect(x, y, l.panel)) return -1;
    float row_y = y - l.panel.y - l.list_y;
    if (row_y < 0.0f) return -1;
    int row = (int)(row_y / l.row_h);
    if (row >= l.rows) return -1;
    int i = p->list_scroll + row;
    return i < p->match_count ? i : -1;
}

static void palette_render(Palette *p, SDL_Renderer *renderer, PaletteLayout l, float pr) {
    fz_context *ctx = ui.ctx;
    int w = (int)l.panel.w, h = (int)l.panel.h;
    float size = l.size, row_h = l.row_h, pad = l.pad;
    float text_dy = row_h * 0.5f + size * 0.35f; // baseline offset within a row
    float small = size * 0.92f;

    fz_pixmap *pix = nullptr;
    fz_device *dev = nullptr;
    fz_var(pix);
    fz_var(dev);
    fz_try(ctx) {
        pix = fz_new_pixmap(ctx, fz_device_rgb(ctx), w, h, nullptr, 0);
        int border = SDL_max(1, (int)pr);
        pixmap_fill_rect(pix, 0, 0, w, h, theme.border);
        pixmap_fill_rect(pix, border, border, w - 2 * border, h - 2 * border, theme.panel);

        // The query box and its caret.
        float input_w = (float)w - 2 * pad;
        pixmap_fill_rect(pix, (int)pad, (int)pad, (int)input_w, (int)row_h, theme.field);
        float text_x0 = pad * 2.0f;
        float avail   = input_w - pad * 2.0f;
        // (What an input method is composing goes in at the caret, and
        // the caret is at the IME's cursor in it.)
        float caret_w = ui_text_width(p->query, p->caret, size) + ui_text_width(ime_edit.text, ime_edit.cursor, size);
        float shift   = caret_w > avail ? caret_w - avail : 0.0f;
        pixmap_fill_rect(pix, (int)(text_x0 + caret_w - shift), (int)(pad + row_h * 0.2f), SDL_max(1, (int)pr),
                         (int)(row_h * 0.6f), theme.text);
        p->ime_box = (SDL_Rect){ (int)pad, (int)pad, (int)input_w, (int)row_h };
        p->ime_caret = (int)(text_x0 + caret_w - shift - pad);

        // The rows under the mouse and selected.
        if (p->hover >= 0) {
            pixmap_fill_rect(pix, border, (int)(l.list_y + (float)(p->hover - p->list_scroll) * row_h), w - 2 * border,
                             (int)row_h, ui_hover_color());
        }
        int sel_row = p->selected - p->list_scroll;
        if (p->match_count > 0 && sel_row >= 0 && sel_row < l.rows) {
            pixmap_fill_rect(pix, border, (int)(l.list_y + (float)sel_row * row_h), w - 2 * border, (int)row_h,
                             theme.selected);
        }

        dev = fz_new_draw_device(ctx, fz_identity, pix);
        if (theme.skin == SKIN_FAIRYTALE) fairytale_palette_goose(dev, fz_make_rect(0, l.list_y, (float)w, (float)h), pr);
        if (theme.skin == SKIN_TROPICAL)  tropical_palette_island(dev, fz_make_rect(0, l.list_y, (float)w, (float)h), pr);
        float x = ui_draw_text(dev, p->query, p->caret, text_x0 - shift, pad + text_dy, size, theme.text);
        if (ui_ime_composing()) {
            x = ui_draw_ime_edit(dev, x, pad + text_dy, size, pr);
        }
        ui_draw_text(dev, p->query + p->caret, p->query_len - p->caret, x, pad + text_dy, size, theme.text);
        if (p->query_len == 0 && !ui_ime_composing()) {
            ui_draw_text(dev, "Type a command, a page number or a file name", -1, text_x0 + pad * 0.3f,
                         pad + text_dy, size, theme.dim);
        }

        float y = l.list_y;
        float x0 = pad * 2.0f, right = (float)w - pad * 2.0f;
        for (int row = 0; row < l.rows && p->list_scroll + row < p->match_count; row++) {
            const PaletteMatch *m = &p->matches[p->list_scroll + row];
            const PaletteItem *it = &p->items[m->item];
            float baseline = y + text_dy;
            const char *kind = it->cmd == CMD_OPEN_RECENT_FILE ? "Recent: " : it->cmd == CMD_OPEN_RECENT_FOLDER ? "Folder: " : "";

            // Shortcut (or folder) on the right, given room for the name.
            float name_w = ui_text_width(it->name, -1, size) + ui_text_width(kind, -1, small);
            char keys[PATH_MAX];
            ui_ellipsize(keys, sizeof(keys), it->keys, SDL_max(0.0f, right - x0 - name_w - pad * 3.0f), small);
            float keys_w = ui_text_width(keys, -1, small);
            ui_draw_text(dev, keys, -1, right - keys_w, baseline, small, theme.dim);

            float x = x0;
            if (kind[0]) x = ui_draw_text(dev, kind, -1, x, baseline, small, theme.dim);
            char name[512];
            ui_ellipsize(name, sizeof(name), it->name, SDL_max(0.0f, right - keys_w - pad * 2.0f - x), size);
            x = ui_draw_text(dev, name, -1, x, baseline, size, theme.text);
            if (m->why.ptr) {
                // Why it's here: the other word for it that matched.
                char why[160];
                snprintf(why, sizeof(why), "  (%.*s)", (int)SDL_min(m->why.len, 120), m->why.ptr);
                char shown[160];
                ui_ellipsize(shown, sizeof(shown), why, SDL_max(0.0f, right - keys_w - pad * 2.0f - x), small);
                ui_draw_text(dev, shown, -1, x, baseline, small, theme.dim);
            }
            y += row_h;
        }
        if (p->match_count == 0) {
            ui_draw_text(dev, "No matching commands", -1, x0, y + text_dy, size, theme.dim);
        }

        fz_close_device(ctx, dev);
        ui_upload(renderer, pix, &p->texture, &p->tex_w, &p->tex_h);
    }
    fz_always(ctx) {
        fz_drop_device(ctx, dev);
        fz_drop_pixmap(ctx, pix);
    }
    fz_catch(ctx) {
        fprintf(stderr, "error: could not draw the command palette: %s\n", fz_caught_message(ctx));
        fz_ignore_error(ctx); // reported above; tells mupdf it's handled
    }
}

// The mouse is at (mx, my), negative if not over the window.
static void palette_draw(Palette *p, SDL_Renderer *renderer, PaletteLayout l, float mx, float my, float pr) {
    int w = (int)l.panel.w, h = (int)l.panel.h;
    if (w < 1 || h < 1) return;
    int hover = palette_match_at(p, l, mx, my);
    if (p->hover != hover) p->dirty = true;
    p->hover = hover;
    if (p->dirty || !p->texture || p->tex_w != w || p->tex_h != h) {
        palette_render(p, renderer, l, pr);
        p->dirty = false;
    }
    if (!p->texture) return;
    draw_texture(renderer, p->texture, (SDL_Rect){ (int)l.panel.x, (int)l.panel.y, w, h });
    ui_ime_area((SDL_Rect){ (int)l.panel.x + p->ime_box.x, (int)l.panel.y + p->ime_box.y, p->ime_box.w, p->ime_box.h },
                p->ime_caret);
}
