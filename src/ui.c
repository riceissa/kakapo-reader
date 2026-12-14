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

// Colors come from the current theme (theme.c).

static void set_draw_color(SDL_Renderer *renderer, uint32_t rgb) {
    SDL_SetRenderDrawColor(renderer, (rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF, 255);
}

static void ui_init(void) {
    if (ui.ctx) return;
    ui.ctx = fz_new_context(nullptr, nullptr, FZ_STORE_DEFAULT);
    register_document_handlers(ui.ctx); // for fz_recognize_document: the open dialog lists what opens
    prefer_japanese_kanji(ui.ctx);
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

// The background of the row under the mouse in the open dialog's and the
// palette's lists: the panel's, a little towards the text's color. Fainter
// than theme.selected and without its hue, as it isn't the selected row.
static uint32_t ui_hover_color(void) {
    uint32_t color = 0;
    for (int shift = 0; shift <= 16; shift += 8) {
        int panel = (theme.panel >> shift) & 0xFF, text = (theme.text >> shift) & 0xFF;
        color |= (uint32_t)(panel + (text - panel) * 8 / 100) << shift;
    }
    return color;
}

// How many rows a turn of the wheel by `dy` scrolls those lists: 3 a notch.
// `rest` keeps the part of a row left over, for the small fractions of a
// notch touchpads send.
static int ui_wheel_rows(float *rest, float dy) {
    *rest -= dy * 3.0f;
    int rows = (int)*rest;
    *rest -= (float)rows;
    return rows;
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

// Stroke a line through n points (an open path), `width` pixels wide.
static void ui_stroke(fz_device *dev, const fz_point *pts, int n, float width, uint32_t rgb) {
    fz_context *ctx = ui.ctx;
    float color[3] = { ((rgb >> 16) & 0xFF) / 255.0f, ((rgb >> 8) & 0xFF) / 255.0f, (rgb & 0xFF) / 255.0f };
    fz_path *path = fz_new_path(ctx);
    fz_moveto(ctx, path, pts[0].x, pts[0].y);
    for (int i = 1; i < n; i++) fz_lineto(ctx, path, pts[i].x, pts[i].y);
    fz_stroke_state stroke = fz_default_stroke_state;
    stroke.linewidth = width;
    stroke.start_cap = stroke.end_cap = FZ_LINECAP_ROUND;
    stroke.linejoin = FZ_LINEJOIN_ROUND;
    fz_stroke_path(ctx, dev, path, &stroke, fz_identity, fz_device_rgb(ctx), color, 1.0f, fz_default_color_params);
    fz_drop_path(ctx, path);
}

// Draw an SVG picture fitted into `r` (keeping its shape, at the top
// left), `alpha` opaque. Straight through MuPDF's SVG parser, not its SVG
// document handler: documents don't get that one (security audit F1).
static void ui_draw_svg(fz_device *dev, const char *svg, fz_rect where, float alpha) {
    fz_context *ctx = ui.ctx;
    const fz_rect r = where;
    fz_buffer       *buf  = nullptr;
    fz_display_list *list = nullptr;
    fz_var(buf);
    fz_var(list);
    fz_try(ctx) {
        buf = fz_new_buffer_from_copied_data(ctx, (const unsigned char *)svg, strlen(svg)); // the parser terminates it
        float w = 0, h = 0;
        list = fz_new_display_list_from_svg(ctx, buf, nullptr, nullptr, &w, &h);
        float s = SDL_min((r.x1 - r.x0) / w, (r.y1 - r.y0) / h);
        fz_matrix m = fz_concat(fz_scale(s, s), fz_translate(r.x0, r.y0));
        if (alpha < 1.0f) fz_begin_group(ctx, dev, r, nullptr, 0, 0, FZ_BLEND_NORMAL, alpha);
        fz_run_display_list(ctx, list, dev, m, fz_infinite_rect, nullptr);
        if (alpha < 1.0f) fz_end_group(ctx, dev);
    }
    fz_always(ctx) {
        fz_drop_display_list(ctx, list);
        fz_drop_buffer(ctx, buf);
    }
    fz_catch(ctx) {
        fprintf(stderr, "error: could not draw a picture: %s\n", fz_caught_message(ctx));
        fz_ignore_error(ctx);
    }
}

// Where the focused text box is, so the input method (a Japanese IME, say)
// puts its candidate window by it instead of at the window's corner. Each
// frame starts with no box; the box with keyboard focus says where it is
// as it's drawn (in output pixels), and ui_ime_sync tells SDL if that
// changed. Boxes are drawn in the order their keyboard focus goes
// (toolbar, then the panels over it), so the last one drawn wins.
typedef struct {
    bool     set;
    SDL_Rect box;   // the text box, output pixels
    int      caret; // the caret's x from box.x, output pixels
} ImeArea;

static ImeArea ime_area, ime_area_told;

// The text the input method is composing (kana not yet converted, say),
// from SDL_EVENT_TEXT_EDITING. It's in no box until the IME commits it
// (SDL_EVENT_TEXT_INPUT, typed in as usual); until then the focused box
// only shows it at its caret, underlined, as other programs do.
static struct {
    char text[512];
    int  cursor; // the IME's cursor in text, a byte offset
} ime_edit;

static bool ui_ime_composing(void) {
    return ime_edit.text[0] != 0;
}

// An SDL_EVENT_TEXT_EDITING: start is the IME's cursor in UTF-8
// characters, or -1 for none (then it's at the end).
static void ui_ime_edit(const char *text, int start) {
    int len = (int)strlen(text);
    if (len >= (int)sizeof(ime_edit.text)) {
        len = (int)sizeof(ime_edit.text) - 1;
        while (len > 0 && (text[len] & 0xC0) == 0x80) len--; // don't split a UTF-8 sequence
    }
    memcpy(ime_edit.text, text, len);
    ime_edit.text[len] = 0;
    int at = 0;
    if (start < 0) at = len;
    else for (int n = 0; at < len && n < start; n++) {
        at++;
        while (at < len && (ime_edit.text[at] & 0xC0) == 0x80) at++;
    }
    ime_edit.cursor = at;
}

// Underline composing text that's drawn from x0 to x1 (baseline y).
static void ui_ime_underline(fz_device *dev, float x0, float x1, float y, float size, float pr) {
    float uy = y + SDL_roundf(size * 0.18f);
    ui_stroke(dev, (fz_point[]){ { x0, uy }, { x1, uy } }, 2, SDL_max(1.0f, SDL_roundf(pr)), theme.text);
}

// Draw the composing text with its left end at x (baseline y), underlined.
// Returns the x after it.
static float ui_draw_ime_edit(fz_device *dev, float x, float y, float size, float pr) {
    float end = ui_draw_text(dev, ime_edit.text, -1, x, y, size, theme.text);
    ui_ime_underline(dev, x, end, y, size, pr);
    return end;
}

static void ui_ime_area(SDL_Rect box, int caret) {
    ime_area = (ImeArea){ .set = true, .box = box, .caret = caret };
}

static void ui_ime_sync(SDL_Window *window, float pr) {
    ImeArea a = ime_area, b = ime_area_told;
    if (a.set == b.set && a.caret == b.caret && a.box.x == b.box.x && a.box.y == b.box.y && a.box.w == b.box.w &&
        a.box.h == b.box.h) return;
    ime_area_told = ime_area;
    // The focus went from the box being typed in (to another box, or to
    // none): what was being composed there is dropped, not carried along.
    // The empty edit event clears it here and gets a frame without it.
    if (b.set && (!a.set || a.box.x != b.box.x || a.box.y != b.box.y) && ui_ime_composing()) {
        SDL_ClearComposition(window);
        SDL_PushEvent(&(SDL_Event){ .edit = { .type = SDL_EVENT_TEXT_EDITING, .text = "", .start = -1, .length = -1 } });
    }
    if (!ime_area.set) {
        SDL_SetTextInputArea(window, nullptr, 0);
        return;
    }
    // SDL wants window coordinates (points), not output pixels.
    SDL_Rect r = {
        (int)SDL_floorf((float)ime_area.box.x / pr), (int)SDL_floorf((float)ime_area.box.y / pr),
        (int)SDL_ceilf((float)ime_area.box.w / pr), (int)SDL_ceilf((float)ime_area.box.h / pr),
    };
    SDL_SetTextInputArea(window, &r, (int)SDL_roundf((float)ime_area.caret / pr));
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
