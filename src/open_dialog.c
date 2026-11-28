// Ctrl+O "open file" overlay. #included from main.c.
//
// The input is a path. Everything up to the last '/' is the folder being
// listed; everything after it is a case-insensitive substring filter on the
// names in that folder. Only folders and files mupdf can open are listed.
// The part of the input that isn't a valid path is drawn in red.
//
// Keys:
//   typing, Backspace, Delete, Left/Right, Home/End   edit the input
//   Ctrl+Backspace, Ctrl+W                             delete back to the previous '/'
//   Ctrl+V                                             paste
//   Tab/Down, Shift+Tab/Up                             cycle through matches
//   Enter                                              open the selected match (enter it if it's a folder)
//   Esc                                                close

#include <dirent.h>
#include <strings.h>
#include <sys/stat.h>

constexpr int   OPEN_VISIBLE_ROWS = 12;     // matches shown at once
constexpr float OPEN_FONT_PX      = 15.0f;  // logical pixels
constexpr float OPEN_MAX_WIDTH_PX = 900.0f; // logical pixels

typedef struct {
    char name[256];
    bool is_dir;
} DirEntry;

enum open_action : int {
    OPEN_ACTION_NONE,
    OPEN_ACTION_CLOSE,
    OPEN_ACTION_OPEN_FILE, // path to open is in OpenDialog.result
};

typedef struct {
    bool active;

    // The input, as UTF-8 bytes. caret is a byte offset.
    char input[PATH_MAX];
    int  input_len;
    int  caret;

    // Listing of the folder part of the input, re-read only when it changes.
    char      listed_dir[PATH_MAX];
    bool      listed_ok;
    DirEntry *entries;
    int       entry_count, entry_cap;

    // Indices into entries that match the filter, and which one is selected.
    int *matches;
    int  match_count;
    int  selected;
    int  list_scroll; // first visible match

    int  valid_len;   // bytes of input that form a valid path; the rest is red
    char error[512];  // shown under the list, e.g. when a file fails to open
    char result[PATH_MAX];

    // Rendering. The overlay has its own mupdf context so it doesn't depend
    // on the document's (which is replaced when a new file is opened).
    fz_context  *ctx;
    fz_font     *font;
    SDL_Texture *texture;
    int  tex_w, tex_h;
    bool dirty;
} OpenDialog;

static bool path_is_dir(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool contains_ignoring_case(const char *haystack, const char *needle) {
    size_t n = strlen(needle);
    for (const char *h = haystack; *h; h++) {
        if (strncasecmp(h, needle, n) == 0) return true;
    }
    return n == 0;
}

static int compare_entries(const void *a, const void *b) {
    const DirEntry *x = a, *y = b;
    if (x->is_dir != y->is_dir) return x->is_dir ? -1 : 1; // folders first
    return strcasecmp(x->name, y->name);
}

// Read `dir` into d->entries: sub-folders and documents mupdf recognizes.
static void open_dialog_list_dir(OpenDialog *d, const char *dir) {
    snprintf(d->listed_dir, sizeof(d->listed_dir), "%s", dir);
    d->entry_count = 0;
    d->listed_ok = false;

    DIR *dp = opendir(dir[0] ? dir : ".");
    if (!dp) return;
    d->listed_ok = true;

    struct dirent *de;
    while ((de = readdir(dp))) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        if (strlen(de->d_name) >= sizeof(d->entries[0].name)) continue;

        char full[PATH_MAX];
        snprintf(full, sizeof(full), "%s%s", dir, de->d_name);
        bool is_dir = path_is_dir(full); // follows symlinks, unlike d_type
        if (!is_dir && !fz_recognize_document(d->ctx, de->d_name)) continue;

        if (d->entry_count == d->entry_cap) {
            d->entry_cap = d->entry_cap ? d->entry_cap * 2 : 256;
            d->entries = realloc(d->entries, d->entry_cap * sizeof(*d->entries));
            d->matches = realloc(d->matches, d->entry_cap * sizeof(*d->matches));
        }
        DirEntry *e = &d->entries[d->entry_count++];
        snprintf(e->name, sizeof(e->name), "%s", de->d_name);
        e->is_dir = is_dir;
    }
    closedir(dp);
    qsort(d->entries, d->entry_count, sizeof(*d->entries), compare_entries);
}

