// The Fairytale skin's pictures (see the skins in theme.c). #included from
// main.c (after ui.c).
//
// Pink and cream with clouds and rainbows when light, a night sky with a
// moon and stars when dark. The pictures are SVG, drawn by mupdf like the
// rest of the interface: clouds (or the moon) at the right end of the tab
// bar, a pastel rainbow under the toolbar, and a goose with a pink bow,
// faint, in a corner of the command palette. And a secret: "honk" in
// the palette (see Honk! below).

constexpr uint32_t RAINBOW[] = { 0xFF9AA2, 0xFFC09F, 0xFFE29A, 0xB9EBC9, 0xA6D4FF, 0xC9B6FF, 0xFFB3DE };

// Draw an SVG picture fitted into `r` (keeping its shape, at the top
// left), `alpha` opaque.
static void ui_draw_svg(fz_device *dev, const char *svg, fz_rect where, float alpha) {
    fz_context *ctx = ui.ctx;
    const fz_rect r = where;
    fz_buffer   *buf  = nullptr;
    fz_stream   *stm  = nullptr;
    fz_document *doc  = nullptr;
    fz_page     *page = nullptr;
    fz_var(buf);
    fz_var(stm);
    fz_var(doc);
    fz_var(page);
    fz_try(ctx) {
        buf  = fz_new_buffer_from_shared_data(ctx, (const unsigned char *)svg, strlen(svg));
        stm  = fz_open_buffer(ctx, buf);
        doc  = fz_open_document_with_stream(ctx, "image/svg+xml", stm);
        page = fz_load_page(ctx, doc, 0);
        fz_rect b = fz_bound_page(ctx, page);
        float s = SDL_min((r.x1 - r.x0) / (b.x1 - b.x0), (r.y1 - r.y0) / (b.y1 - b.y0));
        fz_matrix m = fz_concat(fz_translate(-b.x0, -b.y0), fz_scale(s, s));
        m = fz_concat(m, fz_translate(r.x0, r.y0));
        if (alpha < 1.0f) fz_begin_group(ctx, dev, r, nullptr, 0, 0, FZ_BLEND_NORMAL, alpha);
        fz_run_page(ctx, page, dev, m, nullptr);
        if (alpha < 1.0f) fz_end_group(ctx, dev);
    }
    fz_always(ctx) {
        fz_drop_page(ctx, page);
        fz_drop_document(ctx, doc);
        fz_drop_stream(ctx, stm);
        fz_drop_buffer(ctx, buf);
    }
    fz_catch(ctx) {
        fprintf(stderr, "error: could not draw a picture: %s\n", fz_caught_message(ctx));
        fz_ignore_error(ctx);
    }
}

// A pastel rainbow running left to right across the rectangle.
static void pixmap_fill_rainbow(fz_pixmap *pix, int x, int y, int w, int h, bool dark, uint32_t under) {
    int n = (int)SDL_arraysize(RAINBOW);
    for (int px = 0; px < w; px++) {
        float t = (float)px / (float)SDL_max(1, w - 1) * (float)(n - 1);
        int i = SDL_min((int)t, n - 2);
        float f = t - (float)i;
        uint32_t a = RAINBOW[i], b = RAINBOW[i + 1], c = 0;
        for (int sh = 0; sh <= 16; sh += 8) {
            float v = (1.0f - f) * (float)((a >> sh) & 0xFF) + f * (float)((b >> sh) & 0xFF);
            if (dark) v = 0.75f * v + 0.25f * (float)((under >> sh) & 0xFF); // dimmer at night
            c |= (uint32_t)SDL_clamp((int)v, 0, 255) << sh;
        }
        pixmap_fill_rect(pix, x + px, y, 1, h, c);
    }
}

// --- The goose ---------------------------------------------------------------------
//
// A Canada goose with a pink bow on her head, facing left, in a 170 x 120
// box with her feet at y = 109. Drawn from parts so she can be posed: her
// neck swings about its base, her head tilts, her legs stride, and her
// wings fold or spread.

typedef struct {
    float neck;      // degrees, + leans back
    float tilt;      // head, degrees, + raises the bill
    float stride;    // legs, -1..1
    float bob;       // body, down, in the box's units
    float body;      // body, degrees
    bool  spread;    // wings spread (else folded)
    float wing;      // spread wings, degrees: 0 up, + down
    bool  legs;      // legs shown (tucked up in flight)
} GoosePose;

