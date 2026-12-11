// Copying an image out of a page (the right-click menu's "Copy image").
// #included from main.c.
//
// To find the image under the mouse, the page is run through a device that
// draws nothing and only notes the last (so topmost) image covering that
// point. This works the same for every format, since they all draw their
// pages through a device.
//
// The image is copied at its own resolution and in its own colors, whatever
// the zoom and theme, but as the page shows it otherwise: the right way up
// (PDFs often store images flipped or on their side), with its transparency,
// and without the parts the page crops away.
//
// Only what the document stores as an image counts. A figure drawn with
// lines and text (as most plots in papers are) isn't one.

typedef struct {
    fz_image *image;       // nullptr: there's none; else owned
    fz_matrix ctm;         // places it (a 1x1 square) on the page
    fz_rect   visible;     // what the page crops it to, in page space
    float     rgb[3];      // the color a stencil (imagemask) is painted in
} PageImage;

typedef struct {
    fz_device super;
    fz_point  p;
    int       in_mask;     // > 0: drawing a soft mask, which isn't seen itself
    PageImage found;
} ImageDevice;

static void image_device_found(fz_context *ctx, ImageDevice *dev, fz_image *image, fz_matrix ctm, float alpha,
                               const float *rgb) {
    if (dev->in_mask > 0 || alpha <= 0.0f) return;
    fz_rect visible = fz_intersect_rect(fz_transform_rect(fz_unit_rect, ctm), fz_device_current_scissor(ctx, &dev->super));
    if (!fz_is_point_inside_rect(dev->p, visible)) return;
    fz_matrix inv;
    if (fz_try_invert_matrix(&inv, ctm)) return; // squashed flat
    // It may be at an angle, so its bounds aren't enough.
    if (!fz_is_point_inside_rect(fz_transform_point(dev->p, inv), fz_unit_rect)) return;
    fz_drop_image(ctx, dev->found.image);
    dev->found = (PageImage){ .image = fz_keep_image(ctx, image), .ctm = ctm, .visible = visible };
    if (rgb) memcpy(dev->found.rgb, rgb, sizeof(dev->found.rgb));
}

static void image_device_fill_image(fz_context *ctx, fz_device *dev, fz_image *image, fz_matrix ctm, float alpha,
                                    fz_color_params params) {
    image_device_found(ctx, (ImageDevice *)dev, image, ctm, alpha, nullptr);
}

static void image_device_fill_image_mask(fz_context *ctx, fz_device *dev, fz_image *image, fz_matrix ctm,
                                         fz_colorspace *cs, const float *color, float alpha, fz_color_params params) {
    float rgb[3] = {};
    if (cs) fz_convert_color(ctx, cs, color, fz_device_rgb(ctx), rgb, nullptr, params);
    image_device_found(ctx, (ImageDevice *)dev, image, ctm, alpha, rgb);
}

static void image_device_begin_mask(fz_context *ctx, fz_device *dev, fz_rect area, int luminosity, fz_colorspace *cs,
                                    const float *color, fz_color_params params) {
    ((ImageDevice *)dev)->in_mask++;
}

static void image_device_end_mask(fz_context *ctx, fz_device *dev, fz_function *fn) {
    ((ImageDevice *)dev)->in_mask--;
}

// The topmost image at pos. Its .image is nullptr if there's none (or the
// page can't be read, which is reported here); else the caller drops it.
static PageImage reader_image_at(Reader *r, TextPos pos) {
    fz_context *ctx = r->ctx;
    fz_page *page = nullptr;
    ImageDevice *dev = nullptr;
    PageImage found = {};
    fz_var(page);
    fz_var(dev);
    fz_try(ctx) {
        page = fz_load_page(ctx, r->doc, pos.page);
        dev = fz_new_derived_device(ctx, ImageDevice);
        dev->super.fill_image      = image_device_fill_image;
        dev->super.fill_image_mask = image_device_fill_image_mask;
        dev->super.begin_mask      = image_device_begin_mask;
        dev->super.end_mask        = image_device_end_mask;
        dev->p = pos.p;
        fz_run_page(ctx, page, &dev->super, fz_identity, nullptr);
        fz_close_device(ctx, &dev->super);
    }
    fz_always(ctx) {
        if (dev) {
            found = dev->found; // even if the rest of the page is broken
            fz_drop_device(ctx, &dev->super);
        }
        fz_drop_page(ctx, page);
    }
    fz_catch(ctx) {
        fprintf(stderr, "error: could not look for images on page %d: %s\n", pos.page + 1, fz_caught_message(ctx));
        fz_ignore_error(ctx); // reported above; tells mupdf it's handled
    }
    return found;
}

static bool reader_has_image_at(Reader *r, TextPos pos) {
    PageImage im = reader_image_at(r, pos);
    fz_drop_image(r->ctx, im.image);
    return im.image != nullptr;
}

