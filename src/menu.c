// Menus: the toolbar's (the ≡ button at its right end), the document's
// right-click menu, and those of a document in a folder's tree and of a
// match in a list of them. #included from main.c (after toolbar.c).
//
// One menu is open at a time. Click an entry to run it; Esc, any other
// key or a click anywhere else closes it (a right click elsewhere in a
// document opens the right-click menu there instead). Dimmed entries
// can't be picked now. main.c fills in the rows when it opens a menu,
// and runs a pick.
//
// The toolbar menu has document properties, the theme entries and the
// skin entries, three radio groups under headings (see theme.c), and
// last the About box (about.c).
//
// The right-click menu depends on what's under the mouse. On selected
// text: copy it (joined into paragraphs or line for line, as Ctrl+C /
// Ctrl+Shift+C) or search for it. On a link: open it, open it in a new
// split (internal links, as Ctrl+click / Ctrl+Shift+click) or copy its
// address (web links). On an image: copy it (copy_image.c). Then always: Back, Forward and Mark. Last, in a
// tab split into panes: close this pane, or all the others. A right
// click outside the selection clears it first, as in a browser.
//
// Right-clicking a document in a folder's tree (folder.c) offers the ways
// to open it: in the focused pane (as a click does), in a new tab, or in a
// new split. Right-clicking a match in a list of them (find.c) offers the
// same for it; what a click does there depends on where its document is open.

constexpr float MENU_FONT_PX = 13.0f; // logical pixels
constexpr float MENU_ROW_PX  = 28.0f; // logical pixels
constexpr float MENU_SEP_PX  = 9.0f;  // logical pixels, a separator row
constexpr float MENU_INDENT_PX = 22.0f; // logical pixels, radio entries' labels
constexpr int   MENU_MAX_ROWS = 24;
constexpr int   MENU_SEARCH_LABEL_CHARS = 30; // of the selection shown in "Search for ..."

enum menu_item : int {
    MENU_NONE = -1,
    // Toolbar menu.
    MENU_PROPERTIES,
    MENU_UI_AUTO, MENU_UI_LIGHT, MENU_UI_DARK,    // in theme_mode order
    MENU_DOC_AUTO, MENU_DOC_LIGHT, MENU_DOC_DARK, // same
    MENU_SKIN_DEFAULT, MENU_SKIN_FAIRYTALE, MENU_SKIN_TROPICAL, // in enum skin order
    MENU_ABOUT,
    // A folder tree's right-click menu.
    MENU_FILE_OPEN, MENU_FILE_TAB, MENU_FILE_SPLIT_V, MENU_FILE_SPLIT_H,
    // That of a list of matches, about the selected one. In the same order.
    MENU_MATCH_OPEN, MENU_MATCH_TAB, MENU_MATCH_SPLIT_V, MENU_MATCH_SPLIT_H,
    // Right-click menu. (Entries from here on are about Menu.reader.)
    MENU_COPY_CLEAN, MENU_COPY_RAW, MENU_SEARCH_SELECTION,
    MENU_LINK_OPEN, MENU_LINK_SPLIT_V, MENU_LINK_SPLIT_H, MENU_LINK_COPY,
    MENU_IMAGE_COPY,
    MENU_BACK, MENU_FORWARD, MENU_MARK,
    MENU_PANE_CLOSE, MENU_PANE_CLOSE_OTHERS,
};

enum menu_row_kind : int {
    MENU_ROW_ITEM,
    MENU_ROW_RADIO,
    MENU_ROW_HEADING,
    MENU_ROW_SEPARATOR,
};

typedef struct {
    enum menu_row_kind kind;
    enum menu_item     item;     // for ITEM and RADIO
    const char        *label;
    const char        *keys;     // shortcut, shown dimmed on the right
    bool               disabled; // dimmed, can't be picked
} MenuRow;

typedef struct {
    bool open;
    bool for_toolbar;     // the toolbar's menu (else a right-click menu)
    float x, y;           // right-click menus: where it was opened, output pixels
    MenuRow rows[MENU_MAX_ROWS];
    int row_count;
    unsigned version;     // bumped when rows change, so it's drawn again
    enum menu_item hover; // entry under the mouse, or MENU_NONE

    // What the right-click menu is about: the pane's reader (and its
    // document then, in case the pane got another one), and the link
    // right-clicked, if any; with MENU_IMAGE_COPY, where the image is.
    Reader *reader;
    const fz_document *doc;
    fz_link *link;
    TextPos image_at;
    char search_label[128];
    char file[PATH_MAX];  // a folder tree's right-click menu: the document

    SDL_Texture *texture;
    int  tex_w, tex_h;
    char drawn[64];
} Menu;

