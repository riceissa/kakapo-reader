// Folder tabs: a tab opened on a folder ("Open folder…" in the palette)
// has the folder's tree down its left side, as in an editor. #included
// from main.c (after sidebar.c, whose list drawing it shares).
//
// The tree has the subfolders, and the documents the reader can open. A
// click on a document opens it in the focused pane, replacing what's there
// (Back returns to it); Ctrl+click opens it in a new pane to the right,
// Ctrl+Shift+click below; a right click offers these and a new tab (see
// menu.c). A click on a folder expands or collapses it. So
// only the documents in the tab's panes are open, however big the folder.
//
// A folder is read when it's expanded, and what's expanded is read again
// when the tab is switched to or the window gets focus, which is when
// something may have changed. When the focused pane's document changes,
// the folders it's in are expanded and its row scrolled into view.
//
// For Ctrl+P (quick open), a folder also keeps a list of every document in
// it and its subfolders. A thread makes it, first when the tab is shown, so
// nothing waits for it: reading a big folder through a Flatpak's portal
// takes seconds. It may be out of date: each Ctrl+P shows it as it is and
// has it made again, and the dialog changes if it came out different.
//
// The tree belongs to the tab; the table of contents still belongs to each
// pane. Its width is one setting for all tabs (SessionWindow.tree_w).

typedef struct TreeNode TreeNode;
struct TreeNode {
    const char *name;
    TreeNode   *parent; // nullptr for the folder itself
    TreeNode   *child, *next; // first child (if it was read), next sibling
    int         depth;  // 0 for what's directly in the folder
    bool        is_dir, is_link;
    bool        open;   // a folder, expanded (then it has been read)
};

// Every document in a folder.
typedef struct {
    Arena paths, shown; // arrays of strings
    Arena text;
    int   count;
    bool  partial; // there are too many: not all of them
} FolderFiles;

// A thread listing a folder's documents. folder_lock guards done and
// dropped; files is the thread's until it's done.
typedef struct {
    char path[PATH_MAX];
    FolderFiles files;
    bool done;    // the main thread frees this
    bool dropped; // no one wants it any more: the thread does
} FolderListing;

static SDL_Mutex *folder_lock;     // one for all of them, never destroyed
static bool       folder_quitting; // (under it) the reader is quitting: no more events

typedef struct {
    char path[PATH_MAX]; // no '/' at the end (except "/" itself)
    bool hidden;         // the tree isn't shown

    // The tree is read again into the arena not in use, then they swap.
    Arena     arenas[2];
    int       arena;
    TreeNode *root;      // nullptr until it's first read
    bool      unreadable;
    Arena     visible_arena; // holds visible
    TreeNode **visible;  // the rows: what's not inside a collapsed folder
    int       visible_count;
    float     scroll;    // first visible row, fractional
    char      revealed[PATH_MAX]; // the document last scrolled to
    Sidebar   drawn;

    FolderFiles    files;   // as last listed
    bool           listed;  // it has been
    FolderListing *listing; // being made again (or for the first time), or nullptr
} Folder;

static Folder *folder_new(const char *path) {
    Folder *f = calloc(1, sizeof(*f));
    snprintf(f->path, sizeof(f->path), "%s", path);
    size_t len = strlen(f->path);
    while (len > 1 && f->path[len - 1] == '/') f->path[--len] = 0;
    return f;
}

static void folder_files_release(FolderFiles *files) {
    arena_release(&files->paths);
    arena_release(&files->shown);
    arena_release(&files->text);
}

static void folder_listing_free(FolderListing *l) {
    folder_files_release(&l->files);
    free(l);
}

static void folder_free(Folder *f) {
    if (!f) return;
    if (f->listing) {
        SDL_LockMutex(folder_lock);
        bool done = f->listing->done;
        f->listing->dropped = true;
        SDL_UnlockMutex(folder_lock);
        if (done) folder_listing_free(f->listing);
    }
    folder_files_release(&f->files);
    for (int i = 0; i < 2; i++) arena_release(&f->arenas[i]);
    arena_release(&f->visible_arena);
    if (f->drawn.texture) SDL_DestroyTexture(f->drawn.texture);
    free(f);
}

// Its name, for the tab.
static const char *folder_name(const Folder *f) {
    const char *slash = strrchr(f->path, '/');
    return slash && slash[1] ? slash + 1 : f->path;
}

