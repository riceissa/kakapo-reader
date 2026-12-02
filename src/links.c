// Links in documents. #included from main.c.
//
// Hovering a link shows a hand cursor and, in the bottom-left corner of the
// document view, where it goes ("Page 112" or the URL). A click (without
// dragging, so text selection can still start on a link) follows it:
// internal links jump within the document; http(s) and mailto links open
// with xdg-open. Other schemes (file:, javascript:, ...) are ignored so a
// document can't make us launch arbitrary things.
// Ctrl+click on an internal link splits the pane (Ctrl+Shift+click: below)
// and follows it in the new pane (sidebar closed), leaving this one where
// it was. While Ctrl is held, the status label says which split it opens.
//
// Jumps are recorded per pane, so Alt+Left / Alt+Right, the mouse's
// back/forward buttons and the toolbar's arrows go back and forth like a
// browser. Recorded: links, table of contents, page box, Home/End,
// scrollbar moves of more than half a screen, marks (M or the toolbar's
// anchor: just records where we are), search (only the spot a search
// started from, not every match stepped through), and opening another
// document in the pane (Shift+Enter in Ctrl+O's or Ctrl+P's dialog). Plain scrolling isn't recorded.
//
// Like vim's jumplist, one history covers all the documents the pane has
// shown: going back past where a document was opened reopens the one
// before it, at the spot it was left. Documents aren't kept open while
// they're only in the history. One that can no longer be opened (moved,
// deleted) is dropped from it. The history isn't saved in the session.

#include <spawn.h>
#include <sys/wait.h>

constexpr float LINK_TARGET_GAP_PT = 12.0f; // land a little above a link target

// Links of page i, loaded the first time they're needed. nullptr if none.
static fz_link *reader_get_links(Reader *r, int i) {
    if (r->links_loaded[i]) return r->links[i];
    r->links_loaded[i] = true;
    fz_context *ctx = r->ctx;
    fz_page *page = nullptr;
    fz_var(page);
    fz_try(ctx) {
        page = fz_load_page(ctx, r->doc, i);
        r->links[i] = fz_load_links(ctx, page);
    }
    fz_always(ctx) {
        fz_drop_page(ctx, page);
    }
    fz_catch(ctx) {
        fprintf(stderr, "warning: could not load links on page %d: %s\n", i + 1, fz_caught_message(ctx));
        fz_ignore_error(ctx); // reported above; tells mupdf it's handled
    }
    return r->links[i];
}

// The link under a position, or nullptr.
static fz_link *reader_link_at(Reader *r, TextPos pos) {
    for (fz_link *l = reader_get_links(r, pos.page); l; l = l->next) {
        if (fz_is_point_inside_rect(pos.p, l->rect)) return l;
    }
    return nullptr;
}

// Where an internal link goes, as strip y, or -1 if it can't be resolved.
static float reader_link_target(Reader *r, const fz_link *l, int *page_out) {
    float x = 0.0f, y = 0.0f;
    int page = -1;
    fz_var(page);
    fz_try(r->ctx) {
        fz_location loc = fz_resolve_link(r->ctx, r->doc, l->uri, &x, &y);
        page = fz_page_number_from_location(r->ctx, r->doc, loc);
    }
    fz_catch(r->ctx) {
        fz_ignore_error(r->ctx);
        page = -1;
    }
    if (page < 0 || page >= r->page_count) return -1.0f;
    if (page_out) *page_out = page;
    if (!isfinite(y)) y = 0.0f;
    float offset = y - r->page_bounds[page].y0;
    offset = offset > LINK_TARGET_GAP_PT ? offset - LINK_TARGET_GAP_PT : 0.0f;
    return r->page_top[page] + offset;
}

static bool link_is_openable(const char *uri) {
    return strncasecmp(uri, "http://", 7) == 0 || strncasecmp(uri, "https://", 8) == 0 ||
           strncasecmp(uri, "mailto:", 7) == 0;
}

