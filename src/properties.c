// Document properties overlay (Ctrl+D, or the toolbar menu). #included
// from main.c.
//
// Shows the file (name, folder, size; in a Flatpak its real place, and
// the document portal path it's opened as), what the document says about
// itself (title, author, dates, ...), its page count and size, and the
// fonts it uses. Finding the fonts can take a while in a long document,
// so like search it's done a few pages per frame (props_step) while the
// list fills in.
//
// PDFs: the fonts in each page's resources (and in the forms it uses),
// like pdffonts: name, type, and whether it's embedded or a subset.
// Other formats (EPUB, ...): the fonts the laid-out text is drawn with,
// found by running each page through a device that only notes fonts.
//
// Keys: Up/Down, PageUp/PageDown, Home/End scroll; Ctrl+C copies it all
// as text; Esc or Ctrl+D closes. The wheel scrolls; a click outside closes.
//
// The About box (about.c) is this overlay too, with its own title and
// fields and no document (r is nullptr), so no fonts.

constexpr float PROPS_FONT_PX     = 13.0f;  // logical pixels
constexpr float PROPS_MAX_W_PX    = 640.0f; // logical pixels
constexpr int   PROPS_STEP_MS     = 10;     // font scan budget per frame
constexpr int   PROPS_MAX_FIELDS  = 20;

typedef struct {
    char *name;
    char *info; // "TrueType, embedded subset"; "" if not known
} PropsFont;

typedef struct {
    bool    active;
    Reader *r;     // whose document; nullptr for the About box
    const char *title;

    // Everything here lives while the overlay is open; props_end releases
    // the arenas.
    Arena strings; // field values, font names and infos

    const char *field_key[PROPS_MAX_FIELDS];
    char       *field_value[PROPS_MAX_FIELDS];
    int         field_count;

    Arena      font_arena; // holds fonts
    PropsFont *fonts;
    int        font_count;
    Arena      seen_arena; // holds seen
    int       *seen; // PDF objects (fonts, forms) already looked at
    int        seen_count;
    int        scanned; // pages scanned for fonts so far

    float scroll; // first visible line (whole lines)

    SDL_Texture *texture;
    int  tex_w, tex_h;
    bool dirty;
} Properties;

static void props_add_field(Properties *p, const char *key, const char *value) {
    if (!value || !value[0] || p->field_count == PROPS_MAX_FIELDS) return;
    p->field_key[p->field_count] = key;
    p->field_value[p->field_count] = arena_strdup(&p->strings, value);
    p->field_count++;
}

// A PDF date ("D:20200216105749+00'00'") as "2020-02-16 10:57:49".
static void props_format_date(char *out, size_t size, const char *d) {
    if (strncmp(d, "D:", 2) == 0) d += 2;
    int n = 0;
    while (d[n] >= '0' && d[n] <= '9') n++;
    if (n >= 8) {
        snprintf(out, size, "%.4s-%.2s-%.2s", d, d + 4, d + 6);
        if (n >= 12) {
            size_t len = strlen(out);
            snprintf(out + len, size - len, " %.2s:%.2s", d + 8, d + 10);
            if (n >= 14) { len = strlen(out); snprintf(out + len, size - len, ":%.2s", d + 12); }
        }
    } else {
        snprintf(out, size, "%.60s", d); // not a date we know: as it is, within reason
    }
}

static void props_add_font(Properties *p, const char *name, const char *info) {
    for (int i = 0; i < p->font_count; i++) {
        if (strcmp(p->fonts[i].name, name) == 0 && strcmp(p->fonts[i].info, info) == 0) return;
    }
    PropsFont *f = arena_append(&p->font_arena, sizeof(*f));
    p->font_count++;
    *f = (PropsFont){ arena_strdup(&p->strings, name), arena_strdup(&p->strings, info) };
    p->dirty = true;
}

// Whether PDF object number `num` was looked at before; notes it if not.
// Direct objects (num 0) never count as seen.
static bool props_seen(Properties *p, int num) {
    if (num <= 0) return false;
    for (int i = 0; i < p->seen_count; i++) if (p->seen[i] == num) return true;
    int *slot = arena_append(&p->seen_arena, sizeof(*slot));
    *slot = num;
    p->seen_count++;
    return false;
}