// The path of `name` in folder `dir`. False if it's too long.
[[nodiscard]] static bool path_join(char *out, size_t size, const char *dir, const char *name) {
    int n = snprintf(out, size, "%s%s%s", dir, strcmp(dir, "/") == 0 ? "" : "/", name);
    return n > 0 && (size_t)n < size;
}

[[nodiscard]] static bool folder_node_path(const Folder *f, const TreeNode *node, char *out, size_t size) {
    if (!node->parent) return (size_t)snprintf(out, size, "%s", f->path) < size;
    char dir[PATH_MAX];
    return folder_node_path(f, node->parent, dir, sizeof(dir)) && path_join(out, size, dir, node->name);
}

// What's inside `path`: path's part after the folder, or nullptr.
static const char *path_inside(const char *path, const char *folder) {
    size_t n = strlen(folder);
    if (strncmp(path, folder, n) != 0) return nullptr;
    if (n > 0 && folder[n - 1] == '/') return path + n; // "/"
    return path[n] == '/' ? path + n + 1 : nullptr;
}

static int compare_nodes(const void *a, const void *b) {
    const TreeNode *x = *(TreeNode *const *)a, *y = *(TreeNode *const *)b;
    if (x->is_dir != y->is_dir) return x->is_dir ? -1 : 1; // folders first
    int c = strcasecmp(x->name, y->name);
    return c ? c : strcmp(x->name, y->name);
}

// Read what's in `dir` (whose path is `path`) into arena a: subfolders and
// documents, without hidden ones. Then the subfolders that were expanded in
// `old`, the same folder as it was read before (or nullptr).
//
// With `budget`, reads every subfolder instead (but follows no symlinks to
// folders, which could go round in circles), until it has seen *budget
// names. Returns false if the folder can't be read. ctx tells documents
// from other files: ui.ctx, or a thread's own.
static bool folder_read(fz_context *ctx, Arena *a, TreeNode *dir, const char *path, const TreeNode *old, int *budget) {
    dir->child = nullptr;
    DIR *dp = opendir(path);
    if (!dp) return false;

    Arena list = {}; // the nodes, to sort them
    TreeNode **nodes = arena_append(&list, 0);
    int count = 0;
    struct dirent *de;
    while ((!budget || *budget > 0) && (de = readdir(dp))) {
        if (budget) (*budget)--;
        if (de->d_name[0] == '.') continue;
        bool is_link = de->d_type == DT_LNK;
        bool is_dir  = de->d_type == DT_DIR;
        if (is_link || de->d_type == DT_UNKNOWN) {
            char full[PATH_MAX];
            is_dir = path_join(full, sizeof(full), path, de->d_name) && path_is_dir(full);
        }
        if (!is_dir && !fz_recognize_document(ctx, de->d_name)) continue;

        TreeNode *node = arena_push(a, sizeof(*node));
        *node = (TreeNode){ .name = arena_strdup(a, de->d_name), .parent = dir, .depth = dir->parent ? dir->depth + 1 : 0,
                            .is_dir = is_dir, .is_link = is_link };
        *(TreeNode **)arena_append(&list, sizeof(node)) = node;
        count++;
    }
    closedir(dp);
    if (count) qsort(nodes, (size_t)count, sizeof(*nodes), compare_nodes);
    for (int i = count - 1; i >= 0; i--) {
        nodes[i]->next = dir->child;
        dir->child = nodes[i];
    }
    arena_release(&list);

    for (TreeNode *node = dir->child; node; node = node->next) {
        if (!node->is_dir) continue;
        const TreeNode *was = old ? old->child : nullptr;
        while (was && !(was->open && strcmp(was->name, node->name) == 0)) was = was->next;
        bool open = budget ? !node->is_link && *budget > 0 : was != nullptr;
        char full[PATH_MAX];
        if (open && path_join(full, sizeof(full), path, node->name)) node->open = folder_read(ctx, a, node, full, was, budget);
    }
    return true;
}

static void folder_append_visible(Folder *f, TreeNode *dir) {
    for (TreeNode *node = dir->child; node; node = node->next) {
        *(TreeNode **)arena_append(&f->visible_arena, sizeof(node)) = node;
        f->visible_count++;
        if (node->open) folder_append_visible(f, node);
    }
}

