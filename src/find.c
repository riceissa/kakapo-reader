// Searching many documents at once: every one in a folder ("Search
// folder…", in a folder's tab) or every one open in any tab or pane
// ("Search all open documents…"). Ctrl+Shift+F does the former in a
// folder's tab, the latter elsewhere. #included from main.c (after
// history.c).
//
// The matches are listed in a pane of their own, in a new tab, grouped by
// document. Such a pane is a Reader without a document but with `find`
// set, so it splits, closes and reopens like any other. What to look for
// is typed in the toolbar's search box; unlike in a document it's not
// searched as it's typed (that could mean reading hundreds of books for
// "t", then for "th"), but when Enter is pressed. Ctrl+R / F5 searches
// again, which also finds documents that have come since.
//
// A click on a match (or Enter) goes to it where its document is open:
// in the same tab if it's there, else the most recently used one. If it
// isn't open, it opens in the folder's tab, in place of the document there
// (Back returns to that), or without one, in a new tab. Ctrl+click opens
// it beside the list, Ctrl+Shift+click below; a right click offers these
// and a new tab. The document gets the same search, with this match
// current, so N goes on to the next one in it.
//
// The searching is done by a few threads (the first also lists what's in
// the folder, so the list shows that it's at work right away), each taking the next document
// and opening it for itself: a document that's open needn't be touched,
// and one that hasn't been looked at yet (see Reader.untried) needn't be
// opened in its tab. They share a FindJob with the list. It's freed by
// whoever is done with it last, so nobody waits for a thread that's busy
// laying out a long EPUB.
//
// The list isn't kept in the session.

constexpr int FIND_MAX_THREADS = 8;
constexpr int FIND_MAX_HITS    = 20000; // then it stops: no one reads that many
constexpr int FIND_BEFORE      = 40;    // characters shown before a match
constexpr int FIND_AFTER       = 160;   // and after it
constexpr size_t FIND_STORE    = (size_t)32 << 20; // MuPDF's cache, per thread
constexpr float FIND_HEAD_PX   = 54.0f; // the part above the list, logical pixels
constexpr float FIND_PAGE_W_PX = 62.0f; // the column of page numbers

typedef struct {
    int     page;
    int     nth;  // of the matches on that page
    fz_rect at;   // its first line, on the page; y0 is the top of all of it
    const char *before, *match, *after; // the text around it (in FindJob.text)
} FindHit;

typedef struct {
    const char *path;
    const char *name, *folder; // as shown
    bool     failed;    // it couldn't be read
    FindHit *hits;      // in page order
    int      hit_count, hit_cap;
    // Only the main thread uses these:
    int      listed;    // how many of the matches are in the list (see find_update)
    bool     collapsed; // and whether just the heading shows
} FindDoc;

// find_lock guards everything in here that changes while threads run.
typedef struct {
    char     query[256];
    char     folder[PATH_MAX]; // Find.folder
    bool     listing;   // the folder is still being looked through: no docs yet
    int      listed;    // how many it has so far (only whoever lists them uses this)
    Arena    names;     // the documents' paths and names
    FindDoc *docs;      // once listed, these two don't change
    int      doc_count;
    bool     partial;   // the folder has too many files to look at them all

    int      refs;      // the list's and each thread's
    int      threads;   // still running
    bool     cancelled; // stop: no one wants the rest
    int      next_doc, docs_done, docs_failed, docs_with_hits, hit_count;
    Arena    text;      // holds the hits' text
    unsigned version;   // bumped when anything shown changes
    bool     notified;  // a RENDER_EVENT is on its way
} FindJob;

// The list of matches (Reader.find).
typedef struct Find {
    char     folder[PATH_MAX]; // searched (no '/' at the end), or "": all open documents
    char     label[300];       // for the tab
    FindJob *job;              // nullptr until there's something to look for
    unsigned made;             // bumped when a row is selected or collapsed, or there's a new job

    // The selected row: a match, or a document's heading (hit -1).
    // Until the user moves it, it stays on the first match, whichever that is.
    int   sel_doc, sel_hit;
    bool  sel_moved;

    float scroll;     // first visible row, fractional
    int   row_count;
    // What was at the top last frame, to keep it there as matches of the
    // documents before it come in.
    int   top_doc, top_hit, top_row;
    unsigned seen_version;

    SDL_Texture *texture;
    int  tex_w, tex_h;
    char drawn[128];
} Find;

static SDL_Mutex *find_lock;     // one for all jobs, never destroyed
static bool       find_quitting; // (under it) the reader is quitting: no more events

// --- The threads ----------------------------------------------------------------

// MuPDF's locks for a thread's context. It shares nothing with other
// contexts but HarfBuzz and OpenJPEG, which MuPDF gives their memory
// through globals that this one lock guards, so none of the others are
// needed. MuPDF also takes it for every character it reads, though, and
// then the threads mostly wait for each other (12 copies of 7 books: 21 s
// with it, 5 s without). So where neither can be used (see find_has_jpx
// and find_page_is_plain), it isn't taken either: `user` points to whether
// it is, which only changes between pages.
static void find_fz_lock(void *user, int lock) {
    if (lock == FZ_LOCK_FREETYPE && *(const bool *)user) render_lock(nullptr, lock);
}
static void find_fz_unlock(void *user, int lock) {
    if (lock == FZ_LOCK_FREETYPE && *(const bool *)user) render_unlock(nullptr, lock);
}