// --- PDF fonts ------------------------------------------------------------

static void props_pdf_font(fz_context *ctx, Properties *p, pdf_obj *font) {
    const char *subtype = pdf_to_name(ctx, pdf_dict_gets(ctx, font, "Subtype"));
    const char *name = pdf_to_name(ctx, pdf_dict_gets(ctx, font, "BaseFont"));
    pdf_obj *desc = pdf_dict_gets(ctx, font, "FontDescriptor");
    const char *type = subtype;

    if (strcmp(subtype, "Type0") == 0) {
        // The glyphs are in its descendant (CID) font.
        pdf_obj *cid = pdf_array_get(ctx, pdf_dict_gets(ctx, font, "DescendantFonts"), 0);
        desc = pdf_dict_gets(ctx, cid, "FontDescriptor");
        const char *cid_type = pdf_to_name(ctx, pdf_dict_gets(ctx, cid, "Subtype"));
        type = strcmp(cid_type, "CIDFontType2") == 0 ? "CID TrueType" : "CID Type 0";
    } else if (strcmp(subtype, "Type1") == 0) {
        type = "Type 1";
    } else if (strcmp(subtype, "MMType1") == 0) {
        type = "Type 1 (multiple master)";
    } else if (strcmp(subtype, "Type3") == 0) {
        type = "Type 3";
        if (!name[0]) name = pdf_to_name(ctx, pdf_dict_gets(ctx, font, "Name"));
    }
    if (!name[0]) name = "(unnamed)";
    pdf_obj *file3 = pdf_dict_gets(ctx, desc, "FontFile3");
    if (file3 && strcmp(type, "Type 1") == 0) {
        const char *file_type = pdf_to_name(ctx, pdf_dict_gets(ctx, file3, "Subtype"));
        if (strcmp(file_type, "OpenType") == 0) type = "OpenType";
        else                                     type = "Type 1C";
    }

    bool embedded = strcmp(subtype, "Type3") == 0 || pdf_dict_gets(ctx, desc, "FontFile") ||
                    pdf_dict_gets(ctx, desc, "FontFile2") || file3;
    // A subset's name starts with six capital letters and a '+'.
    bool subset = strlen(name) > 7 && name[6] == '+';
    for (int i = 0; subset && i < 6; i++) subset = name[i] >= 'A' && name[i] <= 'Z';

    char info[128];
    snprintf(info, sizeof(info), "%s, %s", type, subset ? "embedded subset" : embedded ? "embedded" : "not embedded");
    props_add_font(p, subset ? name + 7 : name, info);
}

// Fonts in a resource dictionary, and in the forms (XObjects) it uses.
static void props_pdf_resources(fz_context *ctx, Properties *p, pdf_obj *res, int depth) {
    if (!res || depth > 16) return;
    pdf_obj *fonts = pdf_dict_gets(ctx, res, "Font");
    for (int i = 0, n = pdf_dict_len(ctx, fonts); i < n; i++) {
        pdf_obj *font = pdf_dict_get_val(ctx, fonts, i);
        if (!props_seen(p, pdf_to_num(ctx, font))) props_pdf_font(ctx, p, font);
    }
    pdf_obj *xobjects = pdf_dict_gets(ctx, res, "XObject");
    for (int i = 0, n = pdf_dict_len(ctx, xobjects); i < n; i++) {
        pdf_obj *x = pdf_dict_get_val(ctx, xobjects, i);
        if (strcmp(pdf_to_name(ctx, pdf_dict_gets(ctx, x, "Subtype")), "Form") != 0) continue;
        if (!props_seen(p, pdf_to_num(ctx, x))) props_pdf_resources(ctx, p, pdf_dict_gets(ctx, x, "Resources"), depth + 1);
    }
}

// --- Other formats: fonts the text is drawn with -------------------------

typedef struct {
    fz_device   super;
    Properties *p;
} PropsFontDevice;

