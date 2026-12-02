// Rendering pages, on a thread of each document's own.
//
// Rasterizing a page can be slow: a scanned page is one big image to
// decode and scale, which can take a good part of a second. So that never
// holds up scrolling, each document gets a worker thread. Every frame,
// reader_draw asks for the pages in view and the ones just before and
// after them (render_update). The main thread turns each page it doesn't
// have yet into a display list, which is cheap (it records the drawing;
// images stay compressed), and queues it. The worker plays the list into
// a pixmap, which is the slow part (decoding, scaling, filling), and hands
// it back. The next frame, which its RENDER_EVENT wakes the main loop for,
// uploads it as a texture. Until then, a page in view shows a blank page
// (or, after a zoom or theme change, its old texture stretched).
//
// MuPDF allows this as long as each thread has its own context (the
// worker's is a clone of the document's, so they share the store of
// decoded images and fonts, guarded by the locks below) and only one
// thread uses the document: the worker only ever touches display lists.

typedef struct {
    int      page;
    float    scale;
    uint32_t gen;           // the reader's render_gen when it was asked for
    Theme    colors;        // doc_theme then, for theme_recolor_pixmap
    fz_display_list *list;  // to render; whoever holds the job owns it
    fz_pixmap *pix;         // once rendered; nullptr: it failed
} RenderJob;

typedef struct PageRenderer {
    SDL_Thread    *thread;
    fz_context    *ctx;     // the worker's
    SDL_Mutex     *lock;    // over everything below
    SDL_Condition *wake;    // a job was queued, or it's time to quit
    bool       quit;
    RenderJob  queue[PAGE_CACHE_MAX]; // waiting, most wanted first
    int        queued;
    RenderJob  current;     // being rendered (its list is the worker's)
    bool       working;
    fz_cookie  cookie;      // current's: abort = 1 stops it (no one wants it any more)
    RenderJob  done[PAGE_CACHE_MAX]; // rendered, for render_update to collect
    int        done_count;
} PageRenderer;

static Uint32 RENDER_EVENT; // a page is rendered: draw again

// MuPDF's locks, shared by every document's contexts: it takes them
// around what contexts share (the allocator, the store, FreeType, ...).
static SDL_Mutex *render_mutexes[FZ_LOCK_MAX];
static void render_lock(void *user, int lock)   { SDL_LockMutex(render_mutexes[lock]); }
static void render_unlock(void *user, int lock) { SDL_UnlockMutex(render_mutexes[lock]); }

// For fz_new_context. nullptr if the mutexes can't be made; then pages
// render on the main thread.
static const fz_locks_context *render_locks(void) {
    static fz_locks_context locks = { nullptr, render_lock, render_unlock };
    static bool tried, ok;
    if (!tried) {
        tried = true;
        ok = true;
        for (int i = 0; i < FZ_LOCK_MAX; i++) ok = (render_mutexes[i] = SDL_CreateMutex()) && ok;
    }
    return ok ? &locks : nullptr;
}

// The slow part: play a page's display list into a pixmap (in the page's
// colors). nullptr if it failed or was stopped. Runs on the worker with
// its context, or on the main thread with the document's.
static fz_pixmap *render_pixmap(fz_context *ctx, const RenderJob *job, fz_cookie *cookie) {
    fz_pixmap *pix = nullptr;
    fz_device *dev = nullptr;
    fz_var(pix);
    fz_var(dev);
    fz_try(ctx) {
        // As fz_new_pixmap_from_page does it.
        fz_matrix ctm = fz_scale(job->scale, job->scale);
        fz_irect bbox = fz_round_rect(fz_transform_rect(fz_bound_display_list(ctx, job->list), ctm));
        pix = fz_new_pixmap_with_bbox(ctx, fz_device_rgb(ctx), bbox, nullptr, 0);
        fz_clear_pixmap_with_value(ctx, pix, 0xFF);
        dev = fz_new_draw_device(ctx, ctm, pix);
        fz_run_display_list(ctx, job->list, dev, fz_identity, fz_infinite_rect, cookie);
        fz_close_device(ctx, dev);
        if (cookie && cookie->abort) {
            fz_drop_pixmap(ctx, pix);
            pix = nullptr;
        } else {
            theme_recolor_pixmap(pix, &job->colors);
        }
    }
    fz_always(ctx) {
        fz_drop_device(ctx, dev);
    }
    fz_catch(ctx) {
        fprintf(stderr, "error: could not render page %d: %s\n", job->page + 1, fz_caught_message(ctx));
        fz_drop_pixmap(ctx, pix);
        pix = nullptr;
        fz_ignore_error(ctx); // reported above; tells mupdf it's handled
    }
    return pix;
}

