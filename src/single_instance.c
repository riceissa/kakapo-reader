// Single instance. #included from main.c.
//
// The first reader listens on a Unix socket ($XDG_RUNTIME_DIR/APP_ID.sock).
// That works in a Flatpak too: every instance of the app sees the same
// $XDG_RUNTIME_DIR (the host's /run/user/<uid>/.flatpak/APP_ID/xdg-run).
// A later launch (double-clicking a file, "Open With", the app grid)
// connects to it instead of starting a second window: it sends the files
// to open and its Wayland activation token, then exits. The running reader
// opens the files in new tabs and raises its window.
//
// Message: lines of "open <absolute path>" and at most one
// "activate <token>", ended by closing the connection.
//
// Raising: GNOME only lets a window take focus with an activation token
// from whoever launched it, and SDL_RaiseWindow doesn't take one.
// So we call xdg_activation_v1.activate ourselves, through the
// libwayland-client SDL already loaded (dlopen RTLD_NOLOAD, as with GTK in
// theme.c): no new build dependency. Elsewhere (X11) SDL_RaiseWindow it is.

#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/un.h>

constexpr int SINGLE_INSTANCE_MAX_MESSAGE = 256 * 1024;

static Uint32 SINGLE_INSTANCE_EVENT; // event.user.data1 = malloc'd message, NUL-terminated
static int    single_instance_fd = -1;
static char   single_instance_path[sizeof(((struct sockaddr_un *)0)->sun_path)];

// $XDG_RUNTIME_DIR/APP_ID.sock, or /tmp/APP_ID-<uid>.sock if there's no
// runtime dir or its path is too long for a socket address (108 bytes).
static bool single_instance_socket_path(struct sockaddr_un *addr) {
    *addr = (struct sockaddr_un){ .sun_family = AF_UNIX };
    const char *runtime = getenv("XDG_RUNTIME_DIR");
    if (runtime && runtime[0] == '/') {
        int n = snprintf(addr->sun_path, sizeof(addr->sun_path), "%s/%s.sock", runtime, APP_ID);
        if (n > 0 && (size_t)n < sizeof(addr->sun_path)) return true;
    }
    int n = snprintf(addr->sun_path, sizeof(addr->sun_path), "/tmp/%s-%d.sock", APP_ID, (int)getuid());
    return n > 0 && (size_t)n < sizeof(addr->sun_path);
}

static bool write_all(int fd, const char *s, size_t len) {
    while (len > 0) {
        ssize_t n = write(fd, s, len);
        if (n <= 0) return false;
        s += n;
        len -= (size_t)n;
    }
    return true;
}

// Try to hand our files to a running reader. Returns true if one took
// them (and we should exit).
static bool single_instance_forward(int argc, char **argv) {
    struct sockaddr_un addr;
    if (!single_instance_socket_path(&addr)) return false;
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return false;
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return false;
    }

    bool ok = true;
    char cwd[PATH_MAX];
    if (!getcwd(cwd, sizeof(cwd))) cwd[0] = 0;
    for (int i = 1; i < argc && ok; i++) {
        // Absolute, but without resolving symlinks (like reader_open).
        char line[PATH_MAX * 2 + 16];
        int n = argv[i][0] == '/' ? snprintf(line, sizeof(line), "open %s", argv[i])
                                  : snprintf(line, sizeof(line), "open %s/%s", cwd, argv[i]);
        if (n <= 0 || (size_t)n + 1 >= sizeof(line)) continue;
        if (!path_is_one_line(line)) { // it would arrive as lines of its own
            fprintf(stderr, "error: could not open '%s': file names with line breaks aren't supported\n", argv[i]);
            continue;
        }
        line[n++] = '\n';
        ok = write_all(fd, line, (size_t)n);
    }
    const char *token = getenv("XDG_ACTIVATION_TOKEN");
    if (ok && token && path_is_one_line(token)) {
        char line[1024];
        int n = snprintf(line, sizeof(line), "activate %s\n", token);
        if (n > 0 && (size_t)n < sizeof(line)) ok = write_all(fd, line, (size_t)n);
    }
    close(fd);
    return ok;
}

