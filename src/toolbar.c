// Toolbar under the tab bar. #included from main.c (after search.c).
//
// Far left: sidebar button (toggles the table of contents, like F12), then
// back / forward arrows (like Alt+Left / Alt+Right; see links.c), dim when
// there's nowhere to go. Then the mark button, an anchor (like M): it
// records where we are in that back/forward history, so after reading on,
// Back returns here.
//
// Left: page number box ("[ 12 ] / 207"). Click it, type a page number,
// Enter to jump there.
//
// PDFs also get a book page box before it, for the page numbers printed
// in the book, which often don't match the PDF's (front matter, a scan
// starting at the cover). If the PDF labels its pages itself, the box
// shows the current page's label ("xii"), and typing a label jumps there.
// Otherwise it starts out blank ("Book"): type the book page number of
// the current page, and from then on it shows book page numbers and
// typing one jumps to that book page. Enter on an empty box forgets
// the numbering again. (That offset is kept per file in the history.)
//
// After it: zoom out / in buttons around a zoom box ("[-] [ 100% ] [+]").
// The buttons step through ZOOM_LEVELS like Ctrl+- / Ctrl++; click the box,
// type a percentage (ZOOM_MIN to ZOOM_MAX) and press Enter to zoom to it.
//
// Right: search box. Click it or press Ctrl+F or / and type; matches are
// found as you type. Enter / Shift+Enter in the box, Ctrl+G / Ctrl+Shift+G
// and F3 / Shift+F3 anywhere, N / Shift+N outside the box, or the up /
// down buttons right of the box go to the next / previous match. Esc
// leaves the box and hides the highlights. In a list of matches from many
// documents (find.c) it's the only box, and Enter starts the search.
//
// Far right: the menu button (see menu.c).
//
// When a box gets focus its text is "selected", so typing replaces it.
// Esc or a click elsewhere leaves a box; Ctrl shortcuts other than the
// box's own editing keys leave it too and then work as usual.

constexpr float TOOLBAR_H_PX       = 34.0f;  // logical pixels
constexpr float TOOLBAR_FONT_PX    = 13.0f;  // logical pixels
constexpr float TOOLBAR_SEARCH_W_PX = 240.0f; // logical pixels

// Toolbar buttons that light up under the mouse.
enum toolbar_button : int {
    TOOLBAR_BUTTON_NONE,
    TOOLBAR_BUTTON_BACK,
    TOOLBAR_BUTTON_FORWARD,
    TOOLBAR_BUTTON_MARK,
    TOOLBAR_BUTTON_PREV, // previous match
    TOOLBAR_BUTTON_NEXT, // next match
    TOOLBAR_BUTTON_ZOOM_OUT,
    TOOLBAR_BUTTON_ZOOM_IN,
    TOOLBAR_BUTTON_MENU,
};

enum toolbar_field : int {
    TOOLBAR_FIELD_NONE,
    TOOLBAR_FIELD_BOOK,
    TOOLBAR_FIELD_PAGE,
    TOOLBAR_FIELD_ZOOM,
    TOOLBAR_FIELD_SEARCH,
};

typedef struct {
    enum toolbar_field focus;
    bool replace_on_type; // the field's text is "selected": typing replaces it
    char number_text[32]; // book page, page or zoom box being typed in; the
                          // search text lives in the active Reader's Search
    enum toolbar_button hover; // set by main from the mouse position
    bool menu_open;            // the menu button shows pressed

    SDL_Texture *texture;
    int tex_w, tex_h;
    char drawn[2048]; // summary of what the texture shows; redraw when it changes
    SDL_Rect ime_box; // the focused box and the caret's x in it, in the
    int  ime_caret;   // texture, as last drawn (for the IME: ui_ime_area)
} Toolbar;

typedef struct {
    SDL_FRect sidebar_button;
    SDL_FRect back, forward, mark;
    SDL_FRect book_box; // zero size when there's none
    SDL_FRect page_box;
    SDL_FRect zoom_out, zoom_box, zoom_in;
    SDL_FRect search_box;
    SDL_FRect search_prev, search_next; // buttons right of the search box
    SDL_FRect menu_button;
} ToolbarLayout;

static int toolbar_height(float pr) {
    return (int)SDL_roundf(TOOLBAR_H_PX * pr);
}

static void page_count_label(char *out, size_t size, int page_count) {
    snprintf(out, size, "/ %d", page_count);
}

