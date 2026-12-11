// Table of contents sidebar. #included from main.c.
//
// Whether it's open is per document (Reader.sidebar_open), shown on the
// left of its pane; its width is one setting for all of them
// (SessionWindow.sidebar_w, logical pixels), changed by dragging its right
// edge.
//
// The document's outline is flattened into an array in document order
// (each entry knows its depth, parent and where its subtree ends), which
// makes the tree easy to walk, show and hit-test. Click a title to jump
// there, the triangle to expand/collapse; the wheel scrolls the list. The
// entry for the current reading position is highlighted (or, if it's in a
// collapsed section, the nearest visible parent). When the rows don't all
// fit, a scrollbar like the document's (see scrollbar.c) runs down the
// right edge, just inside the divider, and the titles make room for it.

#include <math.h>

constexpr float SIDEBAR_W_PX     = 260.0f; // default width, logical pixels
constexpr float SIDEBAR_MIN_W_PX = 120.0f;
constexpr float SIDEBAR_MIN_VIEW_PX = 200.0f; // always leave this much for the document
constexpr float SIDEBAR_EDGE_GRAB_PX = 4.0f;  // how close to the edge counts as grabbing it
constexpr float SIDEBAR_ROW_PX   = 24.0f;
constexpr int   SIDEBAR_MAX_ROWS = 1024;   // in view at once (more than any screen has)
constexpr float SIDEBAR_INDENT   = 14.0f;
constexpr float SIDEBAR_FONT_PX  = 13.0f;
constexpr float SIDEBAR_HEADING_GAP_PT = 12.0f; // land a little above a heading

typedef struct {
    SDL_Texture *texture;
    int  tex_w, tex_h;
    char drawn[256];
} Sidebar;

// Limit a width (logical pixels) to what fits next to the document in a
// window `window_w` logical pixels wide.
static float sidebar_clamp_width(float w, int window_w) {
    float max_w = SDL_max(SIDEBAR_MIN_W_PX, (float)window_w - SIDEBAR_MIN_VIEW_PX);
    return SDL_clamp(w, SIDEBAR_MIN_W_PX, max_w);
}

// The sidebar's width in output pixels, for a saved width in logical pixels.
static int sidebar_width(float width, int out_w, float pr) {
    return (int)SDL_roundf(sidebar_clamp_width(width, (int)((float)out_w / pr)) * pr);
}

// How many entries the outline tree `o` has, subtrees included.
static int outline_size(fz_outline *o) {
    int n = 0;
    for (; o; o = o->next) n += 1 + outline_size(o->down);
    return n;
}

// Append `o` and its subtrees to r->outline, which has room for them.
static void outline_append(Reader *r, fz_outline *o, int depth, int parent) {
    fz_context *ctx = r->ctx;
    for (; o; o = o->next) {
        int i = r->outline_count++;

        // PDFs give the page directly; EPUBs give a link to resolve.
        float x = 0.0f, y = o->y;
        int page = fz_page_number_from_location(ctx, r->doc, o->page);
        if (page < 0 && o->uri && !fz_is_external_link(ctx, o->uri)) {
            fz_location loc = fz_resolve_link(ctx, r->doc, o->uri, &x, &y);
            page = fz_page_number_from_location(ctx, r->doc, loc);
        }
        if (page >= r->page_count) page = -1;
        float strip_y = 0.0f;
        if (page >= 0) {
            if (!isfinite(y)) y = 0.0f;
            float offset = y - r->page_bounds[page].y0;
            offset = offset > SIDEBAR_HEADING_GAP_PT ? offset - SIDEBAR_HEADING_GAP_PT : 0.0f;
            strip_y = r->page_top[page] + offset;
        }

        r->outline[i] = (OutlineItem){
            .title  = arena_strdup(&r->arena, o->title ? o->title : ""),
            .depth  = depth,
            .parent = parent,
            .page   = page,
            .y      = strip_y,
            .open   = o->is_open,
        };
        outline_append(r, o->down, depth + 1, i);
        r->outline[i].end = r->outline_count;
    }
}

