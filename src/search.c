// Text search. #included from main.c.
//
// Searching needs each page's extracted text, which is slow to build the
// first time, so the scan runs incrementally: search_step does a few
// milliseconds' worth of pages per frame and the main loop keeps polling
// (instead of blocking) until it's done. Hits arrive in page order.
//
// Moving to the next/previous hit may have to wait for the scan to reach
// it; that request is kept in `pending` and resolved as pages come in.

constexpr int SEARCH_STEP_MS = 10; // scan budget per frame

static bool search_active(const Reader *r) {
    return r->doc && r->search.query[0];
}

static bool search_scanning(const Reader *r) {
    return search_active(r) && r->search.scanned < r->page_count;
}

static void search_reset(Search *s) {
    s->hit_count = 0;
    s->quad_count = 0;
    s->scanned = 0;
    s->current = -1;
    s->pending = 0;
    s->jump = false;
}

// Start a new search. The first hit at or after `from_y` (strip y) becomes
// current once found, so typing more of a word keeps the view where it is.
static void search_set_query(Reader *r, const char *query, float from_y) {
    Search *s = &r->search;
    snprintf(s->query, sizeof(s->query), "%s", query);
    search_reset(s);
    s->visible = true;
    if (s->query[0]) {
        s->pending = 2;
        s->pending_y = from_y;
    }
}

typedef struct {
    Reader *r;
    int page;
} SearchCollect;

static int search_collect_hit(fz_context *ctx, void *opaque, int num_quads, fz_quad *quads) {
    SearchCollect *c = opaque;
    Search *s = &c->r->search;
    if (num_quads <= 0) return 0;

    if (s->quad_count + num_quads > s->quad_cap) {
        s->quad_cap = SDL_max(s->quad_cap * 2, s->quad_count + num_quads + 256);
        s->quads = realloc(s->quads, s->quad_cap * sizeof(*s->quads));
    }
    if (s->hit_count == s->hit_cap) {
        s->hit_cap = s->hit_cap ? s->hit_cap * 2 : 256;
        s->hits = realloc(s->hits, s->hit_cap * sizeof(*s->hits));
    }

    float top = quads[0].ul.y;
    for (int q = 0; q < num_quads; q++) {
        s->quads[s->quad_count + q] = quads[q];
        top = SDL_min(top, fz_rect_from_quad(quads[q]).y0);
    }
    fz_rect bounds = c->r->page_bounds[c->page];
    s->hits[s->hit_count++] = (SearchHit){
        .page       = c->page,
        .first_quad = s->quad_count,
        .quad_count = num_quads,
        .y          = c->r->page_top[c->page] + (top - bounds.y0),
    };
    s->quad_count += num_quads;
    return 0;
}

static void search_set_current(Search *s, int i) {
    s->current = i;
    s->pending = 0;
    s->jump = true;
}

// Try to satisfy a pending next/previous request with the hits found so far.
static void search_resolve(Reader *r) {
    Search *s = &r->search;
    bool done = s->scanned >= r->page_count;
    bool have_current = s->current >= 0 && s->current < s->hit_count;

    switch (s->pending) {
    case 0:
        return;

    case 2: // first hit at or after pending_y (typing)
        for (int i = 0; i < s->hit_count; i++) {
            if (s->hits[i].y >= s->pending_y - 0.5f) { search_set_current(s, i); return; }
        }
        if (done) {
            if (s->hit_count > 0) search_set_current(s, 0); // wrap around
            else s->pending = 0;
        }
        return;

    case 1: // next
        if (have_current) {
            if (s->current + 1 < s->hit_count) search_set_current(s, s->current + 1);
            else if (done) search_set_current(s, 0);
            return;
        }
        for (int i = 0; i < s->hit_count; i++) {
            if (s->hits[i].y > s->pending_y + 0.5f) { search_set_current(s, i); return; }
        }
        if (done) {
            if (s->hit_count > 0) search_set_current(s, 0);
            else s->pending = 0;
        }
        return;

    case -1: // previous
        if (have_current) {
            if (s->current > 0) search_set_current(s, s->current - 1);
            else if (done) search_set_current(s, s->hit_count - 1); // wrap needs the full list
            return;
        }
        // The last hit above pending_y is only known once the scan is past it.
        bool past = done || r->page_top[s->scanned] > s->pending_y;
        if (!past) return;
        for (int i = s->hit_count - 1; i >= 0; i--) {
            if (s->hits[i].y < s->pending_y - 0.5f) { search_set_current(s, i); return; }
        }
        if (done) {
            if (s->hit_count > 0) search_set_current(s, s->hit_count - 1);
            else s->pending = 0;
        }
        return;
    }
}