// Open a URL with the desktop's handler. Double fork, so the child is
// reaped right away and xdg-open is never our zombie.
static void open_external(const char *uri) {
    pid_t pid = fork();
    if (pid < 0) return;
    if (pid == 0) {
        pid_t pid2 = fork();
        if (pid2 == 0) {
            setsid();
            execlp("xdg-open", "xdg-open", uri, (char *)nullptr);
            _exit(127);
        }
        _exit(0);
    }
    waitpid(pid, nullptr, 0);
}

// --- History ----------------------------------------------------------------

static void history_push(ViewPos *stack, int *count, ViewPos v) {
    if (*count == HISTORY_MAX) {
        memmove(&stack[0], &stack[1], (HISTORY_MAX - 1) * sizeof(stack[0])); // forget the oldest
        (*count)--;
    }
    stack[(*count)++] = v;
}

static ViewPos reader_view_pos(const Reader *r) {
    return (ViewPos){ intern_path(r->path), r->scroll_y, r->center_x };
}

static bool view_pos_equal(ViewPos a, ViewPos b) {
    return a.path == b.path && SDL_fabsf(a.scroll_y - b.scroll_y) < 0.5f && SDL_fabsf(a.center_x - b.center_x) < 0.5f;
}

// Record v (normally where we are now, before moving) for Back. A new
// branch of history starts, so Forward is cleared.
static void reader_remember(Reader *r, ViewPos v) {
    if (r->back_count == 0 || !view_pos_equal(r->back[r->back_count - 1], v)) {
        history_push(r->back, &r->back_count, v);
    }
    r->forward_count = 0;
}

// Jump to strip y, remembering where we were for Back (unless it's where
// we already are).
static void reader_jump(Reader *r, float y) {
    if (SDL_fabsf(y - r->scroll_y) >= 0.5f) reader_remember(r, reader_view_pos(r));
    r->scroll_y = y;
}

// Mark where we are (M, the toolbar's anchor): record it like a jump, so
// Back comes here after reading on.
static void reader_mark(Reader *r) {
    reader_remember(r, reader_view_pos(r));
}

// Where Back (dir < 0) or Forward would go, or nullptr if nowhere. Entries
// that are where we already are (e.g. Home pressed at the top) don't count.
static const ViewPos *reader_history_peek(const Reader *r, int dir) {
    const ViewPos *from = dir < 0 ? r->back : r->forward;
    int count = dir < 0 ? r->back_count : r->forward_count;
    ViewPos here = reader_view_pos(r);
    for (int i = count - 1; i >= 0; i--) {
        if (!view_pos_equal(from[i], here)) return &from[i];
    }
    return nullptr;
}

// Go back (dir < 0) or forward. An entry in another document opens that
// document here; if it can't be opened, the entry is dropped and the next
// one tried.
static void reader_history_go(Reader *r, int dir) {
    ViewPos *from = dir < 0 ? r->back : r->forward;
    int *from_count = dir < 0 ? &r->back_count : &r->forward_count;
    ViewPos *to = dir < 0 ? r->forward : r->back;
    int *to_count = dir < 0 ? &r->forward_count : &r->back_count;
    ViewPos here = reader_view_pos(r);
    while (*from_count > 0) {
        ViewPos v = from[--(*from_count)];
        if (view_pos_equal(v, here)) continue;
        if (v.path != here.path) {
            // (The history is carried over to the new document, so from
            // and to still point at it.)
            char err[600];
            if (!reader_switch_document(r, v.path, err, sizeof(err))) {
                fprintf(stderr, "warning: dropped '%s' from back/forward: %s\n", v.path, err);
                continue;
            }
        }
        history_push(to, to_count, here);
        r->scroll_y = v.scroll_y;
        r->center_x = v.center_x;
        return;
    }
}

