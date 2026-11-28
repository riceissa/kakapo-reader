// Vertical scrollbar along the right edge of the document view.
// #included from main.c.
//
// Drag the thumb to scroll; click the track to jump the thumb (centered) to
// that spot and keep dragging from there. It has its own strip of the window
// (the document view is narrowed to make room) so it never covers the page.

constexpr float SCROLLBAR_W_PX       = 12.0f; // logical pixels
constexpr float SCROLLBAR_MIN_THUMB  = 24.0f; // logical pixels, so it stays grabbable in long documents
constexpr float SCROLLBAR_INSET_PX   = 2.0f;  // gap around the thumb

typedef struct {
    bool  scrollable; // false when the whole document fits
    float track_y, track_h;
    float thumb_y, thumb_h; // relative to the window, in output pixels
} ScrollbarGeometry;

static int scrollbar_width(float pr) {
    return (int)SDL_roundf(SCROLLBAR_W_PX * pr);
}

// Where the thumb is for reader r, in a track at (y, h) output pixels.
static ScrollbarGeometry scrollbar_geometry(const Reader *r, float track_y, float track_h, float pr) {
    ScrollbarGeometry g = { .track_y = track_y, .track_h = track_h };
    float view_pt = track_h / r->scale;
    float max_scroll = r->doc_h - view_pt;
    if (!r->doc || max_scroll <= 0.0f || track_h <= 0.0f) {
        g.thumb_y = track_y;
        g.thumb_h = track_h;
        return g;
    }
    g.scrollable = true;
    g.thumb_h = SDL_max(SCROLLBAR_MIN_THUMB * pr, track_h * view_pt / r->doc_h);
    g.thumb_h = SDL_min(g.thumb_h, track_h);
    g.thumb_y = track_y + (track_h - g.thumb_h) * SDL_clamp(r->scroll_y / max_scroll, 0.0f, 1.0f);
    return g;
}

// Scroll so the thumb's top edge is at thumb_y (output pixels).
static void scrollbar_drag_to(Reader *r, ScrollbarGeometry g, float thumb_y) {
    if (!g.scrollable || g.track_h <= g.thumb_h) return;
    float t = (thumb_y - g.track_y) / (g.track_h - g.thumb_h);
    r->scroll_y = SDL_clamp(t, 0.0f, 1.0f) * (r->doc_h - g.track_h / r->scale);
}

static void scrollbar_draw(SDL_Renderer *renderer, ScrollbarGeometry g, float x, float w, float pr,
                           bool hover, bool dragging) {
    SDL_FRect track = { x, g.track_y, w, g.track_h };
    SDL_SetRenderDrawColor(renderer, 30, 30, 30, 255);
    SDL_RenderFillRectF(renderer, &track);
    if (!g.scrollable) return;

    float inset = SDL_roundf(SCROLLBAR_INSET_PX * pr);
    SDL_FRect thumb = { x + inset, g.thumb_y + inset, w - 2.0f * inset, g.thumb_h - 2.0f * inset };
    Uint8 shade = dragging ? 170 : hover ? 135 : 95;
    SDL_SetRenderDrawColor(renderer, shade, shade, shade, 255);
    SDL_RenderFillRectF(renderer, &thumb);
}
