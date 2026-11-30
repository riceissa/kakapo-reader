// Scrollbars: a vertical one along the right edge of the document view, and
// a horizontal one along its bottom when the widest page is wider than the
// view. #included from main.c.
//
// Drag the thumb to scroll; click the track to jump the thumb (centered) to
// that spot and keep dragging from there. Each has its own strip of the
// window (the document view is narrowed or shortened to make room) so it
// never covers the page. The vertical strip is always there; the horizontal
// one only when there's something to scroll sideways.
//
// The geometry is along one axis: "pos" is y for the vertical bar and x for
// the horizontal one.

constexpr float SCROLLBAR_W_PX       = 12.0f; // logical pixels (the height of the horizontal one)
constexpr float SCROLLBAR_MIN_THUMB  = 24.0f; // logical pixels, so it stays grabbable in long documents
constexpr float SCROLLBAR_INSET_PX   = 2.0f;  // gap around the thumb

typedef struct {
    bool  scrollable; // false when the whole document fits
    float track_pos, track_len;
    float thumb_pos, thumb_len; // relative to the window, in output pixels
    float max_scroll;           // in points: how far the view's leading edge can go
} ScrollbarGeometry;

static int scrollbar_width(float pr) {
    return (int)SDL_roundf(SCROLLBAR_W_PX * pr);
}

// Where the thumb is in a track at (track_pos, track_len) output pixels, for
// a view of view_pt points whose leading edge is at scroll_pt in doc_pt.
static ScrollbarGeometry scrollbar_axis(float scroll_pt, float view_pt, float doc_pt,
                                        float track_pos, float track_len, float pr) {
    ScrollbarGeometry g = { .track_pos = track_pos, .track_len = track_len };
    g.max_scroll = doc_pt - view_pt;
    if (g.max_scroll <= 0.0f || track_len <= 0.0f) {
        g.thumb_pos = track_pos;
        g.thumb_len = track_len;
        return g;
    }
    g.scrollable = true;
    g.thumb_len = SDL_max(SCROLLBAR_MIN_THUMB * pr, track_len * view_pt / doc_pt);
    g.thumb_len = SDL_min(g.thumb_len, track_len);
    g.thumb_pos = track_pos + (track_len - g.thumb_len) * SDL_clamp(scroll_pt / g.max_scroll, 0.0f, 1.0f);
    return g;
}

// The vertical bar for reader r, in a track at (y, h) output pixels.
static ScrollbarGeometry scrollbar_geometry(const Reader *r, float track_y, float track_h, float pr) {
    if (!r->doc) return (ScrollbarGeometry){ .track_pos = track_y, .track_len = track_h,
                                             .thumb_pos = track_y, .thumb_len = track_h };
    return scrollbar_axis(r->scroll_y, track_h / r->scale, r->doc_h, track_y, track_h, pr);
}

// The horizontal bar for reader r, in a track at (x, w) output pixels; the
// view is as wide as the track.
static ScrollbarGeometry hscrollbar_geometry(const Reader *r, float track_x, float track_w, float pr) {
    if (!r->doc) return (ScrollbarGeometry){ .track_pos = track_x, .track_len = track_w,
                                             .thumb_pos = track_x, .thumb_len = track_w };
    float view_pt = track_w / r->scale;
    return scrollbar_axis(r->center_x - view_pt / 2.0f, view_pt, r->doc_w, track_x, track_w, pr);
}

// Where the view's leading edge goes (in points) with the thumb's leading
// edge at thumb_pos (output pixels).
static float scrollbar_scroll_at(ScrollbarGeometry g, float thumb_pos) {
    if (g.track_len <= g.thumb_len) return 0.0f;
    float t = (thumb_pos - g.track_pos) / (g.track_len - g.thumb_len);
    return SDL_clamp(t, 0.0f, 1.0f) * g.max_scroll;
}

// Scroll so the vertical thumb's top edge is at thumb_y (output pixels).
static void scrollbar_drag_to(Reader *r, ScrollbarGeometry g, float thumb_y) {
    if (!g.scrollable) return;
    r->scroll_y = scrollbar_scroll_at(g, thumb_y);
}

// Scroll so the horizontal thumb's left edge is at thumb_x (output pixels).
static void hscrollbar_drag_to(Reader *r, ScrollbarGeometry g, float thumb_x) {
    if (!g.scrollable) return;
    r->center_x = scrollbar_scroll_at(g, thumb_x) + g.track_len / r->scale / 2.0f;
}

// Draw a bar whose strip is at (cross, cross_w) across the track: x and
// width for the vertical bar, y and height for the horizontal one.
static void scrollbar_draw(SDL_Renderer *renderer, ScrollbarGeometry g, bool horizontal, float cross, float cross_w,
                           float pr, bool hover, bool dragging) {
    SDL_FRect track = horizontal ? (SDL_FRect){ g.track_pos, cross, g.track_len, cross_w }
                                 : (SDL_FRect){ cross, g.track_pos, cross_w, g.track_len };
    set_draw_color(renderer, theme.scroll_track);
    SDL_RenderFillRect(renderer, &track);
    if (!g.scrollable) return;

    float inset = SDL_roundf(SCROLLBAR_INSET_PX * pr);
    SDL_FRect thumb = horizontal
        ? (SDL_FRect){ g.thumb_pos + inset, cross + inset, g.thumb_len - 2.0f * inset, cross_w - 2.0f * inset }
        : (SDL_FRect){ cross + inset, g.thumb_pos + inset, cross_w - 2.0f * inset, g.thumb_len - 2.0f * inset };
    set_draw_color(renderer, dragging ? theme.scroll_drag : hover ? theme.scroll_hover : theme.scroll_thumb);
    SDL_RenderFillRect(renderer, &thumb);
}