static void outline_update_visible(Reader *r) {
    r->outline_visible_count = 0;
    for (int i = 0; i < r->outline_count; ) {
        r->outline_visible[r->outline_visible_count++] = i;
        i = r->outline[i].open ? i + 1 : r->outline[i].end; // skip a collapsed subtree
    }
}

static void outline_load(Reader *r) {
    if (r->outline_loaded || !r->doc) return;
    r->outline_loaded = true;
    fz_context *ctx = r->ctx;
    fz_outline *root = nullptr;
    fz_var(root);
    fz_try(ctx) {
        root = fz_load_outline(ctx, r->doc);
        r->outline = arena_push(&r->arena, outline_size(root) * sizeof(*r->outline));
        outline_append(r, root, 0, -1);
    }
    fz_always(ctx) {
        fz_drop_outline(ctx, root);
    }
    fz_catch(ctx) {
        fprintf(stderr, "warning: could not load table of contents: %s\n", fz_caught_message(ctx));
        fz_ignore_error(ctx); // reported above; tells mupdf it's handled
        r->outline_count = 0; // entries counted before the throw may be half filled in (no .end)
    }
    r->outline_visible = arena_push(&r->arena, r->outline_count * sizeof(*r->outline_visible));
    outline_update_visible(r);
}

static bool outline_is_shown(const Reader *r, int i) {
    for (int p = r->outline[i].parent; p >= 0; p = r->outline[p].parent) {
        if (!r->outline[p].open) return false;
    }
    return true;
}

// The entry to highlight for the current reading position, or -1.
static int outline_current(const Reader *r) {
    int best = -1;
    float pos = r->scroll_y + 1.0f;
    for (int i = 0; i < r->outline_count; i++) {
        const OutlineItem *it = &r->outline[i];
        if (it->page >= 0 && it->y <= pos && (best < 0 || it->y >= r->outline[best].y)) best = i;
    }
    while (best >= 0 && !outline_is_shown(r, best)) best = r->outline[best].parent;
    return best;
}

static int sidebar_rows_fit(float h, float pr) {
    return (int)(h / SDL_roundf(SIDEBAR_ROW_PX * pr));
}

// How many rows can be in view, with one cut off at each end.
static int sidebar_rows_shown(float h, float pr) {
    return SDL_min(sidebar_rows_fit(h, pr) + 2, SIDEBAR_MAX_ROWS);
}

// The outline and a folder's tree (folder.c) are both lists of rows that
// scroll by rows: `count` of them, the first in view being `scroll`.
static float list_clamp_scroll(float scroll, int count, float h, float pr) {
    return SDL_clamp(scroll, 0.0f, (float)SDL_max(0, count - sidebar_rows_fit(h, pr)));
}

// The scrollbar of a list at (x, y), w x h output pixels, and its strip in
// *strip. Not scrollable when every row fits.
static ScrollbarGeometry list_scrollbar(float scroll, int count, int x, int y, int w, int h, float pr, SDL_FRect *strip) {
    int line = SDL_max(1, (int)pr), sb_w = scrollbar_width(pr);
    *strip = (SDL_FRect){ (float)(x + w - line - sb_w), (float)y, (float)sb_w, (float)h };
    return scrollbar_axis(scroll, (float)sidebar_rows_fit((float)h, pr), (float)count, (float)y, (float)h, pr);
}

static void sidebar_clamp_scroll(Reader *r, float h, float pr) {
    r->outline_scroll = list_clamp_scroll(r->outline_scroll, r->outline_visible_count, h, pr);
}

static ScrollbarGeometry sidebar_scrollbar(const Reader *r, int x, int y, int w, int h, float pr, SDL_FRect *strip) {
    return list_scrollbar(r->outline_scroll, r->outline_visible_count, x, y, w, h, pr, strip);
}

static void sidebar_scroll(Reader *r, float rows, float h, float pr) {
    r->outline_scroll += rows;
    sidebar_clamp_scroll(r, h, pr);
}