static void props_note_text(fz_context *ctx, fz_device *dev, const fz_text *text) {
    PropsFontDevice *d = (PropsFontDevice *)dev;
    for (fz_text_span *s = text->head; s; s = s->next) props_add_font(d->p, fz_font_name(ctx, s->font), "");
}
static void props_fill_text(fz_context *ctx, fz_device *dev, const fz_text *text, fz_matrix ctm,
                            fz_colorspace *cs, const float *color, float alpha, fz_color_params cp) {
    props_note_text(ctx, dev, text);
}
static void props_stroke_text(fz_context *ctx, fz_device *dev, const fz_text *text, const fz_stroke_state *stroke,
                              fz_matrix ctm, fz_colorspace *cs, const float *color, float alpha, fz_color_params cp) {
    props_note_text(ctx, dev, text);
}

// ---------------------------------------------------------------------------

static bool props_scanning(const Properties *p) {
    return p->active && p->r && p->r->doc && p->scanned < p->r->page_count;
}

static int compare_fonts(const void *a, const void *b) {
    const PropsFont *x = a, *y = b;
    int c = strcasecmp(x->name, y->name);
    return c ? c : strcmp(x->info, y->info);
}

// Scan more pages for fonts, for a few milliseconds.
static void props_step(Properties *p) {
    if (!props_scanning(p)) return;
    Reader *r = p->r;
    fz_context *ctx = r->ctx;
    pdf_document *pdf = pdf_specifics(ctx, r->doc);
    Uint64 start = SDL_GetTicks();
    while (p->scanned < r->page_count && SDL_GetTicks() - start < PROPS_STEP_MS) {
        int i = p->scanned++;
        fz_page *page = nullptr;
        fz_device *dev = nullptr;
        fz_var(page);
        fz_var(dev);
        fz_try(ctx) {
            if (pdf) {
                pdf_obj *page_obj = pdf_lookup_page_obj(ctx, pdf, i);
                props_pdf_resources(ctx, p, pdf_dict_get_inheritable(ctx, page_obj, PDF_NAME(Resources)), 0);
            } else {
                page = fz_load_page(ctx, r->doc, i);
                PropsFontDevice *d = fz_new_derived_device(ctx, PropsFontDevice);
                d->p = p;
                d->super.fill_text   = props_fill_text;
                d->super.stroke_text = props_stroke_text;
                dev = &d->super;
                fz_run_page(ctx, page, dev, fz_identity, nullptr);
                fz_close_device(ctx, dev);
            }
        }
        fz_always(ctx) {
            fz_drop_device(ctx, dev);
            fz_drop_page(ctx, page);
        }
        fz_catch(ctx) {
            fprintf(stderr, "warning: could not look for fonts on page %d: %s\n", i + 1, fz_caught_message(ctx));
            fz_ignore_error(ctx); // reported above; tells mupdf it's handled
        }
    }
    qsort(p->fonts, p->font_count, sizeof(*p->fonts), compare_fonts);
    p->dirty = true; // progress
}

static void props_end(Properties *p) {
    arena_release(&p->strings);
    arena_release(&p->font_arena);
    arena_release(&p->seen_arena);
    SDL_Texture *texture = p->texture;
    int tex_w = p->tex_w, tex_h = p->tex_h;
    *p = (Properties){ .texture = texture, .tex_w = tex_w, .tex_h = tex_h };
}

static bool portal_host_path(const char *path, char *out, size_t size); // history.c

