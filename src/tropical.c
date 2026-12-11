// The Tropical skin's pictures (see the skins in theme.c). #included from
// main.c (after ui.c).
//
// A sunny river bank in the jungle when light, the same at sunset when
// dark. The sun and palm trees are at the right end of the tab bar. A river
// runs along the bottom of the toolbar, and an alligator swims in it with a
// penguin on its back while two more look on. Faint, in a corner of the
// command palette, a penguin has an island with a palm tree to itself, more
// or less. The pictures are SVG (ui_draw_svg).

// The parts, as SVG text to paste into a picture inside a <g transform>.

// A palm tree, its foot at (0, 0), 30 high, leaning right.
#define PALM(trunk, leaf, leaf2) \
    "<path d='M0 0 C0 -9 1.5 -16 6 -22' fill='none' stroke='" trunk "' stroke-width='2.2' stroke-linecap='round'/>" \
    "<g transform='translate(6 -22)'><g fill='" leaf2 "'>" \
    "<path d='M0 0 C1 -6 6 -9 11 -7 C7 -6 4 -3 0 0 Z'/><path d='M0 0 C-2 -6 -7 -8 -11 -5 C-7 -5 -3 -3 0 0 Z'/></g>" \
    "<g fill='" leaf "'>" \
    "<path d='M0 0 C5 -5 12 -3 14 4 C10 0 5 -1 0 0 Z'/><path d='M0 0 C-5 -5 -12 -2 -13 5 C-10 1 -5 -1 0 0 Z'/>" \
    "<path d='M0 0 C5 0 9 4 8 10 C6 6 3 3 0 0 Z'/><path d='M0 0 C-4 1 -8 5 -6 11 C-5 7 -3 3 0 0 Z'/></g>" \
    "<circle cx='-0.8' cy='1.2' r='1.3' fill='#8A5A2B'/><circle cx='1.5' cy='1.4' r='1.3' fill='#A56E38'/></g>"

// A penguin looking right, its feet at (0, 0), 30 high.
#define PENGUIN(coat) \
    "<g fill='#F59A23'><ellipse cx='-3' cy='-1' rx='3.4' ry='1.4'/><ellipse cx='3.6' cy='-1' rx='3.4' ry='1.4'/></g>" \
    "<path d='M0 -30 C4.5 -30 6.5 -27 6.5 -23.5 C6.5 -21 8.5 -17 8.5 -11 C8.5 -4.5 5 -1.5 0 -1.5 " \
    "C-5 -1.5 -8.5 -4.5 -8.5 -11 C-8.5 -17 -6.5 -21 -6.5 -23.5 C-6.5 -27 -4.5 -30 0 -30 Z' fill='" coat "'/>" \
    "<path d='M2 -19.5 C5.5 -18 7 -14.5 7 -11 C7 -5.5 4.5 -3 1 -3 C-2.5 -3 -4.5 -6 -4.5 -10.5 C-4.5 -15 -2 -19 2 -19.5 Z' fill='#FFFFFF'/>" \
    "<ellipse cx='2.8' cy='-23.6' rx='3.3' ry='3.1' fill='#FFFFFF'/><circle cx='3' cy='-24.4' r='1.1' fill='#14202A'/>" \
    "<path d='M5.4 -24.2 L11 -22.4 L5.4 -21.2 Z' fill='#F59A23'/>" \
    "<path d='M-6.5 -18 C-10.5 -14 -11 -10 -9.5 -6.5 C-6.5 -9 -5 -13 -5 -16.5 Z' fill='" coat "'/>"

// An alligator swimming right, 86 long; the water is at y = 0 and up to 4
// of it below that.
#define ALLIGATOR(hide, scutes) \
    "<path d='M14 -8 L17 -12.5 L20 -9.5 L23 -14 L26 -10.5 L29 -14.5 L32 -10.5 L35 -14.5 L38 -10.5 L41 -14 L44 -10 L47 -13 L50 -8 Z' fill='" scutes "'/>" \
    "<path d='M0 -9 C5 -3 10 -6 16 -8.5 C26 -12 40 -12 50 -8.5 C51 -13.5 58 -14 60 -9 C66 -7.5 72 -7.5 76 -8.5 " \
    "C79 -10.5 84 -9 84.5 -6 C85 -3 83 -2 81 -2 L58 -2 L58 4 L16 4 C8 4 2 -2 0 -9 Z' fill='" hide "'/>" \
    "<path d='M56 1.5 L80 1.5 C83 1.5 84 0 83 -1 L58 -2 Z' fill='" scutes "'/>" \
    "<path d='M62 -2 L63.5 0.8 L65 -2 Z M67 -2 L68.5 0.8 L70 -2 Z M72 -2 L73.5 0.8 L75 -2 Z M77 -2 L78.5 0.8 L80 -2 Z' fill='#FFFFFF'/>" \
    "<circle cx='55' cy='-10' r='2.5' fill='#FFE27A'/><ellipse cx='55.5' cy='-10' rx='0.8' ry='1.9' fill='#14202A'/>" \
    "<circle cx='81' cy='-7' r='0.8' fill='#14202A'/>"