// Whether a PDF has JPEG 2000 images (or may have: it's damaged). MuPDF
// reads the images on a page even when it's just after the text, these
// with OpenJPEG. They can be anywhere (in forms, patterns, glyphs, as
// masks), so this looks through all the streams in the file. (One in the
// middle of a page's content can't be JPEG 2000: MuPDF refuses it.)
static bool find_has_jpx(fz_context *ctx, pdf_document *pdf) {
    bool found = false;
    pdf_obj *obj = nullptr;
    fz_var(found);
    fz_var(obj);
    fz_try(ctx) {
        int repaired = pdf_was_repaired(ctx, pdf);
        for (int i = 1; i < pdf_xref_len(ctx, pdf) && !found; i++) {
            if (pdf_get_xref_entry_no_null(ctx, pdf, i)->type != 'n') continue; // unused, or in an object stream: not a stream
            obj = pdf_load_object(ctx, pdf, i);
            pdf_obj *filter = pdf_dict_geta(ctx, obj, PDF_NAME(Filter), PDF_NAME(F));
            found = pdf_name_eq(ctx, filter, PDF_NAME(JPXDecode));
            for (int k = 0; k < pdf_array_len(ctx, filter) && !found; k++) {
                found = pdf_name_eq(ctx, pdf_array_get(ctx, filter, k), PDF_NAME(JPXDecode));
            }
            pdf_drop_obj(ctx, obj);
            obj = nullptr;
        }
        if (pdf_was_repaired(ctx, pdf) != repaired) found = true; // the objects changed on the way
    }
    fz_catch(ctx) {
        fz_ignore_error(ctx); // a damaged object: if a page needs it, find_search_page says so
        pdf_drop_obj(ctx, obj);
        found = true;
    }
    return found;
}

// Whether reading this page's text surely doesn't involve HarfBuzz. MuPDF
// uses that to lay out HTML: the pages of an EPUB, and in a PDF the rich
// text of an annotation that comes without its looks. So: a PDF's page with
// no annotations but links.
static bool find_page_is_plain(fz_context *ctx, pdf_document *pdf, int page) {
    bool plain = true;
    fz_var(plain);
    fz_try(ctx) {
        pdf_obj *annots = pdf_dict_get(ctx, pdf_lookup_page_obj(ctx, pdf, page), PDF_NAME(Annots));
        for (int i = 0; i < pdf_array_len(ctx, annots) && plain; i++) {
            plain = pdf_name_eq(ctx, pdf_dict_get(ctx, pdf_array_get(ctx, annots, i), PDF_NAME(Subtype)), PDF_NAME(Link));
        }
    }
    fz_catch(ctx) {
        fz_ignore_error(ctx); // a damaged page: find_search_page says so
        plain = false;
    }
    return plain;
}

// Something to show changed. With find_lock held.
static void find_notify(FindJob *job) {
    job->version++;
    if (job->notified || job->cancelled || find_quitting) return;
    job->notified = true;
    SDL_PushEvent(&(SDL_Event){ .type = RENDER_EVENT });
}

// Let go of the job: the last one to frees it.
static void find_job_unref(FindJob *job) {
    SDL_LockMutex(find_lock);
    bool last = --job->refs == 0;
    SDL_UnlockMutex(find_lock);
    if (!last) return;
    for (int i = 0; i < job->doc_count; i++) free(job->docs[i].hits);
    arena_release(&job->names);
    arena_release(&job->text);
    free(job);
}

// A page's text, one character after another, to find what's around a match.
typedef struct {
    int      c;
    fz_point start, end; // the top left and right corners
} FindChar;

typedef struct {
    FindJob *job;
    FindDoc *doc;
    fz_stext_page *stext;
    int   page;
    int   hits;       // on this page so far
    Arena chars;      // FindChars, once there's a match (reused for each page)
    int   char_count;
    int   at;         // where the last match was found: the next is after it
} FindPage;

static void find_add_chars(FindPage *p, const fz_stext_block *block) {
    for (; block; block = block->next) {
        if (block->type == FZ_STEXT_BLOCK_STRUCT) {
            if (block->u.s.down) find_add_chars(p, block->u.s.down->first_block);
            continue;
        }
        if (block->type != FZ_STEXT_BLOCK_TEXT) continue;
        for (const fz_stext_line *line = block->u.t.first_line; line; line = line->next) {
            int last = 0;
            for (const fz_stext_char *ch = line->first_char; ch; ch = ch->next) {
                *(FindChar *)arena_append(&p->chars, sizeof(FindChar)) = (FindChar){ ch->c, ch->quad.ul, ch->quad.ur };
                p->char_count++;
                last = ch->c;
            }
            // A line break is a space, except in a hyphenated word. It's nowhere near any match.
            if (last == '-') continue;
            *(FindChar *)arena_append(&p->chars, sizeof(FindChar)) = (FindChar){ ' ', { -1e6f, -1e6f }, { -1e6f, -1e6f } };
            p->char_count++;
        }
    }
}

// The character of [from, to) whose start (or end) is nearest to pt.
static int find_char_near(const FindChar *chars, int from, int to, fz_point pt, bool end) {
    int best = from;
    float best_d = INFINITY;
    for (int i = from; i < to && best_d > 0.001f; i++) {
        fz_point q = end ? chars[i].end : chars[i].start;
        float d = SDL_fabsf(q.x - pt.x) + SDL_fabsf(q.y - pt.y);
        if (d < best_d) { best_d = d; best = i; }
    }
    return best;
}

// chars[from .. to-1] as UTF-8, with each run of spaces made one.
static void find_copy_chars(char *out, size_t size, const FindChar *chars, int from, int to) {
    size_t n = 0;
    bool space = false;
    for (int i = from; i < to && n + FZ_UTFMAX + 1 < size; i++) {
        int c = chars[i].c;
        if (c <= ' ' || c == 0xA0) {
            if (!space) out[n++] = ' ';
            space = true;
            continue;
        }
        space = false;
        n += (size_t)fz_runetochar(out + n, c);
    }
    out[n] = 0;
}