// Open the overlay for r's document.
static void props_begin(Properties *p, Reader *r) {
    props_end(p);
    p->active = true;
    p->dirty = true;
    p->r = r;
    p->title = "Document properties";
    p->fonts = arena_append(&p->font_arena, 0); // both grow as they're appended to
    p->seen  = arena_append(&p->seen_arena, 0);
    fz_context *ctx = r->ctx;

    // In a Flatpak, the file's real path, not the document portal's
    // /run/user/<uid>/doc/<id>/<name> it's opened as (that's shown too).
    char host[PATH_MAX];
    bool portal = portal_host_path(r->path, host, sizeof(host));
    const char *path = portal ? host : r->path;
    const char *slash = strrchr(path, '/');
    props_add_field(p, "File", slash ? slash + 1 : path);
    if (slash) {
        char folder[PATH_MAX];
        snprintf(folder, sizeof(folder), "%.*s", (int)(slash - path), path);
        props_add_field(p, "Folder", folder[0] ? folder : "/");
    }
    if (portal) props_add_field(p, "Portal path", r->path);
    struct stat st;
    if (stat(r->path, &st) == 0) {
        char size[64];
        double b = (double)st.st_size;
        if (b >= 1024.0 * 1024.0) snprintf(size, sizeof(size), "%.1f MB (%lld bytes)", b / (1024.0 * 1024.0), (long long)st.st_size);
        else if (b >= 1024.0)     snprintf(size, sizeof(size), "%.0f KB (%lld bytes)", b / 1024.0, (long long)st.st_size);
        else                      snprintf(size, sizeof(size), "%lld bytes", (long long)st.st_size);
        props_add_field(p, "Size", size);
    }

    static const struct { const char *key, *meta; bool date; } META[] = {
        { "Format",     FZ_META_FORMAT,                false },
        { "Title",      FZ_META_INFO_TITLE,            false },
        { "Author",     FZ_META_INFO_AUTHOR,           false },
        { "Subject",    FZ_META_INFO_SUBJECT,          false },
        { "Keywords",   FZ_META_INFO_KEYWORDS,         false },
        { "Created",    FZ_META_INFO_CREATIONDATE,     true },
        { "Modified",   FZ_META_INFO_MODIFICATIONDATE, true },
        { "Creator",    FZ_META_INFO_CREATOR,          false },
        { "Producer",   FZ_META_INFO_PRODUCER,         false },
        { "Encryption", FZ_META_ENCRYPTION,            false },
    };
    for (size_t k = 0; k < sizeof(META) / sizeof(META[0]); k++) {
        char value[1024] = "";
        fz_try(ctx) {
            if (fz_lookup_metadata(ctx, r->doc, META[k].meta, value, sizeof(value)) <= 0) value[0] = 0;
        }
        fz_catch(ctx) {
            fz_ignore_error(ctx);
            value[0] = 0;
        }
        if (META[k].date && value[0]) {
            char date[64];
            props_format_date(date, sizeof(date), value);
            props_add_field(p, META[k].key, date);
        } else {
            props_add_field(p, META[k].key, value);
        }
    }

    char pages[32];
    snprintf(pages, sizeof(pages), "%d", r->page_count);
    props_add_field(p, "Pages", pages);
    if (!fz_is_document_reflowable(ctx, r->doc)) {
        // The current page's size (pages can differ).
        fz_rect b = r->page_bounds[reader_current_page(r)];
        float w = b.x1 - b.x0, h = b.y1 - b.y0;
        char size[96];
        snprintf(size, sizeof(size), "%.2f \xC3\x97 %.2f in (%.0f \xC3\x97 %.0f mm)", w / 72.0f, h / 72.0f,
                 w / 72.0f * 25.4f, h / 72.0f * 25.4f);
        props_add_field(p, "Page size", size);
    }
}

// --- Lines ------------------------------------------------------------------

// Everything shown, one entry per line: the fields, a gap, the fonts
// heading and the fonts (no fonts without a document: the About box).
static int props_line_count(const Properties *p) {
    if (!p->r) return p->field_count;
    return p->field_count + 2 + SDL_max(1, p->font_count);
}

// Line i: a key (dimmed) and a value, or a heading (key only).
static void props_line(const Properties *p, int i, const char **key, const char **value, char *buf, size_t size) {
    *key = "";
    *value = "";
    if (i < p->field_count) {
        *key = p->field_key[i];
        *value = p->field_value[i];
        return;
    }
    i -= p->field_count;
    if (i == 0) return; // gap
    if (i == 1) {
        if (props_scanning(p)) snprintf(buf, size, "Fonts (looking\xE2\x80\xA6 %d%%)", p->scanned * 100 / p->r->page_count);
        else                   snprintf(buf, size, "Fonts (%d)", p->font_count);
        *key = buf;
        return;
    }
    i -= 2;
    if (i < p->font_count) {
        *key = p->fonts[i].name;
        *value = p->fonts[i].info;
    } else if (!props_scanning(p)) {
        *value = "none";
    }
}

