// What a pane shows for a document that's missing: one from the last
// session that can't be opened now (see Reader.missing). #included from
// main.c.
//
// A box in the middle of the pane: which file, why it didn't open, and
// what to do about it.

static const char *history_host(const char *path); // history.c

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
    // What to do in each case the reader can't tell apart. A line starting
    // with "• " is a bullet, one with "  " goes on from the one above.
    const char *gone[] = {
        title,
        r->path,
        reason,
        "• On an external drive? Plug it in, then press Ctrl+R or F5.",
        "• Renamed or moved? Put it back and press Ctrl+R or F5,",
        "  or open it from where it is now with Ctrl+O.",
        "• Deleted? Ctrl+W closes it.",
    };
    // In a Flatpak, a file opened from the file manager is only lent to the
    // reader until logout (see history.c), so that's the likely reason, but
    // the sandbox can't tell. Ctrl+R opens the picker in the file's folder
    // (file_picker_regrant), which also finds one renamed or moved.
    const char *host = history_host(r->path);
    const char *lent[] = {
        title,
        host,
        "• Opened from the file manager? Access to it ends when you log out.",
        "  Press Ctrl+R or F5 and pick it again.",
        "• On an external drive? Plug it in, then press Ctrl+R or F5.",
        "• Renamed or moved? Press Ctrl+R or F5 and find it from its old folder.",
        "• Deleted? Ctrl+W closes it.",
    };
    const char **lines = host ? lent : gone;
    const int  count = host ? (int)SDL_arraysize(lent) : (int)SDL_arraysize(gone);
    const int  dim   = host ? 1 : 2; // lines 1 to dim are details (the file, the reason); the rest, what to do
    constexpr int MAX_LINES = 8;
    static_assert(SDL_arraysize(lent) <= MAX_LINES && SDL_arraysize(gone) <= MAX_LINES);
    float title_size = 16.0f * pr, size = 13.0f * pr;
    float pad = SDL_roundf(16.0f * pr), gap = SDL_roundf(8.0f * pr);
    float line_h = SDL_roundf(20.0f * pr);
    float indent = ui_text_width("• ", -1, size);
    int line = SDL_max(1, (int)pr);

    // As wide as the widest line, but no wider than the pane.
    float max_text_w = (float)area.w - 2.0f * pad - 2.0f * SDL_roundf(12.0f * pr);
    if (max_text_w < 1.0f + indent) return;
    char text[MAX_LINES][PATH_MAX];
    float text_x[MAX_LINES] = {}; // past the bullet, for bulleted lines and their continuations
    float text_w = 0.0f;
    for (int i = 0; i < count; i++) {
        float s = i == 0 ? title_size : size;
        const char *t = lines[i];
        if (strncmp(t, "• ", strlen("• ")) == 0) t += strlen("• "), text_x[i] = indent;
        else if (strncmp(t, "  ", 2) == 0)       t += 2, text_x[i] = indent;
        ui_ellipsize(text[i], sizeof(text[i]), t, max_text_w - text_x[i], s);
        text_w = SDL_max(text_w, text_x[i] + ui_text_width(text[i], -1, s));
    }
    int w = (int)SDL_ceilf(text_w + 2.0f * pad);
    int h = (int)(2.0f * pad + 24.0f * pr + gap + (float)(count - 1) * line_h + gap); // (a gap before the list)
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
            for (int i = 1; i < count; i++) {
                y += line_h;
                if (i == dim + 1) y += gap; // the list
                // The file and the reason are details; what to do is the point.
                uint32_t color = i <= dim ? theme.dim : theme.text;
                if (strncmp(lines[i], "• ", strlen("• ")) == 0) ui_draw_text(dev, "•", -1, pad, y, size, theme.dim);
                ui_draw_text(dev, text[i], -1, pad + text_x[i], y, size, color);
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
