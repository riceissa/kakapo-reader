// Document reader: mupdf for decoding/rendering, SDL2 for the window.
//
// Pages are laid out top to bottom in one continuous strip, scaled so the
// widest page fills the window width.
//
// Keys:
//   Up/Down, mouse wheel      scroll a little
//   Left/Right                previous/next page (snaps to the top of it)
//   PageUp/PageDown, Space    scroll by a screenful
//   Home/End                  start/end of document
//   Esc, q                    quit

#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>

#include <SDL2/SDL.h>
#include <mupdf/fitz.h>

// C23 conventions (see https://abner.page/post/c23-conventions-1/):
//   - bool/true/false/nullptr are keywords; no <stdbool.h>, no NULL.
//   - constexpr instead of #define for constants.
//   - `= {}` for zero-init (clears unions fully, unlike `{0}`).
//   - [[nodiscard]] on anything whose result must be checked.
//   - enums get an explicit underlying type: `enum foo : int { ... }`.

constexpr char DEFAULT_DOC_PATH[] = "digital-minimalism.pdf";

// Layout size used for reflowable formats (EPUB etc). PDFs ignore this.
constexpr float REFLOW_PAGE_W = 450.0f;
constexpr float REFLOW_PAGE_H = 600.0f;
constexpr float REFLOW_EM     = 11.0f;

constexpr float PAGE_GAP_PT    = 8.0f;  // space between pages, in document points
constexpr int   SCROLL_STEP_PX = 60;    // one Up/Down press, in screen pixels
constexpr int   PAGE_CACHE_SLOTS = 8;   // rendered pages kept as textures

// A rendered page, uploaded to the GPU.
typedef struct {
    int page;           // -1 = empty slot
    SDL_Texture *texture;
    int w, h;
    uint64_t last_used; // for LRU eviction
} PageTexture;

typedef struct {
    fz_context  *ctx;
    fz_document *doc;
    int page_count;

    // Layout, in document points (1/72 inch), computed once on open.
    fz_rect *page_bounds; // [page_count]
    float   *page_top;    // [page_count] y of each page's top edge in the strip
    float    doc_w;       // widest page
    float    doc_h;       // total strip height

    // View.
    float scale;    // screen pixels per point
    float scroll_y; // strip y at the top of the window, in points

    PageTexture cache[PAGE_CACHE_SLOTS];
    uint64_t frame;
} Reader;

[[nodiscard]] static bool reader_open(Reader *r, const char *path) {
    r->ctx = fz_new_context(nullptr, nullptr, FZ_STORE_DEFAULT);
    if (!r->ctx) {
        fprintf(stderr, "error: could not create mupdf context\n");
        return false;
    }
    fz_context *ctx = r->ctx;

    bool ok = true;
    fz_try(ctx) {
        fz_register_document_handlers(ctx);
        r->doc = fz_open_document(ctx, path);
        if (fz_is_document_reflowable(ctx, r->doc)) {
            fz_layout_document(ctx, r->doc, REFLOW_PAGE_W, REFLOW_PAGE_H, REFLOW_EM);
        }
        r->page_count = fz_count_pages(ctx, r->doc);
    }
    fz_catch(ctx) {
        fprintf(stderr, "error: could not open '%s': %s\n", path, fz_caught_message(ctx));
        ok = false;
    }
    if (!ok) return false;
    if (r->page_count <= 0) {
        fprintf(stderr, "error: '%s' has no pages\n", path);
        return false;
    }

    r->page_bounds = calloc(r->page_count, sizeof(*r->page_bounds));
    r->page_top    = calloc(r->page_count, sizeof(*r->page_top));

    // Measure every page so we know where each one sits in the strip.
    // A page that fails to load gets the size of a US Letter page.
    float y = 0.0f;
    for (int i = 0; i < r->page_count; i++) {
        fz_rect b = { 0, 0, 612, 792 };
        fz_page *page = nullptr;
        fz_var(page);
        fz_try(ctx) {
            page = fz_load_page(ctx, r->doc, i);
            b = fz_bound_page(ctx, page);
        }
        fz_always(ctx) {
            fz_drop_page(ctx, page);
        }
        fz_catch(ctx) {
            fprintf(stderr, "warning: could not measure page %d: %s\n", i + 1, fz_caught_message(ctx));
        }

        r->page_bounds[i] = b;
        r->page_top[i] = y;
        float w = b.x1 - b.x0;
        if (w > r->doc_w) r->doc_w = w;
        y += (b.y1 - b.y0) + PAGE_GAP_PT;
    }
    r->doc_h = y - PAGE_GAP_PT;

    for (int i = 0; i < PAGE_CACHE_SLOTS; i++) r->cache[i].page = -1;
    return true;
}