static const char GOOSE_BLACK[] = "#26221F";

static int goose_svg(char *out, int size, GoosePose p) {
    int n = 0;
#define PUT(...) (n += snprintf(out + n, (size_t)SDL_max(0, size - n), __VA_ARGS__))
    PUT("<svg xmlns='http://www.w3.org/2000/svg' width='170' height='120' viewBox='0 0 170 120'>"
        "<g transform='translate(0 %g) rotate(%g 100 70)'>", p.bob, p.body);
    // A wing, hinged at the shoulder.
    const char *wing =
        "<g transform='rotate(%g 96 58)'>"
        "<path d='M86 62 C84 40 94 18 116 2 C121 10 125 14 123 20 C129 22 131 28 127 32 C133 36 131 42 125 45 "
        "C129 51 122 57 110 61 Z' fill='%s'/>"
        "<path d='M116 2 C121 10 125 14 123 20 C129 22 131 28 127 32 L118 30 C112 22 112 12 116 2 Z' "
        "fill='%s' fill-opacity='0.85'/>"
        "<path d='M94 52 C98 40 104 30 112 22 M100 56 C106 48 112 42 120 38' fill='none' stroke='#A88E74' "
        "stroke-width='1.5' stroke-linecap='round'/></g>";
    if (p.spread) PUT(wing, p.wing + 18.0f, "#5A4634", GOOSE_BLACK); // the far one
    if (p.legs) {
        for (int k = 0; k < 2; k++) {
            float hip = k == 0 ? 88.0f : 100.0f, d = k == 0 ? p.stride : -p.stride;
            float fx = hip - 2.0f + 8.0f * d;
            PUT("<path d='M%g 84 L%g 106' stroke='%s' stroke-width='3' stroke-linecap='round'/>"
                "<path d='M%g 106 L%g 109 L%g 109 Z' fill='%s' stroke='%s' stroke-width='1.5' stroke-linejoin='round'/>",
                hip, fx, GOOSE_BLACK, fx, fx - 9.0f, fx + 2.0f, GOOSE_BLACK, GOOSE_BLACK);
        }
    }
    // Body: tail, back, pale breast, white under the tail.
    PUT("<path d='M146 62 L157 59 L151 69 Z' fill='%s'/>"
        "<path d='M60 70 C60 54 84 47 108 51 C126 54 140 59 149 63 C143 71 133 79 117 85 C97 91 72 89 64 81 "
        "C61 78 60 74 60 70 Z' fill='#8C7158'/>"
        "<path d='M60 70 C60 60 67 54 76 54 C73 66 76 78 82 88 C71 87 62 81 60 70 Z' fill='#EFE4D4'/>"
        "<path d='M118 84 C130 80 140 73 148 66 C144 77 134 84 120 88 Z' fill='#FFFFFF'/>", GOOSE_BLACK);
    // Neck and head: bill, head, white chinstrap, blush, eye, and the bow.
    PUT("<g transform='rotate(%g 68 60)'>"
        "<path d='M68 62 C61 48 55 36 52 24' fill='none' stroke='%s' stroke-width='10' stroke-linecap='round'/>"
        "<g transform='rotate(%g 50 20)'>"
        "<path d='M42 17 L30 21.5 L42 25 Z' fill='%s'/>"
        "<ellipse cx='50' cy='20' rx='11' ry='9.5' fill='%s'/>"
        "<path d='M52 15 C59 14 62 22 58 28 C54 31 47 30 44 27 C49 26 52 22 52 15 Z' fill='#FFFFFF'/>"
        "<ellipse cx='55' cy='24' rx='2.6' ry='1.8' fill='#FFB3D1'/>"
        "<circle cx='46' cy='17' r='2' fill='#FFFFFF'/><circle cx='46.4' cy='17.3' r='1.1' fill='%s'/>"
        "<g transform='translate(53 12.5) rotate(-12)'>"
        "<path d='M0 0 C-4 -8 -12 -8 -11 -1 C-10 4 -4 3 0 0 Z' fill='#FF8CC2' stroke='#E0559A' stroke-width='1.2'/>"
        "<path d='M0 0 C4 -8 12 -8 11 -1 C10 4 4 3 0 0 Z' fill='#FF8CC2' stroke='#E0559A' stroke-width='1.2'/>"
        "<path d='M-1 1 L-5 8 M1 1 L5 8' stroke='#E0559A' stroke-width='2' stroke-linecap='round'/>"
        "<circle cx='0' cy='0' r='2.6' fill='#E0559A'/></g></g></g>",
        p.neck, GOOSE_BLACK, p.tilt, GOOSE_BLACK, GOOSE_BLACK, GOOSE_BLACK);
    if (p.spread) {
        PUT(wing, p.wing, "#6B543F", GOOSE_BLACK);
    } else {
        PUT("<path d='M78 62 C94 51 120 53 143 62 C127 71 106 75 88 73 C82 71 78 67 78 62 Z' fill='#6B543F'/>"
            "<path d='M92 60 C100 64 112 66 124 64 M100 56 C108 60 118 61 130 60 M88 66 C98 70 110 71 120 70' "
            "fill='none' stroke='#A88E74' stroke-width='1.6' stroke-linecap='round'/>");
    }
    PUT("</g></svg>");
#undef PUT
    return n;
}