// Recompute the listing, matches and valid/red split after the input changed.
static void open_dialog_refresh(OpenDialog *d) {
    d->dirty = true;
    d->selected = 0;
    d->list_scroll = 0;
    d->match_count = 0;
    d->error[0] = 0;

    // Walk the folders in the input one '/' at a time; the first one that
    // isn't a folder ends the valid part.
    const char *last_slash = strrchr(d->input, '/');
    int dir_len = last_slash ? (int)(last_slash - d->input) + 1 : 0;
    d->valid_len = 0;
    for (int i = 0; i < dir_len; i++) {
        if (d->input[i] != '/') continue;
        char prefix[PATH_MAX];
        memcpy(prefix, d->input, i + 1);
        prefix[i + 1] = 0;
        if (!path_is_dir(prefix)) return; // red from valid_len onward, no matches
        d->valid_len = i + 1;
    }

    char dir[PATH_MAX];
    memcpy(dir, d->input, dir_len);
    dir[dir_len] = 0;
    if (!d->listed_ok || strcmp(dir, d->listed_dir) != 0) open_dialog_list_dir(d, dir);

    const char *query = d->input + dir_len;
    bool show_hidden = query[0] == '.';
    for (int i = 0; i < d->entry_count; i++) {
        const char *name = d->entries[i].name;
        if (name[0] == '.' && !show_hidden) continue;
        if (contains_ignoring_case(name, query)) d->matches[d->match_count++] = i;
    }

    // The filter is valid as long as something matches it.
    if (d->match_count > 0 || query[0] == 0) d->valid_len = d->input_len;
}

static void open_dialog_set_input(OpenDialog *d, const char *s) {
    snprintf(d->input, sizeof(d->input), "%s", s);
    d->input_len = (int)strlen(d->input);
    d->caret = d->input_len;
    open_dialog_refresh(d);
}

static void open_dialog_begin(OpenDialog *d, const char *current_doc_path) {
    if (!d->ctx) {
        d->ctx = fz_new_context(nullptr, nullptr, FZ_STORE_DEFAULT);
        fz_register_document_handlers(d->ctx);
        d->font = fz_new_base14_font(d->ctx, "Helvetica");
    }

    // Start in the current document's folder. Only the folder is resolved
    // (to get an absolute path without "..") so that opening a symlinked
    // file starts in the folder it was opened from, not where it points.
    char dir[PATH_MAX] = ".";
    const char *slash = strrchr(current_doc_path, '/');
    if (slash) {
        int n = (int)(slash - current_doc_path);
        if (n == 0) n = 1; // "/file.pdf"
        snprintf(dir, sizeof(dir), "%.*s", n, current_doc_path);
    }
    char resolved[PATH_MAX];
    if (!realpath(dir, resolved)) snprintf(resolved, sizeof(resolved), "%s", dir);
    size_t len = strlen(resolved);
    if (len + 1 < sizeof(resolved) && (len == 0 || resolved[len - 1] != '/')) {
        resolved[len] = '/';
        resolved[len + 1] = 0;
    }

    d->listed_ok = false; // the folder may have changed since last time
    open_dialog_set_input(d, resolved);
    d->active = true;
    SDL_StartTextInput();
}

static void open_dialog_end(OpenDialog *d) {
    d->active = false;
    SDL_StopTextInput();
}

static void open_dialog_insert(OpenDialog *d, const char *s) {
    int n = 0;
    while (s[n] && s[n] != '\n' && s[n] != '\r') n++; // paste: first line only
    if (n == 0 || d->input_len + n >= (int)sizeof(d->input)) return;
    memmove(d->input + d->caret + n, d->input + d->caret, d->input_len - d->caret + 1);
    memcpy(d->input + d->caret, s, n);
    d->input_len += n;
    d->caret += n;
    open_dialog_refresh(d);
}

static void open_dialog_delete_range(OpenDialog *d, int from, int to) {
    if (from >= to) return;
    memmove(d->input + from, d->input + to, d->input_len - to + 1);
    d->input_len -= to - from;
    d->caret = from;
    open_dialog_refresh(d);
}