static void menu_add(Menu *m, enum menu_row_kind kind, enum menu_item item, const char *label, const char *keys,
                     bool disabled) {
    if (m->row_count == MENU_MAX_ROWS) return;
    m->rows[m->row_count++] = (MenuRow){ kind, item, label, keys, disabled };
}

static void menu_add_separator(Menu *m) {
    menu_add(m, MENU_ROW_SEPARATOR, MENU_NONE, "", "", false);
}

static void menu_open_toolbar(Menu *m, bool has_doc) {
    m->row_count = 0;
    menu_add(m, MENU_ROW_ITEM,    MENU_PROPERTIES, "Document properties", "Ctrl+D", !has_doc);
    menu_add_separator(m);
    menu_add(m, MENU_ROW_HEADING, MENU_NONE,       "Interface theme",     "",       false);
    menu_add(m, MENU_ROW_RADIO,   MENU_UI_AUTO,    "Auto",                "",       false);
    menu_add(m, MENU_ROW_RADIO,   MENU_UI_LIGHT,   "Light",               "",       false);
    menu_add(m, MENU_ROW_RADIO,   MENU_UI_DARK,    "Dark",                "",       false);
    menu_add_separator(m);
    menu_add(m, MENU_ROW_HEADING, MENU_NONE,       "Document theme",      "I",      false);
    menu_add(m, MENU_ROW_RADIO,   MENU_DOC_AUTO,   "Auto",                "",       false);
    menu_add(m, MENU_ROW_RADIO,   MENU_DOC_LIGHT,  "Light",               "",       false);
    menu_add(m, MENU_ROW_RADIO,   MENU_DOC_DARK,   "Dark",                "",       false);
    menu_add_separator(m);
    menu_add(m, MENU_ROW_HEADING, MENU_NONE,       "Skin",                "",       false);
    menu_add(m, MENU_ROW_RADIO,   MENU_SKIN_DEFAULT,   "Default",         "",       false);
    menu_add(m, MENU_ROW_RADIO,   MENU_SKIN_FAIRYTALE, "Fairytale",       "",       false);
    menu_add(m, MENU_ROW_RADIO,   MENU_SKIN_TROPICAL,  "Tropical",        "",       false);
    menu_add_separator(m);
    menu_add(m, MENU_ROW_ITEM,    MENU_ABOUT,      "About Kakapo Reader", "",       false);
    m->for_toolbar = true;
    m->open = true;
    m->version++;
}