static const GoosePose GOOSE_STANDING = { .neck = -4.0f, .stride = -0.8f, .legs = true };

// --- Decorations -------------------------------------------------------------------

// Tab bar, right end: clouds and a little rainbow (light), or a moon and
// stars (dark). 200 x 30.
static const char FAIRYTALE_TAB_BAR_LIGHT[] =
    "<svg xmlns='http://www.w3.org/2000/svg' width='200' height='30' viewBox='0 0 200 30'>"
    // rainbow arc behind a cloud
    "<g fill='none' stroke-width='2.4'>"
    "<path d='M118 30 A26 26 0 0 1 170 30' stroke='#FF9AA2'/>"
    "<path d='M120.5 30 A23.5 23.5 0 0 1 167.5 30' stroke='#FFC09F'/>"
    "<path d='M123 30 A21 21 0 0 1 165 30' stroke='#FFE29A'/>"
    "<path d='M125.5 30 A18.5 18.5 0 0 1 162.5 30' stroke='#B9EBC9'/>"
    "<path d='M128 30 A16 16 0 0 1 160 30' stroke='#A6D4FF'/>"
    "<path d='M130.5 30 A13.5 13.5 0 0 1 157.5 30' stroke='#C9B6FF'/>"
    "</g>"
    // clouds
    "<g fill='#FFFFFF'>"
    "<path d='M150 27 C146 27 145 21 150 20 C150 15 157 13 160 17 C163 12 171 13 172 19 C177 18 180 24 176 27 Z'/>"
    "<path d='M112 27 C108 27 107 22 111 21 C111 17 117 15 119 19 C122 16 128 18 127 22 C131 22 131 27 128 27 Z'/>"
    "<path d='M40 18 C37 18 36 14 40 13 C40 10 45 9 47 12 C49 9 55 10 55 14 C58 14 59 18 56 18 Z' fill-opacity='0.85'/>"
    "<path d='M180 13 C178 13 177 10 180 9 C180 7 184 6 185 8 C187 6 191 7 191 10 C193 10 194 13 191 13 Z' fill-opacity='0.85'/>"
    "</g>"
    // sparkles and a heart
    "<g fill='#F59AC6'>"
    "<path d='M80 8 L81.2 11.8 L85 13 L81.2 14.2 L80 18 L78.8 14.2 L75 13 L78.8 11.8 Z'/>"
    "<path d='M195 22 L195.8 24.2 L198 25 L195.8 25.8 L195 28 L194.2 25.8 L192 25 L194.2 24.2 Z'/>"
    "<path d='M96 24 C96 22 93 21 92.5 23.5 C92 21 89 22 89 24 C89 26 92.5 28 92.5 28 C92.5 28 96 26 96 24 Z'/>"
    "</g></svg>";

