// Light/dark theme. #included from main.c (before ui.c).
//
// Two settings, each Auto, Light or Dark (the toolbar menu; saved by
// settings.c): one for the interface (`theme`: toolbar, tabs, sidebar,
// dialogs, the background between pages, the title bar) and one for the
// pages (`doc_theme`: page recoloring and the text selection), so a
// document that looks wrong dark can stay light. Auto follows the
// desktop's light/dark preference, for each on its own.
//
// The desktop's preference SDL reads from the Settings portal (GNOME's
// color-scheme: 'prefer-dark' is dark, 'default' and 'prefer-light' are
// light). The portal works the same inside a Flatpak sandbox. Set
// READER_THEME=dark or READER_THEME=light to stand in for it; it's read
// each time the theme is, so a test can change it and push
// SDL_EVENT_SYSTEM_THEME_CHANGED to switch live.
//
// Changes: SDL sends SDL_EVENT_SYSTEM_THEME_CHANGED, but while we sleep in
// SDL_WaitEvent it only looks at D-Bus every 3 seconds. So a thread of
// ours listens for the portal's SettingChanged signal itself and sends
// that event right away, with the new value. It uses libdbus through
// dlopen (SDL uses it too): no new build dependency. Without it, SDL's
// own (slower) event still comes.
//
// The window's title bar on Wayland is drawn by libdecor's GTK plugin,
// which only reads the preference when the window is created. On every
// theme change we set GTK's gtk-application-prefer-dark-theme ourselves
// (the same thing Emacs 31's pure GTK build does), reaching the GTK the
// plugin already loaded with dlopen(RTLD_NOLOAD). No GTK, no effect.
//
// That isn't enough: Ubuntu's dark style also switches the GTK theme to
// Yaru-dark (or Yaru-<accent>-dark), which is dark with or without the
// preference. So we set the GTK theme too (theme_gtk_pick): for a light
// interface on a dark desktop, Yaru-dark becomes Yaru. Setting it
// ourselves also means the title bar changes when we hear of the
// desktop's change, not a second or two later when GTK does.
//
// In a Flatpak GTK reads the theme from the portal, but a sandbox only
// has the GTK themes installed as Flatpak extensions
// (org.gtk.Gtk3theme.*), usually just the light one, and for a missing
// theme GTK falls back to plain Adwaita, dropping the dark preference: a
// light title bar. So there we pick the nearest installed theme: for a
// dark interface too, Yaru-dark becomes Yaru, which with the dark
// preference is dark.
//
// The plugin also draws the cursor over the title bar, in the desktop's
// cursor theme, which Ubuntu's libdecor reads from the Settings portal.
// The Flatpak runtime's is built without D-Bus and only reads
// XCURSOR_THEME/XCURSOR_SIZE: with neither set, it fell back to a tiny
// built-in cursor. So in a Flatpak we read them from the portal and set
// those before SDL_Init, which starts libdecor (theme_cursor_for_title_bar).
//
// Skins change how the interface looks in light and in dark: Default,
// Fairytale (fairytale.c) or Tropical (tropical.c). Never the pages: those
// look the same in every skin.
//
// In the dark document theme pages are recolored after rendering: white paper
// becomes a soft near-black and black ink a soft off-white (not a plain
// inversion, which is harshly contrasted), keeping the hue of colored
// content.

#include <dlfcn.h>
#include <pthread.h>
#include <stdatomic.h>

// Skins: how the interface looks, light and dark. The theme modes pick
// light or dark; the skin picks which light and which dark. Skins only
// change the interface, never the pages (doc_theme is always the default
// skin's). Saved by settings.c.
enum skin : int {
    SKIN_DEFAULT,
    SKIN_FAIRYTALE, // pink and cream, clouds and rainbows; a night sky when dark
    SKIN_TROPICAL,  // a sunny river in the jungle; sunset when dark
    SKIN_COUNT,
};

