// System file picker: the desktop's own open dialog, through SDL and the
// file chooser portal. #included from main.c.
//
// Inside a Flatpak sandbox the reader can't list folders, so Ctrl+O, Ctrl+T
// and starting with nothing open use this instead of the overlay in
// open_dialog.c. The portal shows the dialog outside the sandbox and hands
// the reader just the files picked (as /run/user/<uid>/doc/... paths).
// Ctrl+P's recent files (quick open) stay the overlay. READER_FILE_PICKER=system or
// READER_FILE_PICKER=overlay overrides the check, to try either outside
// a Flatpak.
//
// The file picked opens in a new tab, or in the blank tab the reader
// started with (Cancel closes that one, which quits). There are no keys
// here to say otherwise: to open a file in this pane or a split, use
// quick open's (Ctrl+P) Shift+Enter, Ctrl+Enter or Ctrl+Shift+Enter.
//
// Several files can be picked at once: each gets a tab, the first is shown,
// and the others aren't opened until their tab is switched to (see
// Reader.untried), so picking a whole folder's worth costs little.
//
// The palette's "Open folder…" shows the picker for a folder instead, in
// the sandbox or not. The folder picked gets a tab with its tree (see
// folder.c), and the palette lists it from then on. In the sandbox that
// gives the reader the folder and everything in it, for good.
//
// The picker doesn't block: the reader keeps running, and the answer comes
// back as a FILE_PICKER_EVENT.

static Uint32 FILE_PICKER_EVENT; // event.user.data1 = the files picked (malloc'd, ending in nullptr), or nullptr: cancelled

static struct {
    bool active; // a picker is up
    bool for_folder; // to pick a folder, not files
    char folder[PATH_MAX]; // where the dialog starts (SDL may read it until the answer)
    // Up for file_picker_regrant: the missing reader to bring back, its
    // path, and the real path of its file.
    Reader *regrant;
    char regrant_path[PATH_MAX], regrant_host[PATH_MAX];
} file_picker;

static bool file_picker_wanted(void) {
    const char *forced = getenv("READER_FILE_PICKER");
    if (forced && strcmp(forced, "system") == 0) return true;
    if (forced && strcmp(forced, "overlay") == 0) return false;
    return in_flatpak();
}

static void file_picker_free(char **paths) {
    for (int i = 0; paths && paths[i]; i++) free(paths[i]);
    free(paths);
}

// Called by SDL when the dialog closes, maybe on another thread.
static void SDLCALL file_picker_done(void *userdata, const char *const *files, int filter) {
    if (!files) fprintf(stderr, "error: file picker: %s\n", SDL_GetError());
    SDL_Event e = { .type = FILE_PICKER_EVENT };
    char **paths = nullptr;
    if (files && files[0]) {
        int count = 0;
        while (files[count]) count++;
        paths = calloc((size_t)count + 1, sizeof(*paths));
        for (int i = 0; i < count; i++) paths[i] = strdup(files[i]);
    }
    e.user.data1 = paths;
    if (!SDL_PushEvent(&e)) file_picker_free(paths);
}

// About to show a picker, starting in the folder of `near` (a path, or
// empty). False if one is already up.
static bool file_picker_start(const char *near) {
    if (file_picker.active) return false;
    file_picker.active = true;
    snprintf(file_picker.folder, sizeof(file_picker.folder), "%s", near);
    char *slash = strrchr(file_picker.folder, '/');
    if (slash) slash[1] = 0;
    else file_picker.folder[0] = 0;
    return true;
}

// Show the picker, starting in the folder of `near`, to pick one file or,
// with `many`, any number. Does nothing if one is already up.
static void file_picker_show(SDL_Window *window, const char *near, bool many) {
    if (!file_picker_start(near)) return;

    // What register_document_handlers opens. Markdown only if this MuPDF
    // has it: it came in 1.28, and a build can leave it out. (SDL reads
    // the filters until the answer: static.)
    static char documents[128];
    if (!documents[0]) {
        snprintf(documents, sizeof(documents), "pdf;epub;xps;oxps;cbz;fb2;mobi%s",
                 fz_recognize_document(ui.ctx, "x.md") ? ";md" : "");
    }
    static const SDL_DialogFileFilter filters[] = {
        { "Documents", documents },
        { "All files", "*" },
    };
    SDL_ShowOpenFileDialog(file_picker_done, nullptr, window, filters, SDL_arraysize(filters),
                           file_picker.folder[0] ? file_picker.folder : nullptr, many);
}

