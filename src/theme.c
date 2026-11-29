// Light/dark theme. #included from main.c (before ui.c).
//
// Follows GNOME's color-scheme setting: 'prefer-dark' is dark, 'default'
// and 'prefer-light' are light. It's read with `gsettings get` at startup
// and watched with a `gsettings monitor` child process, whose output a
// thread turns into a THEME_EVENT, so the reader switches live. Set
// READER_THEME=dark or READER_THEME=light to override.
//
// The window's title bar on Wayland is drawn by libdecor's GTK plugin,
// which only reads the preference when the window is created. On every
// theme change we set GTK's gtk-application-prefer-dark-theme ourselves
// (the same thing Emacs 31's pure GTK build does), reaching the GTK the
// plugin already loaded with dlopen(RTLD_NOLOAD). No GTK, no effect.
//
// In the dark theme pages are recolored after rendering: white paper
// becomes a soft near-black and black ink a soft off-white (not a plain
// inversion, which is harshly contrasted), keeping the hue of colored
// content.

#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <sys/prctl.h>

typedef struct {
    bool     dark;
    uint32_t window_bg;    // behind and between pages
    uint32_t panel;        // toolbar, sidebar, active tab, dialogs
    uint32_t panel_dark;   // tab bar behind the tabs
    uint32_t field;        // inside text boxes
    uint32_t border;
    uint32_t text;
    uint32_t dim;          // secondary text, placeholders
    uint32_t invalid;      // errors, bad input
    uint32_t accent;       // folders, focus borders, active tab marker
    uint32_t selected;     // selected rows / text in boxes
    uint32_t scroll_track, scroll_thumb, scroll_hover, scroll_drag;
    uint32_t text_selection;        // selected text on pages: light, drawn over it this
    uint8_t  text_selection_alpha;  // opaque (0-255); dark, the background it gets (the
                                    // text turns white; see reader_draw_selection)
    uint32_t paper, ink;   // dark theme page recoloring (unused in light)
} Theme;

static const Theme THEME_LIGHT = {
    .dark         = false,
    .window_bg    = 0xD4D4D4,
    .panel        = 0xF3F3F3,
    .panel_dark   = 0xE1E1E1,
    .field        = 0xFFFFFF,
    .border       = 0xC2C2C2,
    .text         = 0x1F1F1F,
    .dim          = 0x707070,
    .invalid      = 0xC62828,
    .accent       = 0x1A66D0,
    .selected     = 0xC8DCF8,
    .scroll_track = 0xE8E8E8,
    .scroll_thumb = 0xB4B4B4,
    .scroll_hover = 0x969696,
    .scroll_drag  = 0x787878,
    .text_selection       = 0x286EFF,
    .text_selection_alpha = 80,
};

static const Theme THEME_DARK = {
    .dark         = true,
    .window_bg    = 0x121212,
    .panel        = 0x2B2B2B,
    .panel_dark   = 0x1E1E1E,
    .field        = 0x1E1E1E,
    .border       = 0x4A4A4A,
    .text         = 0xE0E0E0,
    .dim          = 0x8A8A8A,
    .invalid      = 0xFF6B6B,
    .accent       = 0x8AB4F8,
    .selected     = 0x2F4F7F,
    .scroll_track = 0x1E1E1E,
    .scroll_thumb = 0x5F5F5F,
    .scroll_hover = 0x878787,
    .scroll_drag  = 0xAAAAAA,
    .text_selection       = 0x4B64A5, // red high enough that the text reaches white
    .text_selection_alpha = 255,      // (unused)
    .paper        = 0x1E1E1E, // mostly black, not quite
    .ink          = 0xD2D0CC, // off-white, slightly warm
};

static Theme theme = THEME_LIGHT;
static Uint32 THEME_EVENT; // SDL user event; event.user.code = 1 for dark

static void theme_set(bool dark) {
    theme = dark ? THEME_DARK : THEME_LIGHT;
}

static bool theme_parse(const char *s) {
    return strstr(s, "prefer-dark") != nullptr;
}

// The current GNOME preference (false = light if it can't be read).
static bool theme_system_is_dark(void) {
    FILE *p = popen("gsettings get org.gnome.desktop.interface color-scheme 2>/dev/null", "r");
    if (!p) return false;
    char line[128] = "";
    if (!fgets(line, sizeof(line), p)) line[0] = 0;
    pclose(p);
    return theme_parse(line);
}