static const char FAIRYTALE_TAB_BAR_DARK[] =
    "<svg xmlns='http://www.w3.org/2000/svg' width='200' height='30' viewBox='0 0 200 30'>"
    // crescent moon
    "<path d='M168 4 C159 6 156 18 163 24 C168 28 176 27 180 22 C172 24 164 18 165 10 C165.5 7.5 166.5 5.5 168 4 Z' fill='#FFE9A8'/>"
    // a dim cloud under it
    "<path d='M150 28 C146 28 145 23 150 22 C150 18 156 16 159 20 C162 16 169 17 170 22 C174 22 175 28 171 28 Z' fill='#4A3A66'/>"
    // stars
    "<g fill='#FFF3C4'>"
    "<path d='M120 6 L121.2 9.8 L125 11 L121.2 12.2 L120 16 L118.8 12.2 L115 11 L118.8 9.8 Z'/>"
    "<path d='M192 8 L192.8 10.2 L195 11 L192.8 11.8 L192 14 L191.2 11.8 L189 11 L191.2 10.2 Z'/>"
    "<path d='M86 18 L86.8 20.2 L89 21 L86.8 21.8 L86 24 L85.2 21.8 L83 21 L85.2 20.2 Z'/>"
    "</g><g fill='#D9C9FF'>"
    "<circle cx='140' cy='9' r='1.1'/><circle cx='102' cy='8' r='0.9'/><circle cx='60' cy='13' r='1'/>"
    "<circle cx='134' cy='22' r='0.8'/><circle cx='185' cy='26' r='0.9'/><circle cx='40' cy='7' r='0.8'/>"
    "</g>"
    "<path d='M100 25 C100 23 97 22 96.5 24.5 C96 22 93 23 93 25 C93 27 96.5 29 96.5 29 C96.5 29 100 27 100 25 Z' fill='#FF9CCB'/>"
    "</svg>";

// Toolbar, in the empty stretch between the zoom and search boxes. 220 x 34.
static const char FAIRYTALE_TOOLBAR_LIGHT[] =
    "<svg xmlns='http://www.w3.org/2000/svg' width='220' height='34' viewBox='0 0 220 34'>"
    "<g fill='#FCE4EE'>"
    "<path d='M30 28 C24 28 23 20 30 19 C30 12 40 10 44 16 C48 10 58 12 58 19 C64 19 65 28 59 28 Z'/>"
    "<path d='M150 25 C146 25 145 19 150 18 C150 13 157 11 160 15 C163 11 170 12 170 17 C175 17 176 25 171 25 Z'/>"
    "<path d='M98 14 C95 14 94 10 98 9.5 C98 6.5 103 5.5 105 8 C107 5.5 112 6.5 112 9.5 C115 9.5 116 14 112 14 Z'/>"
    "</g><g fill='#F7B8D4'>"
    "<path d='M78 22 L79 25 L82 26 L79 27 L78 30 L77 27 L74 26 L77 25 Z'/>"
    "<path d='M196 10 L197 13 L200 14 L197 15 L196 18 L195 15 L192 14 L195 13 Z'/>"
    "<path d='M130 28 C130 26.5 127.8 25.8 127.4 27.6 C127 25.8 124.8 26.5 124.8 28 C124.8 29.6 127.4 31 127.4 31 "
    "C127.4 31 130 29.6 130 28 Z'/>"
    "<path d='M14 10 C14 8.5 11.8 7.8 11.4 9.6 C11 7.8 8.8 8.5 8.8 10 C8.8 11.6 11.4 13 11.4 13 C11.4 13 14 11.6 14 10 Z'/>"
    "</g></svg>";

static const char FAIRYTALE_TOOLBAR_DARK[] =
    "<svg xmlns='http://www.w3.org/2000/svg' width='220' height='34' viewBox='0 0 220 34'>"
    "<path d='M150 27 C146 27 145 21 150 20 C150 15 157 13 160 17 C163 13 170 14 170 19 C175 19 176 27 171 27 Z' fill='#3A2D55'/>"
    "<g fill='#FFF3C4'>"
    "<path d='M40 8 L41 11 L44 12 L41 13 L40 16 L39 13 L36 12 L39 11 Z'/>"
    "<path d='M196 18 L197 21 L200 22 L197 23 L196 26 L195 23 L192 22 L195 21 Z'/>"
    "<path d='M110 10 L110.7 12.3 L113 13 L110.7 13.7 L110 16 L109.3 13.7 L107 13 L109.3 12.3 Z'/>"
    "</g><g fill='#B9A6E0'>"
    "<circle cx='70' cy='24' r='1'/><circle cx='88' cy='9' r='0.8'/><circle cx='130' cy='26' r='0.9'/>"
    "<circle cx='176' cy='8' r='1'/><circle cx='18' cy='22' r='0.8'/><circle cx='212' cy='9' r='0.7'/>"
    "</g></svg>";