// Where the boxes are, in window output pixels, for a toolbar whose top is
// at y (page_count: the zoom controls go after the "/ 207" label;
// book_box: whether there's a book page box, i.e. it's a PDF).
static ToolbarLayout toolbar_layout(int out_w, float y, float pr, int page_count, bool book_box) {
    float pad   = SDL_roundf(8.0f * pr);
    float inset = SDL_roundf(6.0f * pr);
    float h     = SDL_roundf(TOOLBAR_H_PX * pr) - 2.0f * inset;
    ToolbarLayout l = {};
    l.sidebar_button = (SDL_FRect){ pad, y + inset, h + SDL_roundf(4.0f * pr), h };
    float x = l.sidebar_button.x + l.sidebar_button.w + SDL_roundf(6.0f * pr);
    l.back    = (SDL_FRect){ x, y + inset, h, h };
    l.forward = (SDL_FRect){ x + h + SDL_roundf(2.0f * pr), y + inset, h, h };
    l.mark    = (SDL_FRect){ l.forward.x + h + SDL_roundf(2.0f * pr), y + inset, h, h };
    x = l.mark.x + l.mark.w + SDL_roundf(10.0f * pr);
    if (book_box) {
        l.book_box = (SDL_FRect){ x, y + inset, SDL_roundf(56.0f * pr), h };
        x += l.book_box.w + SDL_roundf(6.0f * pr);
    }
    l.page_box = (SDL_FRect){ x, y + inset, SDL_roundf(56.0f * pr), h };
    char of[32];
    page_count_label(of, sizeof(of), page_count);
    x = l.page_box.x + l.page_box.w + SDL_roundf(8.0f * pr) + ui_text_width(of, -1, TOOLBAR_FONT_PX * pr) +
        SDL_roundf(18.0f * pr);
    l.zoom_out = (SDL_FRect){ x, y + inset, h, h };
    l.zoom_box = (SDL_FRect){ x + h + SDL_roundf(4.0f * pr), y + inset, SDL_roundf(56.0f * pr), h };
    l.zoom_in  = (SDL_FRect){ l.zoom_box.x + l.zoom_box.w + SDL_roundf(4.0f * pr), y + inset, h, h };
    // Search box and its buttons on the right; the box gives way on narrow windows.
    float gap = SDL_roundf(2.0f * pr);
    l.menu_button = (SDL_FRect){ (float)out_w - pad - h, y + inset, h, h };
    l.search_next = (SDL_FRect){ l.menu_button.x - SDL_roundf(10.0f * pr) - h, y + inset, h, h };
    l.search_prev = (SDL_FRect){ l.search_next.x - gap - h, y + inset, h, h };
    float search_w = SDL_min(TOOLBAR_SEARCH_W_PX * pr, (float)out_w * 0.45f);
    l.search_box = (SDL_FRect){ l.search_prev.x - SDL_roundf(4.0f * pr) - search_w, y + inset, search_w, h };
    return l;
}