// A match on p's page. Returns 1 to stop searching the page.
static int find_collect_hit(fz_context *ctx, void *opaque, int num_quads, fz_quad *quads) {
    FindPage *p = opaque;
    if (num_quads <= 0) return 0;
    fz_rect at = fz_rect_from_quad(quads[0]);
    for (int q = 1; q < num_quads; q++) at.y0 = SDL_min(at.y0, fz_rect_from_quad(quads[q]).y0);

    if (p->hits == 0) {
        arena_reset(&p->chars);
        p->char_count = p->at = 0;
        find_add_chars(p, p->stext->first_block);
    }
    const FindChar *chars = (const FindChar *)p->chars.base;
    int first = find_char_near(chars, p->at, p->char_count, quads[0].ul, false);
    int last  = find_char_near(chars, first, SDL_min(p->char_count, first + 2 * (int)sizeof(p->job->query)),
                               quads[num_quads - 1].ur, true);
    // Some of the text before it, from the start of a word.
    int from = SDL_max(0, first - FIND_BEFORE);
    if (from > 0) {
        int word = from;
        while (word < first && chars[word - 1].c > ' ') word++;
        if (word < first) from = word;
    }
    char before[FIND_BEFORE * FZ_UTFMAX + 16], match[1024], after[FIND_AFTER * FZ_UTFMAX + 16];
    find_copy_chars(before, sizeof(before), chars, from, first);
    find_copy_chars(match, sizeof(match), chars, first, SDL_min(last + 1, p->char_count));
    find_copy_chars(after, sizeof(after), chars, last + 1, SDL_min(p->char_count, last + 1 + FIND_AFTER));
    p->at = SDL_min(first + 1, p->char_count);

    FindJob *job = p->job;
    FindDoc *doc = p->doc;
    SDL_LockMutex(find_lock);
    bool stop = job->cancelled || job->hit_count >= FIND_MAX_HITS;
    if (!stop) {
        if (doc->hit_count == doc->hit_cap) {
            doc->hit_cap = doc->hit_cap ? 2 * doc->hit_cap : 16;
            doc->hits = realloc(doc->hits, (size_t)doc->hit_cap * sizeof(*doc->hits));
        }
        if (doc->hit_count == 0) job->docs_with_hits++;
        doc->hits[doc->hit_count++] = (FindHit){
            .page   = p->page,
            .nth    = p->hits,
            .at     = at,
            .before = arena_strdup(&job->text, before),
            .match  = arena_strdup(&job->text, match),
            .after  = arena_strdup(&job->text, after),
        };
        job->hit_count++;
        find_notify(job);
    }
    SDL_UnlockMutex(find_lock);
    p->hits++;
    return stop;
}

// Open a document as reader_open does, so its pages come out the same.
// nullptr if it can't be read.
static fz_document *find_open(fz_context *ctx, const char *path, int *page_count) {
    fz_document *doc = nullptr;
    int pages = 0;
    fz_var(doc);
    fz_var(pages);
    fz_try(ctx) {
        register_document_handlers(ctx);
        prefer_japanese_kanji(ctx); // laid out as the reader does
        doc = fz_open_document(ctx, path);
        if (fz_needs_password(ctx, doc)) fz_throw(ctx, FZ_ERROR_ARGUMENT, "it needs a password");
        if (fz_is_document_reflowable(ctx, doc)) {
            fz_layout_document(ctx, doc, REFLOW_PAGE_W, REFLOW_PAGE_H, REFLOW_EM);
        }
        pages = fz_count_pages(ctx, doc);
    }
    fz_catch(ctx) {
        fprintf(stderr, "warning: could not search '%s': %s\n", path, fz_caught_message(ctx));
        fz_ignore_error(ctx); // reported above; tells mupdf it's handled
        fz_drop_document(ctx, doc);
        doc = nullptr;
    }
    *page_count = pages;
    return doc;
}

static void find_search_page(fz_context *ctx, fz_document *doc, FindPage *p) {
    fz_stext_page *stext = nullptr;
    fz_var(stext);
    fz_try(ctx) {
        fz_stext_options opts = {}; // as reader_get_stext's
        stext = fz_new_stext_page_from_page_number(ctx, doc, p->page, &opts);
        p->stext = stext;
        p->hits  = 0;
        fz_search_stext_page_cb(ctx, stext, p->job->query, find_collect_hit, p);
    }
    fz_always(ctx) {
        fz_drop_stext_page(ctx, stext);
    }
    fz_catch(ctx) {
        fprintf(stderr, "warning: could not search page %d of '%s': %s\n", p->page + 1, p->doc->path, fz_caught_message(ctx));
        fz_ignore_error(ctx); // reported above; tells mupdf it's handled
    }
}

static void find_job_add(FindJob *job, Arena *docs, const char *path, const char *folder) {
    const char *slash = strrchr(path, '/');
    *(FindDoc *)arena_append(docs, sizeof(FindDoc)) = (FindDoc){
        .path   = arena_strdup(&job->names, path),
        .name   = arena_strdup(&job->names, slash ? slash + 1 : path),
        .folder = arena_strdup(&job->names, folder),
    };
    job->listed++;
}

// `path` without the last name in it.
static void find_folder_of(char *out, size_t size, const char *path) {
    const char *slash = strrchr(path, '/');
    snprintf(out, size, "%.*s", slash ? (int)(slash - path) : 0, path);
}