static void folder_update_visible(Folder *f) {
    arena_reset(&f->visible_arena);
    f->visible = arena_append(&f->visible_arena, 0);
    f->visible_count = 0;
    if (f->root) folder_append_visible(f, f->root);
}

// Read the folder, or read it again, keeping what's expanded.
static void folder_rescan(Folder *f) {
    Arena *a = &f->arenas[!f->arena];
    arena_reset(a);
    TreeNode *root = arena_push(a, sizeof(*root));
    root->name   = "";
    root->is_dir = root->open = true;
    f->unreadable = !folder_read(ui.ctx, a, root, f->path, f->root, nullptr);
    f->root  = root;
    f->arena = !f->arena;
    folder_update_visible(f);
}

static void folder_toggle(Folder *f, TreeNode *node) {
    char path[PATH_MAX];
    node->open = !node->open && folder_node_path(f, node, path, sizeof(path)) &&
                 folder_read(ui.ctx, &f->arenas[f->arena], node, path, nullptr, nullptr);
    folder_update_visible(f);
}

// Expand the folders document `path` is in, and scroll to its row in a
// tree `h` output pixels high. Nothing happens if it isn't in the folder.
static void folder_reveal(Folder *f, const char *path, float h, float pr) {
    const char *rest = path_inside(path, f->path);
    TreeNode *node = f->root;
    while (rest && *rest) {
        size_t len = strcspn(rest, "/");
        if (!node->open) folder_toggle(f, node);
        node = node->child;
        while (node && !(strlen(node->name) == len && memcmp(node->name, rest, len) == 0)) node = node->next;
        if (!node) return;
        rest += len;
        while (*rest == '/') rest++;
    }
    for (int i = 0; i < f->visible_count; i++) {
        if (f->visible[i] != node) continue;
        int fit = SDL_max(1, sidebar_rows_fit(h, pr));
        if ((float)i < f->scroll)                f->scroll = (float)i;
        if ((float)(i + 1) > f->scroll + (float)fit) f->scroll = (float)(i + 1 - fit);
    }
}

// The row at y (from the tree's top), or nullptr.
static TreeNode *folder_node_at(const Folder *f, float y, float pr) {
    int row = (int)SDL_floorf(y / SDL_roundf(SIDEBAR_ROW_PX * pr) + f->scroll);
    return y >= 0.0f && row >= 0 && row < f->visible_count ? f->visible[row] : nullptr;
}

// Draw the tree at (x, y), w x h output pixels, with doc_path's row (or
// the collapsed folder it's in) highlighted. The flags are sidebar_draw's.
static void folder_draw(Folder *f, SDL_Renderer *renderer, const char *doc_path, int x, int y, int w, int h, float pr,
                        bool dragging, bool bar_hover, bool bar_dragging) {
    static SidebarRow rows[SIDEBAR_MAX_ROWS];
    int first = (int)SDL_floorf(f->scroll), count = 0;
    for (int i = first; i < f->visible_count && count < sidebar_rows_shown((float)h, pr); i++) {
        const TreeNode *node = f->visible[i];
        char path[PATH_MAX];
        bool current = folder_node_path(f, node, path, sizeof(path)) &&
                       (strcmp(path, doc_path) == 0 || (node->is_dir && !node->open && path_inside(doc_path, path)));
        rows[count++] = (SidebarRow){ .title = node->name, .depth = node->depth, .expandable = node->is_dir,
                                      .open = node->open, .current = current };
    }
    const char *note = f->unreadable ? "Can't read this folder" : f->visible_count == 0 ? "No documents here" : nullptr;
    sidebar_draw_rows(&f->drawn, renderer, rows, count, f->scroll, f->visible_count, note, x, y, w, h, pr,
                      dragging, bar_hover, bar_dragging);
}

// --- All the documents in a folder ----------------------------------------------

constexpr int FOLDER_FIND_BUDGET = 50000; // names looked at: someone may open their home folder