static bool point_in_frect(float x, float y, SDL_FRect r) {
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

static void toolbar_end_edit(Toolbar *t) {
    if (t->focus == TOOLBAR_FIELD_NONE) return;
    t->focus = TOOLBAR_FIELD_NONE;
}

// Start typing in the book page, page or zoom box, which shows `text`
// until then.
static void toolbar_begin_number_edit(Toolbar *t, enum toolbar_field field, const char *text) {
    toolbar_end_edit(t);
    snprintf(t->number_text, sizeof(t->number_text), "%s", text);
    t->focus = field;
    t->replace_on_type = true;
}

static void toolbar_begin_search_edit(Toolbar *t, Reader *r) {
    toolbar_end_edit(t);
    t->focus = TOOLBAR_FIELD_SEARCH;
    t->replace_on_type = r->search.query[0] != 0;
    r->search.visible = true;
}

// The search text changed: restart the search from the current hit (or
// the top of the view), so the view only moves if it has to.
static void toolbar_search_changed(Reader *r, const char *query) {
    Search *s = &r->search;
    if (r->find) { // not searched until Enter
        snprintf(s->query, sizeof(s->query), "%s", query);
        return;
    }
    float from = (s->current >= 0 && s->current < s->hit_count) ? s->hits[s->current].y : r->scroll_y;
    search_set_query(r, query, from);
}

static void toolbar_search_insert(Toolbar *t, Reader *r, const char *text) {
    char q[sizeof(r->search.query)];
    snprintf(q, sizeof(q), "%s", t->replace_on_type ? "" : r->search.query);
    t->replace_on_type = false;
    size_t len = strlen(q);
    for (const char *c = text; *c && len + 1 < sizeof(q); c++) {
        if (*c == '\n' || *c == '\r' || *c == '\t') continue;
        q[len++] = *c;
    }
    q[len] = 0;
    toolbar_search_changed(r, q);
}

// Key/text event while a field has focus. Returns false if the event wasn't
// consumed (a Ctrl shortcut that isn't the field's own), after leaving the
// field, so the caller handles it as usual. view_h: the document view's
// height (zooming keeps its middle in place).
static bool toolbar_handle_event(Toolbar *t, Reader *r, const SDL_Event *e, int view_h) {
    bool search = t->focus == TOOLBAR_FIELD_SEARCH;
    if (!r->doc && !(r->find && search)) { toolbar_end_edit(t); return false; }

    if (e->type == SDL_EVENT_TEXT_INPUT) {
        if (search) {
            toolbar_search_insert(t, r, e->text.text);
        } else {
            // Numbers only, except page labels, which can be anything ("xii", "A-3").
            bool any = t->focus == TOOLBAR_FIELD_BOOK && r->page_labels;
            int max_len = any ? 20 : t->focus == TOOLBAR_FIELD_ZOOM ? 3 : 6;
            int len = t->replace_on_type ? 0 : (int)strlen(t->number_text);
            t->replace_on_type = false;
            for (const unsigned char *c = (const unsigned char *)e->text.text; *c; c++) {
                bool ok = any ? *c >= 0x20 : (*c >= '0' && *c <= '9');
                if (ok && len < max_len) t->number_text[len++] = (char)*c;
            }
            t->number_text[len] = 0;
        }
        return true;
    }
    if (e->type != SDL_EVENT_KEY_DOWN) return false;
    if (e->key.mod & SDL_KMOD_ALT) return false; // Alt shortcuts (back/forward) work while typing

    SDL_Keycode key = event_key(e);
    bool ctrl  = e->key.mod & SDL_KMOD_CTRL;
    bool shift = e->key.mod & SDL_KMOD_SHIFT;
    char *text = search ? r->search.query : t->number_text;

    // Pressing Ctrl itself arrives with the Ctrl modifier already set: it
    // isn't a shortcut, so keep the field (or Ctrl+V etc. would never work).
    if (key == SDLK_LCTRL || key == SDLK_RCTRL || key == SDLK_LSHIFT || key == SDLK_RSHIFT ||
        key == SDLK_LGUI  || key == SDLK_RGUI) return true;

    if (ctrl) {
        if (search && key == SDLK_V) {
            char *clip = SDL_GetClipboardText();
            if (clip) toolbar_search_insert(t, r, clip);
            SDL_free(clip);
            return true;
        }
        if (key == SDLK_A) { t->replace_on_type = text[0] != 0; return true; }
        if (search && key == SDLK_G) {
            // Like Firefox's find bar: next/previous without leaving the box.
            search_move(r, shift ? -1 : 1);
            t->replace_on_type = false;
            return true;
        }
        if (key == SDLK_BACKSPACE) {
            // Delete the last word (and the spaces after it).
            char q[sizeof(r->search.query)];
            snprintf(q, sizeof(q), "%s", t->replace_on_type ? "" : text);
            int len = (int)strlen(q);
            while (len > 0 && q[len - 1] == ' ') len--;
            while (len > 0 && q[len - 1] != ' ') len--;
            q[len] = 0;
            t->replace_on_type = false;
            if (search) toolbar_search_changed(r, q);
            else        snprintf(t->number_text, sizeof(t->number_text), "%.31s", q);
            return true;
        }
        toolbar_end_edit(t);
        return false;
    }

    switch (key) {
    case SDLK_F12:
        return false; // sidebar toggle works while typing too
    case SDLK_ESCAPE:
        if (search) r->search.visible = false;
        toolbar_end_edit(t);
        break;
    case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_F3:
        if (search && r->find) {
            if (find_start(r)) toolbar_end_edit(t); // the keys are the list's now
        } else if (search) {
            search_move(r, shift ? -1 : 1);
            t->replace_on_type = false;
        } else if (t->focus == TOOLBAR_FIELD_BOOK) {
            const char *text = t->number_text;
            if (!r->page_labels && !text[0]) {
                // Empty: forget the book's numbering.
                if (r->has_book_offset) {
                    r->has_book_offset = false;
                    book_offset_changed(r);
                }
            } else if (!r->page_labels && !r->has_book_offset) {
                // First number given: that's the book page of the current page.
                r->has_book_offset = true;
                r->book_offset = atoi(text) - (reader_current_page(r) + 1);
                book_offset_changed(r);
            } else {
                int i = reader_find_book_page(r, text);
                if (i >= 0) reader_jump(r, r->page_top[i]);
            }
            toolbar_end_edit(t);
        } else if (t->focus == TOOLBAR_FIELD_ZOOM) {
            if (t->number_text[0]) reader_set_zoom(r, zoom_from_percent(atoi(t->number_text)), view_h);
            toolbar_end_edit(t);
        } else {
            if (t->number_text[0]) reader_jump(r, r->page_top[SDL_clamp(atoi(t->number_text), 1, r->page_count) - 1]);
            toolbar_end_edit(t);
        }
        break;
    case SDLK_BACKSPACE: {
        char q[sizeof(r->search.query)];
        snprintf(q, sizeof(q), "%s", t->replace_on_type ? "" : text);
        int len = (int)strlen(q);
        if (!t->replace_on_type && len > 0) {
            len--;
            while (len > 0 && (q[len] & 0xC0) == 0x80) len--; // whole UTF-8 character
        }
        q[len] = 0;
        t->replace_on_type = false;
        if (search) toolbar_search_changed(r, q);
        else        snprintf(t->number_text, sizeof(t->number_text), "%.31s", q);
    } break;
    case SDLK_LEFT: case SDLK_RIGHT: case SDLK_HOME: case SDLK_END:
        t->replace_on_type = false; // "deselect"; the caret always sits at the end
        break;
    case SDLK_DOWN: case SDLK_UP: case SDLK_PAGEDOWN: case SDLK_PAGEUP:
        if (!r->find) break;
        toolbar_end_edit(t); // into the list
        return false;
    }
    return true; // everything else is swallowed while a field has focus
}

// --- Drawing ----------------------------------------------------------------

// A text field: border (blue when focused), dark inside.
static void draw_field_frame(fz_pixmap *pix, SDL_FRect box, bool focused, int line) {
    pixmap_fill_rect(pix, (int)box.x, (int)box.y, (int)box.w, (int)box.h, focused ? theme.accent : theme.border);
    pixmap_fill_rect(pix, (int)box.x + line, (int)box.y + line, (int)box.w - 2 * line, (int)box.h - 2 * line, theme.field);
}

// Sidebar icon: a page outline with a left pane, filled in when open.
static void draw_sidebar_icon(fz_pixmap *pix, SDL_FRect b, bool open, float pr, int line) {
    if (open) pixmap_fill_rect(pix, (int)b.x, (int)b.y, (int)b.w, (int)b.h, theme.selected);
    float iw = SDL_roundf(16.0f * pr), ih = SDL_roundf(12.0f * pr);
    int x = (int)(b.x + (b.w - iw) / 2.0f), y = (int)(b.y + (b.h - ih) / 2.0f);
    int w = (int)iw, h = (int)ih, pane = (int)SDL_roundf(iw * 0.35f);
    uint32_t c = theme.text;
    pixmap_fill_rect(pix, x, y, w, line, c);
    pixmap_fill_rect(pix, x, y + h - line, w, line, c);
    pixmap_fill_rect(pix, x, y, line, h, c);
    pixmap_fill_rect(pix, x + w - line, y, line, h, c);
    if (open) pixmap_fill_rect(pix, x, y, pane, h, c);
    else      pixmap_fill_rect(pix, x + pane, y, line, h, c);
}

// The focused box's text as shown: what's typed, then what an input
// method is composing (the caret is always at the end); only the latter
// if typing would replace what's there.
static void toolbar_shown_text(const Toolbar *t, char *out, size_t size, const char *typed) {
    snprintf(out, size, "%s%s", ui_ime_composing() && t->replace_on_type ? "" : typed, ime_edit.text);
}

static void toolbar_render(Toolbar *t, SDL_Renderer *renderer, int w, int h, float pr, const Reader *r, bool sidebar_open,
                           bool can_back, bool can_forward) {
    fz_context *ctx = ui.ctx;
    float size = TOOLBAR_FONT_PX * pr;
    int   line = SDL_max(1, (int)pr);
    fz_var(line);
    float tpad = SDL_roundf(6.0f * pr); // text padding inside a box
    ToolbarLayout l = toolbar_layout(w, 0.0f, pr, r->page_count, r->is_pdf);
    float baseline = l.page_box.y + l.page_box.h * 0.5f + size * 0.35f;
    float sel_y = l.page_box.y + l.page_box.h * 0.2f, sel_h = l.page_box.h * 0.6f;
    bool has_doc = r->doc != nullptr;
    bool can_search = has_doc || r->find;
    const Search *s = &r->search;

    // Page and zoom box text, right-aligned like number fields; the zoom
    // box's number is followed by a "%" that isn't part of what's typed.
    char number[600] = "";
    if (t->focus == TOOLBAR_FIELD_PAGE) toolbar_shown_text(t, number, sizeof(number), t->number_text);
    else if (has_doc)                   snprintf(number, sizeof(number), "%d", reader_current_page(r) + 1);
    float number_w = ui_text_width(number, -1, size);
    float number_x = l.page_box.x + l.page_box.w - tpad - number_w;

    char book[600] = "";
    if (t->focus == TOOLBAR_FIELD_BOOK) toolbar_shown_text(t, book, sizeof(book), t->number_text);
    else if (has_doc)                   reader_book_page(r, reader_current_page(r), book, sizeof(book));
    // Unknown book page: a hint instead, unless it's that the current
    // page comes before book page 1.
    bool book_hint = !book[0] && t->focus != TOOLBAR_FIELD_BOOK && !r->page_labels && !r->has_book_offset;
    float book_avail = l.book_box.w - 2.0f * tpad - line;
    while (book[0] && ui_text_width(book, -1, size) > book_avail) memmove(book, book + 1, strlen(book)); // keep the end
    float book_w = ui_text_width(book, -1, size);
    float book_x = l.book_box.x + l.book_box.w - tpad - book_w;

    char zoom[600] = "";
    if (t->focus == TOOLBAR_FIELD_ZOOM) toolbar_shown_text(t, zoom, sizeof(zoom), t->number_text);
    else if (has_doc)                   snprintf(zoom, sizeof(zoom), "%d", zoom_percent(r->zoom));
    float percent_w = ui_text_width("%", -1, size);
    float zoom_w = ui_text_width(zoom, -1, size);
    float zoom_x = l.zoom_box.x + l.zoom_box.w - tpad - percent_w - zoom_w;

    // Search box text: if it doesn't fit, show the end of it.
    char shown_query[sizeof(s->query) + sizeof(ime_edit.text)];
    if (t->focus == TOOLBAR_FIELD_SEARCH) toolbar_shown_text(t, shown_query, sizeof(shown_query), s->query);
    else                                  snprintf(shown_query, sizeof(shown_query), "%s", s->query);
    const char *query = shown_query;
    float avail = l.search_box.w - 2.0f * tpad - line;
    while (*query && ui_text_width(query, -1, size) > avail) {
        query++;
        while ((*query & 0xC0) == 0x80) query++;
    }
    float query_w = ui_text_width(query, -1, size);
    float query_x = l.search_box.x + tpad;

    // While an input method composes text, it's at the end of the focused
    // box's text (see toolbar_shown_text), and the caret is at its cursor.
    bool  composing   = ui_ime_composing() && t->focus != TOOLBAR_FIELD_NONE;
    float ime_w       = composing ? ui_text_width(ime_edit.text, -1, size) : 0.0f;
    float ime_after_w = composing ? ui_text_width(ime_edit.text + ime_edit.cursor, -1, size) : 0.0f;
    bool  selected    = t->replace_on_type && !composing; // the text shows selected
    bool  show_caret  = !selected;

    // Match count, right-aligned against the left of the search box.
    char status[64] = "";
    uint32_t status_color = theme.dim;
    if (has_doc && s->query[0] && s->visible) {
        bool scanning = s->scanned < r->page_count;
        bool have_current = s->current >= 0 && s->current < s->hit_count;
        if (s->hit_count == 0 && scanning) {
            snprintf(status, sizeof(status), "Searching… %d%%", s->scanned * 100 / r->page_count);
        } else if (s->hit_count == 0) {
            snprintf(status, sizeof(status), "No matches");
            status_color = theme.invalid;
        } else if (have_current) {
            snprintf(status, sizeof(status), "%d of %d%s", s->current + 1, s->hit_count, scanning ? "+…" : "");
        } else {
            snprintf(status, sizeof(status), "%d match%s%s", s->hit_count, s->hit_count == 1 ? "" : "es", scanning ? "+…" : "");
        }
    }

    fz_pixmap *pix = nullptr;
    fz_device *dev = nullptr;
    fz_var(pix);
    fz_var(dev);
    fz_try(ctx) {
        pix = fz_new_pixmap(ctx, fz_device_rgb(ctx), w, h, nullptr, 0);
        pixmap_fill_rect(pix, 0, 0, w, h, theme.panel);
        if (theme.skin == SKIN_FAIRYTALE) {
            int band = SDL_max(2, (int)SDL_roundf(3.0f * pr));
            pixmap_fill_rainbow(pix, 0, h - band, w, band, theme.dark, theme.panel);
        } else if (theme.skin != SKIN_TROPICAL) { // (its river is drawn below, over the alligator)
            pixmap_fill_rect(pix, 0, h - line, w, line, theme.border);
        }
        const char *picture = theme.skin == SKIN_FAIRYTALE ? (theme.dark ? FAIRYTALE_TOOLBAR_DARK : FAIRYTALE_TOOLBAR_LIGHT)
                            : theme.skin == SKIN_TROPICAL  ? (theme.dark ? TROPICAL_TOOLBAR_DARK : TROPICAL_TOOLBAR_LIGHT)
                            : nullptr;
        if (picture) {
            // Part of the background, between the zoom and search boxes if it
            // fits. Where it is depends only on the window's width (hence the
            // made-up page count), so it stays put whatever the toolbar
            // shows; the match count is drawn over it if it reaches that far.
            ToolbarLayout fixed = toolbar_layout(w, 0.0f, pr, 999, true);
            float gap_x0 = fixed.zoom_in.x + fixed.zoom_in.w + 12.0f * pr;
            float gap_x1 = fixed.search_box.x - 12.0f * pr;
            float dw = 220.0f * pr, dh = 34.0f * pr;
            if (gap_x1 - gap_x0 >= dw) {
                float x = SDL_roundf((gap_x0 + gap_x1 - dw) / 2.0f), y = SDL_roundf(((float)h - dh) / 2.0f);
                fz_device *deco = fz_new_draw_device(ctx, fz_identity, pix);
                ui_draw_svg(deco, picture, fz_make_rect(x, y, x + dw, y + dh), 1.0f);
                fz_close_device(ctx, deco);
                fz_drop_device(ctx, deco);
            }
        }
        if (theme.skin == SKIN_TROPICAL) tropical_river(pix, pr);
        draw_sidebar_icon(pix, l.sidebar_button, sidebar_open, pr, line);

        if (has_doc) {
            if (r->is_pdf) {
                bool book_focus = t->focus == TOOLBAR_FIELD_BOOK;
                draw_field_frame(pix, l.book_box, book_focus, line);
                if (book_focus && selected && book[0]) {
                    pixmap_fill_rect(pix, (int)book_x - line, (int)sel_y, (int)book_w + 2 * line, (int)sel_h, theme.selected);
                }
                if (book_focus && show_caret) {
                    pixmap_fill_rect(pix, (int)(book_x + book_w - ime_after_w) + line, (int)sel_y, line, (int)sel_h, theme.text);
                }
            }

            bool page_focus = t->focus == TOOLBAR_FIELD_PAGE;
            draw_field_frame(pix, l.page_box, page_focus, line);
            if (page_focus && selected && number[0]) {
                pixmap_fill_rect(pix, (int)number_x - line, (int)sel_y, (int)number_w + 2 * line, (int)sel_h, theme.selected);
            }
            if (page_focus && show_caret) {
                pixmap_fill_rect(pix, (int)(number_x + number_w - ime_after_w) + line, (int)sel_y, line, (int)sel_h, theme.text);
            }

            bool zoom_focus = t->focus == TOOLBAR_FIELD_ZOOM;
            draw_field_frame(pix, l.zoom_box, zoom_focus, line);
            if (zoom_focus && selected && zoom[0]) {
                pixmap_fill_rect(pix, (int)zoom_x - line, (int)sel_y, (int)zoom_w + 2 * line, (int)sel_h, theme.selected);
            }
            if (zoom_focus && show_caret) {
                pixmap_fill_rect(pix, (int)(zoom_x + zoom_w - ime_after_w), (int)sel_y, line, (int)sel_h, theme.text);
            }
        }
        if (can_search) {
            bool search_focus = t->focus == TOOLBAR_FIELD_SEARCH;
            draw_field_frame(pix, l.search_box, search_focus, line);
            if (search_focus && selected && query[0]) {
                pixmap_fill_rect(pix, (int)query_x - line, (int)sel_y, (int)query_w + 2 * line, (int)sel_h, theme.selected);
            }
            if (search_focus && show_caret) {
                pixmap_fill_rect(pix, (int)(query_x + query_w - ime_after_w) + line, (int)sel_y, line, (int)sel_h, theme.text);
            }
        }
        // The focused box, for the IME (the caret is always at the end).
        SDL_FRect ime_box = {};
        float text_x0 = 0.0f, text_x1 = 0.0f; // where the box's text is
        if (can_search) switch (t->focus) {
        case TOOLBAR_FIELD_NONE: break;
        case TOOLBAR_FIELD_BOOK:   ime_box = l.book_box;   text_x0 = book_x;   text_x1 = book_x + book_w;     break;
        case TOOLBAR_FIELD_PAGE:   ime_box = l.page_box;   text_x0 = number_x; text_x1 = number_x + number_w; break;
        case TOOLBAR_FIELD_ZOOM:   ime_box = l.zoom_box;   text_x0 = zoom_x;   text_x1 = zoom_x + zoom_w;     break;
        case TOOLBAR_FIELD_SEARCH: ime_box = l.search_box; text_x0 = query_x;  text_x1 = query_x + query_w;   break;
        }
        t->ime_box = (SDL_Rect){ (int)ime_box.x, (int)ime_box.y, (int)ime_box.w, (int)ime_box.h };
        t->ime_caret = (int)(text_x1 - ime_after_w - ime_box.x);
        {
            // The button under the mouse (main only sets hover for live ones).
            SDL_FRect b = {};
            switch (t->hover) {
            case TOOLBAR_BUTTON_NONE: break;
            case TOOLBAR_BUTTON_BACK:     b = l.back; break;
            case TOOLBAR_BUTTON_FORWARD:  b = l.forward; break;
            case TOOLBAR_BUTTON_MARK:     b = l.mark; break;
            case TOOLBAR_BUTTON_PREV:     b = l.search_prev; break;
            case TOOLBAR_BUTTON_NEXT:     b = l.search_next; break;
            case TOOLBAR_BUTTON_ZOOM_OUT: b = l.zoom_out; break;
            case TOOLBAR_BUTTON_ZOOM_IN:  b = l.zoom_in; break;
            case TOOLBAR_BUTTON_MENU:     b = l.menu_button; break;
            }
            if (t->menu_open) b = l.menu_button;
            if (b.w > 0.0f) pixmap_fill_rect(pix, (int)b.x, (int)b.y, (int)b.w, (int)b.h, theme.selected);
        }

        dev = fz_new_draw_device(ctx, fz_identity, pix);
        {
            // Back / forward: arrows, dim when there's nowhere to go.
            float arm = SDL_roundf(6.0f * pr), head = SDL_roundf(4.0f * pr), stroke = 1.5f * pr;
            for (int k = 0; k < 2; k++) {
                SDL_FRect b = k == 0 ? l.back : l.forward;
                uint32_t color = (k == 0 ? can_back : can_forward) ? theme.text : theme.dim;
                float cx = b.x + b.w / 2.0f, cy = b.y + b.h / 2.0f;
                float tip = k == 0 ? cx - arm : cx + arm, dir = k == 0 ? 1.0f : -1.0f; // dir: from the tip inward
                ui_stroke(dev, (fz_point[]){ { cx - arm, cy }, { cx + arm, cy } }, 2, stroke, color);
                ui_stroke(dev, (fz_point[]){ { tip + dir * head, cy - head }, { tip, cy }, { tip + dir * head, cy + head } }, 3, stroke, color);
            }
        }
        {
            // Mark: an anchor (ring, stock, shank, and the arms curving up
            // to barbed flukes), dim without a document.
            SDL_FRect b = l.mark;
            uint32_t color = has_doc ? theme.text : theme.dim;
            float stroke = 1.5f * pr, u = pr; // u: one logical pixel
            float cx = b.x + b.w / 2.0f, cy = b.y + b.h / 2.0f;
            fz_point ring[13];
            for (int i = 0; i < 13; i++) {
                float a = (float)i * 2.0f * SDL_PI_F / 12.0f;
                ring[i] = (fz_point){ cx + 1.8f * u * SDL_cosf(a), cy - 5.5f * u + 1.8f * u * SDL_sinf(a) };
            }
            ui_stroke(dev, ring, 13, stroke, color);
            ui_stroke(dev, (fz_point[]){ { cx - 3.5f * u, cy - 1.5f * u }, { cx + 3.5f * u, cy - 1.5f * u } }, 2, stroke, color);
            ui_stroke(dev, (fz_point[]){ { cx, cy - 3.7f * u }, { cx, cy + 6.5f * u } }, 2, stroke, color);
            float arm = 5.5f * u, acy = cy + 1.0f * u;
            fz_point arc[13];
            for (int i = 0; i < 13; i++) {
                float a = (float)i * SDL_PI_F / 12.0f;
                arc[i] = (fz_point){ cx + arm * SDL_cosf(a), acy + arm * SDL_sinf(a) };
            }
            ui_stroke(dev, arc, 13, stroke, color);
            for (int k = -1; k <= 1; k += 2) {
                float fx = cx + (float)k * arm;
                ui_stroke(dev, (fz_point[]){ { fx - 1.8f * u, acy + 1.8f * u }, { fx, acy - 0.3f * u }, { fx + 1.8f * u, acy + 1.8f * u } },
                          3, stroke, color);
            }
        }
        {
            // Menu: three lines.
            SDL_FRect b = l.menu_button;
            float cx = b.x + b.w / 2.0f, cy = b.y + b.h / 2.0f, arm = SDL_roundf(6.0f * pr), gap = SDL_roundf(4.5f * pr);
            for (int k = -1; k <= 1; k++) {
                ui_stroke(dev, (fz_point[]){ { cx - arm, cy + k * gap }, { cx + arm, cy + k * gap } }, 2, 1.5f * pr, theme.text);
            }
        }
        if (has_doc) {
            if (r->is_pdf) {
                if (book_hint) ui_draw_text(dev, "Book", -1, l.book_box.x + tpad, baseline, size, theme.dim);
                else           ui_draw_text(dev, book, -1, book_x, baseline, size, theme.text);
            }
            ui_draw_text(dev, number, -1, number_x, baseline, size, theme.text);
            char of[32];
            page_count_label(of, sizeof(of), r->page_count);
            ui_draw_text(dev, of, -1, l.page_box.x + l.page_box.w + SDL_roundf(8.0f * pr), baseline, size, theme.dim);

            ui_draw_text(dev, zoom, -1, zoom_x, baseline, size, theme.text);
            ui_draw_text(dev, "%", -1, zoom_x + zoom_w, baseline, size, theme.dim);
            // Zoom out / in: a minus and a plus, dim at the end of the range.
            float arm = SDL_roundf(4.5f * pr), stroke = 1.5f * pr;
            uint32_t out_color = zoom_step(r->zoom, -1) != r->zoom ? theme.text : theme.dim;
            uint32_t in_color  = zoom_step(r->zoom, +1) != r->zoom ? theme.text : theme.dim;
            float ocx = l.zoom_out.x + l.zoom_out.w / 2.0f, icx = l.zoom_in.x + l.zoom_in.w / 2.0f;
            float cy = l.zoom_in.y + l.zoom_in.h / 2.0f;
            ui_stroke(dev, (fz_point[]){ { ocx - arm, cy }, { ocx + arm, cy } }, 2, stroke, out_color);
            ui_stroke(dev, (fz_point[]){ { icx - arm, cy }, { icx + arm, cy } }, 2, stroke, in_color);
            ui_stroke(dev, (fz_point[]){ { icx, cy - arm }, { icx, cy + arm } }, 2, stroke, in_color);
        }
        if (can_search) {
            if (query[0]) {
                ui_draw_text(dev, query, -1, query_x, baseline, size, theme.text);
            } else if (t->focus != TOOLBAR_FIELD_SEARCH) {
                ui_draw_text(dev, "Search", -1, query_x, baseline, size, theme.dim);
            }
            if (composing && ime_box.w > 0.0f) {
                // Underline the composing text (only its end, if the
                // box's text is cut short at the front).
                ui_ime_underline(dev, SDL_max(text_x0, text_x1 - ime_w), text_x1, baseline, size, pr);
            }
        }
        if (has_doc) {
            if (status[0]) {
                float status_w = ui_text_width(status, -1, size);
                ui_draw_text(dev, status, -1, l.search_box.x - SDL_roundf(10.0f * pr) - status_w, baseline, size, status_color);
            }

            // Previous / next match: chevrons pointing up / down, dim
            // while there's nothing to search for.
            uint32_t color = s->query[0] ? theme.text : theme.dim;
            float arm = SDL_roundf(4.0f * pr), stroke = 1.5f * pr;
            float rise = SDL_roundf(2.0f * pr);
            for (int k = 0; k < 2; k++) {
                SDL_FRect b = k == 0 ? l.search_prev : l.search_next;
                float cx = b.x + b.w / 2.0f, cy = b.y + b.h / 2.0f;
                float dy = k == 0 ? -rise : rise; // the tip's side
                ui_stroke(dev, (fz_point[]){ { cx - arm, cy - dy }, { cx, cy + dy }, { cx + arm, cy - dy } }, 3, stroke, color);
            }
        }
        fz_close_device(ctx, dev);
        ui_upload(renderer, pix, &t->texture, &t->tex_w, &t->tex_h);
    }
    fz_always(ctx) {
        fz_drop_device(ctx, dev);
        fz_drop_pixmap(ctx, pix);
    }
    fz_catch(ctx) {
        fprintf(stderr, "error: could not draw toolbar: %s\n", fz_caught_message(ctx));
        fz_ignore_error(ctx); // reported above; tells mupdf it's handled
    }
}

// Draw the toolbar at y for the active tab's reader.
static void toolbar_draw(Toolbar *t, SDL_Renderer *renderer, int out_w, int y, float pr, const Reader *r, bool sidebar_open) {
    int h = toolbar_height(pr);
    if (out_w < 1 || h < 1) return;

    // Redraw only when something shown changed.
    const Search *s = &r->search;
    bool can_back = reader_history_peek(r, -1), can_forward = reader_history_peek(r, +1);
    char key[sizeof(t->drawn)];
    snprintf(key, sizeof(key), "%d %d %p %d %d %d %d %.3f %d %d %d %d %d %s %d %d|%d %d %d %d %d %d %s|%d %s", can_back, can_forward, r->doc ? (void *)r->doc : (void *)r->find, (int)t->hover + 100 * t->menu_open, sidebar_open, out_w, h, pr,
             r->doc ? reader_current_page(r) : -1, r->page_count, zoom_percent(r->zoom), (int)t->focus,
             t->replace_on_type, t->number_text, r->has_book_offset, r->book_offset,
             s->visible, s->scanned, s->hit_count, s->current, r->page_count ? s->scanned * 100 / r->page_count : 0,
             (int)strlen(s->query), s->query, ime_edit.cursor, ime_edit.text);
    if (strcmp(key, t->drawn) != 0 || !t->texture) {
        toolbar_render(t, renderer, out_w, h, pr, r, sidebar_open, can_back, can_forward);
        memcpy(t->drawn, key, sizeof(key));
    }
    if (!t->texture) return;
    SDL_Rect dst = { 0, y, out_w, h };
    draw_texture(renderer, t->texture, dst);
    if (t->focus != TOOLBAR_FIELD_NONE && t->ime_box.w > 0) {
        ui_ime_area((SDL_Rect){ t->ime_box.x, y + t->ime_box.y, t->ime_box.w, t->ime_box.h }, t->ime_caret);
    }
}