// The documents are known: the threads can start on them. With find_lock held.
static void find_set_docs(FindJob *job, Arena *docs) {
    size_t size = (size_t)job->listed * sizeof(*job->docs);
    job->docs = arena_push(&job->names, size);
    if (size) memcpy(job->docs, docs->base, size);
    arena_release(docs);
    job->doc_count = job->listed;
}

static int find_thread(void *arg);

// Start up to `want` threads. With find_lock held, so that none finishes
// before they're all counted.
static void find_start_threads(FindJob *job, int want) {
    for (int i = 0; i < want; i++) {
        SDL_Thread *t = SDL_CreateThread(find_thread, "search", job);
        if (!t) {
            fprintf(stderr, "error: could not start a search thread: %s\n", SDL_GetError());
            break;
        }
        SDL_DetachThread(t);
        job->refs++;
        job->threads++;
    }
}

// All but one of the processor's cores, so the reader stays quick.
static int find_threads_for(int doc_count) {
    return SDL_min(SDL_clamp(SDL_GetNumLogicalCPUCores() - 1, 1, FIND_MAX_THREADS), doc_count);
}

// The first thread of a folder's search lists what's in it, as that can
// take a while, then starts the others.
static void find_list_folder(FindJob *job, const fz_locks_context *locks) {
    Arena docs = {};
    bool partial = false;
    fz_context *ctx = fz_new_context(nullptr, locks, FIND_STORE);
    if (ctx) {
        register_document_handlers(ctx); // to tell documents from other files
        Folder *f = folder_new(job->folder);
        FolderFiles files = folder_files(ctx, f);
        const char **paths = (const char **)files.paths.base, **shown = (const char **)files.shown.base;
        for (int i = 0; i < files.count; i++) {
            char dir[PATH_MAX];
            find_folder_of(dir, sizeof(dir), shown[i]);
            find_job_add(job, &docs, paths[i], dir);
        }
        partial = files.partial;
        arena_release(&files.paths);
        arena_release(&files.shown);
        arena_release(&files.text);
        folder_free(f);
        fz_drop_context(ctx);
    }
    SDL_LockMutex(find_lock);
    find_set_docs(job, &docs);
    job->partial = partial;
    job->listing = false;
    if (!job->cancelled && !find_quitting) find_start_threads(job, find_threads_for(job->doc_count) - 1); // and this one
    find_notify(job);
    SDL_UnlockMutex(find_lock);
}

static int find_thread(void *arg) {
    bool use_lock = true;
    const fz_locks_context locks = { &use_lock, find_fz_lock, find_fz_unlock };
    FindJob *job = arg;
    FindPage page = { .job = job };
    SDL_LockMutex(find_lock);
    bool list = job->listing; // (then this is the only thread)
    SDL_UnlockMutex(find_lock);
    if (list) find_list_folder(job, &locks);
    SDL_LockMutex(find_lock);
    while (!job->cancelled && job->hit_count < FIND_MAX_HITS && job->next_doc < job->doc_count) {
        page.doc = &job->docs[job->next_doc++];
        SDL_UnlockMutex(find_lock);

        // A context of its own for each document: all it cached goes with it.
        fz_context *ctx = fz_new_context(nullptr, &locks, FIND_STORE);
        fz_document *doc = nullptr;
        int pages = 0;
        if (ctx) {
            // MuPDF has a lot to say about the PDFs of this world: not here.
            fz_set_warning_callback(ctx, nullptr, nullptr);
            fz_set_error_callback(ctx, nullptr, nullptr);
            doc = find_open(ctx, page.doc->path, &pages);
        }
        pdf_document *pdf = doc ? pdf_specifics(ctx, doc) : nullptr;
        bool need_lock = !pdf || find_has_jpx(ctx, pdf);
        for (page.page = 0; page.page < pages && doc; page.page++) {
            SDL_LockMutex(find_lock);
            bool stop = job->cancelled || job->hit_count >= FIND_MAX_HITS;
            SDL_UnlockMutex(find_lock);
            if (stop) break;
            use_lock = need_lock || !find_page_is_plain(ctx, pdf, page.page);
            find_search_page(ctx, doc, &page);
            use_lock = true;
        }
        bool failed = !doc;
        if (ctx) {
            fz_drop_document(ctx, doc);
            fz_drop_context(ctx);
        }

        SDL_LockMutex(find_lock);
        page.doc->failed = failed;
        job->docs_failed += failed;
        job->docs_done++;
        find_notify(job);
    }
    job->threads--;
    find_notify(job);
    SDL_UnlockMutex(find_lock);
    arena_release(&page.chars);
    find_job_unref(job);
    return 0;
}

// --- Starting and stopping --------------------------------------------------------

// Every document that's open (or waiting to be) in some pane, once.
static void find_list_open(FindJob *job, Arena *docs) {
    for (int i = 0; i < tab_count; i++) {
        for (Pane *p = pane_first_leaf(tabs[i].root); p; p = pane_next_leaf(p)) {
            if (!reader_has_doc(p->reader)) continue;
            const char *path = p->reader->path;
            const FindDoc *have = (const FindDoc *)docs->base;
            int k = 0;
            while (k < job->listed && strcmp(have[k].path, path) != 0) k++;
            if (k < job->listed) continue;
            char dir[PATH_MAX];
            const char *host = history_host(path); // its real folder, if it came through the portal
            find_folder_of(dir, sizeof(dir), host ? host : path);
            find_job_add(job, docs, path, dir);
        }
    }
}

static const char *find_label(const Reader *r) {
    return r->find->label;
}

static void find_update_label(Find *f) {
    if (f->job) snprintf(f->label, sizeof(f->label), "Search: %s", f->job->query);
    else        snprintf(f->label, sizeof(f->label), "Search");
}