// Open the right-click menu at (x, y) for reader r. `selected`: the text
// right-clicked is selected (its clean copy, for the search entry's
// label); link: the link right-clicked, or nullptr; image_at: where an
// image was right-clicked, or nullptr; split: r's tab has other panes.
static void menu_open_context(Menu *m, float x, float y, Reader *r, const char *selected, fz_link *link,
                              const TextPos *image_at, bool split) {
    m->row_count = 0;
    if (selected) {
        // "Search for “first few words…”", on one line.
        char quoted[96];
        int n = 0, chars = 0;
        bool space = false, cut = false;
        for (const char *s = selected; *s; ) {
            int c;
            int len = fz_chartorune(&c, s);
            s += len;
            if (c == ' ' || c == '\n' || c == '\t' || c == '\r') { space = n > 0; continue; }
            if (chars + space >= MENU_SEARCH_LABEL_CHARS || n + len + 2 >= (int)sizeof(quoted)) { cut = true; break; }
            if (space) { quoted[n++] = ' '; chars++; space = false; }
            memcpy(quoted + n, s - len, (size_t)len);
            n += len;
            chars++;
        }
        quoted[n] = 0;
        snprintf(m->search_label, sizeof(m->search_label), "Search for “%s%s”", quoted, cut ? "…" : "");
        menu_add(m, MENU_ROW_ITEM, MENU_COPY_CLEAN,       "Copy clean text", "Ctrl+C",       false);
        menu_add(m, MENU_ROW_ITEM, MENU_COPY_RAW,         "Copy raw text",   "Ctrl+Shift+C", false);
        menu_add(m, MENU_ROW_ITEM, MENU_SEARCH_SELECTION, m->search_label,   "",             false);
        menu_add_separator(m);
    }
    if (link) {
        if (fz_is_external_link(r->ctx, link->uri)) {
            menu_add(m, MENU_ROW_ITEM, MENU_LINK_OPEN, "Open link in browser", "", !link_is_openable(link->uri));
            menu_add(m, MENU_ROW_ITEM, MENU_LINK_COPY, "Copy link address",    "", false);
        } else {
            bool resolves = reader_link_target(r, link, nullptr) >= 0.0f;
            menu_add(m, MENU_ROW_ITEM, MENU_LINK_OPEN,    "Open link",                  "",                 !resolves);
            menu_add(m, MENU_ROW_ITEM, MENU_LINK_SPLIT_V, "Open in split to the right", "Ctrl+click",       !resolves);
            menu_add(m, MENU_ROW_ITEM, MENU_LINK_SPLIT_H, "Open in split below",        "Ctrl+Shift+click", !resolves);
        }
        menu_add_separator(m);
    }
    if (image_at) {
        m->image_at = *image_at;
        menu_add(m, MENU_ROW_ITEM, MENU_IMAGE_COPY, "Copy image", "", false);
        menu_add_separator(m);
    }
    menu_add(m, MENU_ROW_ITEM, MENU_BACK,    "Back",           "Alt+Left",  !reader_history_peek(r, -1));
    menu_add(m, MENU_ROW_ITEM, MENU_FORWARD, "Forward",        "Alt+Right", !reader_history_peek(r, +1));
    menu_add(m, MENU_ROW_ITEM, MENU_MARK,    "Mark this spot", "M",         false);
    if (split) {
        menu_add_separator(m);
        menu_add(m, MENU_ROW_ITEM, MENU_PANE_CLOSE,        "Close this pane",        "Ctrl+W", false);
        menu_add(m, MENU_ROW_ITEM, MENU_PANE_CLOSE_OTHERS, "Close all other panes", "",       false);
    }
    m->for_toolbar = false;
    m->x = x;
    m->y = y;
    m->reader = r;
    m->doc = r->doc;
    m->link = link;
    m->open = true;
    m->version++;
}

// Open the right-click menu at (x, y) for document `path` in a folder's
// tree. here: it can be opened in the focused pane (it isn't already);
// tab, split_v, split_h: there's room for that.
static void menu_open_file(Menu *m, float x, float y, const char *path, bool here, bool tab, bool split_v, bool split_h) {
    m->row_count = 0;
    menu_add(m, MENU_ROW_ITEM, MENU_FILE_OPEN,    "Open in this pane",          "Click",            !here);
    menu_add(m, MENU_ROW_ITEM, MENU_FILE_TAB,     "Open in new tab",            "",                 !tab);
    menu_add(m, MENU_ROW_ITEM, MENU_FILE_SPLIT_V, "Open in split to the right", "Ctrl+click",       !split_v);
    menu_add(m, MENU_ROW_ITEM, MENU_FILE_SPLIT_H, "Open in split below",        "Ctrl+Shift+click", !split_h);
    snprintf(m->file, sizeof(m->file), "%s", path);
    m->for_toolbar = false;
    m->x = x;
    m->y = y;
    m->reader = nullptr;
    m->doc = nullptr;
    m->link = nullptr;
    m->open = true;
    m->version++;
}

// Open the right-click menu at (x, y) for the match selected in a list of
// them. `open`: what a click does, or nullptr if that's opening it in a new
// tab; tab, split_v, split_h: there's room for that.
static void menu_open_match(Menu *m, float x, float y, const char *open, bool tab, bool split_v, bool split_h) {
    m->row_count = 0;
    if (open) menu_add(m, MENU_ROW_ITEM, MENU_MATCH_OPEN, open, "Click", false);
    menu_add(m, MENU_ROW_ITEM, MENU_MATCH_TAB,     "Open in new tab",            open ? "" : "Click", !tab);
    menu_add(m, MENU_ROW_ITEM, MENU_MATCH_SPLIT_V, "Open in split to the right", "Ctrl+click",        !split_v);
    menu_add(m, MENU_ROW_ITEM, MENU_MATCH_SPLIT_H, "Open in split below",        "Ctrl+Shift+click",  !split_h);
    m->for_toolbar = false;
    m->x = x;
    m->y = y;
    m->reader = nullptr;
    m->doc = nullptr;
    m->link = nullptr;
    m->open = true;
    m->version++;
}