// Click at (x, y) relative to the sidebar's top-left. Returns true if the
// view jumped somewhere.
static bool sidebar_click(Reader *r, float x, float y, float h, float pr) {
    float row_h = SDL_roundf(SIDEBAR_ROW_PX * pr);
    int row = (int)SDL_floorf(y / row_h + r->outline_scroll);
    if (y < 0.0f || row < 0 || row >= r->outline_visible_count) return false;
    int i = r->outline_visible[row];
    OutlineItem *it = &r->outline[i];

    // The triangle sits just left of the title.
    float pad = SDL_roundf(6.0f * pr), indent = SDL_roundf(SIDEBAR_INDENT * pr);
    float tri_x0 = pad + it->depth * indent, tri_x1 = tri_x0 + indent;
    bool has_children = it->end > i + 1;
    if (has_children && x >= tri_x0 - pad && x < tri_x1) {
        it->open = !it->open;
        outline_update_visible(r);
        sidebar_clamp_scroll(r, h, pr);
        return false;
    }
    if (it->page < 0) return false;
    reader_jump(r, it->y);
    return true;
}

// Triangle for an expandable row: pointing right (closed) or down (open),
// drawn one scanline at a time, each shorter toward the tip.
static void pixmap_fill_triangle(fz_pixmap *pix, float cx, float cy, float size, bool down, uint32_t rgb) {
    int half = (int)(size / 2.0f);
    for (int k = 0; k <= half; k++) {
        int span = half - k; // half-length of this scanline
        if (down) pixmap_fill_rect(pix, (int)cx - span, (int)(cy - half / 2.0f) + k, 2 * span + 1, 1, rgb);
        else      pixmap_fill_rect(pix, (int)(cx - half / 2.0f) + k, (int)cy - span, 1, 2 * span + 1, rgb);
    }
}

// A row as it's drawn.
typedef struct {
    const char *title;
    int  depth;
    bool expandable, open; // has a triangle, and which way it points
    bool current; // highlighted
    bool dim;
} SidebarRow;

// The rows in view, from y0 down, without the scrollbar (drawn over them
// by sidebar_draw_rows), which takes the last `bar_w` pixels before the
// divider. `note` is shown instead if there are no rows (or nullptr).
static void sidebar_render(Sidebar *sb, SDL_Renderer *renderer, const SidebarRow *rows, int count, float y0,
                           const char *note, int w, int h, float pr, int bar_w, bool dragging) {
    fz_context *ctx = ui.ctx;
    float size   = SIDEBAR_FONT_PX * pr;
    float row_h  = SDL_roundf(SIDEBAR_ROW_PX * pr);
    float pad    = SDL_roundf(6.0f * pr);
    float indent = SDL_roundf(SIDEBAR_INDENT * pr);
    int   line   = SDL_max(1, (int)pr);

    fz_pixmap *pix = nullptr;
    fz_device *dev = nullptr;
    fz_var(pix);
    fz_var(dev);
    fz_try(ctx) {
        pix = fz_new_pixmap(ctx, fz_device_rgb(ctx), w, h, nullptr, 0);
        pixmap_fill_rect(pix, 0, 0, w, h, theme.sidebar);
        // Divider; highlighted while being dragged.
        pixmap_fill_rect(pix, w - (dragging ? 2 * line : line), 0, dragging ? 2 * line : line, h,
                         dragging ? theme.accent : theme.border);

        for (int k = 0; k < count; k++) {
            const SidebarRow *row = &rows[k];
            float y = y0 + k * row_h;
            if (row->current) pixmap_fill_rect(pix, 0, (int)y, w - line, (int)row_h, theme.selected);
            if (row->expandable) {
                float tri = SDL_roundf(7.0f * pr);
                pixmap_fill_triangle(pix, pad + row->depth * indent + indent / 2.0f, y + row_h / 2.0f, tri, row->open, theme.dim);
            }
        }

        dev = fz_new_draw_device(ctx, fz_identity, pix);
        if (count == 0 && note) {
            ui_draw_text(dev, note, -1, pad * 2.0f, row_h * 0.5f + size * 0.35f + pad, size, theme.dim);
        }
        for (int k = 0; k < count; k++) {
            const SidebarRow *row = &rows[k];
            float x = pad + (row->depth + 1) * indent + SDL_roundf(2.0f * pr);
            char label[512];
            ui_ellipsize(label, sizeof(label), row->title, (float)(w - bar_w) - x - pad, size);
            ui_draw_text(dev, label, -1, x, y0 + k * row_h + row_h * 0.5f + size * 0.35f, size,
                         row->dim ? theme.dim : theme.text);
        }
        fz_close_device(ctx, dev);
        ui_upload(renderer, pix, &sb->texture, &sb->tex_w, &sb->tex_h);
    }
    fz_always(ctx) {
        fz_drop_device(ctx, dev);
        fz_drop_pixmap(ctx, pix);
    }
    fz_catch(ctx) {
        fprintf(stderr, "error: could not draw sidebar: %s\n", fz_caught_message(ctx));
        fz_ignore_error(ctx); // reported above; tells mupdf it's handled
    }
}

