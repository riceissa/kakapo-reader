// Toolbar under the tab bar. #included from main.c.
//
// For now it holds one control: a page number box ("[ 12 ] / 207"). It
// shows the current page; click it (or press Ctrl+G) to type a page
// number, Enter to jump there, Esc or a click elsewhere to cancel. When
// editing starts the number is selected, so typing replaces it.

constexpr float TOOLBAR_H_PX    = 34.0f; // logical pixels
constexpr float TOOLBAR_FONT_PX = 13.0f; // logical pixels

typedef struct {
    bool editing;
    bool replace_on_type; // the text is "selected": the next digit replaces it
    char text[12];
    int  len;

    SDL_Texture *texture;
    int tex_w, tex_h;

    // What the texture shows, to only redraw when something changed.
    struct {
        int  w, page, page_count;
        bool editing, replace_on_type;
        char text[12];
    } drawn;
} Toolbar;

static int toolbar_height(float pr) {
    return (int)SDL_roundf(TOOLBAR_H_PX * pr);
}

// The page box, in window output pixels, for a toolbar whose top is at y.
static SDL_FRect toolbar_page_box(float y, float pr) {
    float pad = SDL_roundf(8.0f * pr);
    float h   = SDL_roundf(TOOLBAR_H_PX * pr) - 2.0f * SDL_roundf(6.0f * pr);
    return (SDL_FRect){ pad, y + SDL_roundf(6.0f * pr), SDL_roundf(56.0f * pr), h };
}