// Behind the command palette's list: the goose, faint, on a cloud, in
// the bottom right corner. `r` is the list's area (pixmap pixels).
static void fairytale_palette_goose(fz_device *dev, fz_rect r, float pr) {
    float h = SDL_min(70.0f * pr, r.y1 - r.y0 - 8.0f * pr), w = h * 170.0f / 120.0f;
    if (h < 50.0f * pr) return; // too few entries: she stays hidden
    float x0 = r.x1 - w - 130.0f * pr, y0 = r.y1 - h - 4.0f * pr; // left of the shortcuts
    char svg[8192];
    goose_svg(svg, sizeof(svg), GOOSE_STANDING);
    char cloud[512];
    snprintf(cloud, sizeof(cloud),
             "<svg xmlns='http://www.w3.org/2000/svg' width='170' height='40' viewBox='0 0 170 40'>"
             "<path d='M40 34 C28 34 26 22 38 21 C38 11 54 7 60 15 C66 6 84 8 86 17 C94 10 110 13 110 21 "
             "C122 19 128 33 116 34 Z' fill='%s'/></svg>", theme.dark ? "#6A5590" : "#F7B8D4");
    float alpha = theme.dark ? 0.45f : 0.22f;
    ui_draw_svg(dev, cloud, fz_make_rect(x0, y0 + h * 0.76f, x0 + w, y0 + h * 0.76f + w * 40.0f / 170.0f), alpha);
    ui_draw_svg(dev, svg, fz_make_rect(x0, y0, x0 + w, y0 + h), alpha);
}

// --- Honk! -------------------------------------------------------------------------
//
// The palette's hidden entry (type "honk" or "goose", Fairytale skin
// only): the goose waddles in from the right along the bottom of the
// window, stops, looks up at the sky, and flies off out of the top left.
// She's drawn over everything and always finishes; the reader works as
// usual meanwhile, and draws a frame every GOOSE_FRAME_MS until she's gone.

constexpr Uint64 GOOSE_WALK_MS    = 4800; // in from the right
constexpr Uint64 GOOSE_STOP_MS    = 5400; // settle
constexpr Uint64 GOOSE_LOOK_MS    = 7400; // look up at the sky
constexpr Uint64 GOOSE_RAISE_MS   = 8200; // wings up
constexpr Uint64 GOOSE_FLIGHT_MS  = 10800; // flown out of the window: done
constexpr Sint64 GOOSE_FRAME_MS   = 16;
constexpr float  GOOSE_HEIGHT_PX  = 110.0f; // logical pixels, her 170 x 120 box
constexpr float  GOOSE_STEP_MS    = 600.0f; // one stride

typedef struct {
    bool   active;
    Uint64 start;
    SDL_Texture *texture;
    int    tex_w, tex_h;
} GooseFlight;

static GooseFlight goose_flight;

static void goose_flight_start(void) {
    if (goose_flight.active) return; // she's busy
    goose_flight.active = true;
    goose_flight.start  = SDL_GetTicks();
}