// Copy everything as text: "Key: value" lines, then the fonts.
static void props_copy(const Properties *p) {
    size_t cap = 4096, len = 0;
    char *text = malloc(cap);
    text[0] = 0;
    for (int i = 0; i < props_line_count(p); i++) {
        const char *key, *value;
        char buf[128];
        props_line(p, i, &key, &value, buf, sizeof(buf));
        size_t need = strlen(key) + strlen(value) + 8;
        if (len + need >= cap) {
            cap = (len + need) * 2;
            text = realloc(text, cap);
        }
        bool font = i >= p->field_count + 2;
        if (i < p->field_count) len += (size_t)snprintf(text + len, cap - len, "%s: %s\n", key, value);
        else if (font && value[0] && key[0]) len += (size_t)snprintf(text + len, cap - len, "  %s (%s)\n", key, value);
        else if (font) len += (size_t)snprintf(text + len, cap - len, "  %s%s\n", key, value);
        else len += (size_t)snprintf(text + len, cap - len, "%s\n", key);
    }
    if (!SDL_SetClipboardText(text)) fprintf(stderr, "error: could not set clipboard: %s\n", SDL_GetError());
    free(text);
}

// --- Drawing and input -------------------------------------------------------

typedef struct {
    float size, row_h, pad, title_h;
    int   w, h, rows; // panel size; lines that fit
    SDL_Rect panel;   // where it goes in the window
} PropsLayout;

static PropsLayout props_layout(const Properties *p, int out_w, int out_h, float pr) {
    PropsLayout l;
    l.size    = PROPS_FONT_PX * pr;
    l.row_h   = SDL_roundf(l.size * 1.7f);
    l.pad     = SDL_roundf(14.0f * pr);
    l.title_h = SDL_roundf(l.size * 2.6f);
    l.w = (int)SDL_min((float)out_w - 2.0f * l.pad, PROPS_MAX_W_PX * pr);
    float max_h = (float)out_h * 0.84f;
    int lines = props_line_count(p);
    int fit = (int)((max_h - l.title_h - 2.0f * l.pad - l.row_h) / l.row_h); // a footer row for the keys hint
    l.rows = SDL_max(1, SDL_min(lines, fit));
    l.h = (int)(l.pad + l.title_h + l.rows * l.row_h + l.row_h + l.pad);
    l.panel = (SDL_Rect){ (out_w - l.w) / 2, (int)SDL_max(l.pad, (float)out_h * 0.08f), l.w, l.h };
    return l;
}

static void props_scroll(Properties *p, float lines, int rows) {
    float max_scroll = (float)SDL_max(0, props_line_count(p) - rows);
    float s = SDL_clamp(p->scroll + lines, 0.0f, max_scroll);
    if (s != p->scroll) {
        p->scroll = s;
        p->dirty = true;
    }
}

