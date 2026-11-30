// The toolbar's menu (the ≡ button at its right end). #included from
// main.c (after toolbar.c).
//
// Click the button to open it, click an entry to run it; Esc or a click
// anywhere else closes it. Entries that need a document are dimmed in a
// tab without one. The theme entries are two radio groups under headings
// (see theme.c); main.c applies a pick.

constexpr float MENU_FONT_PX = 13.0f; // logical pixels
constexpr float MENU_ROW_PX  = 28.0f; // logical pixels
constexpr float MENU_SEP_PX  = 9.0f;  // logical pixels, a separator row
constexpr float MENU_INDENT_PX = 22.0f; // logical pixels, radio entries' labels

enum menu_item : int {
    MENU_NONE = -1,
    MENU_PROPERTIES,
    MENU_UI_AUTO, MENU_UI_LIGHT, MENU_UI_DARK,    // in theme_mode order
    MENU_DOC_AUTO, MENU_DOC_LIGHT, MENU_DOC_DARK, // same
};

enum menu_row_kind : int {
    MENU_ROW_ITEM,
    MENU_ROW_RADIO,
    MENU_ROW_HEADING,
    MENU_ROW_SEPARATOR,
};

static const struct {
    enum menu_row_kind kind;
    enum menu_item     item;  // for ITEM and RADIO
    const char        *label;
    const char        *keys;  // shortcut, shown dimmed on the right
} MENU_ROWS[] = {
    { MENU_ROW_ITEM,      MENU_PROPERTIES, "Document properties", "Ctrl+D" },
    { MENU_ROW_SEPARATOR, MENU_NONE,       "",                    "" },
    { MENU_ROW_HEADING,   MENU_NONE,       "Interface theme",     "" },
    { MENU_ROW_RADIO,     MENU_UI_AUTO,    "Auto",                "" },
    { MENU_ROW_RADIO,     MENU_UI_LIGHT,   "Light",               "" },
    { MENU_ROW_RADIO,     MENU_UI_DARK,    "Dark",                "" },
    { MENU_ROW_SEPARATOR, MENU_NONE,       "",                    "" },
    { MENU_ROW_HEADING,   MENU_NONE,       "Document theme",      "I" },
    { MENU_ROW_RADIO,     MENU_DOC_AUTO,   "Auto",                "" },
    { MENU_ROW_RADIO,     MENU_DOC_LIGHT,  "Light",               "" },
    { MENU_ROW_RADIO,     MENU_DOC_DARK,   "Dark",                "" },
};
constexpr int MENU_ROW_COUNT = (int)SDL_arraysize(MENU_ROWS);

typedef struct {
    bool open;
    enum menu_item hover; // entry under the mouse, or MENU_NONE

    SDL_Texture *texture;
    int  tex_w, tex_h;
    char drawn[64];
} Menu;

// Whether `item` can be picked now.
static bool menu_item_enabled(enum menu_item item, bool has_doc) {
    return item != MENU_NONE && (item != MENU_PROPERTIES || has_doc);
}

// Whether radio entry `item` is the current choice.
static bool menu_item_checked(enum menu_item item) {
    if (item >= MENU_UI_AUTO && item <= MENU_UI_DARK)   return theme_ui_mode  == (enum theme_mode)(item - MENU_UI_AUTO);
    if (item >= MENU_DOC_AUTO && item <= MENU_DOC_DARK) return theme_doc_mode == (enum theme_mode)(item - MENU_DOC_AUTO);
    return false;
}

static float menu_row_h(int i, float pr) {
    return SDL_roundf((MENU_ROWS[i].kind == MENU_ROW_SEPARATOR ? MENU_SEP_PX : MENU_ROW_PX) * pr);
}