// Draw a list at (x, y), w x h output pixels: rows[0 .. count-1] are those
// in view, starting with row number floor(scroll) of `total`. `dragging`
// is its edge being dragged; bar_hover and bar_dragging are its
// scrollbar's thumb under the mouse or being dragged.
static void sidebar_draw_rows(Sidebar *sb, SDL_Renderer *renderer, const SidebarRow *rows, int count,
                              float scroll, int total, const char *note, int x, int y, int w, int h, float pr,
                              bool dragging, bool bar_hover, bool bar_dragging) {
    if (w < 1 || h < 1) return;
    SDL_FRect strip;
    ScrollbarGeometry bar = list_scrollbar(scroll, total, x, y, w, h, pr, &strip);
    int bar_w = bar.scrollable ? (int)strip.w : 0;
    float part = scroll - SDL_floorf(scroll); // of the first row, above the top

    // Redraw only when something shown changed.
    unsigned sig = 2166136261u;
    for (int k = 0; k < count; k++) {
        const SidebarRow *row = &rows[k];
        for (const char *c = row->title; *c; c++) sig = (sig ^ (unsigned char)*c) * 16777619u;
        unsigned rest = (unsigned)row->depth << 4 | row->expandable << 3 | row->open << 2 | row->current << 1 | row->dim;
        sig = (sig ^ (rest + 256u)) * 16777619u;
    }
    char key[sizeof(sb->drawn)];
    snprintf(key, sizeof(key), "%d %d %.3f %.3f %d %d %u %d %s", w, h, pr, part, bar_w, count, sig, dragging, note ? note : "");
    if (strcmp(key, sb->drawn) != 0 || !sb->texture) {
        sidebar_render(sb, renderer, rows, count, -part * SDL_roundf(SIDEBAR_ROW_PX * pr), note, w, h, pr, bar_w, dragging);
        memcpy(sb->drawn, key, sizeof(key));
    }
    if (!sb->texture) return;
    SDL_Rect dst = { x, y, w, h };
    draw_texture(renderer, sb->texture, dst);
    if (bar.scrollable) scrollbar_draw(renderer, bar, false, strip.x, strip.w, pr, bar_hover, bar_dragging);
}

// Draw the table of contents of reader r (see sidebar_draw_rows).
static void sidebar_draw(Sidebar *sb, SDL_Renderer *renderer, Reader *r, int x, int y, int w, int h, float pr,
                         bool dragging, bool bar_hover, bool bar_dragging) {
    outline_load(r);
    sidebar_clamp_scroll(r, (float)h, pr);
    int current = outline_current(r);
    static SidebarRow rows[SIDEBAR_MAX_ROWS];
    int first = (int)SDL_floorf(r->outline_scroll), count = 0;
    for (int k = first; k < r->outline_visible_count && count < sidebar_rows_shown((float)h, pr); k++) {
        int i = r->outline_visible[k];
        const OutlineItem *it = &r->outline[i];
        rows[count++] = (SidebarRow){ .title = it->title, .depth = it->depth, .expandable = it->end > i + 1,
                                      .open = it->open, .current = i == current, .dim = it->page < 0 };
    }
    const char *note = r->doc && r->outline_count == 0 ? "No table of contents" : nullptr; // (blank tab: nothing to show)
    sidebar_draw_rows(sb, renderer, rows, count, r->outline_scroll, r->outline_visible_count, note, x, y, w, h, pr,
                      dragging, bar_hover, bar_dragging);
}