// Tab bar, right end. 200 x 30. (The bank runs on past that: the picture is
// scaled to stay above the bar's bottom line, which leaves a gap at the right.)
static const char TROPICAL_TAB_BAR_LIGHT[] =
    "<svg xmlns='http://www.w3.org/2000/svg' width='200' height='30' viewBox='0 0 200 30'>"
    // the sun, high
    "<g stroke='#FFC22E' stroke-width='1.8' stroke-linecap='round'>"
    "<path d='M112 1.5 L112 3.5 M112 24.5 L112 26.5 M99.5 14 L101.5 14 M122.5 14 L124.5 14 "
    "M103.2 5.2 L104.6 6.6 M119.4 21.4 L120.8 22.8 M103.2 22.8 L104.6 21.4 M119.4 6.6 L120.8 5.2'/></g>"
    "<circle cx='112' cy='14' r='7.5' fill='#FFD34D'/>"
    // birds
    "<path d='M74 11 C76 8.5 78 8.5 79 11 C80 8.5 82 8.5 84 11 M60 18 C61.5 16 63 16 64 18 C65 16 66.5 16 68 18' "
    "fill='none' stroke='#6FA98A' stroke-width='1.2' stroke-linecap='round'/>"
    // the jungle behind, and the bank
    "<path d='M124 30 C126 23 132 22 136 25 C139 19 147 19 150 24 C154 18 163 18 166 23 C170 18 179 18 182 23 "
    "C186 19 194 19 200 22 L208 23 L208 30 Z' fill='#A9D99B'/>"
    "<g transform='translate(146 28.6) scale(0.95)'>" PALM("#B07B45", "#2E9E5B", "#57BD74") "</g>"
    "<g transform='translate(184 28.6) scale(-0.8 0.8)'>" PALM("#B07B45", "#2E9E5B", "#57BD74") "</g>"
    "<path d='M112 30 C122 26 132 27 142 28 C156 26 172 25 200 27 L208 28 L208 30 Z' fill='#6CC07A'/>"
    "</svg>";

static const char TROPICAL_TAB_BAR_DARK[] =
    "<svg xmlns='http://www.w3.org/2000/svg' width='200' height='30' viewBox='0 0 200 30'>"
    // the sun going down, its glow around it
    "<path d='M87.1 30 A25 25 0 1 1 136.9 30 Z' fill='#FF9A3C' fill-opacity='0.12'/>"
    "<path d='M93.1 30 A19 19 0 1 1 130.9 30 Z' fill='#FF9A3C' fill-opacity='0.18'/>"
    "<path d='M99.2 30 A13 13 0 1 1 124.8 30 Z' fill='#FFB347'/>"
    // first stars
    "<g fill='#FFF0B8'><circle cx='58' cy='9' r='0.9'/><circle cx='76' cy='17' r='0.7'/><circle cx='36' cy='14' r='0.7'/>"
    "<circle cx='168' cy='5' r='0.9'/><circle cx='194' cy='9' r='0.8'/></g>"
    "<path d='M124 30 C126 23 132 22 136 25 C139 19 147 19 150 24 C154 18 163 18 166 23 C170 18 179 18 182 23 "
    "C186 19 194 19 200 22 L208 23 L208 30 Z' fill='#1B4A3A'/>"
    "<g transform='translate(146 28.6) scale(0.95)'>" PALM("#7A5836", "#2F8A5C", "#256E4B") "</g>"
    "<g transform='translate(184 28.6) scale(-0.8 0.8)'>" PALM("#7A5836", "#2F8A5C", "#256E4B") "</g>"
    "<path d='M84 30 C104 26 132 27 142 28 C156 26 172 25 200 27 L208 28 L208 30 Z' fill='#17402F'/>"
    "</svg>";

// Toolbar, in the empty stretch between the zoom and search boxes, as
// tall as the toolbar: the river is drawn over its last few. 220 x 34.
static const char TROPICAL_TOOLBAR_LIGHT[] =
    "<svg xmlns='http://www.w3.org/2000/svg' width='220' height='34' viewBox='0 0 220 34'>"
    "<path d='M0 34 C4 28 16 27 30 27.5 C44 27 54 29 60 34 Z' fill='#F2DC9B'/>"
    "<g transform='translate(12 29)'>" PALM("#B07B45", "#2E9E5B", "#57BD74") "</g>"
    "<g transform='translate(35 29) scale(0.7)'>" PENGUIN("#2B3A48") "</g>"
    "<g transform='translate(48 30) scale(0.52)'>" PENGUIN("#2B3A48") "</g>"
    "<g transform='translate(112 18.6) scale(0.6)'>" PENGUIN("#2B3A48") "</g>"
    "<g transform='translate(82 28)'>" ALLIGATOR("#5FA552", "#44853D") "</g>"
    "</svg>";