// Where the open menu is, in output pixels: under `button`, its right
// edge lined up with the button's.
static SDL_FRect menu_rect(SDL_FRect button, float pr) {
    float size = MENU_FONT_PX * pr, pad = SDL_roundf(12.0f * pr);
    float w = 0.0f, h = 2.0f * SDL_roundf(4.0f * pr);
    for (int i = 0; i < MENU_ROW_COUNT; i++) {
        float indent = MENU_ROWS[i].kind == MENU_ROW_RADIO ? SDL_roundf(MENU_INDENT_PX * pr) : 0.0f;
        float row = indent + ui_text_width(MENU_ROWS[i].label, -1, size) + SDL_roundf(32.0f * pr) +
                    ui_text_width(MENU_ROWS[i].keys, -1, size);
        w = SDL_max(w, row);
        h += menu_row_h(i, pr);
    }
    w = SDL_ceilf(w + 2.0f * pad);
    return (SDL_FRect){ button.x + button.w - w, button.y + button.h + SDL_roundf(4.0f * pr), w, h };
}

// The entry at (x, y), or MENU_NONE (also on a heading or separator).
static enum menu_item menu_item_at(SDL_FRect rect, float pr, float x, float y) {
    if (x < rect.x || x >= rect.x + rect.w) return MENU_NONE;
    float top = rect.y + SDL_roundf(4.0f * pr);
    for (int i = 0; i < MENU_ROW_COUNT; i++) {
        float h = menu_row_h(i, pr);
        if (y >= top && y < top + h) return MENU_ROWS[i].item;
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

static void menu_render(Menu *m, SDL_Renderer *renderer, int w, int h, float pr, bool has_doc) {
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
        for (int i = 0; i < MENU_ROW_COUNT; i++) {
            float row_h = menu_row_h(i, pr);
            if (MENU_ROWS[i].kind == MENU_ROW_SEPARATOR) {
                pixmap_fill_rect(pix, line, (int)(top + row_h / 2.0f), w - 2 * line, line, theme.border);
            } else if (MENU_ROWS[i].item == m->hover && menu_item_enabled(m->hover, has_doc)) {
                pixmap_fill_rect(pix, line, (int)top, w - 2 * line, (int)row_h, theme.selected);
            }
            top += row_h;
        }
        dev = fz_new_draw_device(ctx, fz_identity, pix);
        top = SDL_roundf(4.0f * pr);
        for (int i = 0; i < MENU_ROW_COUNT; i++) {
            float row_h = menu_row_h(i, pr);
            float baseline = top + row_h * 0.5f + size * 0.35f;
            float x = pad;
            uint32_t color = theme.text;
            switch (MENU_ROWS[i].kind) {
            case MENU_ROW_SEPARATOR: break;
            case MENU_ROW_HEADING:   color = theme.dim; break;
            case MENU_ROW_ITEM:      color = menu_item_enabled(MENU_ROWS[i].item, has_doc) ? theme.text : theme.dim; break;
            case MENU_ROW_RADIO:
                menu_draw_radio(dev, pad + 5.5f * pr, top + row_h * 0.5f, pr, menu_item_checked(MENU_ROWS[i].item));
                x += indent;
                break;
            }
            ui_draw_text(dev, MENU_ROWS[i].label, -1, x, baseline, size, color);
            float keys_w = ui_text_width(MENU_ROWS[i].keys, -1, size);
            ui_draw_text(dev, MENU_ROWS[i].keys, -1, (float)w - pad - keys_w, baseline, size, theme.dim);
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

static void menu_draw(Menu *m, SDL_Renderer *renderer, SDL_FRect rect, float pr, bool has_doc) {
    int w = (int)rect.w, h = (int)rect.h;
    if (w < 1 || h < 1) return;
    char key[sizeof(m->drawn)];
    snprintf(key, sizeof(key), "%d %d %d %.3f %d %d %d %d", w, h, m->hover, pr, has_doc, theme.dark,
             theme_ui_mode, theme_doc_mode);
    if (strcmp(key, m->drawn) != 0 || !m->texture) {
        menu_render(m, renderer, w, h, pr, has_doc);
        memcpy(m->drawn, key, sizeof(key));
    }
    if (!m->texture) return;
    SDL_Rect dst = { (int)rect.x, (int)rect.y, w, h };
    draw_texture(renderer, m->texture, dst);
}