static void file_picker_begin(SDL_Window *window, const char *near) {
    file_picker_show(window, near, true);
}

// Show the picker for a folder, starting in the folder of document `near`.
static void file_picker_begin_folder(SDL_Window *window, const char *near) {
    char host[PATH_MAX]; // not the portal's folder for it, which has just that file
    if (!file_picker_start(portal_host_path(near, host, sizeof(host)) ? host : near)) return;
    file_picker.for_folder = true;
    SDL_ShowOpenFolderDialog(file_picker_done, nullptr, window,
                             file_picker.folder[0] ? file_picker.folder : nullptr, false);
}

// Open folder `path` in a tab of its own (see folder.c), or switch to its
// tab if it has one, and remember it for the palette. The blank tab the
// reader starts with becomes the folder's.
static void tabs_open_folder(SDL_Window *window, const char *path) {
    const char *err = !path_is_one_line(path) ? "Folder names with line breaks aren't supported."
                    : strlen(path) >= PATH_MAX ? "Its path is too long." : nullptr;
    Folder *f = folder_new(path);
    int i = 0;
    while (i < tab_count && !(tabs[i].folder && strcmp(tabs[i].folder->path, f->path) == 0)) i++;
    if (!err && i == tab_count) {
        const Reader defaults = { .zoom = ZOOM_DEFAULT };
        bool blank = tab_count > 0 && tab_is_blank(&tabs[active_tab]);
        i = blank ? active_tab : tabs_add_blank(tab_count > 0 ? tabs[active_tab].focus->reader : &defaults);
        if (i >= 0) {
            tabs[i].folder = f;
            f = nullptr;
        } else {
            err = "There are too many tabs open.";
        }
    }
    if (err) {
        fprintf(stderr, "error: could not open folder '%s': %s\n", path, err);
        char msg[PATH_MAX + 600];
        snprintf(msg, sizeof(msg), "Could not open %.*s:\n%s", PATH_MAX, path, err);
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Could not open folder", msg, window);
    } else {
        tabs_activate(i);
        history_remember_folder(tabs[i].folder->path);
        history_save();
    }
    folder_free(f);
}

// Ctrl+R / F5 on missing reader r, whose file came through the document
// portal and was only lent until logout (see history.c): the picker, in
// the file's folder (host is its real path), to choose it again. Chosen,
// it opens in r where it was left; another file opens as usual.
static void file_picker_regrant(SDL_Window *window, Reader *r, const char *host) {
    if (file_picker.active) return;
    file_picker_show(window, host, false);
    file_picker.regrant = r;
    snprintf(file_picker.regrant_path, sizeof(file_picker.regrant_path), "%s", r->path);
    snprintf(file_picker.regrant_host, sizeof(file_picker.regrant_host), "%s", host);
}

// The picker's answer to file_picker_regrant: if `path` is the file it
// was up for, bring its missing pane back with it and focus that. False
// if it isn't, or that pane is gone (closed meanwhile).
static bool file_picker_regranted(const char *path) {
    Reader *r = file_picker.regrant;
    file_picker.regrant = nullptr;
    char host[PATH_MAX];
    bool same = strcmp(path, file_picker.regrant_host) == 0 ||
                (portal_host_path(path, host, sizeof(host)) && strcmp(host, file_picker.regrant_host) == 0);
    if (!r || !same) return false;
    for (int i = 0; i < tab_count; i++) {
        for (Pane *p = pane_first_leaf(tabs[i].root); p; p = pane_next_leaf(p)) {
            if (p->reader != r || !r->missing || strcmp(r->path, file_picker.regrant_path) != 0) continue;
            snprintf(r->path, sizeof(r->path), "%s", path);
            if (!reader_reopen(r)) {
                fprintf(stderr, "error: could not open '%s': %s\n", path, r->error);
                snprintf(r->path, sizeof(r->path), "%s", file_picker.regrant_path);
                return false;
            }
            history_restore_book_offset(r); // the session has positions, not this
            p->sidebar.drawn[0] = 0;
            tabs_activate(i);
            tabs[i].focus = p;
            return true;
        }
    }
    return false;
}