// Whether `item` can be picked now.
static bool menu_item_enabled(const Menu *m, enum menu_item item) {
    if (item == MENU_NONE) return false;
    for (int i = 0; i < m->row_count; i++) {
        if (m->rows[i].item == item) return !m->rows[i].disabled;
    }
    return false;
}

// Whether radio entry `item` is the current choice.
static bool menu_item_checked(enum menu_item item) {
    if (item >= MENU_UI_AUTO && item <= MENU_UI_DARK)   return theme_ui_mode  == (enum theme_mode)(item - MENU_UI_AUTO);
    if (item >= MENU_DOC_AUTO && item <= MENU_DOC_DARK) return theme_doc_mode == (enum theme_mode)(item - MENU_DOC_AUTO);
    if (item >= MENU_SKIN_DEFAULT && item <= MENU_SKIN_TROPICAL) return theme_skin == (enum skin)(item - MENU_SKIN_DEFAULT);
    return false;
}

static float menu_row_h(const Menu *m, int i, float pr) {
    return SDL_roundf((m->rows[i].kind == MENU_ROW_SEPARATOR ? MENU_SEP_PX : MENU_ROW_PX) * pr);
}

// Where the open menu is, in output pixels. The toolbar's is under
// `button`, its right edge lined up with the button's. The right-click
// menu's top-left corner is where it was opened, unless it would go past
// the window's right or bottom edge (out_w, out_h): then it opens to the
// left of or above that point instead.
static SDL_FRect menu_rect(const Menu *m, SDL_FRect button, int out_w, int out_h, float pr) {
    float size = MENU_FONT_PX * pr, pad = SDL_roundf(12.0f * pr);
    float w = 0.0f, h = 2.0f * SDL_roundf(4.0f * pr);
    for (int i = 0; i < m->row_count; i++) {
        float indent = m->rows[i].kind == MENU_ROW_RADIO ? SDL_roundf(MENU_INDENT_PX * pr) : 0.0f;
        float row = indent + ui_text_width(m->rows[i].label, -1, size) + SDL_roundf(32.0f * pr) +
                    ui_text_width(m->rows[i].keys, -1, size);
        w = SDL_max(w, row);
        h += menu_row_h(m, i, pr);
    }
    w = SDL_ceilf(w + 2.0f * pad);
    if (m->for_toolbar) {
        return (SDL_FRect){ button.x + button.w - w, button.y + button.h + SDL_roundf(4.0f * pr), w, h };
    }
    float x = m->x, y = m->y;
    if (x + w > (float)out_w) x -= w;
    if (y + h > (float)out_h) y -= h;
    x = SDL_max(0.0f, SDL_min(x, (float)out_w - w));
    y = SDL_max(0.0f, SDL_min(y, (float)out_h - h));
    return (SDL_FRect){ SDL_roundf(x), SDL_roundf(y), w, h };
}

// The entry at (x, y), or MENU_NONE (also on a heading or separator).
static enum menu_item menu_item_at(const Menu *m, SDL_FRect rect, float pr, float x, float y) {
    if (x < rect.x || x >= rect.x + rect.w) return MENU_NONE;
    float top = rect.y + SDL_roundf(4.0f * pr);
    for (int i = 0; i < m->row_count; i++) {
        float h = menu_row_h(m, i, pr);
        if (y >= top && y < top + h) return m->rows[i].item;
        top += h;
    }
    return MENU_NONE;
}

// A radio button centered on (cx, cy): a ring, with a dot in it if checked.
static void menu_draw_radio(fz_device *dev, float cx, float cy, float pr, bool checked) {
    constexpr int N = 32;
    float r = 5.5f * pr;
    fz_point ring[N + 1], dot[N + 1];
    for (int k = 0; k <= N; k++) {
        float a = (float)k * 2.0f * SDL_PI_F / (float)N;
        ring[k] = (fz_point){ cx + r * SDL_cosf(a), cy + r * SDL_sinf(a) };
        dot[k]  = (fz_point){ cx + 0.25f * r * SDL_cosf(a), cy + 0.25f * r * SDL_sinf(a) };
    }
    ui_stroke(dev, ring, N + 1, SDL_max(1.0f, 1.25f * pr), checked ? theme.accent : theme.dim);
    if (checked) ui_stroke(dev, dot, N + 1, 0.5f * r, theme.accent); // a disc of radius r / 2
}