// Byte offset of the previous/next UTF-8 code point from `i`.
static int utf8_prev(const char *s, int i) {
    if (i > 0) i--;
    while (i > 0 && (s[i] & 0xC0) == 0x80) i--;
    return i;
}
static int utf8_next(const char *s, int len, int i) {
    if (i < len) i++;
    while (i < len && (s[i] & 0xC0) == 0x80) i++;
    return i;
}

static void open_dialog_move_selection(OpenDialog *d, int delta) {
    if (d->match_count == 0) return;
    d->selected = (d->selected + delta + d->match_count) % d->match_count;
    if (d->selected < d->list_scroll) d->list_scroll = d->selected;
    if (d->selected >= d->list_scroll + OPEN_VISIBLE_ROWS) d->list_scroll = d->selected - OPEN_VISIBLE_ROWS + 1;
    d->dirty = true;
}

// Enter: open the selected file, or move into the selected folder. With no
// matches, try the input itself as a file.
[[nodiscard]] static enum open_action open_dialog_accept(OpenDialog *d) {
    if (d->match_count == 0) {
        if (d->input_len > 0 && !path_is_dir(d->input)) {
            snprintf(d->result, sizeof(d->result), "%s", d->input);
            return OPEN_ACTION_OPEN_FILE;
        }
        return OPEN_ACTION_NONE;
    }

    const DirEntry *e = &d->entries[d->matches[d->selected]];
    char path[sizeof(d->listed_dir) + sizeof(e->name) + 1];
    snprintf(path, sizeof(path), "%s%s%s", d->listed_dir, e->name, e->is_dir ? "/" : "");
    if (strlen(path) >= sizeof(d->result)) {
        snprintf(d->error, sizeof(d->error), "path too long");
        d->dirty = true;
        return OPEN_ACTION_NONE;
    }
    if (e->is_dir) {
        open_dialog_set_input(d, path);
        return OPEN_ACTION_NONE;
    }
    memcpy(d->result, path, strlen(path) + 1);
    return OPEN_ACTION_OPEN_FILE;
}

[[nodiscard]] static enum open_action open_dialog_handle_event(OpenDialog *d, const SDL_Event *e) {
    if (e->type == SDL_TEXTINPUT) {
        open_dialog_insert(d, e->text.text);
        return OPEN_ACTION_NONE;
    }
    if (e->type != SDL_KEYDOWN) return OPEN_ACTION_NONE;

    SDL_Keymod mod = e->key.keysym.mod;
    bool ctrl  = mod & KMOD_CTRL;
    bool shift = mod & KMOD_SHIFT;
    switch (e->key.keysym.sym) {
    case SDLK_ESCAPE: return OPEN_ACTION_CLOSE;
    case SDLK_RETURN: case SDLK_KP_ENTER: return open_dialog_accept(d);
    case SDLK_TAB:  open_dialog_move_selection(d, shift ? -1 : 1); break;
    case SDLK_DOWN: open_dialog_move_selection(d, 1); break;
    case SDLK_UP:   open_dialog_move_selection(d, -1); break;
    case SDLK_LEFT:  d->caret = utf8_prev(d->input, d->caret); d->dirty = true; break;
    case SDLK_RIGHT: d->caret = utf8_next(d->input, d->input_len, d->caret); d->dirty = true; break;
    case SDLK_HOME:  d->caret = 0; d->dirty = true; break;
    case SDLK_END:   d->caret = d->input_len; d->dirty = true; break;
    case SDLK_DELETE:
        open_dialog_delete_range(d, d->caret, utf8_next(d->input, d->input_len, d->caret));
        break;
    case SDLK_w:
        if (!ctrl) break;
        [[fallthrough]];
    case SDLK_BACKSPACE:
        if (ctrl) {
            // Delete back to just after the previous '/' (skipping one
            // directly before the caret, so repeated presses go up a level).
            int i = d->caret;
            if (i > 0 && d->input[i - 1] == '/') i--;
            while (i > 0 && d->input[i - 1] != '/') i--;
            open_dialog_delete_range(d, i, d->caret);
        } else {
            open_dialog_delete_range(d, utf8_prev(d->input, d->caret), d->caret);
        }
        break;
    case SDLK_v:
        if (ctrl) {
            char *clip = SDL_GetClipboardText();
            if (clip) open_dialog_insert(d, clip);
            SDL_free(clip);
        }
        break;
    }
    return OPEN_ACTION_NONE;
}

