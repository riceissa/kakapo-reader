// What a pane shows for a document that's missing: one from the last
// session that can't be opened now (see Reader.missing). #included from
// main.c.
//
// A box in the middle of the pane: which file, why it didn't open, and
// what to do about it.

typedef struct {
    SDL_Texture *texture;
    int  tex_w, tex_h;
    char drawn[PATH_MAX + 768]; // key: size, scale, theme and the text
} MissingNote;

static void missing_note_draw(MissingNote *n, SDL_Renderer *renderer, const Reader *r, SDL_Rect area, float pr) {
    const char *slash = strrchr(r->path, '/');
    char title[PATH_MAX + 32];
    snprintf(title, sizeof(title), "Can't open %s", slash ? slash + 1 : r->path);
    // MuPDF says "cannot open <path>: <reason>"; the path is on a line of
    // its own already, so just the reason.
    const char *reason = r->error;
    const char *at = strstr(r->error, r->path);
    size_t path_len = strlen(r->path);
    if (at && strncmp(at + path_len, ": ", 2) == 0) reason = at + path_len + 2;
    const char *lines[] = {
        title,
        r->path,
        reason,
        "Plug in its drive or put the file back, then press Ctrl+R or F5.",
        "Ctrl+W closes it.",
    };
    constexpr int LINE_COUNT = (int)(sizeof(lines) / sizeof(lines[0]));
    float title_size = 16.0f * pr, size = 13.0f * pr;
    float pad = SDL_roundf(16.0f * pr), gap = SDL_roundf(8.0f * pr);
    float line_h = SDL_roundf(20.0f * pr);
    int line = SDL_max(1, (int)pr);

    // As wide as the widest line, but no wider than the pane.
    float max_text_w = (float)area.w - 2.0f * pad - 2.0f * SDL_roundf(12.0f * pr);
    if (max_text_w < 1.0f) return;
    char text[LINE_COUNT][PATH_MAX];
    float text_w = 0.0f;
    for (int i = 0; i < LINE_COUNT; i++) {
        float s = i == 0 ? title_size : size;
        ui_ellipsize(text[i], sizeof(text[i]), lines[i], max_text_w, s);
        text_w = SDL_max(text_w, ui_text_width(text[i], -1, s));
    }
    int w = (int)SDL_ceilf(text_w + 2.0f * pad);
    int h = (int)(2.0f * pad + 24.0f * pr + gap + (float)(LINE_COUNT - 1) * line_h);
    if (w < 1 || h < 1 || h > area.h) return;

    char key[sizeof(n->drawn)];
    snprintf(key, sizeof(key), "%d %d %.3f %d %d %s|%s", w, h, pr, theme.dark, (int)theme.skin, r->error, r->path);
    if (strcmp(key, n->drawn) != 0 || !n->texture) {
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
            float y = pad + 18.0f * pr; // the title's baseline
            ui_draw_text(dev, text[0], -1, pad, y, title_size, theme.text);
            y += gap;
            for (int i = 1; i < LINE_COUNT; i++) {
                y += line_h;
                // The file and the reason are details; what to do is the point.
                ui_draw_text(dev, text[i], -1, pad, y, size, i <= 2 ? theme.dim : theme.text);
            }
            fz_close_device(ctx, dev);
            ui_upload(renderer, pix, &n->texture, &n->tex_w, &n->tex_h);
            memcpy(n->drawn, key, sizeof(key));
        }
        fz_always(ctx) {
            fz_drop_device(ctx, dev);
            fz_drop_pixmap(ctx, pix);
        }
        fz_catch(ctx) {
            fprintf(stderr, "error: could not draw the missing document's note: %s\n", fz_caught_message(ctx));
            fz_ignore_error(ctx); // reported above; tells mupdf it's handled
        }
    }
    if (!n->texture) return;
    SDL_Rect dst = { area.x + (area.w - n->tex_w) / 2, area.y + (area.h - n->tex_h) / 3, n->tex_w, n->tex_h };
    draw_texture(renderer, n->texture, dst);
}