// Stop r's search, if it has one going on. What it found stays.
static void find_stop(Reader *r) {
    if (!r->find || !r->find->job) return;
    SDL_LockMutex(find_lock);
    if (r->find->job->threads > 0) {
        r->find->job->cancelled = true;
        r->find->job->version++;
    }
    SDL_UnlockMutex(find_lock);
}

static void find_drop_job(Reader *r) {
    if (!r->find->job) return;
    find_stop(r);
    find_job_unref(r->find->job);
    r->find->job = nullptr;
}

static void find_free(Reader *r) {
    if (!r->find) return;
    find_drop_job(r);
    if (r->find->texture) SDL_DestroyTexture(r->find->texture);
    free(r->find);
    r->find = nullptr;
}

// Look for what's in the search box of r, a list of matches. Returns false
// if that's nothing.
static bool find_start(Reader *r) {
    Find *f = r->find;
    const char *query = r->search.query;
    if (!query[strspn(query, " ")]) return false;
    if (!find_lock) find_lock = SDL_CreateMutex();
    render_locks(); // makes the mutexes find_fz_lock takes
    find_drop_job(r);

    FindJob *job = calloc(1, sizeof(*job));
    snprintf(job->query, sizeof(job->query), "%s", query);
    snprintf(job->folder, sizeof(job->folder), "%s", f->folder);
    job->refs = 1;
    int want = 1; // a folder: the thread that lists it, which starts the rest
    Arena docs = {};
    if (f->folder[0]) job->listing = true;
    else find_list_open(job, &docs);
    SDL_LockMutex(find_lock);
    if (!job->listing) {
        find_set_docs(job, &docs);
        want = find_threads_for(job->doc_count);
    }
    find_start_threads(job, want);
    if (want > 0 && job->threads == 0) job->cancelled = true;
    SDL_UnlockMutex(find_lock);

    f->job = job;
    f->made++;
    f->seen_version = (unsigned)-1; // of another job
    f->row_count = 0;
    f->scroll = 0.0f;
    f->sel_doc = f->sel_hit = 0;
    f->sel_moved = false;
    f->top_doc = f->top_row = 0;
    f->top_hit = -1;
    find_update_label(f);
    return true;
}

// Open a tab that searches `folder` ("": all open documents), starting with
// what `from` is searched for, if anything. Returns its index, or -1 if
// there's no room. Doesn't activate it.
static int find_add_tab(const Reader *from, const char *folder) {
    int i = tabs_add_blank(from);
    if (i < 0) return -1;
    Reader *r = tabs[i].focus->reader;
    r->find = calloc(1, sizeof(*r->find));
    snprintf(r->find->folder, sizeof(r->find->folder), "%s", folder);
    find_update_label(r->find);
    if (from->doc && from->search.visible) {
        snprintf(r->search.query, sizeof(r->search.query), "%s", from->search.query);
        find_start(r);
    }
    return i;
}

// Search again, for the same.
static void find_again(Reader *r) {
    if (!r->find->job) return;
    snprintf(r->search.query, sizeof(r->search.query), "%s", r->find->job->query);
    find_start(r);
}

// The reader is quitting: threads still running mustn't use SDL any more.
static void find_quit(void) {
    SDL_LockMutex(find_lock);
    find_quitting = true;
    SDL_UnlockMutex(find_lock);
}

// --- The list ---------------------------------------------------------------------
//
// A row for each document with matches, and under it (unless it's
// collapsed) one for each match. The threads keep adding matches, but the
// list only takes them in once per frame (find_update), so a click gets
// the row that was drawn there.

static int find_rows_of_doc(const FindDoc *d) {
    return d->listed == 0 ? 0 : d->collapsed ? 1 : 1 + d->listed;
}

// The row of a match, or (hit -1, or when it's collapsed) its document's heading.
static int find_row_of(const FindJob *job, int doc, int hit) {
    int row = 0;
    for (int i = 0; i < doc; i++) row += find_rows_of_doc(&job->docs[i]);
    return job->docs[doc].collapsed ? row : row + 1 + hit; // (a heading is hit -1)
}

// What's in row `row`. False if there's no such row.
static bool find_at_row(const FindJob *job, int row, int *doc, int *hit) {
    if (row < 0) return false;
    for (int i = 0; i < job->doc_count; i++) {
        int n = find_rows_of_doc(&job->docs[i]);
        if (row < n) {
            *doc = i;
            *hit = row - 1;
            return true;
        }
        row -= n;
    }
    return false;
}

// The list in a pane at `rect`: under the part that says what was found.
static SDL_Rect find_list_rect(SDL_Rect rect, float pr) {
    int head = SDL_min((int)SDL_roundf(FIND_HEAD_PX * pr), rect.h);
    return (SDL_Rect){ rect.x, rect.y + head, rect.w, rect.h - head };
}

static ScrollbarGeometry find_scrollbar(const Find *f, SDL_Rect rect, float pr, SDL_FRect *strip) {
    SDL_Rect l = find_list_rect(rect, pr);
    return list_scrollbar(f->scroll, f->row_count, l.x, l.y, l.w, l.h, pr, strip);
}