// The image's own pixels, as described at the top. Throws on failure.
static fz_pixmap *page_image_pixmap(fz_context *ctx, const PageImage *im, float scale) {
    fz_image *image = im->image;
    float w = (float)image->w, h = (float)image->h;
    if (image->mask) { // often finer than the image itself in scans
        w = SDL_max(w, (float)image->mask->w);
        h = SDL_max(h, (float)image->mask->h);
    }
    fz_matrix m = im->ctm;
    if (image->scalable) { // an SVG has no pixels of its own: at least as big as it's shown
        w = SDL_max(w, SDL_ceilf(SDL_sqrtf(m.a * m.a + m.b * m.b) * scale));
        h = SDL_max(h, SDL_ceilf(SDL_sqrtf(m.c * m.c + m.d * m.d) * scale));
    }
    // Draw it one pixel to one, turned and flipped as on the page (to the
    // nearest right angle, so no pixel gets blurred).
    fz_matrix to;
    if (SDL_fabsf(m.a) + SDL_fabsf(m.d) >= SDL_fabsf(m.b) + SDL_fabsf(m.c)) {
        to = (fz_matrix){ m.a < 0 ? -w : w, 0, 0, m.d < 0 ? -h : h, m.a < 0 ? w : 0, m.d < 0 ? h : 0 };
    } else {
        to = (fz_matrix){ 0, m.b < 0 ? -w : w, m.c < 0 ? -h : h, 0, m.c < 0 ? h : 0, m.b < 0 ? w : 0 };
    }
    // The part the page shows.
    fz_rect crop = fz_transform_rect(im->visible, fz_concat(fz_invert_matrix(m), to));
    fz_irect bbox = fz_intersect_irect(fz_round_rect(crop), fz_round_rect(fz_transform_rect(fz_unit_rect, to)));
    if (fz_is_empty_irect(bbox)) fz_throw(ctx, FZ_ERROR_GENERIC, "none of the image is visible");

    fz_pixmap *pix = nullptr;
    fz_device *dev = nullptr;
    fz_var(pix);
    fz_var(dev);
    fz_try(ctx) {
        pix = fz_new_pixmap_with_bbox(ctx, fz_device_rgb(ctx), bbox, nullptr, 1);
        fz_clear_pixmap(ctx, pix);
        dev = fz_new_draw_device(ctx, fz_identity, pix);
        if (image->imagemask) {
            fz_fill_image_mask(ctx, dev, image, to, fz_device_rgb(ctx), im->rgb, 1.0f, fz_default_color_params);
        } else {
            if (image->mask) fz_clip_image_mask(ctx, dev, image->mask, to, fz_infinite_rect);
            fz_fill_image(ctx, dev, image, to, 1.0f, fz_default_color_params);
            if (image->mask) fz_pop_clip(ctx, dev);
        }
        fz_close_device(ctx, dev);
    }
    fz_always(ctx) {
        fz_drop_device(ctx, dev);
    }
    fz_catch(ctx) {
        fz_drop_pixmap(ctx, pix);
        fz_rethrow(ctx);
    }
    return pix;
}

// What's on the clipboard, until SDL says it's been replaced.
typedef struct {
    size_t size;
    unsigned char png[];
} ClipboardImage;

static const void *SDLCALL clipboard_image_data(void *userdata, const char *mime_type, size_t *size) {
    const ClipboardImage *c = userdata;
    *size = mime_type ? c->size : 0;
    return mime_type ? c->png : nullptr;
}

static void SDLCALL clipboard_image_cleanup(void *userdata) {
    free(userdata);
}

// Put the image at pos on the clipboard, as a PNG.
static void reader_copy_image(Reader *r, TextPos pos) {
    fz_context *ctx = r->ctx;
    PageImage im = reader_image_at(r, pos);
    if (!im.image) return;
    fz_pixmap *pix = nullptr;
    fz_buffer *png = nullptr;
    ClipboardImage *clip = nullptr;
    fz_var(pix);
    fz_var(png);
    fz_var(clip);
    fz_try(ctx) {
        pix = page_image_pixmap(ctx, &im, r->scale);
        png = fz_new_buffer_from_pixmap_as_png(ctx, pix, fz_default_color_params);
        unsigned char *data;
        size_t size = fz_buffer_storage(ctx, png, &data);
        clip = malloc(sizeof(*clip) + size);
        if (!clip) fz_throw(ctx, FZ_ERROR_SYSTEM, "out of memory");
        clip->size = size;
        memcpy(clip->png, data, size);
    }
    fz_always(ctx) {
        fz_drop_buffer(ctx, png);
        fz_drop_pixmap(ctx, pix);
        fz_drop_image(ctx, im.image);
    }
    fz_catch(ctx) {
        fprintf(stderr, "error: could not copy the image: %s\n", fz_caught_message(ctx));
        fz_ignore_error(ctx); // reported above; tells mupdf it's handled
        return;
    }
    // From here SDL owns clip (it keeps it even if this fails).
    const char *mime = "image/png";
    if (!SDL_SetClipboardData(clipboard_image_data, clipboard_image_cleanup, clip, &mime, 1)) {
        fprintf(stderr, "error: could not set clipboard: %s\n", SDL_GetError());
    }
}