// Follow a link: jump, or open it outside.
static void reader_follow_link(Reader *r, const fz_link *l) {
    if (fz_is_external_link(r->ctx, l->uri)) {
        if (link_is_openable(l->uri)) open_external(l->uri);
        else fprintf(stderr, "note: not opening link '%s' (only http, https and mailto)\n", l->uri);
        return;
    }
    float y = reader_link_target(r, l, nullptr);
    if (y >= 0.0f) reader_jump(r, y);
}

// What the status label says for a link. `note` follows an internal link's
// page: what a click does now, if not the usual (e.g. with Ctrl held).
static void link_description(Reader *r, const fz_link *l, const char *note, char *out, size_t size) {
    if (fz_is_external_link(r->ctx, l->uri)) {
        snprintf(out, size, "%s%s", l->uri, link_is_openable(l->uri) ? "" : "  (won't open)");
        return;
    }
    int page = -1;
    if (reader_link_target(r, l, &page) >= 0.0f) snprintf(out, size, "Page %d%s", page + 1, note);
    else snprintf(out, size, "Broken link");
}

// --- Status label ------------------------------------------------------------

typedef struct {
    SDL_Texture *texture;
    int  tex_w, tex_h;
    char drawn[1200]; // key: size, scale, theme and the text
} StatusLabel;

// How wide status_label_draw makes the box for `text`, at most max_w.
static int status_label_width(const char *text, int max_w, float pr) {
    float size = 12.0f * pr, pad = SDL_roundf(6.0f * pr);
    char label[1024];
    ui_ellipsize(label, sizeof(label), text, (float)max_w - 2.0f * pad, size);
    return (int)SDL_ceilf(ui_text_width(label, -1, size) + 2.0f * pad); // up, so the text fits in it again
}

// Draw `text` in a small box at the bottom-left of the given area.
static void status_label_draw(StatusLabel *s, SDL_Renderer *renderer, const char *text, int x, int bottom, int max_w, float pr) {
    float size = 12.0f * pr, pad = SDL_roundf(6.0f * pr);
    int line = SDL_max(1, (int)pr);
    char label[1024];
    ui_ellipsize(label, sizeof(label), text, (float)max_w - 2.0f * pad, size);
    int w = (int)(ui_text_width(label, -1, size) + 2.0f * pad);
    int h = (int)SDL_roundf(22.0f * pr);
    if (w < 1 || h < 1) return;

    char key[sizeof(s->drawn)];
    snprintf(key, sizeof(key), "%d %.3f %d %s", w, pr, theme.dark, label);
    if (strcmp(key, s->drawn) != 0 || !s->texture) {
        fz_context *ctx = ui.ctx;
        fz_pixmap *pix = nullptr;
        fz_device *dev = nullptr;
        fz_var(pix);
        fz_var(dev);
        fz_try(ctx) {
            pix = fz_new_pixmap(ctx, fz_device_rgb(ctx), w, h, nullptr, 0);
            pixmap_fill_rect(pix, 0, 0, w, h, theme.border);
            pixmap_fill_rect(pix, line, line, w - 2 * line, h - 2 * line, theme.panel);
            dev = fz_new_draw_device(ctx, fz_identity, pix);
            ui_draw_text(dev, label, -1, pad, (float)h * 0.5f + size * 0.35f, size, theme.text);
            fz_close_device(ctx, dev);
            ui_upload(renderer, pix, &s->texture, &s->tex_w, &s->tex_h);
            memcpy(s->drawn, key, sizeof(key));
        }
        fz_always(ctx) {
            fz_drop_device(ctx, dev);
            fz_drop_pixmap(ctx, pix);
        }
        fz_catch(ctx) {
            fz_ignore_error(ctx);
        }
    }
    if (!s->texture) return;
    SDL_Rect dst = { x, bottom - s->tex_h, s->tex_w, s->tex_h };
    draw_texture(renderer, s->texture, dst);
}