// Reads gsettings monitor's output from a pipe. Uses read(), not stdio: a
// thread blocked in fgets holds that FILE's lock, and glibc's exit()
// flushes all FILEs, so quitting would hang waiting for the next line.
static void *theme_watch_thread(void *arg) {
    int fd = (int)(intptr_t)arg;
    char line[256];
    int len = 0;
    for (;;) {
        char c;
        ssize_t n = read(fd, &c, 1);
        if (n <= 0) break; // gsettings exited
        if (c != '\n') {
            if (len + 1 < (int)sizeof(line)) line[len++] = c;
            continue;
        }
        line[len] = 0;
        len = 0;
        SDL_Event e = {};
        e.type = THEME_EVENT;
        e.user.code = theme_parse(line) ? 1 : 0;
        SDL_PushEvent(&e); // wakes up the main loop
    }
    close(fd);
    return nullptr;
}

// Start following the system setting. Call after SDL_Init.
static void theme_init(void) {
    THEME_EVENT = SDL_RegisterEvents(1);

    const char *forced = getenv("READER_THEME");
    if (forced && forced[0]) {
        theme_set(strcmp(forced, "dark") == 0);
        return; // no watching when overridden
    }
    theme_set(theme_system_is_dark());

    // gsettings monitor prints a line each time the key changes. It runs
    // as a child that dies with us (PR_SET_PDEATHSIG), so it never lingers.
    int fds[2];
    if (pipe(fds) != 0) return;
    pid_t pid = fork();
    if (pid < 0) { close(fds[0]); close(fds[1]); return; }
    if (pid == 0) {
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        dup2(fds[1], STDOUT_FILENO);
        close(fds[0]);
        close(fds[1]);
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) dup2(devnull, STDERR_FILENO);
        execlp("gsettings", "gsettings", "monitor", "org.gnome.desktop.interface", "color-scheme", (char *)nullptr);
        _exit(127);
    }
    close(fds[1]);
    pthread_t thread;
    if (pthread_create(&thread, nullptr, theme_watch_thread, (void *)(intptr_t)fds[0]) == 0) pthread_detach(thread);
    else close(fds[0]);
}

// Tell the GTK that draws our title bar (if it's loaded) which variant to
// use. Must run on the main thread, where libdecor runs GTK.
static void theme_sync_title_bar(bool dark) {
    void *gtk = dlopen("libgtk-3.so.0", RTLD_LAZY | RTLD_NOLOAD);
    if (!gtk) return;
    // dlsym on a library handle also searches its dependencies (GObject).
    void *(*settings_get_default)(void) = (void *(*)(void))dlsym(gtk, "gtk_settings_get_default");
    void (*object_set)(void *, const char *, ...) = (void (*)(void *, const char *, ...))dlsym(gtk, "g_object_set");
    void *settings = settings_get_default ? settings_get_default() : nullptr;
    if (settings && object_set) {
        object_set(settings, "gtk-application-prefer-dark-theme", dark ? 1 : 0, (char *)nullptr);
    }
    dlclose(gtk); // only drops the reference RTLD_NOLOAD took
}

// Dark theme page recoloring, in place on an RGB pixmap. Each pixel's
// luminance picks a point between ink (dark pixels) and paper (light
// pixels); its difference from gray is added back on, so colored text and
// figures keep their hue instead of flipping to the opposite color.
static void theme_recolor_pixmap(fz_pixmap *pix) {
    if (!theme.dark || pix->n < 3) return;
    // What each gray level becomes, per channel, worked out once rather
    // than per pixel: a page has millions of pixels, and this runs for
    // every page rendered (each tab switch, zoom, scroll to a new page).
    int paper[3] = { (theme.paper >> 16) & 0xFF, (theme.paper >> 8) & 0xFF, theme.paper & 0xFF };
    int ink[3]   = { (theme.ink >> 16) & 0xFF,   (theme.ink >> 8) & 0xFF,   theme.ink & 0xFF };
    unsigned char base[3][256];
    for (int c = 0; c < 3; c++) {
        for (int lum = 0; lum < 256; lum++) base[c][lum] = (unsigned char)(ink[c] + (paper[c] - ink[c]) * lum / 255);
    }
    for (int y = 0; y < pix->h; y++) {
        unsigned char *p = pix->samples + y * pix->stride;
        for (int x = 0; x < pix->w; x++, p += pix->n) {
            int r = p[0], g = p[1], b = p[2];
            if (r == g && g == b) {
                // Gray, like most of a page: its luminance is r itself.
                p[0] = base[0][r];
                p[1] = base[1][r];
                p[2] = base[2][r];
                continue;
            }
            int lum = (r * 77 + g * 150 + b * 29) >> 8; // 0..255
            for (int c = 0; c < 3; c++) {
                int v = base[c][lum] + (p[c] - lum);
                p[c] = (unsigned char)(v < 0 ? 0 : v > 255 ? 255 : v);
            }
        }
    }
}