static void *single_instance_thread(void *arg) {
    for (;;) {
        int client = accept(single_instance_fd, nullptr, nullptr);
        if (client < 0) {
            if (errno == EINTR) continue;
            return nullptr; // socket closed at exit
        }
        fcntl(client, F_SETFD, FD_CLOEXEC); // don't leak into xdg-open etc.
        char *msg = malloc(SINGLE_INSTANCE_MAX_MESSAGE + 1);
        size_t len = 0;
        ssize_t n;
        while (msg && len < SINGLE_INSTANCE_MAX_MESSAGE &&
               (n = read(client, msg + len, SINGLE_INSTANCE_MAX_MESSAGE - len)) > 0) {
            len += (size_t)n;
        }
        close(client);
        if (!msg) continue;
        msg[len] = 0;
        SDL_Event e = {};
        e.type = SINGLE_INSTANCE_EVENT;
        e.user.data1 = msg;
        if (!SDL_PushEvent(&e)) free(msg);
    }
}

static void single_instance_stop(void) {
    if (single_instance_fd < 0) return;
    unlink(single_instance_path);
    shutdown(single_instance_fd, SHUT_RDWR); // wakes the accept()
    close(single_instance_fd);
    single_instance_fd = -1;
}

// Become the running reader. Call after SDL_Init (events) and before
// loading the session. Returns false if another reader got there first
// (then forward to it instead).
static bool single_instance_listen(void) {
    SINGLE_INSTANCE_EVENT = SDL_RegisterEvents(1);
    struct sockaddr_un addr;
    if (!single_instance_socket_path(&addr)) return true; // no socket: just run
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return true;

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        if (errno != EADDRINUSE) { close(fd); return true; }
        // Left over from a reader that crashed, or someone else just took it?
        int probe = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        bool alive = probe >= 0 && connect(probe, (struct sockaddr *)&addr, sizeof(addr)) == 0;
        if (probe >= 0) close(probe);
        if (alive) { close(fd); return false; }
        unlink(addr.sun_path);
        if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) { close(fd); return errno != EADDRINUSE; }
    }
    if (listen(fd, 8) != 0) { close(fd); unlink(addr.sun_path); return true; }

    single_instance_fd = fd;
    memcpy(single_instance_path, addr.sun_path, sizeof(single_instance_path));
    pthread_t thread;
    if (pthread_create(&thread, nullptr, single_instance_thread, nullptr) == 0) pthread_detach(thread);
    return true;
}

// --- Raising the window with an activation token (Wayland) -----------------

// Just enough of libwayland-client's ABI (wayland-util.h) to describe one
// protocol interface and make two requests, without its headers.
struct si_wl_message   { const char *name; const char *signature; const void **types; };
struct si_wl_interface {
    const char *name; int version;
    int method_count; const struct si_wl_message *methods;
    int event_count;  const struct si_wl_message *events;
};

static const void *si_activation_token_types[] = { nullptr };
static const void *si_activate_types[]         = { nullptr, nullptr };
static const struct si_wl_message si_activation_requests[] = {
    { "destroy", "", nullptr },
    { "get_activation_token", "n", si_activation_token_types },
    { "activate", "so", si_activate_types }, // opcode 2: token, wl_surface
};
static const struct si_wl_interface si_xdg_activation_v1 = { "xdg_activation_v1", 1, 3, si_activation_requests, 0, nullptr };

typedef struct {
    void *(*marshal_flags)(void *proxy, uint32_t opcode, const void *interface, uint32_t version, uint32_t flags, ...);
    uint32_t (*get_version)(void *proxy);
    void *(*create_wrapper)(void *proxy);
    void  (*wrapper_destroy)(void *proxy);
    void  (*set_queue)(void *proxy, void *queue);
    int   (*add_listener)(void *proxy, void (**listener)(void), void *data);
    void  (*proxy_destroy)(void *proxy);
    void *(*create_queue)(void *display);
    void  (*queue_destroy)(void *queue);
    int   (*roundtrip_queue)(void *display, void *queue);
    int   (*flush)(void *display);
    const void *registry_interface;
    void *activation; // bound xdg_activation_v1, filled by the registry listener
} SiWayland;