// --- Drawing ----------------------------------------------------------------
//
// The whole panel is drawn into one mupdf pixmap (rectangles written directly,
// text through mupdf's draw device) and uploaded as a texture, only when
// something changed.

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

static float text_width(OpenDialog *d, const char *s, int len, float size) {
    char buf[PATH_MAX];
    if (len < 0) len = (int)strlen(s);
    if (len >= (int)sizeof(buf)) len = sizeof(buf) - 1;
    memcpy(buf, s, len);
    buf[len] = 0;
    fz_matrix end = fz_measure_string(d->ctx, d->font, fz_scale(size, -size), buf, 0, 0, FZ_BIDI_LTR, FZ_LANG_UNSET);
    return end.e;
}

// Draw `len` bytes of `s` with its baseline at (x, y). Returns the x after it.
static float draw_text(OpenDialog *d, fz_device *dev, const char *s, int len, float x, float y, float size, uint32_t rgb) {
    char buf[PATH_MAX];
    if (len < 0) len = (int)strlen(s);
    if (len >= (int)sizeof(buf)) len = sizeof(buf) - 1;
    memcpy(buf, s, len);
    buf[len] = 0;

    fz_context *ctx = d->ctx;
    float color[3] = { ((rgb >> 16) & 0xFF) / 255.0f, ((rgb >> 8) & 0xFF) / 255.0f, (rgb & 0xFF) / 255.0f };
    fz_text *text = fz_new_text(ctx);
    fz_matrix end = fz_show_string(ctx, text, d->font, fz_make_matrix(size, 0, 0, -size, x, y), buf, 0, 0, FZ_BIDI_LTR, FZ_LANG_UNSET);
    fz_fill_text(ctx, dev, text, fz_identity, fz_device_rgb(ctx), color, 1.0f, fz_default_color_params);
    fz_drop_text(ctx, text);
    return end.e;
}

constexpr uint32_t OPEN_COLOR_BG        = 0x2B2B2B;
constexpr uint32_t OPEN_COLOR_BORDER    = 0x5A5A5A;
constexpr uint32_t OPEN_COLOR_INPUT_BG  = 0x1E1E1E;
constexpr uint32_t OPEN_COLOR_TEXT      = 0xE6E6E6;
constexpr uint32_t OPEN_COLOR_INVALID   = 0xFF5555;
constexpr uint32_t OPEN_COLOR_DIR       = 0x8AB4F8;
constexpr uint32_t OPEN_COLOR_DIM       = 0x8A8A8A;
constexpr uint32_t OPEN_COLOR_SELECTED  = 0x2F4F7F;

