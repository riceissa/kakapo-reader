// Settings file: preferences, as opposed to the session (where things
// were left). #included from main.c (after session.c, for xdg_path).
//
// Lives at $XDG_CONFIG_HOME/kakapo-reader/settings (default
// ~/.config/kakapo-reader/settings). Saved whenever a setting changes.
// Plain text, one setting per line; unknown lines are ignored:
//
//   interface_theme <auto|light|dark>   see theme.c
//   document_theme <auto|light|dark>
//   skin <default|fairytale>             see theme.c

static const char *const THEME_MODE_NAMES[] = {
    [THEME_MODE_AUTO]  = "auto",
    [THEME_MODE_LIGHT] = "light",
    [THEME_MODE_DARK]  = "dark",
};

static const char *const SKIN_NAMES[] = {
    [SKIN_DEFAULT]   = "default",
    [SKIN_FAIRYTALE] = "fairytale",
};

static bool settings_path(char *out, size_t size, bool create) {
    return xdg_path("XDG_CONFIG_HOME", ".config", SESSION_DIR, "settings", out, size, create);
}

// The mode called `name`, or `fallback` if none is.
static enum theme_mode settings_parse_theme(const char *name, enum theme_mode fallback) {
    for (int m = 0; m < (int)SDL_arraysize(THEME_MODE_NAMES); m++) {
        if (strcmp(name, THEME_MODE_NAMES[m]) == 0) return (enum theme_mode)m;
    }
    fprintf(stderr, "warning: unknown theme in settings file: %s\n", name);
    return fallback;
}

static void settings_load(void) {
    char path[PATH_MAX];
    if (!settings_path(path, sizeof(path), false)) return;
    FILE *f = fopen(path, "r");
    if (!f) return; // nothing set yet

    char line[256];
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (strncmp(line, "interface_theme ", 16) == 0) {
            theme_ui_mode = settings_parse_theme(line + 16, theme_ui_mode);
        } else if (strncmp(line, "document_theme ", 15) == 0) {
            theme_doc_mode = settings_parse_theme(line + 15, theme_doc_mode);
        } else if (strncmp(line, "skin ", 5) == 0) {
            int k = 0;
            while (k < SKIN_COUNT && strcmp(line + 5, SKIN_NAMES[k]) != 0) k++;
            if (k < SKIN_COUNT) theme_skin = (enum skin)k;
            else fprintf(stderr, "warning: unknown skin in settings file: %s\n", line + 5);
        }
    }
    fclose(f);
}

static void settings_save(void) {
    char path[PATH_MAX], tmp[PATH_MAX + 8];
    if (!settings_path(path, sizeof(path), true)) {
        fprintf(stderr, "warning: no place to save the settings (HOME not set?)\n");
        return;
    }
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);

    FILE *f = fopen(tmp, "w");
    if (!f) {
        fprintf(stderr, "warning: could not save settings to '%s': %s\n", tmp, strerror(errno));
        return;
    }
    fprintf(f, "# kakapo-reader settings\n");
    fprintf(f, "interface_theme %s\n", THEME_MODE_NAMES[theme_ui_mode]);
    fprintf(f, "document_theme %s\n", THEME_MODE_NAMES[theme_doc_mode]);
    fprintf(f, "skin %s\n", SKIN_NAMES[theme_skin]);
    bool ok = fclose(f) == 0;
    if (!ok || rename(tmp, path) != 0) {
        fprintf(stderr, "warning: could not save settings to '%s': %s\n", path, strerror(errno));
        remove(tmp);
    }
}
