// Tab bar across the top of the window. #included from main.c.
//
// Click a tab to switch to it; click its X (or middle-click it) to close it.

constexpr float TAB_BAR_H_PX = 30.0f;  // logical pixels
constexpr float TAB_MAX_W_PX = 220.0f; // logical pixels
constexpr float TAB_FONT_PX  = 13.0f;  // logical pixels
constexpr float TAB_CLOSE_PX = 18.0f;  // close button (a square), logical pixels

typedef struct {
    SDL_Texture *texture;
    int  tex_w, tex_h;
    bool dirty;      // set by main whenever tabs open, close, switch or change document
    int  hover_close; // tab whose close button is under the mouse, or -1
} TabBar;

static int tab_bar_height(float pr) {
    return (int)SDL_roundf(TAB_BAR_H_PX * pr);
}

static float tab_width(int out_w, float pr, int count) {
    return SDL_min(TAB_MAX_W_PX * pr, (float)out_w / (float)count);
}

// Tab i's close button, in output pixels: a square at its right end.
static SDL_FRect tab_close_rect(int out_w, float pr, int count, int i) {
    float tab_w = tab_width(out_w, pr, count);
    float size  = SDL_roundf(TAB_CLOSE_PX * pr);
    float h     = (float)tab_bar_height(pr);
    return (SDL_FRect){ SDL_floorf((float)(i + 1) * tab_w) - SDL_roundf(6.0f * pr) - size,
                        SDL_roundf((h - size) / 2.0f), size, size };
}

// Which tab is at (x, y) (output pixels), or -1. *on_close says whether
// that's on its close button.
static int tab_bar_hit(int out_w, float pr, int count, float x, float y, bool *on_close) {
    *on_close = false;
    if (count <= 0 || x < 0.0f) return -1;
    int i = (int)(x / tab_width(out_w, pr, count));
    if (i >= count) return -1;
    SDL_FRect c = tab_close_rect(out_w, pr, count, i);
    *on_close = x >= c.x && x < c.x + c.w && y >= c.y && y < c.y + c.h;
    return i;
}

static void tab_bar_render(TabBar *bar, SDL_Renderer *renderer, int w, int h, float pr,
                           const char **titles, int count, int active) {
    fz_context *ctx = ui.ctx;
    float size  = TAB_FONT_PX * pr;
    float tab_w = tab_width(w, pr, count);
    float pad   = SDL_roundf(10.0f * pr);
    int   line  = SDL_max(1, (int)pr);

    fz_pixmap *pix = nullptr;
    fz_device *dev = nullptr;
    fz_var(pix);
    fz_var(dev);
    fz_try(ctx) {
        pix = fz_new_pixmap(ctx, fz_device_rgb(ctx), w, h, nullptr, 0);
        pixmap_fill_rect(pix, 0, 0, w, h, theme.panel_dark);
        pixmap_fill_rect(pix, 0, h - line, w, line, theme.border); // bottom edge
        for (int i = 0; i < count; i++) {
            int x = (int)(i * tab_w);
            if (i == active) {
                // The active tab sits "on top of" the bottom edge.
                pixmap_fill_rect(pix, x, 0, (int)tab_w, h, theme.panel);
                pixmap_fill_rect(pix, x, 0, (int)tab_w, 2 * line, theme.accent);
            }
            pixmap_fill_rect(pix, x + (int)tab_w - line, (int)(h * 0.2f), line, (int)(h * 0.6f), theme.border);
            if (i == bar->hover_close) {
                SDL_FRect c = tab_close_rect(w, pr, count, i);
                pixmap_fill_rect(pix, (int)c.x, (int)c.y, (int)c.w, (int)c.h, i == active ? theme.panel_dark : theme.border);
            }
        }

        dev = fz_new_draw_device(ctx, fz_identity, pix);
        const char *picture = theme.skin == SKIN_FAIRYTALE ? (theme.dark ? FAIRYTALE_TAB_BAR_DARK : FAIRYTALE_TAB_BAR_LIGHT)
                            : theme.skin == SKIN_TROPICAL  ? (theme.dark ? TROPICAL_TAB_BAR_DARK : TROPICAL_TAB_BAR_LIGHT)
                            : nullptr;
        if (picture) {
            // Right of the tabs, if there's room.
            float dw = 200.0f * pr;
            if ((float)w - (float)count * tab_w >= dw) {
                ui_draw_svg(dev, picture, fz_make_rect((float)w - dw, 0.0f, (float)w, (float)(h - line)), 1.0f);
            }
        }
        for (int i = 0; i < count; i++) {
            SDL_FRect c = tab_close_rect(w, pr, count, i);
            char label[PATH_MAX];
            ui_ellipsize(label, sizeof(label), titles[i], c.x - i * tab_w - pad - SDL_roundf(4.0f * pr), size);
            uint32_t color = i == active ? theme.text : theme.dim;
            ui_draw_text(dev, label, -1, i * tab_w + pad, (float)h * 0.5f + size * 0.35f, size, color);

            // The X: two strokes across the middle of the button.
            float cx = c.x + c.w / 2.0f, cy = c.y + c.h / 2.0f, arm = SDL_roundf(3.5f * pr);
            float stroke = 1.3f * pr;
            ui_stroke(dev, (fz_point[]){ { cx - arm, cy - arm }, { cx + arm, cy + arm } }, 2, stroke, color);
            ui_stroke(dev, (fz_point[]){ { cx - arm, cy + arm }, { cx + arm, cy - arm } }, 2, stroke, color);
        }
        fz_close_device(ctx, dev);
        ui_upload(renderer, pix, &bar->texture, &bar->tex_w, &bar->tex_h);
    }
    fz_always(ctx) {
        fz_drop_device(ctx, dev);
        fz_drop_pixmap(ctx, pix);
    }
    fz_catch(ctx) {
        fprintf(stderr, "error: could not draw tab bar: %s\n", fz_caught_message(ctx));
        fz_ignore_error(ctx); // reported above; tells mupdf it's handled
    }
}

static void tab_bar_draw(TabBar *bar, SDL_Renderer *renderer, int out_w, float pr,
                         const char **titles, int count, int active) {
    int h = tab_bar_height(pr);
    if (out_w < 1 || h < 1) return;
    if (bar->dirty || !bar->texture || bar->tex_w != out_w || bar->tex_h != h) {
        tab_bar_render(bar, renderer, out_w, h, pr, titles, count, active);
        bar->dirty = false;
    }
    if (!bar->texture) return;
    SDL_Rect dst = { 0, 0, out_w, h };
    draw_texture(renderer, bar->texture, dst);
}