// Every frame, before anything else: take in what the threads found since.
static void find_update(Find *f, SDL_Rect rect, float pr) {
    FindJob *job = f->job;
    f->row_count = 0;
    if (!job) return;
    float h = (float)find_list_rect(rect, pr).h;
    SDL_LockMutex(find_lock);
    job->notified = false;
    bool changed = f->seen_version != job->version;
    f->seen_version = job->version;
    int doc_count = job->doc_count;
    for (int i = 0; i < doc_count && changed; i++) job->docs[i].listed = job->docs[i].hit_count;
    SDL_UnlockMutex(find_lock);
    for (int i = 0; i < doc_count; i++) f->row_count += find_rows_of_doc(&job->docs[i]);
    if (f->row_count == 0) return;
    if (!f->sel_moved) find_at_row(job, 1, &f->sel_doc, &f->sel_hit); // the first match
    if (changed && f->scroll > 0.0f) f->scroll += (float)(find_row_of(job, f->top_doc, f->top_hit) - f->top_row);
    f->scroll = list_clamp_scroll(f->scroll, f->row_count, h, pr);
    f->top_row = (int)SDL_floorf(f->scroll);
    find_at_row(job, f->top_row, &f->top_doc, &f->top_hit);
}

// Select row `row` (the first or last, if it's past those) and scroll to it.
static void find_select_row(Find *f, int row, SDL_Rect rect, float pr) {
    if (f->row_count == 0) return;
    row = SDL_clamp(row, 0, f->row_count - 1);
    find_at_row(f->job, row, &f->sel_doc, &f->sel_hit);
    f->sel_moved = true;
    f->made++;
    int fit = SDL_max(1, sidebar_rows_fit((float)find_list_rect(rect, pr).h, pr));
    if ((float)row < f->scroll)                  f->scroll = (float)row;
    if ((float)(row + 1) > f->scroll + (float)fit) f->scroll = (float)(row + 1 - fit);
    if (row == 1 && f->scroll == 1.0f) f->scroll = 0.0f; // the first match: its heading too
}

static int find_selected_row(const Find *f) {
    return f->row_count == 0 ? -1 : find_row_of(f->job, f->sel_doc, f->sel_hit);
}

// To the next (dir 1) or previous (-1) match, past headings, around the ends.
static void find_step(Find *f, int dir, SDL_Rect rect, float pr) {
    int row = find_selected_row(f);
    for (int i = 0; i < f->row_count; i++) {
        row = (row + dir + f->row_count) % f->row_count;
        int doc = 0, hit = -1;
        find_at_row(f->job, row, &doc, &hit);
        if (hit >= 0) break;
    }
    find_select_row(f, row, rect, pr);
}

// Collapse or expand the selected row's document; its heading is selected.
static void find_collapse(Find *f, bool collapsed) {
    if (f->row_count == 0) return;
    f->job->docs[f->sel_doc].collapsed = collapsed;
    // What's at the top of the list stays there, unless it was a match
    // that's gone now: then its heading is.
    if (collapsed && f->top_doc == f->sel_doc && f->top_hit >= 0) {
        f->top_hit = -1;
        f->top_row = find_row_of(f->job, f->top_doc, -1);
        f->scroll  = (float)f->top_row;
    }
    f->sel_hit = -1;
    f->sel_moved = true;
    f->made++;
}

// The row at y (a window position, output pixels) in a list in a pane at
// `rect`, or -1.
static int find_row_at(const Find *f, SDL_Rect rect, float y, float pr) {
    float top = (float)find_list_rect(rect, pr).y;
    int row = (int)SDL_floorf((y - top) / SDL_roundf(SIDEBAR_ROW_PX * pr) + f->scroll);
    return y >= top && row >= 0 && row < f->row_count ? row : -1;
}

// --- Going to a match ----------------------------------------------------------------

// The selected match (on a heading: its document's first). False if there's none.
static bool find_selected(const Find *f, const char **path, FindHit *hit) {
    if (f->row_count == 0) return false;
    SDL_LockMutex(find_lock);
    const FindDoc *d = &f->job->docs[f->sel_doc];
    *path = d->path;
    *hit  = d->hits[SDL_max(0, f->sel_hit)];
    SDL_UnlockMutex(find_lock);
    return true;
}

// Where a click on a match in document `path` goes.
enum find_dest : int {
    FIND_DEST_OPEN,   // a pane it's open in
    FIND_DEST_FOLDER, // the folder's tab
    FIND_DEST_NEW,    // a new tab
};

static enum find_dest find_destination(const Find *f, const char *path, int *tab, Pane **pane) {
    // This tab first (mru[0], unless Ctrl+Tab is cycling), then by last use.
    for (int k = -1; k < tab_count; k++) {
        int i = k < 0 ? active_tab : mru[k];
        // The focused pane first: the same document may be in several.
        Pane *found = reader_has_doc(tabs[i].focus->reader) && strcmp(tabs[i].focus->reader->path, path) == 0
                    ? tabs[i].focus : nullptr;
        for (Pane *p = pane_first_leaf(tabs[i].root); p && !found; p = pane_next_leaf(p)) {
            if (reader_has_doc(p->reader) && strcmp(p->reader->path, path) == 0) found = p;
        }
        if (!found) continue;
        *tab  = i;
        *pane = found;
        return FIND_DEST_OPEN;
    }
    for (int k = 0; k < tab_count && f->folder[0]; k++) {
        const Tab *t = &tabs[mru[k]];
        if (!t->folder || strcmp(t->folder->path, f->folder) != 0) continue;
        *tab  = mru[k];
        *pane = t->focus;
        return FIND_DEST_FOLDER;
    }
    return FIND_DEST_NEW;
}

