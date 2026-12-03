// The About box (the toolbar menu's last entry, or the palette): which
// reader this is, for bug reports. #included from main.c (after
// settings.c). It's the document properties overlay (properties.c) with
// other fields and no document, so it scrolls, copies (Ctrl+C) and
// closes the same way.

constexpr char APP_HOMEPAGE[] = "https://github.com/riceissa/kakapo-reader";

// The Flatpak runtime we run on, "org.freedesktop.Platform 25.08", from
// /.flatpak-info's "runtime=runtime/<name>/<arch>/<branch>" line (the
// "runtime/" is optional, as in an app's metadata file).
static bool about_flatpak_runtime(char *out, size_t size) {
    FILE *f = fopen("/.flatpak-info", "r");
    if (!f) return false;
    char line[512];
    bool found = false;
    while (!found && fgets(line, sizeof(line), f)) {
        if (strncmp(line, "runtime=", 8) != 0) continue;
        char *name = line + 8;
        if (strncmp(name, "runtime/", 8) == 0) name += 8;
        char *arch = strchr(name, '/');
        char *branch = arch ? strchr(arch + 1, '/') : nullptr;
        if (!branch) continue;
        branch[strcspn(branch, "\r\n")] = 0;
        snprintf(out, size, "%.*s %s", (int)(arch - name), name, branch + 1);
        found = true;
    }
    fclose(f);
    return found;
}

// Open the About box over everything.
static void about_begin(Properties *p, SDL_Renderer *renderer) {
    props_end(p);
    p->active = true;
    p->dirty = true;
    p->title = "About Kakapo Reader";

    props_add_field(p, "Version", APP_VERSION);
    props_add_field(p, "Commit", KAKAPO_COMMIT);

#ifdef __OPTIMIZE__
    const char *opt = "optimized";
#else
    const char *opt = "debug";
#endif
    char build[256], runtime[128];
    if (!in_flatpak())                                       snprintf(build, sizeof(build), "Native, %s", opt);
    else if (about_flatpak_runtime(runtime, sizeof(runtime))) snprintf(build, sizeof(build), "Flatpak (%s), %s", runtime, opt);
    else                                                     snprintf(build, sizeof(build), "Flatpak, %s", opt);
    props_add_field(p, "Build", build);

    props_add_field(p, "MuPDF", FZ_VERSION);
    // The SDL we run with, and the one we were built with if they differ.
    char sdl[96];
    int v = SDL_GetVersion();
    int n = snprintf(sdl, sizeof(sdl), "%d.%d.%d", SDL_VERSIONNUM_MAJOR(v), SDL_VERSIONNUM_MINOR(v), SDL_VERSIONNUM_MICRO(v));
    if (v != SDL_VERSION) {
        snprintf(sdl + n, sizeof(sdl) - (size_t)n, " (built with %d.%d.%d)", SDL_MAJOR_VERSION, SDL_MINOR_VERSION,
                 SDL_MICRO_VERSION);
    }
    props_add_field(p, "SDL", sdl);
#if defined(__clang__)
    props_add_field(p, "Compiler", __VERSION__);
#elif defined(__GNUC__)
    props_add_field(p, "Compiler", "GCC " __VERSION__);
#endif
    // How SDL draws: the video driver (wayland, x11) and renderer.
    const char *video = SDL_GetCurrentVideoDriver();
    const char *render = SDL_GetRendererName(renderer);
    char display[128];
    snprintf(display, sizeof(display), "%s, %s", video ? video : "?", render ? render : "?");
    props_add_field(p, "Display", display);

    char path[PATH_MAX];
    if (settings_path(path, sizeof(path), false)) props_add_field(p, "Settings", path);
    if (session_path(path, sizeof(path), false))  props_add_field(p, "Session", path);
    if (history_path(path, sizeof(path), false))  props_add_field(p, "History", path);
    props_add_field(p, "Homepage", APP_HOMEPAGE);
    props_add_field(p, "License", "MIT; this build AGPL-3.0-or-later (it includes MuPDF)");
}