static float goose_ease(float t) { // 0..1, smooth at both ends
    t = SDL_clamp(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

static float goose_lerp(float a, float b, float t) { return a + (b - a) * t; }

// Where she is `ms` into her walk and flight in an out_w x out_h window,
// and how she stands: her box's top left (output pixels) in *x, *y.
static GoosePose goose_flight_pose(Uint64 ms, int out_w, int out_h, float pr, float *x, float *y) {
    float h = GOOSE_HEIGHT_PX * pr, w = h * 170.0f / 120.0f;
    float stop_x = (float)out_w * 0.55f - w / 2.0f;
    float ground = (float)out_h - h - 6.0f * pr; // her feet near the bottom edge
    float t = (float)ms;
    GoosePose p = { .legs = true };
    *x = stop_x;
    *y = ground;
    if (ms < GOOSE_WALK_MS) {
        float f = t / (float)GOOSE_WALK_MS;
        *x = goose_lerp((float)out_w, stop_x, 1.0f - (1.0f - f) * (1.0f - f)); // slowing down
        float phase = t / GOOSE_STEP_MS * SDL_PI_F;
        p.stride = 0.8f * SDL_sinf(phase);
        p.bob    = 1.5f * SDL_fabsf(SDL_sinf(phase));
        p.neck   = 3.0f * SDL_sinf(phase); // and her head nods with each step
        p.body   = 1.5f * SDL_sinf(phase);
    } else if (ms < GOOSE_STOP_MS) {
        // feet together
    } else if (ms < GOOSE_LOOK_MS) {
        float f = goose_ease((t - (float)GOOSE_STOP_MS) / 1000.0f);
        p.neck = 14.0f * f;
        p.tilt = 40.0f * f;
    } else if (ms < GOOSE_RAISE_MS) {
        float f = goose_ease((t - (float)GOOSE_LOOK_MS) / (float)(GOOSE_RAISE_MS - GOOSE_LOOK_MS));
        p.neck   = goose_lerp(14.0f, -30.0f, f);
        p.tilt   = goose_lerp(40.0f, 0.0f, f);
        p.spread = true;
        p.wing   = goose_lerp(80.0f, -10.0f, f); // up from her sides
        p.body   = -6.0f * f;
        p.bob    = 3.0f * SDL_sinf(f * SDL_PI_F); // a crouch before the jump
    } else {
        float f = (t - (float)GOOSE_RAISE_MS) / (float)(GOOSE_FLIGHT_MS - GOOSE_RAISE_MS); // 0..1
        float g = goose_ease(f * 4.0f); // into flying position, quickly
        p.neck   = goose_lerp(-30.0f, -58.0f, g);
        p.tilt   = goose_lerp(0.0f, 58.0f, g);
        p.body   = goose_lerp(-6.0f, -10.0f, g);
        p.spread = true;
        p.wing   = 45.0f - 60.0f * SDL_cosf(f * 9.0f * SDL_PI_F * 2.0f); // up and down, -15..105
        p.legs   = f < 0.12f;
        // Up and away to the top left, faster and faster, out of the window.
        float d = f * f;
        *x = stop_x - d * ((float)out_w * 0.55f + w);
        *y = ground - d * (ground + h * 1.2f) - 10.0f * pr * f;
    }
    return p;
}

// Draw her in `pose` into goose_flight.texture, w x h. Whether it worked.
static bool goose_flight_render(SDL_Renderer *renderer, GoosePose pose, int w, int h) {
    fz_context *ctx = ui.ctx;
    GooseFlight *g = &goose_flight;
    fz_pixmap *pix = nullptr;
    fz_device *dev = nullptr;
    bool ok = false;
    fz_var(pix);
    fz_var(dev);
    fz_var(ok);
    fz_try(ctx) {
        pix = fz_new_pixmap(ctx, fz_device_rgb(ctx), w, h, nullptr, 1);
        fz_clear_pixmap(ctx, pix); // transparent
        dev = fz_new_draw_device(ctx, fz_identity, pix);
        char svg[8192];
        goose_svg(svg, sizeof(svg), pose);
        ui_draw_svg(dev, svg, fz_make_rect(0, 0, (float)w, (float)h), 1.0f);
        fz_close_device(ctx, dev);
        if (!g->texture || g->tex_w != w || g->tex_h != h) {
            if (g->texture) SDL_DestroyTexture(g->texture);
            g->texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING, w, h);
            if (g->texture) SDL_SetTextureBlendMode(g->texture, SDL_BLENDMODE_BLEND_PREMULTIPLIED); // as mupdf draws
            g->tex_w = w;
            g->tex_h = h;
        }
        ok = g->texture && SDL_UpdateTexture(g->texture, nullptr, pix->samples, (int)pix->stride);
    }
    fz_always(ctx) {
        fz_drop_device(ctx, dev);
        fz_drop_pixmap(ctx, pix);
    }
    fz_catch(ctx) {
        fprintf(stderr, "error: could not draw the goose: %s\n", fz_caught_message(ctx));
        fz_ignore_error(ctx);
    }
    return ok;
}

// Draw her as she is now, if she's out; she's gone at the end.
static void goose_flight_draw(SDL_Renderer *renderer, int out_w, int out_h, float pr) {
    if (!goose_flight.active) return;
    Uint64 ms = SDL_GetTicks() - goose_flight.start;
    if (ms >= GOOSE_FLIGHT_MS) {
        goose_flight.active = false;
        return;
    }
    float x, y;
    GoosePose pose = goose_flight_pose(ms, out_w, out_h, pr, &x, &y);
    int h = (int)SDL_ceilf(GOOSE_HEIGHT_PX * pr), w = (int)SDL_ceilf((float)h * 170.0f / 120.0f);
    if (!goose_flight_render(renderer, pose, w, h)) return;
    SDL_FRect dst = { SDL_roundf(x), SDL_roundf(y), (float)w, (float)h };
    SDL_RenderTexture(renderer, goose_flight.texture, nullptr, &dst);
}