// Go to the match selected in r, a list of matches: where `where` says,
// beside the list or in a new tab, or (OPEN_HERE) where a click goes. On
// failure nothing changes and err says why.
[[nodiscard]] static bool find_open_selected(const Reader *r, enum open_where where, int divider, float min_size,
                                             char *err, size_t err_size) {
    const char *path;
    FindHit hit;
    if (!find_selected(r->find, &path, &hit)) {
        snprintf(err, err_size, "nothing is selected");
        return false;
    }
    int tab = 0;
    Pane *pane = nullptr;
    enum find_dest dest = where == OPEN_HERE ? find_destination(r->find, path, &tab, &pane) : FIND_DEST_NEW;
    if (dest == FIND_DEST_NEW) {
        if (!open_document(path, where == OPEN_HERE ? OPEN_IN_NEW_TAB : where, divider, min_size, err, err_size)) return false;
    } else {
        // Its tab's documents may not have been opened yet this time.
        Reader *to = pane->reader;
        if (to->missing) tab_reopen_missing(&tabs[tab]);
        if (dest == FIND_DEST_FOLDER && !reader_open_here(to, path, err, err_size)) return false;
        if (!to->doc) {
            snprintf(err, err_size, "could not open: %.480s", to->error);
            return false;
        }
        tabs_activate(tab);
        tabs[tab].focus = pane;
    }
    search_go_to(tabs[active_tab].focus->reader, r->find->job->query, hit.page, hit.nth, hit.at);
    return true;
}

// --- Drawing -------------------------------------------------------------------------

typedef struct {
    bool heading;
    bool selected, collapsed;
    const char *name, *folder; // a heading's
    int  hit_count;
    FindHit hit;               // a match's
} FindRow;

// How much of s (bytes) fits in w: all of it, or as much as does with a "…" after it.
static int find_fit_text(const char *s, float w, float size) {
    int len = (int)strlen(s);
    if (ui_text_width(s, len, size) <= w) return len;
    w -= ui_text_width("…", -1, size);
    int lo = 0, hi = len; // lo fits, hi doesn't
    while (hi - lo > 1) {
        int mid = (lo + hi) / 2;
        if (ui_text_width(s, mid, size) <= w) lo = mid;
        else hi = mid;
    }
    while (lo > 0 && (s[lo] & 0xC0) == 0x80) lo--; // whole UTF-8 characters
    return lo;
}

// Draw s at (x, y), cut short with "…" if it's wider than w. Returns the x after it.
static float find_draw_text(fz_device *dev, const char *s, float x, float y, float w, float size, uint32_t rgb) {
    if (w <= 0.0f) return x;
    int len = find_fit_text(s, w, size);
    x = ui_draw_text(dev, s, len, x, y, size, rgb);
    return s[len] ? ui_draw_text(dev, "…", -1, x, y, size, rgb) : x;
}

static void find_draw_row(fz_pixmap *pix, fz_device *dev, const FindRow *row, float y, float w, float pr) {
    float size  = SIDEBAR_FONT_PX * pr;
    float row_h = SDL_roundf(SIDEBAR_ROW_PX * pr);
    float pad   = SDL_roundf(12.0f * pr);
    float base  = y + row_h * 0.5f + size * 0.35f;
    if (row->selected) pixmap_fill_rect(pix, 0, (int)y, pix->w, (int)row_h, theme.selected);
    char text[64];
    if (row->heading) {
        float tri = SDL_roundf(7.0f * pr), x = pad + SDL_roundf(16.0f * pr);
        pixmap_fill_triangle(pix, pad + tri / 2.0f, y + row_h / 2.0f, tri, !row->collapsed, theme.dim);
        snprintf(text, sizeof(text), "%d", row->hit_count);
        float count_x = w - pad - ui_text_width(text, -1, size);
        ui_draw_text(dev, text, -1, count_x, base, size, theme.dim);
        x = find_draw_text(dev, row->name, x, base, count_x - pad - x, size, theme.accent) + pad;
        find_draw_text(dev, row->folder, x, base, count_x - pad - x, size, theme.dim);
        return;
    }
    const FindHit *hit = &row->hit;
    float x = pad + SDL_roundf(FIND_PAGE_W_PX * pr);
    snprintf(text, sizeof(text), "p. %d", hit->page + 1);
    ui_draw_text(dev, text, -1, x - SDL_roundf(10.0f * pr) - ui_text_width(text, -1, size), base, size, theme.dim);
    // The match always shows: what's before it gets less than half the room.
    const char *before = hit->before;
    while (*before && ui_text_width(before, -1, size) > 0.4f * (w - pad - x)) {
        before++;
        while ((*before & 0xC0) == 0x80) before++;
    }
    x = ui_draw_text(dev, before, -1, x, base, size, theme.text);
    float match_w = SDL_min(ui_text_width(hit->match, -1, size), w - pad - x);
    pixmap_fill_rect(pix, (int)x, (int)(y + 3.0f * pr), (int)SDL_ceilf(match_w), (int)(row_h - 6.0f * pr),
                     theme.dark ? 0x7A5C00 : 0xFFE27A);
    x = find_draw_text(dev, hit->match, x, base, w - pad - x, size, theme.text);
    find_draw_text(dev, hit->after, x, base, w - pad - x, size, theme.text);
}

static const char *plural(int n) { return n == 1 ? "" : "s"; }