static void si_registry_global(void *data, void *registry, uint32_t name, const char *interface, uint32_t version) {
    SiWayland *w = data;
    if (strcmp(interface, "xdg_activation_v1") == 0 && !w->activation) {
        // wl_registry.bind (opcode 0): name, then the new_id as (interface name, version, id)
        w->activation = w->marshal_flags(registry, 0, &si_xdg_activation_v1, 1, 0,
                                         name, si_xdg_activation_v1.name, 1u, nullptr);
    }
}
static void si_registry_global_remove(void *data, void *registry, uint32_t name) {}

// Ask the compositor to raise and focus our window with `token`. Returns
// false if that wasn't possible here (not Wayland, no xdg-activation).
static bool single_instance_activate_wayland(SDL_Window *window, const char *token) {
    SDL_PropertiesID props = SDL_GetWindowProperties(window);
    void *display = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr);
    void *surface = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr);
    if (!display || !surface) return false; // not Wayland

    void *lib = dlopen("libwayland-client.so.0", RTLD_LAZY | RTLD_NOLOAD);
    if (!lib) return false;
    SiWayland w = {
        .marshal_flags      = (void *(*)(void *, uint32_t, const void *, uint32_t, uint32_t, ...))dlsym(lib, "wl_proxy_marshal_flags"),
        .get_version        = (uint32_t (*)(void *))dlsym(lib, "wl_proxy_get_version"),
        .create_wrapper     = (void *(*)(void *))dlsym(lib, "wl_proxy_create_wrapper"),
        .wrapper_destroy    = (void (*)(void *))dlsym(lib, "wl_proxy_wrapper_destroy"),
        .set_queue          = (void (*)(void *, void *))dlsym(lib, "wl_proxy_set_queue"),
        .add_listener       = (int (*)(void *, void (**)(void), void *))dlsym(lib, "wl_proxy_add_listener"),
        .proxy_destroy      = (void (*)(void *))dlsym(lib, "wl_proxy_destroy"),
        .create_queue       = (void *(*)(void *))dlsym(lib, "wl_display_create_queue"),
        .queue_destroy      = (void (*)(void *))dlsym(lib, "wl_event_queue_destroy"),
        .roundtrip_queue    = (int (*)(void *, void *))dlsym(lib, "wl_display_roundtrip_queue"),
        .flush              = (int (*)(void *))dlsym(lib, "wl_display_flush"),
        .registry_interface = dlsym(lib, "wl_registry_interface"),
    };
    bool ok = false;
    if (w.marshal_flags && w.get_version && w.create_wrapper && w.wrapper_destroy && w.set_queue && w.add_listener &&
        w.proxy_destroy && w.create_queue && w.queue_destroy && w.roundtrip_queue && w.flush && w.registry_interface) {
        // Our own event queue, so this roundtrip doesn't dispatch SDL's events.
        void *queue = w.create_queue(display);
        void *display_wrapper = w.create_wrapper(display);
        w.set_queue(display_wrapper, queue);
        // wl_display.get_registry (opcode 1)
        void *registry = w.marshal_flags(display_wrapper, 1, w.registry_interface, w.get_version(display_wrapper), 0, nullptr);
        static void (*listener[2])(void) = { (void (*)(void))si_registry_global, (void (*)(void))si_registry_global_remove };
        w.add_listener(registry, listener, &w);
        w.roundtrip_queue(display, queue);
        if (w.activation) {
            w.marshal_flags(w.activation, 2, nullptr, 1, 0, token, surface); // xdg_activation_v1.activate
            w.marshal_flags(w.activation, 0, nullptr, 1, 1 /* WL_MARSHAL_FLAG_DESTROY */);
            w.flush(display);
            ok = true;
        }
        w.proxy_destroy(registry);
        w.wrapper_destroy(display_wrapper);
        w.queue_destroy(queue);
    }
    dlclose(lib);
    return ok;
}

// Handle a message from another launch: open its files, raise the window.
static void single_instance_handle(SDL_Window *window, char *msg) {
    const char *token = nullptr;
    for (char *line = strtok(msg, "\n"); line; line = strtok(nullptr, "\n")) {
        if (strncmp(line, "open ", 5) == 0)          tabs_open_path(line + 5);
        else if (strncmp(line, "activate ", 9) == 0) token = line + 9;
    }
    if (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) SDL_RestoreWindow(window);
    if (!token || !single_instance_activate_wayland(window, token)) SDL_RaiseWindow(window);
}