static void open_dialog_render(OpenDialog *d, SDL_Renderer *renderer, int w, int h, float pr) {
    fz_context *ctx = d->ctx;
    float size  = OPEN_FONT_PX * pr;
    float row_h = SDL_roundf(size * 1.6f);
    float pad   = SDL_roundf(10.0f * pr);
    float text_dy = row_h * 0.5f + size * 0.35f; // baseline offset within a row

    fz_pixmap *pix = nullptr;
    fz_device *dev = nullptr;
    fz_var(pix);
    fz_var(dev);
    fz_try(ctx) {
        pix = fz_new_pixmap(ctx, fz_device_rgb(ctx), w, h, nullptr, 0);

        // Frame, background, input box.
        int border = SDL_max(1, (int)pr);
        pixmap_fill_rect(pix, 0, 0, w, h, OPEN_COLOR_BORDER);
        pixmap_fill_rect(pix, border, border, w - 2 * border, h - 2 * border, OPEN_COLOR_BG);
        float input_x = pad, input_y = pad, input_w = (float)w - 2 * pad;
        pixmap_fill_rect(pix, (int)input_x, (int)input_y, (int)input_w, (int)row_h, OPEN_COLOR_INPUT_BG);

        // Scroll the input sideways if the caret would be past the right edge.
        float text_x0 = input_x + pad * 0.6f;
        float avail   = input_w - pad * 1.2f;
        float caret_w = text_width(d, d->input, d->caret, size);
        float shift   = caret_w > avail ? caret_w - avail : 0.0f;
        float caret_x = text_x0 + caret_w - shift;
        pixmap_fill_rect(pix, (int)caret_x, (int)(input_y + row_h * 0.2f), SDL_max(1, (int)pr), (int)(row_h * 0.6f), OPEN_COLOR_TEXT);

        // Selected-row highlight.
        float list_y = input_y + row_h + pad * 0.5f;
        int sel_row = d->selected - d->list_scroll;
        if (d->match_count > 0 && sel_row >= 0 && sel_row < OPEN_VISIBLE_ROWS) {
            pixmap_fill_rect(pix, (int)pad, (int)(list_y + sel_row * row_h), (int)input_w, (int)row_h, OPEN_COLOR_SELECTED);
        }

        dev = fz_new_draw_device(ctx, fz_identity, pix);

        // Input: valid part normal, the rest red.
        float x = draw_text(d, dev, d->input, d->valid_len, text_x0 - shift, input_y + text_dy, size, OPEN_COLOR_TEXT);
        draw_text(d, dev, d->input + d->valid_len, d->input_len - d->valid_len, x, input_y + text_dy, size, OPEN_COLOR_INVALID);

        // Matches.
        float y = list_y;
        for (int row = 0; row < OPEN_VISIBLE_ROWS && d->list_scroll + row < d->match_count; row++) {
            const DirEntry *e = &d->entries[d->matches[d->list_scroll + row]];
            float nx = draw_text(d, dev, e->name, -1, pad * 1.6f, y + text_dy, size, e->is_dir ? OPEN_COLOR_DIR : OPEN_COLOR_TEXT);
            if (e->is_dir) draw_text(d, dev, "/", 1, nx, y + text_dy, size, OPEN_COLOR_DIR);
            y += row_h;
        }
        if (d->match_count == 0 && d->valid_len == d->input_len) {
            draw_text(d, dev, "no documents here", -1, pad * 1.6f, y + text_dy, size, OPEN_COLOR_DIM);
            y += row_h;
        }

        // Footer: position in the list, or an error.
        y = (float)h - pad - row_h;
        if (d->error[0]) {
            draw_text(d, dev, d->error, -1, pad * 1.6f, y + text_dy, size, OPEN_COLOR_INVALID);
        } else if (d->match_count > OPEN_VISIBLE_ROWS) {
            char info[64];
            snprintf(info, sizeof(info), "%d of %d", d->selected + 1, d->match_count);
            draw_text(d, dev, info, -1, pad * 1.6f, y + text_dy, size, OPEN_COLOR_DIM);
        }

        fz_close_device(ctx, dev);

        if (!d->texture || d->tex_w != w || d->tex_h != h) {
            if (d->texture) SDL_DestroyTexture(d->texture);
            d->texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STATIC, w, h);
            d->tex_w = w;
            d->tex_h = h;
        }
        if (d->texture) SDL_UpdateTexture(d->texture, nullptr, pix->samples, (int)pix->stride);
    }
    fz_always(ctx) {
        fz_drop_device(ctx, dev);
        fz_drop_pixmap(ctx, pix);
    }
    fz_catch(ctx) {
        fprintf(stderr, "error: could not draw open dialog: %s\n", fz_caught_message(ctx));
        fz_ignore_error(ctx); // reported above; tells mupdf it's handled
    }
}

static void open_dialog_draw(OpenDialog *d, SDL_Renderer *renderer, int out_w, int out_h, float pr) {
    // Dim the document behind the panel.
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 120);
    SDL_RenderFillRect(renderer, nullptr);
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);

    float size  = OPEN_FONT_PX * pr;
    float row_h = SDL_roundf(size * 1.6f);
    float pad   = SDL_roundf(10.0f * pr);
    int w = (int)SDL_min((float)out_w - 2.0f * pad, OPEN_MAX_WIDTH_PX * pr);
    // Input row, the list, and a footer row for errors / "n of m".
    int h = (int)(pad + row_h + pad * 0.5f + OPEN_VISIBLE_ROWS * row_h + row_h + pad);
    if (w < 1 || h < 1) return;

    if (d->dirty || !d->texture || d->tex_w != w || d->tex_h != h) {
        open_dialog_render(d, renderer, w, h, pr);
        d->dirty = false;
    }
    if (!d->texture) return;

    SDL_Rect dst = { (out_w - w) / 2, (int)SDL_max(pad, out_h * 0.08f), w, h };
    SDL_RenderCopy(renderer, d->texture, nullptr, &dst);
}