static int render_thread(void *arg) {
    PageRenderer *w = arg;
    SDL_LockMutex(w->lock);
    for (;;) {
        while (!w->quit && w->queued == 0) SDL_WaitCondition(w->wake, w->lock);
        if (w->quit) break;
        RenderJob job = w->queue[0];
        w->queued--;
        memmove(w->queue, w->queue + 1, (size_t)w->queued * sizeof(*w->queue));
        w->current = job;
        w->working = true;
        w->cookie  = (fz_cookie){};
        SDL_UnlockMutex(w->lock);

        job.pix = render_pixmap(w->ctx, &job, &w->cookie);
        fz_drop_display_list(w->ctx, job.list);
        job.list = nullptr;

        SDL_LockMutex(w->lock);
        w->working = false;
        if (w->cookie.abort || w->done_count == PAGE_CACHE_MAX) {
            fz_drop_pixmap(w->ctx, job.pix); // unwanted (or nowhere to put it: asked again next frame)
        } else {
            w->done[w->done_count++] = job;
        }
        SDL_Event e = { .type = RENDER_EVENT };
        SDL_PushEvent(&e);
    }
    SDL_UnlockMutex(w->lock);
    return 0;
}

// Start r's render thread. nullptr if it can't be (said once on stderr).
static PageRenderer *render_start(Reader *r) {
    if (r->render || r->render_failed) return r->render;
    r->render_failed = true; // unless it gets going below
    if (!render_locks()) return nullptr;
    PageRenderer *w = calloc(1, sizeof(*w));
    if (!w) return nullptr;
    w->ctx  = fz_clone_context(r->ctx);
    w->lock = SDL_CreateMutex();
    w->wake = SDL_CreateCondition();
    if (w->ctx && w->lock && w->wake) w->thread = SDL_CreateThread(render_thread, "render", w);
    if (!w->thread) {
        fprintf(stderr, "warning: no render thread (%s); rendering pages as they're needed\n", SDL_GetError());
        if (w->ctx) fz_drop_context(w->ctx);
        SDL_DestroyMutex(w->lock);
        SDL_DestroyCondition(w->wake);
        free(w);
        return nullptr;
    }
    r->render_failed = false;
    r->render = w;
    return w;
}

// Forget every page asked for: drop the queue and what's rendered but not
// collected, and stop the one being rendered.
static void render_cancel(Reader *r) {
    PageRenderer *w = r->render;
    if (!w) return;
    SDL_LockMutex(w->lock);
    for (int i = 0; i < w->queued; i++) fz_drop_display_list(r->ctx, w->queue[i].list);
    for (int i = 0; i < w->done_count; i++) fz_drop_pixmap(r->ctx, w->done[i].pix);
    w->queued = 0;
    w->done_count = 0;
    if (w->working) w->cookie.abort = 1;
    SDL_UnlockMutex(w->lock);
}

// End r's render thread (waiting for it) and free what it had.
static void render_stop(Reader *r) {
    PageRenderer *w = r->render;
    if (!w) return;
    render_cancel(r);
    SDL_LockMutex(w->lock);
    w->quit = true;
    SDL_SignalCondition(w->wake);
    SDL_UnlockMutex(w->lock);
    SDL_WaitThread(w->thread, nullptr);
    render_cancel(r); // anything it finished meanwhile
    fz_drop_context(w->ctx);
    SDL_DestroyCondition(w->wake);
    SDL_DestroyMutex(w->lock);
    free(w);
    r->render = nullptr;
}

// --- The rendered pages (r->cache) -------------------------------------------

// Rendered for how the page is shown now (or failed trying)?
static bool cache_exact(const Reader *r, const PageTexture *t) {
    return t->page >= 0 && t->scale == r->scale && t->gen == r->render_gen;
}

// Page i as shown now (exact), or else any texture of it there is (from
// another zoom or in other colors), or nullptr.
static PageTexture *cache_find(Reader *r, int i, bool exact) {
    for (int k = 0; k < PAGE_CACHE_MAX; k++) {
        PageTexture *t = &r->cache[k];
        if (t->page != i) continue;
        if (exact ? cache_exact(r, t) : t->texture != nullptr) return t;
    }
    return nullptr;
}