static float page_height(const Reader *r, int i) {
    return r->page_bounds[i].y1 - r->page_bounds[i].y0;
}

// The page under the top edge of the window.
static int reader_current_page(const Reader *r) {
    int current = 0;
    // A small tolerance so that snapping to a page top counts as being on that page.
    while (current + 1 < r->page_count && r->page_top[current + 1] <= r->scroll_y + 0.5f) current++;
    return current;
}

static void reader_clamp_scroll(Reader *r, int out_h) {
    float max_scroll = r->doc_h - (float)out_h / r->scale;
    if (max_scroll < 0.0f) max_scroll = 0.0f;
    if (r->scroll_y > max_scroll) r->scroll_y = max_scroll;
    if (r->scroll_y < 0.0f) r->scroll_y = 0.0f;
}

// Snap to the top of page `index`. Going past the last page means "the end",
// so pressing Right on the last page never scrolls back up to its top.
static void reader_goto_page(Reader *r, int index) {
    if (index < 0) index = 0;
    if (index > r->page_count - 1) {
        r->scroll_y = r->doc_h; // clamped to the real maximum before drawing
        return;
    }
    r->scroll_y = r->page_top[index];
}

static void reader_invalidate_cache(Reader *r) {
    for (int i = 0; i < PAGE_CACHE_SLOTS; i++) {
        if (r->cache[i].texture) SDL_DestroyTexture(r->cache[i].texture);
        r->cache[i] = (PageTexture){ .page = -1 };
    }
}

// Returns the texture for page `index` at the current scale, rendering it
// into the least recently used cache slot if needed. nullptr on failure.
static PageTexture *reader_get_page_texture(Reader *r, SDL_Renderer *renderer, int index) {
    PageTexture *slot = &r->cache[0];
    for (int i = 0; i < PAGE_CACHE_SLOTS; i++) {
        PageTexture *t = &r->cache[i];
        if (t->page == index) {
            t->last_used = r->frame;
            return t;
        }
        if (t->last_used < slot->last_used) slot = t;
    }

    if (slot->texture) SDL_DestroyTexture(slot->texture);
    *slot = (PageTexture){ .page = -1 };

    fz_context *ctx = r->ctx;
    fz_page   *page = nullptr;
    fz_pixmap *pix  = nullptr;
    fz_var(page);
    fz_var(pix);

    bool ok = true;
    fz_try(ctx) {
        page = fz_load_page(ctx, r->doc, index);
        fz_matrix ctm = fz_scale(r->scale, r->scale);
        pix = fz_new_pixmap_from_page(ctx, page, ctm, fz_device_rgb(ctx), 0);

        int w = fz_pixmap_width(ctx, pix);
        int h = fz_pixmap_height(ctx, pix);
        slot->texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STATIC, w, h);
        if (!slot->texture) fz_throw(ctx, FZ_ERROR_GENERIC, "SDL_CreateTexture: %s", SDL_GetError());
        SDL_UpdateTexture(slot->texture, nullptr, fz_pixmap_samples(ctx, pix), fz_pixmap_stride(ctx, pix));
        slot->w = w;
        slot->h = h;
        slot->page = index;
        slot->last_used = r->frame;
    }
    fz_always(ctx) {
        fz_drop_pixmap(ctx, pix);
        fz_drop_page(ctx, page);
    }
    fz_catch(ctx) {
        fprintf(stderr, "error: could not render page %d: %s\n", index + 1, fz_caught_message(ctx));
        ok = false;
    }
    return ok ? slot : nullptr;
}