static void menu_render(Menu *m, SDL_Renderer *renderer, int w, int h, float pr) {
    fz_context *ctx = ui.ctx;
    float size   = MENU_FONT_PX * pr;
    float pad    = SDL_roundf(12.0f * pr);
    float indent = SDL_roundf(MENU_INDENT_PX * pr);
    int   line   = SDL_max(1, (int)pr);

    fz_pixmap *pix = nullptr;
    fz_device *dev = nullptr;
    fz_var(pix);
    fz_var(dev);
    fz_try(ctx) {
        pix = fz_new_pixmap(ctx, fz_device_rgb(ctx), w, h, nullptr, 0);
        pixmap_fill_rect(pix, 0, 0, w, h, theme.border);
        pixmap_fill_rect(pix, line, line, w - 2 * line, h - 2 * line, theme.panel);
        float top = SDL_roundf(4.0f * pr);
        for (int i = 0; i < m->row_count; i++) {
            float row_h = menu_row_h(m, i, pr);
            if (m->rows[i].kind == MENU_ROW_SEPARATOR) {
                pixmap_fill_rect(pix, line, (int)(top + row_h / 2.0f), w - 2 * line, line, theme.border);
            } else if (m->rows[i].item == m->hover && menu_item_enabled(m, m->hover)) {
                pixmap_fill_rect(pix, line, (int)top, w - 2 * line, (int)row_h, theme.selected);
            }
            top += row_h;
        }
        dev = fz_new_draw_device(ctx, fz_identity, pix);
        top = SDL_roundf(4.0f * pr);
        for (int i = 0; i < m->row_count; i++) {
            const MenuRow *row = &m->rows[i];
            float row_h = menu_row_h(m, i, pr);
            float baseline = top + row_h * 0.5f + size * 0.35f;
            float x = pad;
            uint32_t color = theme.text;
            switch (row->kind) {
            case MENU_ROW_SEPARATOR: break;
            case MENU_ROW_HEADING:   color = theme.dim; break;
            case MENU_ROW_ITEM:      color = row->disabled ? theme.dim : theme.text; break;
            case MENU_ROW_RADIO:
                menu_draw_radio(dev, pad + 5.5f * pr, top + row_h * 0.5f, pr, menu_item_checked(row->item));
                x += indent;
                break;
            }
            ui_draw_text(dev, row->label, -1, x, baseline, size, color);
            float keys_w = ui_text_width(row->keys, -1, size);
            ui_draw_text(dev, row->keys, -1, (float)w - pad - keys_w, baseline, size, theme.dim);
            top += row_h;
        }
        fz_close_device(ctx, dev);
        ui_upload(renderer, pix, &m->texture, &m->tex_w, &m->tex_h);
    }
    fz_always(ctx) {
        fz_drop_device(ctx, dev);
        fz_drop_pixmap(ctx, pix);
    }
    fz_catch(ctx) {
        fprintf(stderr, "error: could not draw menu: %s\n", fz_caught_message(ctx));
        fz_ignore_error(ctx); // reported above; tells mupdf it's handled
    }
}

static void menu_draw(Menu *m, SDL_Renderer *renderer, SDL_FRect rect, float pr) {
    int w = (int)rect.w, h = (int)rect.h;
    if (w < 1 || h < 1) return;
    char key[sizeof(m->drawn)];
    snprintf(key, sizeof(key), "%d %d %d %.3f %u %d %d %d", w, h, m->hover, pr, m->version, theme.dark,
             theme_ui_mode, theme_doc_mode);
    if (strcmp(key, m->drawn) != 0 || !m->texture) {
        menu_render(m, renderer, w, h, pr);
        memcpy(m->drawn, key, sizeof(key));
    }
    if (!m->texture) return;
    SDL_Rect dst = { (int)rect.x, (int)rect.y, w, h };
    draw_texture(renderer, m->texture, dst);
}