// Scan pages for a few milliseconds.
static void search_step(Reader *r) {
    if (!search_scanning(r)) return;
    Search *s = &r->search;
    Uint64 start = SDL_GetTicks64();
    while (s->scanned < r->page_count && SDL_GetTicks64() - start < SEARCH_STEP_MS) {
        int page = s->scanned;
        fz_stext_page *stext = reader_get_stext(r, page);
        if (stext) {
            SearchCollect c = { r, page };
            fz_try(r->ctx) {
                fz_search_stext_page_cb(r->ctx, stext, s->query, search_collect_hit, &c);
            }
            fz_catch(r->ctx) {
                fprintf(stderr, "error: search failed on page %d: %s\n", page + 1, fz_caught_message(r->ctx));
                fz_ignore_error(r->ctx); // reported above; tells mupdf it's handled
            }
        }
        s->scanned++;
        search_resolve(r);
    }
    search_resolve(r);
}

// F3 / Enter: dir = +1 next, -1 previous, relative to the current hit or,
// if there isn't one, to the top of the view.
static void search_move(Reader *r, int dir) {
    if (!search_active(r)) return;
    Search *s = &r->search;
    s->visible = true;
    s->pending = dir;
    s->pending_y = r->scroll_y;
    search_resolve(r);
}

// Scroll so the current hit sits a third of the way down the view, and
// horizontally into view if zoomed in.
static void search_scroll_to_current(Reader *r, int view_w, int view_h) {
    Search *s = &r->search;
    if (s->current < 0 || s->current >= s->hit_count) return;
    const SearchHit *h = &s->hits[s->current];
    r->scroll_y = h->y - (float)view_h / r->scale / 3.0f;

    fz_rect b = r->page_bounds[h->page];
    fz_rect hit = fz_rect_from_quad(s->quads[h->first_quad]);
    float hit_x0 = page_left(r, h->page) + (hit.x0 - b.x0);
    float hit_x1 = page_left(r, h->page) + (hit.x1 - b.x0);
    float half = (float)view_w / r->scale / 2.0f;
    if (hit_x0 < r->center_x - half || hit_x1 > r->center_x + half) {
        r->center_x = (hit_x0 + hit_x1) / 2.0f;
    }
}

static void search_draw_page(Reader *r, SDL_Renderer *renderer, int i, float page_x, float page_y) {
    Search *s = &r->search;
    if (!s->visible || s->hit_count == 0) return;

    // Hits are in page order: binary search for the first one on page i.
    int lo = 0, hi = s->hit_count;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (s->hits[mid].page < i) lo = mid + 1;
        else hi = mid;
    }

    fz_rect bounds = r->page_bounds[i];
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    for (int h = lo; h < s->hit_count && s->hits[h].page == i; h++) {
        if (h == s->current) SDL_SetRenderDrawColor(renderer, 255, 140, 0, 130);
        else                 SDL_SetRenderDrawColor(renderer, 255, 220, 0, 100);
        for (int q = 0; q < s->hits[h].quad_count; q++) {
            fz_rect qr = fz_rect_from_quad(s->quads[s->hits[h].first_quad + q]);
            SDL_FRect rect = {
                .x = page_x + (qr.x0 - bounds.x0) * r->scale,
                .y = page_y + (qr.y0 - bounds.y0) * r->scale,
                .w = (qr.x1 - qr.x0) * r->scale,
                .h = (qr.y1 - qr.y0) * r->scale,
            };
            SDL_RenderFillRectF(renderer, &rect);
        }
    }
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
}