static void reader_draw(Reader *r, SDL_Renderer *renderer, int out_w, int out_h) {
    r->frame++;

    float view_top = r->scroll_y;
    float view_bottom = r->scroll_y + (float)out_h / r->scale;

    for (int i = reader_current_page(r); i < r->page_count && r->page_top[i] < view_bottom; i++) {
        if (r->page_top[i] + page_height(r, i) < view_top) continue;

        PageTexture *t = reader_get_page_texture(r, renderer, i);
        if (!t) continue;

        SDL_Rect dst = {
            .x = (out_w - t->w) / 2,
            .y = (int)SDL_floorf((r->page_top[i] - r->scroll_y) * r->scale),
            .w = t->w,
            .h = t->h,
        };
        SDL_RenderCopy(renderer, t->texture, nullptr, &dst);
    }
}

int main(int argc, char **argv) {
    const char *path = argc > 1 ? argv[1] : DEFAULT_DOC_PATH;

    Reader reader = {};
    if (!reader_open(&reader, path)) return 1;
    printf("opened '%s' (%d pages)\n", path, reader.page_count);

    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "error: SDL_Init: %s\n", SDL_GetError());
        return 1;
    }

    SDL_Window *window = SDL_CreateWindow("reader", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                          800, 1000, SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    if (!window) {
        fprintf(stderr, "error: SDL_CreateWindow: %s\n", SDL_GetError());
        return 1;
    }

    SDL_Renderer *renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!renderer) {
        fprintf(stderr, "error: SDL_CreateRenderer: %s\n", SDL_GetError());
        return 1;
    }

    int title_page = -1;
    bool running = true;
    while (running) {
        // Output size is in real pixels (differs from window size on HiDPI).
        int out_w, out_h;
        SDL_GetRendererOutputSize(renderer, &out_w, &out_h);

        // Fit the widest page to the window width. When the width changes,
        // scroll_y stays put (it's in points) so we keep our place.
        float scale = (float)out_w / reader.doc_w;
        if (scale != reader.scale) {
            reader.scale = scale;
            reader_invalidate_cache(&reader);
        }
        reader_clamp_scroll(&reader, out_h);

        int current = reader_current_page(&reader);
        if (current != title_page) {
            title_page = current;
            char title[512];
            snprintf(title, sizeof(title), "%s  [%d / %d]", path, current + 1, reader.page_count);
            SDL_SetWindowTitle(window, title);
        }

        SDL_SetRenderDrawColor(renderer, 40, 40, 40, 255);
        SDL_RenderClear(renderer);
        reader_draw(&reader, renderer, out_w, out_h);
        SDL_RenderPresent(renderer);

        // Block until something happens; a document viewer has no reason to spin.
        // Holding a key scrolls continuously via the OS key repeat.
        SDL_Event e;
        if (!SDL_WaitEvent(&e)) break;
        do {
            float step   = (float)SCROLL_STEP_PX / reader.scale;
            float screen = 0.9f * (float)out_h / reader.scale;
            switch (e.type) {
            case SDL_QUIT: running = false; break;
            case SDL_MOUSEWHEEL:
                reader.scroll_y -= (float)e.wheel.y * step;
                break;
            case SDL_KEYDOWN:
                switch (e.key.keysym.sym) {
                case SDLK_ESCAPE: case SDLK_q: running = false; break;
                case SDLK_DOWN: reader.scroll_y += step; break;
                case SDLK_UP:   reader.scroll_y -= step; break;
                case SDLK_PAGEDOWN: case SDLK_SPACE: reader.scroll_y += screen; break;
                case SDLK_PAGEUP:                    reader.scroll_y -= screen; break;
                case SDLK_RIGHT: reader_goto_page(&reader, reader_current_page(&reader) + 1); break;
                case SDLK_LEFT:  reader_goto_page(&reader, reader_current_page(&reader) - 1); break;
                case SDLK_HOME: reader.scroll_y = 0.0f; break;
                case SDLK_END:  reader.scroll_y = reader.doc_h; break; // clamped next frame
                }
                break;
            }
        } while (SDL_PollEvent(&e));
    }

    // The OS reclaims everything on exit; only drop the doc/context so mupdf
    // can flush anything it cares about.
    fz_drop_document(reader.ctx, reader.doc);
    fz_drop_context(reader.ctx);
    SDL_Quit();
    return 0;
}
