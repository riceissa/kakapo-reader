// Session file: the open tabs and where each one was scrolled to, saved on
// quit and restored on startup. #included from main.c (after the tab code).
//
// Lives at $XDG_STATE_HOME/kakapo-reader/session (default
// ~/.local/state/kakapo-reader/session); a session from before the rename
// (in .../document-reader/) is read if there's no new one yet. Plain text,
// one item per line:
//
//   window <width> <height> <maximized 0/1>  size in logical pixels; when
//                                             maximized, the size to restore to
//   sidebar_width <logical pixels>             same for all tabs
//   active <tab index>
//   mru <tab index> <tab index> ...        most recently used first
//   tab <zoom %> <page> <y offset in page, pt> <center x, pt> sidebar=<0/1> <path>
//
// The path is last so it can contain spaces. sidebar= is optional (older
// session files don't have it). Positions are stored as page +
// offset rather than an absolute scroll so they survive small layout changes.

#include <errno.h>

constexpr char SESSION_DIR[]        = "kakapo-reader";
constexpr char SESSION_LEGACY_DIR[] = "document-reader"; // the app's name before

// Fills `out` with the session file path in folder `name` under the state
// directory (and creates the folder if `create`).
static bool session_path_in(const char *name, char *out, size_t size, bool create) {
    char dir[PATH_MAX];
    const char *state = getenv("XDG_STATE_HOME");
    const char *home  = getenv("HOME");
    if (state && state[0] == '/') {
        snprintf(dir, sizeof(dir), "%s", state);
    } else if (home && home[0]) {
        snprintf(dir, sizeof(dir), "%s/.local/state", home);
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
    int n = snprintf(out, size, "%.*s/%s/session", (int)(PATH_MAX - 64), dir, name);
    return n > 0 && (size_t)n < size;
}

static bool session_path(char *out, size_t size, bool create) {
    return session_path_in(SESSION_DIR, out, size, create);
}

// The session file to read: the current one, or else one saved under the
// app's old name.
static FILE *session_open_for_reading(void) {
    char path[PATH_MAX];
    FILE *f = nullptr;
    if (session_path_in(SESSION_DIR, path, sizeof(path), false)) f = fopen(path, "r");
    if (!f && session_path_in(SESSION_LEGACY_DIR, path, sizeof(path), false)) f = fopen(path, "r");
    return f;
}

static int zoom_index_for_percent(int percent) {
    int best = ZOOM_DEFAULT;
    float best_diff = 1e9f;
    for (int i = 0; i < ZOOM_LEVEL_COUNT; i++) {
        float diff = SDL_fabsf(ZOOM_LEVELS[i] * 100.0f - (float)percent);
        if (diff < best_diff) { best_diff = diff; best = i; }
    }
    return best;
}

// The window as it should be restored. normal_w/h is the size when not
// maximized (main keeps it up to date, since a maximized window's own size
// is the screen's).
typedef struct {
    int  normal_w, normal_h;
    bool maximized;
    float sidebar_w; // logical pixels
} SessionWindow;

static void session_save(SessionWindow win) {
    char path[PATH_MAX], tmp[PATH_MAX + 8];
    if (!session_path(path, sizeof(path), true)) {
        fprintf(stderr, "warning: no place to save the session (HOME not set?)\n");
        return;
    }
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);

    FILE *f = fopen(tmp, "w");
    if (!f) {
        fprintf(stderr, "warning: could not save session to '%s': %s\n", tmp, strerror(errno));
        return;
    }

    // Blank tabs (an open dialog still up at quit) aren't saved, so number
    // the saved tabs separately.
    int saved_index[MAX_TABS];
    int saved = 0;
    for (int i = 0; i < tab_count; i++) saved_index[i] = tabs[i].doc ? saved++ : -1;

    fprintf(f, "# kakapo-reader session\n");
    fprintf(f, "window %d %d %d\n", win.normal_w, win.normal_h, win.maximized ? 1 : 0);
    fprintf(f, "sidebar_width %d\n", (int)SDL_roundf(win.sidebar_w));
    if (saved > 0 && saved_index[active_tab] >= 0) fprintf(f, "active %d\n", saved_index[active_tab]);
    fprintf(f, "mru");
    for (int k = 0; k < tab_count; k++) {
        if (saved_index[mru[k]] >= 0) fprintf(f, " %d", saved_index[mru[k]]);
    }
    fprintf(f, "\n");
    for (int i = 0; i < tab_count; i++) {
        const Reader *r = &tabs[i];
        if (!r->doc) continue;
        int page = reader_current_page(r);
        fprintf(f, "tab %d %d %.2f %.2f sidebar=%d %s\n",
                (int)SDL_roundf(ZOOM_LEVELS[r->zoom] * 100.0f), page,
                r->scroll_y - r->page_top[page], r->center_x, r->sidebar_open ? 1 : 0, r->path);
    }

    bool ok = fflush(f) == 0;
    ok = fclose(f) == 0 && ok;
    if (!ok || rename(tmp, path) != 0) {
        fprintf(stderr, "warning: could not save session to '%s': %s\n", path, strerror(errno));
        remove(tmp);
    }
}