// Put a rendered page (job->pix; nullptr: it failed) in the cache. It
// holds at least PAGE_CACHE_SLOTS pages, and room for every wanted one;
// past that, the least recently drawn page that isn't wanted goes.
static void cache_put(Reader *r, SDL_Renderer *renderer, const RenderJob *job, const int *wanted, int n) {
    PageTexture *slot = cache_find(r, job->page, true); // rendered twice: replace it
    if (!slot) {
        int used = 0;
        for (int k = 0; k < PAGE_CACHE_MAX; k++) used += r->cache[k].page >= 0;
        int limit = SDL_max(PAGE_CACHE_SLOTS, n + 2); // <= PAGE_CACHE_MAX: reader_draw caps n
        for (int k = 0; k < PAGE_CACHE_MAX && !slot; k++) {
            PageTexture *t = &r->cache[k];
            if (used < limit && t->page < 0) slot = t;
        }
        for (int k = 0; k < PAGE_CACHE_MAX && used >= limit; k++) {
            PageTexture *t = &r->cache[k];
            bool keep = false;
            for (int j = 0; j < n && cache_exact(r, t); j++) keep = keep || wanted[j] == t->page;
            if (!keep && (!slot || t->last_used < slot->last_used)) slot = t;
        }
    }
    if (slot->texture) SDL_DestroyTexture(slot->texture);
    *slot = (PageTexture){ .page = job->page, .scale = job->scale, .gen = job->gen, .last_used = r->frame };
    if (!job->pix) return;
    fz_pixmap *pix = job->pix;
    slot->w = pix->w;
    slot->h = pix->h;
    slot->texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STATIC, pix->w, pix->h);
    if (!slot->texture) {
        fprintf(stderr, "error: could not render page %d: SDL_CreateTexture: %s\n", job->page + 1, SDL_GetError());
        return;
    }
    SDL_UpdateTexture(slot->texture, nullptr, pix->samples, (int)pix->stride);
}

// Textures from another zoom or in old colors are only kept while they
// stand in for a page that isn't rendered again yet.
static void cache_drop_outdated(Reader *r) {
    for (int k = 0; k < PAGE_CACHE_MAX; k++) {
        PageTexture *t = &r->cache[k];
        if (t->page < 0 || cache_exact(r, t) || t->last_used == r->frame) continue;
        if (t->texture) SDL_DestroyTexture(t->texture);
        *t = (PageTexture){ .page = -1 };
    }
}

// Give `copy` (a new pane on r's document, at r's scale) r's rendered
// pages, so it shows them at once instead of rendering them all again,
// which on a slow document (a scanned book) takes a while. Each texture
// is copied on the GPU: a texture can't have two owners, since each
// pane's cache drops its own.
static void cache_copy(Reader *copy, const Reader *r) {
    int n = 0;
    for (int k = 0; k < PAGE_CACHE_MAX; k++) {
        const PageTexture *t = &r->cache[k];
        if (!cache_exact(r, t) || copy->scale != t->scale) continue;
        PageTexture *slot = &copy->cache[n++];
        *slot = (PageTexture){ .page = t->page, .w = t->w, .h = t->h, .scale = t->scale,
                               .gen = copy->render_gen };
        if (!t->texture) continue; // it failed to render: no need to try again either
        SDL_Renderer *renderer = SDL_GetRendererFromTexture(t->texture);
        SDL_Texture *texture = renderer ? SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888,
                                                            SDL_TEXTUREACCESS_TARGET, t->w, t->h) : nullptr;
        SDL_Texture *target = renderer ? SDL_GetRenderTarget(renderer) : nullptr;
        SDL_ScaleMode mode = SDL_SCALEMODE_LINEAR;
        if (!texture || !SDL_GetTextureScaleMode(t->texture, &mode) ||
            !SDL_SetTextureScaleMode(t->texture, SDL_SCALEMODE_NEAREST) || !SDL_SetRenderTarget(renderer, texture)) {
            // Can't copy it: the new pane renders this one itself.
            if (texture) SDL_DestroyTexture(texture);
            *slot = (PageTexture){ .page = -1 };
            n--;
            continue;
        }
        SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_NONE); // as the RGB24 original draws
        draw_texture(renderer, t->texture, (SDL_Rect){ 0, 0, t->w, t->h });
        SDL_SetRenderTarget(renderer, target);
        SDL_SetTextureScaleMode(t->texture, mode);
        SDL_SetTextureScaleMode(texture, mode);
        slot->texture = texture;
    }
}