// Several files were picked: a tab for each, in order (the first in the
// blank tab, if that's what is there), and the first is opened. One that
// can't be opened says so in its tab, like a missing one. Returns true if
// the first was opened.
static bool file_picker_open_many(SDL_Window *window, char **paths) {
    const Reader defaults = { .zoom = ZOOM_DEFAULT };
    const Reader *like = tab_count > 0 ? tabs[active_tab].focus->reader : &defaults;
    bool blank = tab_count > 0 && tab_is_blank(&tabs[active_tab]);
    int first = -1, bad_names = 0, no_room = 0;
    for (int k = 0; paths[k]; k++) {
        if (!path_is_one_line(paths[k])) { // the session couldn't keep it
            fprintf(stderr, "error: could not open '%s': file names with line breaks aren't supported\n", paths[k]);
            bad_names++;
            continue;
        }
        int i = blank ? active_tab : tabs_add_blank(like);
        blank = false;
        if (i < 0) {
            fprintf(stderr, "error: too many tabs to open '%s'\n", paths[k]);
            no_room++;
            continue;
        }
        reader_set_untried(tabs[i].focus->reader, paths[k]);
        if (first < 0) first = i;
    }
    bool opened = false;
    if (first >= 0) {
        tabs_activate(first);
        opened = tab_reopen_missing(&tabs[first]);
    }
    if (bad_names + no_room > 0) {
        char names[80] = "", room[80] = "";
        if (bad_names) snprintf(names, sizeof(names), "\n%d with line breaks in the name", bad_names);
        if (no_room)   snprintf(room, sizeof(room), "\n%d with no room for more tabs (%d at most)", no_room, MAX_TABS);
        char msg[256];
        snprintf(msg, sizeof(msg), "Some files were not opened:%s%s", names, room);
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Could not open every file", msg, window);
    }
    // Not one: the picker again, as when a single file can't be opened.
    if (first < 0) file_picker_begin(window, paths[0]);
    return opened;
}

// Handle the picker's answer (takes paths; nullptr if cancelled). Returns
// true if a document was opened.
static bool file_picker_handle(SDL_Window *window, char **paths, int divider, float min_size) {
    file_picker.active = false;
    const char *path = paths ? paths[0] : nullptr;
    bool for_folder = file_picker.for_folder;
    file_picker.for_folder = false;
    if (for_folder && path) {
        tabs_open_folder(window, path);
        file_picker_free(paths);
        return false;
    }
    if (file_picker.regrant && path && file_picker_regranted(path)) {
        file_picker_free(paths);
        return true;
    }
    file_picker.regrant = nullptr;
    bool blank = tab_count > 0 && tab_is_blank(&tabs[active_tab]);
    bool opened = false;
    if (!path) {
        // Cancelled, like Esc in the overlay: the blank tab started with goes.
        if (blank) tabs_close(active_tab);
    } else if (paths[1]) {
        opened = file_picker_open_many(window, paths);
    } else if (tab_count == 0) {
        opened = tabs_open_path(path);
    } else {
        char err[512];
        if (open_document(path, OPEN_IN_NEW_TAB, divider, min_size, err, sizeof(err))) {
            opened = true;
        } else {
            // There's no overlay to show it in: a message box, then the
            // picker again (Cancel there gives up, as above).
            fprintf(stderr, "error: could not open '%s': %s\n", path, err);
            char msg[PATH_MAX + 600];
            snprintf(msg, sizeof(msg), "Could not open %s:\n%s", path, err);
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Could not open file", msg, window);
            file_picker_begin(window, path);
        }
    }
    file_picker_free(paths);
    return opened;
}

// SDL_WaitEvent, except while the picker is up: SDL reads the portal's
// answer from D-Bus, and while waiting it only does that every 3 seconds.
// So wake up every 50 ms until the answer is in (only while the dialog is
// open; otherwise the reader sleeps as usual). Measured with a stand-in
// portal: 0.4-2 s to get the answer without this, 6-11 ms with it.
static bool wait_event(SDL_Event *e) {
    while (file_picker.active) {
        if (SDL_WaitEventTimeout(e, 50)) return true;
    }
    return SDL_WaitEvent(e);
}