// Read just the window and sidebar lines (needed before the window is
// created; the tabs are opened afterwards by session_load). Leaves `win` as
// is for lines that aren't there.
static void session_load_window(SessionWindow *win) {
    FILE *f = session_open_for_reading();
    if (!f) return;
    char line[PATH_MAX + 256];
    while (fgets(line, sizeof(line), f)) {
        int w, h, maximized, sidebar_w;
        if (sscanf(line, "window %d %d %d", &w, &h, &maximized) == 3) {
            // Guard against a corrupt or hand-edited file making a useless window.
            win->normal_w  = SDL_clamp(w, 200, 16384);
            win->normal_h  = SDL_clamp(h, 200, 16384);
            win->maximized = maximized != 0;
        } else if (sscanf(line, "sidebar_width %d", &sidebar_w) == 1) {
            win->sidebar_w = SDL_clamp((float)sidebar_w, SIDEBAR_MIN_W_PX, 4096.0f);
        }
    }
    fclose(f);
}

// Open the tabs from the last session. Files that can't be opened anymore
// are skipped with a warning.
static void session_load(void) {
    FILE *f = session_open_for_reading();
    if (!f) return; // first run

    int saved_active = 0;
    int saved_mru[MAX_TABS], saved_mru_count = 0;
    int new_index[MAX_TABS]; // saved tab number -> index in tabs[], or -1
    int saved_tabs = 0;

    char line[PATH_MAX + 256];
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;

        if (strncmp(line, "active ", 7) == 0) {
            saved_active = atoi(line + 7);
        } else if (strncmp(line, "mru", 3) == 0) {
            char *p = line + 3;
            int value, used;
            while (saved_mru_count < MAX_TABS && sscanf(p, "%d%n", &value, &used) == 1) {
                saved_mru[saved_mru_count++] = value;
                p += used;
            }
        } else if (strncmp(line, "tab ", 4) == 0 && saved_tabs < MAX_TABS) {
            int zoom_pct, page, used = 0;
            float offset, center_x;
            int idx = saved_tabs++;
            new_index[idx] = -1;
            if (sscanf(line + 4, "%d %d %f %f %n", &zoom_pct, &page, &offset, &center_x, &used) != 4 || used == 0) {
                fprintf(stderr, "warning: bad line in session file: %s\n", line);
                continue;
            }
            const char *doc_path = line + 4 + used;
            int sidebar_open = 0, used2 = 0;
            if (sscanf(doc_path, "sidebar=%d %n", &sidebar_open, &used2) == 1 && used2 > 0) doc_path += used2;

            Reader *r = &tabs[tab_count];
            *r = (Reader){};
            if (!reader_open(r, doc_path)) {
                fprintf(stderr, "warning: could not reopen '%s': %s\n", doc_path, r->error);
                reader_close(r);
                continue;
            }
            r->zoom     = zoom_index_for_percent(zoom_pct);
            page        = SDL_clamp(page, 0, r->page_count - 1);
            r->scroll_y = r->page_top[page] + offset;
            r->center_x = center_x;
            r->sidebar_open = sidebar_open != 0;
            printf("reopened '%s' (%d pages)\n", r->path, r->page_count);
            new_index[idx] = tab_count++;
        }
    }
    fclose(f);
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