typedef struct {
    bool     dark;
    enum skin skin;
    uint32_t window_bg;    // behind and between pages
    uint32_t panel;        // toolbar, active tab, dialogs
    uint32_t sidebar;      // table of contents, folder tree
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
    .sidebar      = 0xF3F3F3,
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
    .sidebar      = 0x2B2B2B,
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

static const Theme THEME_FAIRYTALE_LIGHT = {
    .dark         = false,
    .skin         = SKIN_FAIRYTALE,
    .window_bg    = 0xF4E4EA, // pale rose
    .panel        = 0xFFF8EF, // cream
    .sidebar      = 0xFFF8EF,
    .panel_dark   = 0xFCE4EE, // pink
    .field        = 0xFFFFFF,
    .border       = 0xEDC6D6,
    .text         = 0x4A2C3A, // plum, readable on cream
    .dim          = 0x9A7488,
    .invalid      = 0xD03060,
    .accent       = 0xE0559A,
    .selected     = 0xFFD6E8,
    .scroll_track = 0xFBEDF2,
    .scroll_thumb = 0xF0B8CF,
    .scroll_hover = 0xE893B8,
    .scroll_drag  = 0xDA6FA0,
    .text_selection       = 0x286EFF,
    .text_selection_alpha = 80,
};

static const Theme THEME_FAIRYTALE_DARK = {
    .dark         = true,
    .skin         = SKIN_FAIRYTALE,
    .window_bg    = 0x1A1426, // night
    .panel        = 0x2A2040,
    .sidebar      = 0x2A2040,
    .panel_dark   = 0x1E1731,
    .field        = 0x1A1426,
    .border       = 0x4A3A66,
    .text         = 0xF3E8F1,
    .dim          = 0xA897B8,
    .invalid      = 0xFF7A9A,
    .accent       = 0xFF9CCB,
    .selected     = 0x55356A,
    .scroll_track = 0x1E1731,
    .scroll_thumb = 0x5A4878,
    .scroll_hover = 0x7D68A0,
    .scroll_drag  = 0xA690C8,
    .text_selection       = 0x4B64A5,
    .text_selection_alpha = 255,
    .paper        = 0x1E1E1E,
    .ink          = 0xD2D0CC,
};

static const Theme THEME_TROPICAL_LIGHT = {
    .dark         = false,
    .skin         = SKIN_TROPICAL,
    .window_bg    = 0xD2EBE4, // shallow water
    .panel        = 0xFFFAE6, // sunlit sand
    .sidebar      = 0xE6F5DC, // light green
    .panel_dark   = 0xDFF2D2, // young leaves
    .field        = 0xFFFFFF,
    .border       = 0xA8D0AC,
    .text         = 0x17392B, // deep jungle
    .dim          = 0x527264,
    .invalid      = 0xC4321C,
    .accent       = 0x0B7C84, // river
    .selected     = 0xFFE48F, // sunshine
    .scroll_track = 0xE4F3E2,
    .scroll_thumb = 0x9CCCA4,
    .scroll_hover = 0x6FB27F,
    .scroll_drag  = 0x4A9562,
    .text_selection       = 0x286EFF,
    .text_selection_alpha = 80,
};

static const Theme THEME_TROPICAL_DARK = {
    .dark         = true,
    .skin         = SKIN_TROPICAL,
    .window_bg    = 0x0A1916, // the jungle after sunset
    .panel        = 0x15302A,
    .sidebar      = 0x15302A,
    .panel_dark   = 0x0E231E,
    .field        = 0x0A1916,
    .border       = 0x2D5547,
    .text         = 0xEBF3E1,
    .dim          = 0x92B5A3,
    .invalid      = 0xFF8468,
    .accent       = 0xFFB84D, // the last of the sun
    .selected     = 0x1D5A5C, // river
    .scroll_track = 0x0E231E,
    .scroll_thumb = 0x356454,
    .scroll_hover = 0x4F8A74,
    .scroll_drag  = 0x74B197,
    .text_selection       = 0x4B64A5,
    .text_selection_alpha = 255,
    .paper        = 0x1E1E1E,
    .ink          = 0xD2D0CC,
};

enum theme_mode : int {
    THEME_MODE_AUTO, // the desktop's preference
    THEME_MODE_LIGHT,
    THEME_MODE_DARK,
};

static enum theme_mode theme_ui_mode  = THEME_MODE_AUTO;
static enum theme_mode theme_doc_mode = THEME_MODE_AUTO;
static enum skin       theme_skin     = SKIN_DEFAULT;

static Theme theme     = THEME_LIGHT; // the interface
static Theme doc_theme = THEME_LIGHT; // the pages

// The portal's color-scheme as our listener last heard it (0 no
// preference, 1 prefer dark, 2 prefer light), or -1 before any change.
static atomic_int theme_portal_scheme = -1;

// Whether the desktop prefers dark now: READER_THEME if set, else the
// desktop's preference (light if there's none). Call after SDL_Init.
static bool theme_system_dark(void) {
    const char *forced = getenv("READER_THEME");
    if (forced && forced[0]) return strcmp(forced, "dark") == 0;
    int scheme = atomic_load(&theme_portal_scheme);
    if (scheme >= 0) return scheme == 1;
    return SDL_GetSystemTheme() == SDL_SYSTEM_THEME_DARK;
}

typedef struct {
    bool ui, doc; // which of the two changed
} ThemeChange;

// Point `theme` and `doc_theme` at what the modes and the desktop say now.
static ThemeChange theme_update(void) {
    bool system = theme_system_dark();
    bool ui  = theme_ui_mode  == THEME_MODE_AUTO ? system : theme_ui_mode  == THEME_MODE_DARK;
    bool doc = theme_doc_mode == THEME_MODE_AUTO ? system : theme_doc_mode == THEME_MODE_DARK;
    ThemeChange c = { .ui = ui != theme.dark || theme_skin != theme.skin, .doc = doc != doc_theme.dark };
    if (theme_skin == SKIN_FAIRYTALE)     theme = ui ? THEME_FAIRYTALE_DARK : THEME_FAIRYTALE_LIGHT;
    else if (theme_skin == SKIN_TROPICAL) theme = ui ? THEME_TROPICAL_DARK : THEME_TROPICAL_LIGHT;
    else                                  theme = ui ? THEME_DARK : THEME_LIGHT;
    doc_theme = doc ? THEME_DARK : THEME_LIGHT;
    return c;
}

// The few libdbus functions we need. Its types are opaque pointers here,
// except an argument iterator, which is never more than 16 pointers
// (dbus-message.h).
typedef struct { void *opaque[16]; } ThemeDBusIter;
typedef struct {
    void    *(*bus_get_private)(int type, void *error);
    void     (*close)(void *conn);
    void     (*conn_unref)(void *conn);
    void    *(*new_method_call)(const char *dest, const char *path, const char *iface, const char *method);
    uint32_t (*append_args)(void *msg, int first_type, ...);
    void    *(*send_with_reply_and_block)(void *conn, void *msg, int timeout_ms, void *error);
    void     (*set_exit_on_disconnect)(void *conn, uint32_t exit);
    void     (*add_match)(void *conn, const char *rule, void *error);
    uint32_t (*read_write)(void *conn, int timeout_ms);
    void    *(*pop_message)(void *conn);
    uint32_t (*is_signal)(void *msg, const char *iface, const char *member);
    void     (*unref)(void *msg);
    uint32_t (*iter_init)(void *msg, ThemeDBusIter *it);
    int      (*iter_type)(ThemeDBusIter *it);
    uint32_t (*iter_next)(ThemeDBusIter *it);
    void     (*iter_recurse)(ThemeDBusIter *it, ThemeDBusIter *sub);
    void     (*iter_get)(ThemeDBusIter *it, void *value);
} ThemeDBus;

static ThemeDBus theme_dbus;

// SettingChanged("org.freedesktop.appearance", "color-scheme", <uint32>):
// the value, or -1 if msg isn't that.
static int theme_scheme_from_signal(void *msg) {
    ThemeDBus *d = &theme_dbus;
    if (!d->is_signal(msg, "org.freedesktop.portal.Settings", "SettingChanged")) return -1;
    ThemeDBusIter it, value;
    const char *ns = nullptr, *key = nullptr;
    if (!d->iter_init(msg, &it) || d->iter_type(&it) != 's') return -1;
    d->iter_get(&it, &ns);
    if (!d->iter_next(&it) || d->iter_type(&it) != 's') return -1;
    d->iter_get(&it, &key);
    if (strcmp(ns, "org.freedesktop.appearance") != 0 || strcmp(key, "color-scheme") != 0) return -1;
    if (!d->iter_next(&it) || d->iter_type(&it) != 'v') return -1;
    d->iter_recurse(&it, &value);
    if (d->iter_type(&value) != 'u') return -1;
    uint32_t scheme = 0;
    d->iter_get(&value, &scheme);
    return (int)scheme;
}

// Blocks on its own connection to the session bus until a signal comes.
static void *theme_listen_thread(void *arg) {
    ThemeDBus *d = &theme_dbus;
    void *conn = d->bus_get_private(0 /* DBUS_BUS_SESSION */, nullptr);
    if (!conn) return nullptr;
    d->set_exit_on_disconnect(conn, 0); // libdbus would exit() the app otherwise
    d->add_match(conn, "type='signal',interface='org.freedesktop.portal.Settings',member='SettingChanged',"
                       "arg0='org.freedesktop.appearance',arg1='color-scheme'", nullptr);
    while (d->read_write(conn, -1)) { // false: the bus went away
        for (void *msg; (msg = d->pop_message(conn));) {
            int scheme = theme_scheme_from_signal(msg);
            d->unref(msg);
            if (scheme < 0) continue;
            atomic_store(&theme_portal_scheme, scheme);
            SDL_Event e = { .type = SDL_EVENT_SYSTEM_THEME_CHANGED };
            SDL_PushEvent(&e); // wakes up the main loop
        }
    }
    return nullptr;
}

// Find the libdbus functions. False if there's no libdbus (or it's
// missing some).
static bool theme_dbus_load(void) {
    static int loaded; // 0 not tried, 1 ok, -1 failed
    if (loaded) return loaded > 0;
    loaded = -1;
    void *lib = dlopen("libdbus-1.so.3", RTLD_LAZY);
    if (!lib) return false; // kept open: the listener uses it for good
    theme_dbus = (ThemeDBus){
        .bus_get_private        = (void *(*)(int, void *))dlsym(lib, "dbus_bus_get_private"),
        .close                  = (void (*)(void *))dlsym(lib, "dbus_connection_close"),
        .conn_unref             = (void (*)(void *))dlsym(lib, "dbus_connection_unref"),
        .new_method_call        = (void *(*)(const char *, const char *, const char *, const char *))dlsym(lib, "dbus_message_new_method_call"),
        .append_args            = (uint32_t (*)(void *, int, ...))dlsym(lib, "dbus_message_append_args"),
        .send_with_reply_and_block = (void *(*)(void *, void *, int, void *))dlsym(lib, "dbus_connection_send_with_reply_and_block"),
        .set_exit_on_disconnect = (void (*)(void *, uint32_t))dlsym(lib, "dbus_connection_set_exit_on_disconnect"),
        .add_match              = (void (*)(void *, const char *, void *))dlsym(lib, "dbus_bus_add_match"),
        .read_write             = (uint32_t (*)(void *, int))dlsym(lib, "dbus_connection_read_write"),
        .pop_message            = (void *(*)(void *))dlsym(lib, "dbus_connection_pop_message"),
        .is_signal              = (uint32_t (*)(void *, const char *, const char *))dlsym(lib, "dbus_message_is_signal"),
        .unref                  = (void (*)(void *))dlsym(lib, "dbus_message_unref"),
        .iter_init              = (uint32_t (*)(void *, ThemeDBusIter *))dlsym(lib, "dbus_message_iter_init"),
        .iter_type              = (int (*)(ThemeDBusIter *))dlsym(lib, "dbus_message_iter_get_arg_type"),
        .iter_next              = (uint32_t (*)(ThemeDBusIter *))dlsym(lib, "dbus_message_iter_next"),
        .iter_recurse           = (void (*)(ThemeDBusIter *, ThemeDBusIter *))dlsym(lib, "dbus_message_iter_recurse"),
        .iter_get               = (void (*)(ThemeDBusIter *, void *))dlsym(lib, "dbus_message_iter_get_basic"),
    };
    ThemeDBus *d = &theme_dbus;
    if (!d->bus_get_private || !d->close || !d->conn_unref || !d->new_method_call || !d->append_args ||
        !d->send_with_reply_and_block || !d->set_exit_on_disconnect || !d->add_match || !d->read_write ||
        !d->pop_message || !d->is_signal || !d->unref || !d->iter_init || !d->iter_type || !d->iter_next ||
        !d->iter_recurse || !d->iter_get) {
        return false;
    }
    loaded = 1;
    return true;
}

// Start listening for theme changes (see the top of the file). Call after
// SDL_Init (the thread pushes SDL events). Not when READER_THEME overrides.
static void theme_listen(void) {
    const char *forced = getenv("READER_THEME");
    if (forced && forced[0]) return;
    if (!theme_dbus_load()) return;
    pthread_t thread;
    if (pthread_create(&thread, nullptr, theme_listen_thread, nullptr) == 0) pthread_detach(thread);
}

// Settings.ReadOne(ns, key) on conn: the reply (unref it), with `value`
// on the setting's value, or nullptr.
static void *theme_portal_read(void *conn, const char *ns, const char *key, ThemeDBusIter *value) {
    ThemeDBus *d = &theme_dbus;
    void *msg = d->new_method_call("org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
                                   "org.freedesktop.portal.Settings", "ReadOne");
    if (!msg) return nullptr;
    void *reply = nullptr;
    if (d->append_args(msg, 's', &ns, 's', &key, 0 /* DBUS_TYPE_INVALID */)) {
        reply = d->send_with_reply_and_block(conn, msg, 1000, nullptr); // don't hold up startup for long
    }
    d->unref(msg);
    ThemeDBusIter it;
    if (reply && d->iter_init(reply, &it) && d->iter_type(&it) == 'v') {
        d->iter_recurse(&it, value);
        return reply;
    }
    if (reply) d->unref(reply);
    return nullptr;
}

// In a Flatpak, pass the desktop's cursor theme and size to the libdecor
// that draws the title bar (see the top of the file). Call before SDL_Init:
// libdecor reads them when SDL starts it. Leaves XCURSOR_THEME alone if set.
static void theme_cursor_for_title_bar(void) {
    if (!in_flatpak() || getenv("XCURSOR_THEME") || !theme_dbus_load()) return;
    ThemeDBus *d = &theme_dbus;
    void *conn = d->bus_get_private(0 /* DBUS_BUS_SESSION */, nullptr);
    if (!conn) return;
    d->set_exit_on_disconnect(conn, 0);
    ThemeDBusIter v;
    void *reply = theme_portal_read(conn, "org.gnome.desktop.interface", "cursor-theme", &v);
    if (reply) {
        const char *name = nullptr;
        if (d->iter_type(&v) == 's') d->iter_get(&v, &name);
        if (name && name[0]) setenv("XCURSOR_THEME", name, 1);
        d->unref(reply);
    }
    reply = theme_portal_read(conn, "org.gnome.desktop.interface", "cursor-size", &v);
    if (reply) {
        int32_t size = 0;
        if (d->iter_type(&v) == 'i') d->iter_get(&v, &size);
        char text[16];
        snprintf(text, sizeof(text), "%d", (int)size);
        if (size > 0 && !getenv("XCURSOR_SIZE")) setenv("XCURSOR_SIZE", text, 1);
        d->unref(reply);
    }
    d->close(conn);
    d->conn_unref(conn);
}

// Whether GTK 3 can load the theme called name: built in, or a
// <dir>/name/gtk-3.0/gtk.css in a folder GTK searches (the user's, then
// each of XDG_DATA_DIRS; Flatpak theme extensions are under one of those).
static bool theme_gtk_exists(const char *name) {
    if (strcmp(name, "Adwaita") == 0 || strcmp(name, "HighContrast") == 0 ||
        strcmp(name, "HighContrastInverse") == 0) return true;
    char path[PATH_MAX];
    const char *home = getenv("HOME");
    const char *data_home = getenv("XDG_DATA_HOME");
    if (data_home && data_home[0]) {
        snprintf(path, sizeof path, "%s/themes/%s/gtk-3.0/gtk.css", data_home, name);
        if (access(path, R_OK) == 0) return true;
    }
    if (home) {
        snprintf(path, sizeof path, "%s/.themes/%s/gtk-3.0/gtk.css", home, name);
        if (access(path, R_OK) == 0) return true;
    }
    const char *dirs = getenv("XDG_DATA_DIRS");
    if (!dirs || !dirs[0]) dirs = "/usr/local/share:/usr/share";
    for (const char *d = dirs; *d; ) {
        size_t n = strcspn(d, ":");
        snprintf(path, sizeof path, "%.*s/themes/%s/gtk-3.0/gtk.css", (int)n, d, name);
        if (n && access(path, R_OK) == 0) return true;
        d += n + (d[n] == ':');
    }
    return false;
}

// The GTK theme for the title bar, into out, from the desktop's (name).
// For a light one, name without a "-dark" ending (Yaru-dark: Yaru) if
// that's installed: the desktop's dark style picks a dark theme, which
// stays dark even without the dark preference. Then, if that isn't
// installed (a Flatpak), the nearest one that is: without a "-dark"
// ending (Yaru-blue-dark: Yaru-blue), else up to the first '-' (Yaru),
// else Adwaita. The dark preference supplies the dark.
static void theme_gtk_pick(const char *name, bool dark, char *out, size_t size) {
    snprintf(out, size, "%s", name);
    size_t n = strlen(out);
    if (!dark && n > 5 && strcmp(out + n - 5, "-dark") == 0) {
        out[n - 5] = 0;
        if (theme_gtk_exists(out)) return;
        out[n - 5] = '-';
    }
    if (theme_gtk_exists(out)) return;
    size_t len = strlen(out);
    if (len > 5 && strcmp(out + len - 5, "-dark") == 0) {
        out[len - 5] = 0;
        if (theme_gtk_exists(out)) return;
    }
    char *dash = strchr(out, '-');
    if (dash) {
        *dash = 0;
        if (theme_gtk_exists(out)) return;
    }
    snprintf(out, size, "Adwaita");
}

// Tell the GTK that draws our title bar (if it's loaded) which variant to
// use. Must run on the main thread, where libdecor runs GTK.
static void theme_sync_title_bar(bool dark) {
    void *gtk = dlopen("libgtk-3.so.0", RTLD_LAZY | RTLD_NOLOAD);
    if (!gtk) return;
    // dlsym on a library handle also searches its dependencies (GObject).
    void *(*settings_get_default)(void) = (void *(*)(void))dlsym(gtk, "gtk_settings_get_default");
    void (*object_set)(void *, const char *, ...) = (void (*)(void *, const char *, ...))dlsym(gtk, "g_object_set");
    void (*object_get)(void *, const char *, ...) = (void (*)(void *, const char *, ...))dlsym(gtk, "g_object_get");
    void (*reset_property)(void *, const char *) = (void (*)(void *, const char *))dlsym(gtk, "gtk_settings_reset_property");
    void (*g_free)(void *) = (void (*)(void *))dlsym(gtk, "g_free");
    void *settings = settings_get_default ? settings_get_default() : nullptr;
    if (settings && object_set) {
        object_set(settings, "gtk-application-prefer-dark-theme", dark ? 1 : 0, (char *)nullptr);
    }
    // The theme itself (theme_gtk_pick): the light variant of a dark
    // one for a light interface, and in a Flatpak an installed one (see
    // the top of the file). Every time, and set by us (which outranks the
    // desktop's value), so a theme change GTK hears of after this can't
    // undo it: the interface can be set lighter or darker than the
    // desktop, and GTK hears of the desktop's changes a second or two
    // after we do. First drop our last choice to see the desktop's
    // theme again (perhaps not yet its newest: either way the light or
    // dark variant comes out of the same family).
    if (settings && object_set && object_get && reset_property && g_free) {
        reset_property(settings, "gtk-theme-name");
        char *name = nullptr;
        object_get(settings, "gtk-theme-name", &name, (char *)nullptr);
        char pick[256];
        theme_gtk_pick(name ? name : "Adwaita", dark, pick, sizeof pick);
        object_set(settings, "gtk-theme-name", pick, (char *)nullptr);
        g_free(name);
    }
    dlclose(gtk); // only drops the reference RTLD_NOLOAD took
}

// Dark theme page recoloring, in place on an RGB pixmap. Each pixel's
// luminance picks a point between ink (dark pixels) and paper (light
// pixels); its difference from gray is added back on, so colored text and
// figures keep their hue instead of flipping to the opposite color.
// `t` is the page theme the page was asked for in (a copy of doc_theme:
// this runs on the render thread, and doc_theme can change meanwhile).
static void theme_recolor_pixmap(fz_pixmap *pix, const Theme *t) {
    if (!t->dark || pix->n < 3) return;
    // What each gray level becomes, per channel, worked out once rather
    // than per pixel: a page has millions of pixels, and this runs for
    // every page rendered (each tab switch, zoom, scroll to a new page).
    int paper[3] = { (t->paper >> 16) & 0xFF, (t->paper >> 8) & 0xFF, t->paper & 0xFF };
    int ink[3]   = { (t->ink >> 16) & 0xFF,   (t->ink >> 8) & 0xFF,   t->ink & 0xFF };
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