static void props_render(Properties *p, SDL_Renderer *renderer, PropsLayout l, float pr) {
    fz_context *ctx = ui.ctx;
    int line = SDL_max(1, (int)pr);
    fz_var(line);
    float key_w = SDL_roundf(110.0f * pr); // key column

    fz_pixmap *pix = nullptr;
    fz_device *dev = nullptr;
    fz_var(pix);
    fz_var(dev);
    fz_try(ctx) {
        pix = fz_new_pixmap(ctx, fz_device_rgb(ctx), l.w, l.h, nullptr, 0);
        pixmap_fill_rect(pix, 0, 0, l.w, l.h, theme.border);
        pixmap_fill_rect(pix, line, line, l.w - 2 * line, l.h - 2 * line, theme.panel);
        pixmap_fill_rect(pix, (int)l.pad, (int)(l.pad + l.title_h - l.row_h * 0.4f), l.w - 2 * (int)l.pad, line, theme.border);

        dev = fz_new_draw_device(ctx, fz_identity, pix);
        ui_draw_text(dev, p->title, -1, l.pad, l.pad + l.title_h * 0.4f, l.size * 1.25f, theme.text);

        int first = (int)p->scroll;
        for (int k = 0; k < l.rows && first + k < props_line_count(p); k++) {
            int i = first + k;
            const char *key, *value;
            char buf[128];
            props_line(p, i, &key, &value, buf, sizeof(buf));
            float baseline = l.pad + l.title_h + k * l.row_h + l.row_h * 0.5f + l.size * 0.35f;
            float right = (float)l.w - l.pad;
            char shown[PATH_MAX];
            if (i < p->field_count) {
                ui_draw_text(dev, key, -1, l.pad, baseline, l.size, theme.dim);
                ui_ellipsize(shown, sizeof(shown), value, right - (l.pad + key_w), l.size);
                ui_draw_text(dev, shown, -1, l.pad + key_w, baseline, l.size, theme.text);
            } else if (i == p->field_count + 1) {
                ui_draw_text(dev, key, -1, l.pad, baseline, l.size, theme.text); // fonts heading
            } else if (i > p->field_count + 1) {
                // Font name, then what kind it is, dimmed and right-aligned.
                float info_w = ui_text_width(value, -1, l.size);
                ui_draw_text(dev, value, -1, right - info_w, baseline, l.size, theme.dim);
                ui_ellipsize(shown, sizeof(shown), key, right - info_w - SDL_roundf(16.0f * pr) - (l.pad + key_w * 0.25f), l.size);
                ui_draw_text(dev, shown, -1, l.pad + key_w * 0.25f, baseline, l.size, theme.text);
            }
        }

        // Footer: how to get around, and where we are if it scrolls.
        float footer = (float)l.h - l.pad - l.row_h * 0.5f + l.size * 0.35f;
        ui_draw_text(dev, "Esc to close \xC2\xB7 Ctrl+C to copy", -1, l.pad, footer, l.size * 0.9f, theme.dim);
        if (props_line_count(p) > l.rows) {
            char where[64];
            snprintf(where, sizeof(where), "lines %d\xE2\x80\x93%d of %d", first + 1, SDL_min(first + l.rows, props_line_count(p)),
                     props_line_count(p));
            float ww = ui_text_width(where, -1, l.size * 0.9f);
            ui_draw_text(dev, where, -1, (float)l.w - l.pad - ww, footer, l.size * 0.9f, theme.dim);
        }
        fz_close_device(ctx, dev);
        ui_upload(renderer, pix, &p->texture, &p->tex_w, &p->tex_h);
    }
    fz_always(ctx) {
        fz_drop_device(ctx, dev);
        fz_drop_pixmap(ctx, pix);
    }
    fz_catch(ctx) {
        fprintf(stderr, "error: could not draw document properties: %s\n", fz_caught_message(ctx));
        fz_ignore_error(ctx); // reported above; tells mupdf it's handled
    }
}

static void props_draw(Properties *p, SDL_Renderer *renderer, int out_w, int out_h, float pr) {
    // Dim the document behind the panel, like the open dialog.
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, theme.dark ? 120 : 70);
    SDL_RenderFillRect(renderer, nullptr);
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);

    ime_area.set = false; // it takes the keyboard but has no text box
    PropsLayout l = props_layout(p, out_w, out_h, pr);
    if (l.w < 1 || l.h < 1) return;
    props_scroll(p, 0.0f, l.rows); // keep it in range (the window may have grown)
    if (p->dirty || !p->texture || p->tex_w != l.w || p->tex_h != l.h) {
        props_render(p, renderer, l, pr);
        p->dirty = false;
    }
    if (!p->texture) return;
    draw_texture(renderer, p->texture, l.panel);
}

// A key while the overlay is up (it gets them all). Returns false when it
// should close.
static bool props_handle_key(Properties *p, const SDL_Event *e, int out_w, int out_h, float pr) {
    if (e->type != SDL_EVENT_KEY_DOWN) return true;
    PropsLayout l = props_layout(p, out_w, out_h, pr);
    bool ctrl = e->key.mod & SDL_KMOD_CTRL;
    switch (event_key(e)) {
    case SDLK_ESCAPE: return false;
    case SDLK_D:      if (ctrl) return false; break;
    case SDLK_C:      if (ctrl) props_copy(p); break;
    case SDLK_DOWN:     props_scroll(p, 1.0f, l.rows); break;
    case SDLK_UP:       props_scroll(p, -1.0f, l.rows); break;
    case SDLK_PAGEDOWN: case SDLK_SPACE: props_scroll(p, (float)SDL_max(1, l.rows - 1), l.rows); break;
    case SDLK_PAGEUP:   props_scroll(p, -(float)SDL_max(1, l.rows - 1), l.rows); break;
    case SDLK_HOME:     props_scroll(p, -1e9f, l.rows); break;
    case SDLK_END:      props_scroll(p, 1e9f, l.rows); break;
    }
    return true;
}