static const char TROPICAL_TOOLBAR_DARK[] =
    "<svg xmlns='http://www.w3.org/2000/svg' width='220' height='34' viewBox='0 0 220 34'>"
    "<path d='M0 34 C4 28 16 27 30 27.5 C44 27 54 29 60 34 Z' fill='#6B5B3C'/>"
    "<g transform='translate(12 29)'>" PALM("#7A5836", "#2F8A5C", "#256E4B") "</g>"
    "<g transform='translate(35 29) scale(0.7)'>" PENGUIN("#4A6178") "</g>"
    "<g transform='translate(48 30) scale(0.52)'>" PENGUIN("#4A6178") "</g>"
    "<g transform='translate(112 18.6) scale(0.6)'>" PENGUIN("#4A6178") "</g>"
    "<g transform='translate(82 28)'>" ALLIGATOR("#4C8A4A", "#356B38") "</g>"
    "</svg>";

// Command palette. 170 x 120.
static const char TROPICAL_PALETTE[] =
    "<svg xmlns='http://www.w3.org/2000/svg' width='170' height='120' viewBox='0 0 170 120'>"
    "<circle cx='26' cy='24' r='14' fill='#FFC22E'/>"
    "<path d='M50 106 C60 90 84 88 104 89 C128 89 144 95 150 106 Z' fill='#E5C87A'/>"
    "<g transform='translate(108 92) scale(2.9)'>" PALM("#B07B45", "#2E9E5B", "#57BD74") "</g>"
    "<g transform='translate(82 95) scale(1.5)'>" PENGUIN("#2B3A48") "</g>"
    "<g transform='translate(2 106) scale(0.8)'>" ALLIGATOR("#5FA552", "#44853D") "</g>"
    "<path d='M0 106 C7 103 14 103 21 106 C28 109 35 109 42 106 C49 103 56 103 63 106 C70 109 77 109 84 106 "
    "C91 103 98 103 105 106 C112 109 119 109 126 106 C133 103 140 103 147 106 C154 109 162 109 170 106 C158 115 130 118 85 118 C40 118 12 115 0 106 Z' fill='#35B3BF'/>"
    "</svg>";

#undef PALM
#undef PENGUIN
#undef ALLIGATOR

// The river along the bottom of the toolbar: rippling water with a lighter
// crest. Each column's edges are blended by how much of a pixel they cover.
static void tropical_river(fz_pixmap *pix, float pr) {
    const uint32_t water = theme.dark ? 0x1F7F86 : 0x35B3BF, crest = theme.dark ? 0x4FB5B2 : 0x8FDCDC;
    for (int x = 0; x < pix->w; x++) {
        float top = (float)pix->h - (3.6f + 0.9f * SDL_sinf((float)x / (24.0f * pr) * 2.0f * SDL_PI_F)) * pr;
        float mid = top + 1.2f * pr; // where the crest ends
        for (int y = SDL_max(0, (int)top); y < pix->h; y++) {
            float in_river = SDL_clamp((float)(y + 1) - top, 0.0f, 1.0f);
            float in_water = SDL_clamp((float)(y + 1) - mid, 0.0f, 1.0f);
            unsigned char *p = pix->samples + y * pix->stride + x * pix->n;
            for (int c = 0; c < 3; c++) {
                int sh = 16 - 8 * c;
                float from = (float)((crest >> sh) & 0xFF), to = (float)((water >> sh) & 0xFF);
                float v = from + (to - from) * in_water;
                p[c] = (unsigned char)((float)p[c] + (v - (float)p[c]) * in_river);
            }
        }
    }
}

// Behind the command palette's list: the island, faint, in the bottom
// right corner. `r` is the list's area (pixmap pixels).
static void tropical_palette_island(fz_device *dev, fz_rect r, float pr) {
    float h = SDL_min(90.0f * pr, r.y1 - r.y0 - 8.0f * pr), w = h * 170.0f / 120.0f;
    if (h < 50.0f * pr) return; // too few entries for it
    float x0 = r.x1 - w - 130.0f * pr, y0 = r.y1 - h - 4.0f * pr; // left of the shortcuts
    ui_draw_svg(dev, TROPICAL_PALETTE, fz_make_rect(x0, y0, x0 + w, y0 + h), theme.dark ? 0.4f : 0.28f);
}
