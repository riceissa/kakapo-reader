// Shared UI drawing helpers. #included from main.c.
//
// UI panels (open dialog, tab bar) are drawn into a mupdf pixmap, rectangles
// written directly and text through mupdf's draw device with its built-in
// Helvetica, then uploaded as a texture. UI drawing has its own mupdf
// context so it doesn't depend on any document's (those come and go).

typedef struct {
    fz_context *ctx;
    fz_font    *font;
} Ui;

static Ui ui;

constexpr uint32_t UI_COLOR_BG        = 0x2B2B2B;
constexpr uint32_t UI_COLOR_BG_DARK   = 0x1E1E1E;
constexpr uint32_t UI_COLOR_BORDER    = 0x5A5A5A;
constexpr uint32_t UI_COLOR_TEXT      = 0xE6E6E6;
constexpr uint32_t UI_COLOR_INVALID   = 0xFF5555;
constexpr uint32_t UI_COLOR_DIR       = 0x8AB4F8;
constexpr uint32_t UI_COLOR_DIM       = 0x8A8A8A;
constexpr uint32_t UI_COLOR_SELECTED  = 0x2F4F7F;

static void ui_init(void) {
    if (ui.ctx) return;
    ui.ctx = fz_new_context(nullptr, nullptr, FZ_STORE_DEFAULT);
    fz_register_document_handlers(ui.ctx); // for fz_recognize_document
    ui.font = fz_new_base14_font(ui.ctx, "Helvetica");
}

static void pixmap_fill_rect(fz_pixmap *pix, int x, int y, int w, int h, uint32_t rgb) {
    int x0 = SDL_max(x, 0), y0 = SDL_max(y, 0);
    int x1 = SDL_min(x + w, pix->w), y1 = SDL_min(y + h, pix->h);
    for (int py = y0; py < y1; py++) {
        unsigned char *p = pix->samples + py * pix->stride + x0 * pix->n;
        for (int px = x0; px < x1; px++, p += pix->n) {
            p[0] = (rgb >> 16) & 0xFF;
            p[1] = (rgb >> 8) & 0xFF;
            p[2] = rgb & 0xFF;
        }
    }
}

// Copy `len` bytes of `s` (all of it if len < 0) into a terminated buffer.
static void ui_copy_text(char *buf, size_t size, const char *s, int len) {
    if (len < 0) len = (int)strlen(s);
    if (len >= (int)size) len = (int)size - 1;
    memcpy(buf, s, len);
    buf[len] = 0;
}

static float ui_text_width(const char *s, int len, float size) {
    char buf[PATH_MAX];
    ui_copy_text(buf, sizeof(buf), s, len);
    fz_matrix end = fz_measure_string(ui.ctx, ui.font, fz_scale(size, -size), buf, 0, 0, FZ_BIDI_LTR, FZ_LANG_UNSET);
    return end.e;
}

// Draw `len` bytes of `s` with its baseline at (x, y). Returns the x after it.
static float ui_draw_text(fz_device *dev, const char *s, int len, float x, float y, float size, uint32_t rgb) {
    char buf[PATH_MAX];
    ui_copy_text(buf, sizeof(buf), s, len);

    fz_context *ctx = ui.ctx;
    float color[3] = { ((rgb >> 16) & 0xFF) / 255.0f, ((rgb >> 8) & 0xFF) / 255.0f, (rgb & 0xFF) / 255.0f };
    fz_text *text = fz_new_text(ctx);
    fz_matrix end = fz_show_string(ctx, text, ui.font, fz_make_matrix(size, 0, 0, -size, x, y), buf, 0, 0, FZ_BIDI_LTR, FZ_LANG_UNSET);
    fz_fill_text(ctx, dev, text, fz_identity, fz_device_rgb(ctx), color, 1.0f, fz_default_color_params);
    fz_drop_text(ctx, text);
    return end.e;
}

// Write `s` into `out`, cut short with "…" if it's wider than max_w.
static void ui_ellipsize(char *out, size_t out_size, const char *s, float max_w, float size) {
    ui_copy_text(out, out_size, s, -1);
    if (ui_text_width(out, -1, size) <= max_w) return;

    static const char ELLIPSIS[] = "\xE2\x80\xA6"; // U+2026
    int len = (int)strlen(out);
    while (len > 0) {
        len--;
        while (len > 0 && (out[len] & 0xC0) == 0x80) len--; // don't split a UTF-8 sequence
        char buf[PATH_MAX];
        snprintf(buf, sizeof(buf), "%.*s%s", len, out, ELLIPSIS);
        if (ui_text_width(buf, -1, size) <= max_w || len == 0) {
            ui_copy_text(out, out_size, buf, -1);
            return;
        }
    }
}

// Upload an RGB pixmap into *texture, (re)creating it if the size changed.
static void ui_upload(SDL_Renderer *renderer, fz_pixmap *pix, SDL_Texture **texture, int *tex_w, int *tex_h) {
    if (!*texture || *tex_w != pix->w || *tex_h != pix->h) {
        if (*texture) SDL_DestroyTexture(*texture);
        *texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STATIC, pix->w, pix->h);
        *tex_w = pix->w;
        *tex_h = pix->h;
    }
    if (*texture) SDL_UpdateTexture(*texture, nullptr, pix->samples, (int)pix->stride);
}
