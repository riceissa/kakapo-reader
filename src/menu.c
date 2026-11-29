// The toolbar's menu (the ≡ button at its right end). #included from
// main.c (after toolbar.c).
//
// Click the button to open it, click an entry to run it; Esc or a click
// anywhere else closes it. Entries that need a document are dimmed in a
// tab without one.

constexpr float MENU_FONT_PX = 13.0f; // logical pixels
constexpr float MENU_ROW_PX  = 28.0f; // logical pixels

enum menu_item : int {
    MENU_PROPERTIES,
    MENU_ITEM_COUNT,
};

static const struct {
    const char *label;
    const char *keys; // shortcut, shown dimmed on the right
} MENU_ITEMS[MENU_ITEM_COUNT] = {
    [MENU_PROPERTIES] = { "Document properties", "Ctrl+D" },
};

typedef struct {
    bool open;
    int  hover; // entry under the mouse, or -1

    SDL_Texture *texture;
    int  tex_w, tex_h;
    char drawn[64];
} Menu;

// Where the open menu is, in output pixels: under `button`, its right
// edge lined up with the button's.
static SDL_FRect menu_rect(SDL_FRect button, float pr) {
    float size = MENU_FONT_PX * pr, pad = SDL_roundf(12.0f * pr);
    float w = 0.0f;
    for (int i = 0; i < MENU_ITEM_COUNT; i++) {
        float row = ui_text_width(MENU_ITEMS[i].label, -1, size) + SDL_roundf(32.0f * pr) +
                    ui_text_width(MENU_ITEMS[i].keys, -1, size);
        w = SDL_max(w, row);
    }
    w = SDL_ceilf(w + 2.0f * pad);
    float h = MENU_ITEM_COUNT * SDL_roundf(MENU_ROW_PX * pr) + 2.0f * SDL_roundf(4.0f * pr);
    return (SDL_FRect){ button.x + button.w - w, button.y + button.h + SDL_roundf(4.0f * pr), w, h };
}

// The entry at (x, y), or -1.
static int menu_item_at(SDL_FRect rect, float pr, float x, float y) {
    float top = rect.y + SDL_roundf(4.0f * pr), row_h = SDL_roundf(MENU_ROW_PX * pr);
    if (x < rect.x || x >= rect.x + rect.w || y < top) return -1;
    int i = (int)((y - top) / row_h);
    return i < MENU_ITEM_COUNT ? i : -1;
}

static void menu_render(Menu *m, SDL_Renderer *renderer, int w, int h, float pr, bool has_doc) {
    fz_context *ctx = ui.ctx;
    float size  = MENU_FONT_PX * pr;
    float pad   = SDL_roundf(12.0f * pr);
    float top   = SDL_roundf(4.0f * pr);
    float row_h = SDL_roundf(MENU_ROW_PX * pr);
    int   line  = SDL_max(1, (int)pr);

    fz_pixmap *pix = nullptr;
    fz_device *dev = nullptr;
    fz_var(pix);
    fz_var(dev);
    fz_try(ctx) {
        pix = fz_new_pixmap(ctx, fz_device_rgb(ctx), w, h, nullptr, 0);
        pixmap_fill_rect(pix, 0, 0, w, h, theme.border);
        pixmap_fill_rect(pix, line, line, w - 2 * line, h - 2 * line, theme.panel);
        if (m->hover >= 0 && has_doc) {
            pixmap_fill_rect(pix, line, (int)(top + m->hover * row_h), w - 2 * line, (int)row_h, theme.selected);
        }
        dev = fz_new_draw_device(ctx, fz_identity, pix);
        for (int i = 0; i < MENU_ITEM_COUNT; i++) {
            float baseline = top + i * row_h + row_h * 0.5f + size * 0.35f;
            ui_draw_text(dev, MENU_ITEMS[i].label, -1, pad, baseline, size, has_doc ? theme.text : theme.dim);
            float keys_w = ui_text_width(MENU_ITEMS[i].keys, -1, size);
            ui_draw_text(dev, MENU_ITEMS[i].keys, -1, (float)w - pad - keys_w, baseline, size, theme.dim);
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
    snprintf(key, sizeof(key), "%d %d %d %.3f %d %d", w, h, m->hover, pr, has_doc, theme.dark);
    if (strcmp(key, m->drawn) != 0 || !m->texture) {
        menu_render(m, renderer, w, h, pr, has_doc);
        memcpy(m->drawn, key, sizeof(key));
    }
    if (!m->texture) return;
    SDL_Rect dst = { (int)rect.x, (int)rect.y, w, h };
    SDL_RenderCopy(renderer, m->texture, nullptr, &dst);
}