static void folder_append_files(FolderFiles *files, const TreeNode *dir, const char *path, const char *shown) {
    for (const TreeNode *node = dir->child; node; node = node->next) {
        char node_path[PATH_MAX], node_shown[PATH_MAX];
        if (!path_join(node_path, sizeof(node_path), path, node->name) ||
            !path_join(node_shown, sizeof(node_shown), shown, node->name)) continue;
        if (node->is_dir) {
            folder_append_files(files, node, node_path, node_shown);
        } else {
            *(const char **)arena_append(&files->paths, sizeof(char *)) = arena_strdup(&files->text, node_path);
            *(const char **)arena_append(&files->shown, sizeof(char *)) = arena_strdup(&files->text, node_shown);
            files->count++;
        }
    }
}

// Every document in f and its subfolders, in the tree's order. The paths
// are shown from the folder's name on. Release the arenas after. This can
// take seconds: in a Flatpak, a folder is read through the portal, slowly.
static FolderFiles folder_files(fz_context *ctx, const Folder *f) {
    FolderFiles files = {};
    Arena a = {};
    TreeNode root = { .name = "", .is_dir = true };
    int budget = FOLDER_FIND_BUDGET;
    folder_read(ctx, &a, &root, f->path, nullptr, &budget);
    files.partial = budget <= 0;
    arena_append(&files.paths, 0);
    arena_append(&files.shown, 0);
    folder_append_files(&files, &root, f->path, folder_name(f));
    arena_release(&a);
    return files;
}

static int folder_list_thread(void *arg) {
    FolderListing *l = arg;
    fz_context *ctx = fz_new_context(nullptr, nullptr, FZ_STORE_DEFAULT); // only tells documents from other files
    if (ctx) {
        register_document_handlers(ctx);
        Folder *f = folder_new(l->path);
        l->files = folder_files(ctx, f);
        folder_free(f);
        fz_drop_context(ctx);
    }
    SDL_LockMutex(folder_lock);
    bool dropped = l->dropped;
    l->done = true;
    if (!dropped && !folder_quitting) SDL_PushEvent(&(SDL_Event){ .type = RENDER_EVENT }); // folder_update collects it
    SDL_UnlockMutex(folder_lock);
    if (dropped) folder_listing_free(l);
    return 0;
}

// List f's documents (again), on a thread, unless one is at it already.
static void folder_list_start(Folder *f) {
    if (f->listing) return;
    if (!folder_lock) folder_lock = SDL_CreateMutex();
    f->listing = calloc(1, sizeof(*f->listing));
    snprintf(f->listing->path, sizeof(f->listing->path), "%s", f->path);
    SDL_Thread *t = SDL_CreateThread(folder_list_thread, "folder", f->listing);
    if (t) {
        SDL_DetachThread(t);
    } else {
        fprintf(stderr, "error: could not start a thread to list a folder: %s\n", SDL_GetError());
        folder_list_thread(f->listing); // then everything waits for it
    }
}

// Take the new list if it's done. Returns whether it's different (or the first).
static bool folder_list_collect(Folder *f) {
    FolderListing *l = f->listing;
    if (!l) return false;
    SDL_LockMutex(folder_lock);
    bool done = l->done;
    SDL_UnlockMutex(folder_lock);
    if (!done) return false;

    bool same = f->listed && f->files.count == l->files.count && f->files.partial == l->files.partial;
    const char **old = (const char **)f->files.paths.base, **new = (const char **)l->files.paths.base;
    for (int i = 0; same && i < f->files.count; i++) same = strcmp(old[i], new[i]) == 0;
    if (!same) {
        FolderFiles t = f->files;
        f->files = l->files;
        l->files = t;
    }
    f->listed = true;
    f->listing = nullptr;
    folder_listing_free(l);
    return !same;
}

// The reader is quitting: a thread still running mustn't use SDL's events any more.
static void folder_quit(void) {
    SDL_LockMutex(folder_lock);
    folder_quitting = true;
    SDL_UnlockMutex(folder_lock);
}

// Before drawing: read the folder if it hasn't been, and follow the
// focused pane's document (its path; empty if there's none). Returns
// whether the list of its documents changed.
static bool folder_update(Folder *f, const char *doc_path, float h, float pr) {
    if (!f->root) folder_rescan(f);
    if (strcmp(f->revealed, doc_path) != 0) {
        snprintf(f->revealed, sizeof(f->revealed), "%s", doc_path);
        folder_reveal(f, doc_path, h, pr);
    }
    f->scroll = list_clamp_scroll(f->scroll, f->visible_count, h, pr);
    if (!f->listed) folder_list_start(f);
    return folder_list_collect(f);
}
