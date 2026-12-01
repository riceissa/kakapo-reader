// System file picker: the desktop's own open dialog, through SDL and the
// file chooser portal. #included from main.c.
//
// Inside a Flatpak sandbox the reader can't list folders, so Ctrl+O, Ctrl+T
// and starting with nothing open use this instead of the overlay in
// open_dialog.c. The portal shows the dialog outside the sandbox and hands
// the reader just the file picked (as a /run/user/<uid>/doc/... path).
// Ctrl+P's recent files (quick open) stay the overlay. READER_FILE_PICKER=system or
// READER_FILE_PICKER=overlay overrides the check, to try either outside
// a Flatpak.
//
// The picker doesn't block: the reader keeps running, and the answer comes
// back as a FILE_PICKER_EVENT. It's for the pane it was opened from; if
// that's gone by then (closed, say), the file opens in a new tab.

static Uint32 FILE_PICKER_EVENT; // event.user.data1 = malloc'd path, or nullptr: cancelled

static struct {
    Reader *target;     // whose document the pick replaces; nullptr: no picker up
    bool    new_tab;    // target is a blank tab made for the picker: cancelling closes it
    int     tab_before; // and goes back to this tab
    char    folder[PATH_MAX]; // where the dialog starts (SDL may read it until the answer)
} file_picker;

static bool file_picker_wanted(void) {
    const char *forced = getenv("READER_FILE_PICKER");
    if (forced && strcmp(forced, "system") == 0) return true;
    if (forced && strcmp(forced, "overlay") == 0) return false;
    return in_flatpak();
}

// Called by SDL when the dialog closes, maybe on another thread.
static void SDLCALL file_picker_done(void *userdata, const char *const *files, int filter) {
    if (!files) fprintf(stderr, "error: file picker: %s\n", SDL_GetError());
    SDL_Event e = { .type = FILE_PICKER_EVENT };
    e.user.data1 = files && files[0] ? strdup(files[0]) : nullptr;
    if (!SDL_PushEvent(&e)) free(e.user.data1);
}

// Show the picker for `target`, starting in the folder of `near` (a path,
// or empty). Does nothing if one is already up.
static void file_picker_begin(SDL_Window *window, Reader *target, bool new_tab, int tab_before, const char *near) {
    if (file_picker.target) return;
    file_picker.target = target;
    file_picker.new_tab = new_tab;
    file_picker.tab_before = tab_before;
    snprintf(file_picker.folder, sizeof(file_picker.folder), "%s", near);
    char *slash = strrchr(file_picker.folder, '/');
    if (slash) slash[1] = 0;
    else file_picker.folder[0] = 0;

    // Markdown only if this MuPDF opens it: it came in 1.28, and a build
    // can leave it out. (SDL reads the filters until the answer: static.)
    static char documents[128];
    if (!documents[0]) {
        snprintf(documents, sizeof(documents), "pdf;epub;xps;oxps;cbz;fb2;mobi;svg;xhtml;html;htm%s",
                 fz_recognize_document(ui.ctx, "x.md") ? ";md" : "");
    }
    static const SDL_DialogFileFilter filters[] = {
        { "Documents", documents },
        { "All files", "*" },
    };
    SDL_ShowOpenFileDialog(file_picker_done, nullptr, window, filters, SDL_arraysize(filters),
                           file_picker.folder[0] ? file_picker.folder : nullptr, false);
}

// The tab and pane showing r. False if it's not open anymore.
static bool find_reader(const Reader *r, int *tab, Pane **pane) {
    for (int i = 0; i < tab_count; i++) {
        for (Pane *p = pane_first_leaf(tabs[i].root); p; p = pane_next_leaf(p)) {
            if (p->reader == r) {
                *tab = i;
                *pane = p;
                return true;
            }
        }
    }
    return false;
}

// Handle the picker's answer (takes path; nullptr if cancelled). Returns
// true if a document was replaced.
static bool file_picker_handle(SDL_Window *window, char *path) {
    Reader *r = file_picker.target;
    bool new_tab = file_picker.new_tab;
    int before = file_picker.tab_before;
    file_picker.target = nullptr;

    int t;
    Pane *p;
    bool open = r && find_reader(r, &t, &p);
    bool replaced = false;
    if (!path) {
        // Cancelled, like Esc in the overlay: a blank tab made for it goes.
        if (open && new_tab && !r->doc) {
            tabs_close(t);
            if (tab_count > 0) tabs_activate(SDL_min(before, tab_count - 1));
        }
    } else if (!open) {
        tabs_open_path(path);
    } else {
        char err[512];
        if (reader_open_here(r, path, err, sizeof(err))) {
            tabs_activate(t);
            tabs[t].focus = p;
            replaced = true;
        } else {
            // There's no overlay to show it in: a message box, then the
            // picker again (Cancel there gives up, as above).
            fprintf(stderr, "error: could not open '%s': %s\n", path, err);
            char msg[PATH_MAX + 600];
            snprintf(msg, sizeof(msg), "Could not open %s:\n%s", path, err);
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Could not open file", msg, window);
            file_picker_begin(window, r, new_tab, before, path);
        }
    }
    free(path);
    return replaced;
}

// SDL_WaitEvent, except while the picker is up: SDL reads the portal's
// answer from D-Bus, and while waiting it only does that every 3 seconds.
// So wake up every 50 ms until the answer is in (only while the dialog is
// open; otherwise the reader sleeps as usual). Measured with a stand-in
// portal: 0.4-2 s to get the answer without this, 6-11 ms with it.
static bool wait_event(SDL_Event *e) {
    while (file_picker.target) {
        if (SDL_WaitEventTimeout(e, 50)) return true;
    }
    return SDL_WaitEvent(e);
}