// --- Each frame -----------------------------------------------------------------

// Page i's display list, made on the main thread (it reads the document).
// nullptr if the page can't be loaded.
static fz_display_list *render_list(Reader *r, int i) {
    fz_context *ctx = r->ctx;
    fz_page *page = nullptr;
    fz_display_list *list = nullptr;
    fz_var(page);
    fz_var(list);
    fz_try(ctx) {
        page = fz_load_page(ctx, r->doc, i);
        list = fz_new_display_list_from_page(ctx, page);
    }
    fz_always(ctx) {
        fz_drop_page(ctx, page);
    }
    fz_catch(ctx) {
        fprintf(stderr, "error: could not render page %d: %s\n", i + 1, fz_caught_message(ctx));
        fz_ignore_error(ctx); // reported above; tells mupdf it's handled
    }
    return list;
}

static bool render_job_is(const Reader *r, const RenderJob *job, int page) {
    return job->page == page && job->scale == r->scale && job->gen == r->render_gen;
}

// Collect the pages the worker finished, then make sure it's working on
// `wanted` (most wanted first) that aren't rendered yet, and on nothing
// else.
static void render_update(Reader *r, SDL_Renderer *renderer, const int *wanted, int n) {
    PageRenderer *w = r->render;
    if (w) {
        RenderJob done[PAGE_CACHE_MAX];
        SDL_LockMutex(w->lock);
        int done_count = w->done_count;
        memcpy(done, w->done, (size_t)done_count * sizeof(*done));
        w->done_count = 0;
        SDL_UnlockMutex(w->lock);
        for (int k = 0; k < done_count; k++) {
            if (render_job_is(r, &done[k], done[k].page)) cache_put(r, renderer, &done[k], wanted, n);
            fz_drop_pixmap(r->ctx, done[k].pix);
        }
    }

    int need[PAGE_CACHE_MAX];
    int need_count = 0;
    for (int k = 0; k < n; k++) {
        if (!cache_find(r, wanted[k], true)) need[need_count++] = wanted[k];
    }
    r->pages_missing = need_count;
    if (need_count > 0) w = render_start(r);

    if (!w) { // no thread: render them here and now
        for (int k = 0; k < need_count; k++) {
            RenderJob job = { .page = need[k], .scale = r->scale, .gen = r->render_gen, .colors = doc_theme };
            job.list = render_list(r, need[k]);
            if (job.list) job.pix = render_pixmap(r->ctx, &job, nullptr);
            cache_put(r, renderer, &job, wanted, n);
            fz_drop_pixmap(r->ctx, job.pix);
            fz_drop_display_list(r->ctx, job.list);
        }
        r->pages_missing = 0;
        return;
    }

    // Requeue in the order wanted now, keeping the display lists already
    // made. (Under the lock throughout: the worker only waits for it
    // between pages.)
    SDL_LockMutex(w->lock);
    RenderJob old[PAGE_CACHE_MAX];
    int old_count = w->queued;
    memcpy(old, w->queue, (size_t)old_count * sizeof(*old));
    w->queued = 0;
    bool current_wanted = false;
    for (int k = 0; k < need_count; k++) {
        int page = need[k];
        if (w->working && !w->cookie.abort && render_job_is(r, &w->current, page)) {
            current_wanted = true;
            continue;
        }
        bool finished = false; // since collected above: in next frame's batch
        for (int j = 0; j < w->done_count; j++) finished = finished || render_job_is(r, &w->done[j], page);
        if (finished) continue;
        RenderJob job = {};
        for (int j = 0; j < old_count && !job.list; j++) {
            if (old[j].list && render_job_is(r, &old[j], page)) {
                job = old[j];
                old[j].list = nullptr;
            }
        }
        if (!job.list) {
            job = (RenderJob){ .page = page, .scale = r->scale, .gen = r->render_gen, .colors = doc_theme };
            job.list = render_list(r, page);
            if (!job.list) { // failed: don't ask again
                cache_put(r, renderer, &job, wanted, n);
                r->pages_missing--;
                continue;
            }
        }
        w->queue[w->queued++] = job;
    }
    if (w->working && !current_wanted) w->cookie.abort = 1;
    for (int j = 0; j < old_count; j++) {
        if (old[j].list) fz_drop_display_list(r->ctx, old[j].list);
    }
    if (w->queued > 0) SDL_SignalCondition(w->wake);
    SDL_UnlockMutex(w->lock);
}