// What the top of the list says: what's searched, and how far it is.
static void find_status(const Find *f, char *title, size_t title_size, char *status, size_t status_size) {
    const char *slash = strrchr(f->folder, '/');
    const char *what  = !f->folder[0] ? "all open documents" : slash && slash[1] ? slash + 1 : f->folder;
    const FindJob *job = f->job;
    if (!job) {
        snprintf(title, title_size, "Search %s", what);
        snprintf(status, status_size, "Type what to look for in the search box above, then press Enter");
        return;
    }
    snprintf(title, title_size, "“%s” in %s", job->query, what);
    SDL_LockMutex(find_lock);
    char found[128], failed[64] = "";
    if (job->hit_count == 0) snprintf(found, sizeof(found), "No matches");
    else snprintf(found, sizeof(found), "%d match%s in %d document%s", job->hit_count, job->hit_count == 1 ? "" : "es",
                  job->docs_with_hits, plural(job->docs_with_hits));
    if (job->docs_failed) snprintf(failed, sizeof(failed), " (%d couldn't be read)", job->docs_failed);
    if (job->cancelled && job->listing) {
        snprintf(status, status_size, "Stopped. F5 searches again");
    } else if (job->listing) {
        snprintf(status, status_size, "Looking for documents in the folder…");
    } else if (job->cancelled) {
        snprintf(status, status_size, "%s; stopped after %d of %d. F5 searches again", found, job->docs_done, job->doc_count);
    } else if (job->hit_count >= FIND_MAX_HITS) {
        snprintf(status, status_size, "Stopped at %s", found); // "Stopped at 20000 matches in 6 documents"
    } else if (job->threads > 0) {
        snprintf(status, status_size, "Searching… %d of %d%s%s", job->docs_done, job->doc_count,
                 job->hit_count ? ", " : "", job->hit_count ? found : "");
    } else {
        snprintf(status, status_size, "%s; searched %d document%s%s%s", found, job->doc_count, plural(job->doc_count), failed,
                 job->partial ? ", not all: the folder has too many files" : "");
    }
    SDL_UnlockMutex(find_lock);
}

static void find_render(Find *f, SDL_Renderer *renderer, const FindRow *rows, int count, float y0,
                        const char *title, const char *status, int w, int h, int head, int list_w, float pr) {
    fz_context *ctx = ui.ctx;
    fz_pixmap *pix = nullptr;
    fz_device *dev = nullptr;
    fz_var(pix);
    fz_var(dev);
    fz_try(ctx) {
        pix = fz_new_pixmap(ctx, fz_device_rgb(ctx), w, h, nullptr, 0);
        pixmap_fill_rect(pix, 0, 0, w, h, theme.field);
        dev = fz_new_draw_device(ctx, fz_identity, pix);
        for (int i = 0; i < count; i++) {
            find_draw_row(pix, dev, &rows[i], y0 + (float)i * SDL_roundf(SIDEBAR_ROW_PX * pr), (float)list_w, pr);
        }
        // The top goes over a row that's partly scrolled out.
        int line = SDL_max(1, (int)pr);
        float pad = SDL_roundf(12.0f * pr), text_w = (float)w - 2.0f * pad;
        pixmap_fill_rect(pix, 0, 0, w, head, theme.panel);
        pixmap_fill_rect(pix, 0, head - line, w, line, theme.border);
        find_draw_text(dev, title, pad, SDL_roundf(22.0f * pr), text_w, 15.0f * pr, theme.text);
        find_draw_text(dev, status, pad, SDL_roundf(42.0f * pr), text_w, 12.0f * pr, theme.dim);
        fz_close_device(ctx, dev);
        ui_upload(renderer, pix, &f->texture, &f->tex_w, &f->tex_h);
    }
    fz_always(ctx) {
        fz_drop_device(ctx, dev);
        fz_drop_pixmap(ctx, pix);
    }
    fz_catch(ctx) {
        fprintf(stderr, "error: could not draw the matches: %s\n", fz_caught_message(ctx));
        fz_ignore_error(ctx); // reported above; tells mupdf it's handled
    }
}

// Draw the list in a pane at `rect` (after find_update). bar_hover and
// bar_dragging: its scrollbar's thumb is under the mouse or being dragged.
static void find_draw(Find *f, SDL_Renderer *renderer, SDL_Rect rect, float pr, bool bar_hover, bool bar_dragging) {
    if (rect.w < 1 || rect.h < 1) return;
    SDL_Rect list = find_list_rect(rect, pr);
    SDL_FRect strip;
    ScrollbarGeometry bar = find_scrollbar(f, rect, pr, &strip);
    int list_w = bar.scrollable ? rect.w - (int)strip.w : rect.w;

    char key[sizeof(f->drawn)];
    snprintf(key, sizeof(key), "%d %d %.3f %d %d %.3f %d %u %u", rect.w, rect.h, pr, theme.dark, (int)theme.skin,
             f->scroll, f->row_count, f->made, f->job ? f->seen_version : 0);
    if (strcmp(key, f->drawn) != 0 || !f->texture) {
        static FindRow rows[SIDEBAR_MAX_ROWS];
        int first = (int)SDL_floorf(f->scroll), count = 0;
        char title[PATH_MAX + 300], status[300];
        find_status(f, title, sizeof(title), status, sizeof(status));
        if (f->row_count > 0) {
            SDL_LockMutex(find_lock);
            int doc, hit;
            while (count < sidebar_rows_shown((float)list.h, pr) && find_at_row(f->job, first + count, &doc, &hit)) {
                const FindDoc *d = &f->job->docs[doc];
                rows[count++] = (FindRow){
                    .heading = hit < 0, .collapsed = d->collapsed, .selected = doc == f->sel_doc && hit == f->sel_hit,
                    .name = d->name, .folder = d->folder, .hit_count = d->listed,
                    .hit = hit >= 0 ? d->hits[hit] : (FindHit){},
                };
            }
            SDL_UnlockMutex(find_lock);
        }
        float y0 = (float)(list.y - rect.y) - (f->scroll - (float)first) * SDL_roundf(SIDEBAR_ROW_PX * pr);
        find_render(f, renderer, rows, count, y0, title, status, rect.w, rect.h, list.y - rect.y, list_w, pr);
        memcpy(f->drawn, key, sizeof(key));
    }
    if (!f->texture) return;
    draw_texture(renderer, f->texture, rect);
    if (bar.scrollable) scrollbar_draw(renderer, bar, false, strip.x, strip.w, pr, bar_hover, bar_dragging);
}