static bool point_in_frect(float x, float y, SDL_FRect r) {
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

static void toolbar_begin_edit(Toolbar *t, int current_page) {
    snprintf(t->text, sizeof(t->text), "%d", current_page);
    t->len = (int)strlen(t->text);
    t->editing = true;
    t->replace_on_type = true;
    SDL_StartTextInput();
}

static void toolbar_end_edit(Toolbar *t) {
    if (!t->editing) return;
    t->editing = false;
    SDL_StopTextInput();
}

enum toolbar_action : int {
    TOOLBAR_ACTION_NONE,
    TOOLBAR_ACTION_GOTO_PAGE, // 1-based page number in *page
};

// Handle a key or text event while editing. Ctrl shortcuts end the edit
// and are left for the caller (returns false = not consumed).
static bool toolbar_handle_event(Toolbar *t, const SDL_Event *e, enum toolbar_action *action, int *page) {
    *action = TOOLBAR_ACTION_NONE;
    if (e->type == SDL_TEXTINPUT) {
        for (const char *c = e->text.text; *c; c++) {
            if (*c < '0' || *c > '9') continue;
            if (t->replace_on_type) { t->len = 0; t->replace_on_type = false; }
            if (t->len < 6) t->text[t->len++] = *c;
        }
        t->text[t->len] = 0;
        return true;
    }
    if (e->type != SDL_KEYDOWN) return false;
    if (e->key.keysym.mod & KMOD_CTRL) {
        toolbar_end_edit(t);
        return false;
    }
    switch (e->key.keysym.sym) {
    case SDLK_ESCAPE:
        toolbar_end_edit(t);
        break;
    case SDLK_RETURN: case SDLK_KP_ENTER:
        if (t->len > 0) {
            *action = TOOLBAR_ACTION_GOTO_PAGE;
            *page = atoi(t->text);
        }
        toolbar_end_edit(t);
        break;
    case SDLK_BACKSPACE:
        if (t->replace_on_type) t->len = 0;
        else if (t->len > 0) t->len--;
        t->text[t->len] = 0;
        t->replace_on_type = false;
        break;
    case SDLK_LEFT: case SDLK_RIGHT: case SDLK_HOME: case SDLK_END:
        t->replace_on_type = false; // "deselect"; the caret always sits at the end
        break;
    }
    return true; // everything else is swallowed while editing
}

static void toolbar_render(Toolbar *t, SDL_Renderer *renderer, int w, int h, float pr, int page, int page_count) {
    fz_context *ctx = ui.ctx;
    float size = TOOLBAR_FONT_PX * pr;
    int   line = SDL_max(1, (int)pr);
    SDL_FRect box = toolbar_page_box(0.0f, pr);
    float baseline = box.y + box.h * 0.5f + size * 0.35f;

    char number[16];
    if (t->editing)        snprintf(number, sizeof(number), "%s", t->text);
    else if (page_count)   snprintf(number, sizeof(number), "%d", page);
    else                   number[0] = 0;
    float number_w = ui_text_width(number, -1, size);
    float number_x = box.x + box.w - SDL_roundf(6.0f * pr) - number_w; // right-aligned, like a number field

    fz_pixmap *pix = nullptr;
    fz_device *dev = nullptr;
    fz_var(pix);
    fz_var(dev);
    fz_try(ctx) {
        pix = fz_new_pixmap(ctx, fz_device_rgb(ctx), w, h, nullptr, 0);
        pixmap_fill_rect(pix, 0, 0, w, h, UI_COLOR_BG);
        pixmap_fill_rect(pix, 0, h - line, w, line, UI_COLOR_BORDER);

        if (page_count > 0) {
            // Box: border (blue while editing), dark inside.
            uint32_t border = t->editing ? UI_COLOR_DIR : UI_COLOR_BORDER;
            pixmap_fill_rect(pix, (int)box.x, (int)box.y, (int)box.w, (int)box.h, border);
            pixmap_fill_rect(pix, (int)box.x + line, (int)box.y + line, (int)box.w - 2 * line, (int)box.h - 2 * line, UI_COLOR_BG_DARK);
            if (t->editing && t->replace_on_type && t->len > 0) {
                pixmap_fill_rect(pix, (int)number_x - line, (int)(box.y + box.h * 0.2f), (int)number_w + 2 * line,
                                 (int)(box.h * 0.6f), UI_COLOR_SELECTED);
            }
            if (t->editing && !t->replace_on_type) {
                pixmap_fill_rect(pix, (int)(number_x + number_w) + line, (int)(box.y + box.h * 0.2f), line,
                                 (int)(box.h * 0.6f), UI_COLOR_TEXT);
            }
        }

        dev = fz_new_draw_device(ctx, fz_identity, pix);
        if (page_count > 0) {
            ui_draw_text(dev, number, -1, number_x, baseline, size, UI_COLOR_TEXT);
            char of[32];
            snprintf(of, sizeof(of), "/ %d", page_count);
            ui_draw_text(dev, of, -1, box.x + box.w + SDL_roundf(8.0f * pr), baseline, size, UI_COLOR_DIM);
        }
        fz_close_device(ctx, dev);
        ui_upload(renderer, pix, &t->texture, &t->tex_w, &t->tex_h);
    }
    fz_always(ctx) {
        fz_drop_device(ctx, dev);
        fz_drop_pixmap(ctx, pix);
    }
    fz_catch(ctx) {
        fprintf(stderr, "error: could not draw toolbar: %s\n", fz_caught_message(ctx));
        fz_ignore_error(ctx); // reported above; tells mupdf it's handled
    }
}

// Draw the toolbar at y. page is 1-based; page_count 0 means no document.
static void toolbar_draw(Toolbar *t, SDL_Renderer *renderer, int out_w, int y, float pr, int page, int page_count) {
    int h = toolbar_height(pr);
    if (out_w < 1 || h < 1) return;

    bool changed = !t->texture || t->tex_w != out_w || t->tex_h != h ||
                   t->drawn.page != page || t->drawn.page_count != page_count ||
                   t->drawn.editing != t->editing || t->drawn.replace_on_type != t->replace_on_type ||
                   strcmp(t->drawn.text, t->text) != 0;
    if (changed) {
        toolbar_render(t, renderer, out_w, h, pr, page, page_count);
        t->drawn.w = out_w;
        t->drawn.page = page;
        t->drawn.page_count = page_count;
        t->drawn.editing = t->editing;
        t->drawn.replace_on_type = t->replace_on_type;
        memcpy(t->drawn.text, t->text, sizeof(t->text));
    }
    if (!t->texture) return;
    SDL_Rect dst = { 0, y, out_w, h };
    SDL_RenderCopy(renderer, t->texture, nullptr, &dst);
}
