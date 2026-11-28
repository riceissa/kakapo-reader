// Tab bar across the top of the window. #included from main.c.
// Only shown when more than one tab is open.

constexpr float TAB_BAR_H_PX = 30.0f;  // logical pixels
constexpr float TAB_MAX_W_PX = 220.0f; // logical pixels
constexpr float TAB_FONT_PX  = 13.0f;  // logical pixels

typedef struct {
    SDL_Texture *texture;
    int  tex_w, tex_h;
    bool dirty; // set by main whenever tabs open, close, switch or change document
} TabBar;

static int tab_bar_height(float pr) {
    return (int)SDL_roundf(TAB_BAR_H_PX * pr);
}

static float tab_width(int out_w, float pr, int count) {
    return SDL_min(TAB_MAX_W_PX * pr, (float)out_w / (float)count);
}

// Which tab is at x (output pixels), or -1.
static int tab_bar_hit(int out_w, float pr, int count, float x) {
    if (count <= 0 || x < 0.0f) return -1;
    int i = (int)(x / tab_width(out_w, pr, count));
    return i < count ? i : -1;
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
        pixmap_fill_rect(pix, 0, 0, w, h, UI_COLOR_BG_DARK);
        pixmap_fill_rect(pix, 0, h - line, w, line, UI_COLOR_BORDER); // bottom edge
        for (int i = 0; i < count; i++) {
            int x = (int)(i * tab_w);
            if (i == active) {
                // The active tab sits "on top of" the bottom edge.
                pixmap_fill_rect(pix, x, 0, (int)tab_w, h, UI_COLOR_BG);
                pixmap_fill_rect(pix, x, 0, (int)tab_w, 2 * line, UI_COLOR_DIR);
            }
            pixmap_fill_rect(pix, x + (int)tab_w - line, (int)(h * 0.2f), line, (int)(h * 0.6f), UI_COLOR_BORDER);
        }

        dev = fz_new_draw_device(ctx, fz_identity, pix);
        for (int i = 0; i < count; i++) {
            char label[PATH_MAX];
            ui_ellipsize(label, sizeof(label), titles[i], tab_w - 2.0f * pad, size);
            ui_draw_text(dev, label, -1, i * tab_w + pad, (float)h * 0.5f + size * 0.35f, size,
                         i == active ? UI_COLOR_TEXT : UI_COLOR_DIM);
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
    SDL_RenderCopy(renderer, bar->texture, nullptr, &dst);
}
