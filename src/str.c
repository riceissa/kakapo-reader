// Strings as a pointer and a length, for picking text apart (the session,
// history and settings files, the palette's matching) without copying it
// or writing NULs into it. #included from main.c, after arena.c.
//
// A Str is a view: it points into someone else's text and needn't end in
// a NUL, so never hand .ptr to a C function that wants a C string. Copy
// it out with str_dup, or print it with "%.*s" via STR_FMT/STR_ARG:
//
//   printf("path: " STR_FMT "\n", STR_ARG(s));
//
// Text we keep (paths and names) stays in C strings, since everything that
// takes it (fopen, mupdf, SDL) wants a NUL anyway.

typedef struct {
    const char *ptr;
    ptrdiff_t   len;
} Str;

// A Str of a string literal (its length known at compile time).
#define S(lit) ((Str){ ("" lit ""), (ptrdiff_t)sizeof(lit) - 1 })

#define STR_FMT "%.*s"
#define STR_ARG(s) (int)(s).len, (s).ptr

static Str str_from_cstr(const char *s) {
    return (Str){ s, (ptrdiff_t)strlen(s) };
}

static bool str_eq(Str a, Str b) {
    return a.len == b.len && (a.len == 0 || memcmp(a.ptr, b.ptr, (size_t)a.len) == 0);
}

static bool str_starts_with(Str s, Str prefix) {
    return s.len >= prefix.len && memcmp(s.ptr, prefix.ptr, (size_t)prefix.len) == 0;
}

// If s starts with prefix, drop it from s and say so.
static bool str_chop_prefix(Str *s, Str prefix) {
    if (!str_starts_with(*s, prefix)) return false;
    s->ptr += prefix.len;
    s->len -= prefix.len;
    return true;
}

static bool str_is_space(char c) {
    return c == ' ' || c == '\t';
}

static Str str_trim_left(Str s) {
    while (s.len > 0 && str_is_space(s.ptr[0])) s.ptr++, s.len--;
    return s;
}

// The part of *s before the first `delim` (all of it if there's none);
// *s keeps what follows the delim.
static Str str_chop_by_delim(Str *s, char delim) {
    ptrdiff_t i = 0;
    while (i < s->len && s->ptr[i] != delim) i++;
    Str head = { s->ptr, i };
    if (i < s->len) i++; // the delim
    s->ptr += i;
    s->len -= i;
    return head;
}

// The next line of *s, without its "\n" or "\r\n".
static Str str_chop_line(Str *s) {
    Str line = str_chop_by_delim(s, '\n');
    if (line.len > 0 && line.ptr[line.len - 1] == '\r') line.len--;
    return line;
}

// The next word of *s (skipping spaces before it); *s keeps what follows.
static Str str_chop_word(Str *s) {
    *s = str_trim_left(*s);
    ptrdiff_t i = 0;
    while (i < s->len && !str_is_space(s->ptr[i])) i++;
    Str word = { s->ptr, i };
    s->ptr += i;
    s->len -= i;
    return word;
}

// s as a whole number ("-12"): false if it's anything else or too big.
[[nodiscard]] static bool str_to_int64(Str s, int64_t *out) {
    bool minus = s.len > 0 && s.ptr[0] == '-';
    if (minus || (s.len > 0 && s.ptr[0] == '+')) s.ptr++, s.len--;
    if (s.len == 0 || s.len > 18) return false; // 18 digits always fit
    int64_t n = 0;
    for (ptrdiff_t i = 0; i < s.len; i++) {
        if (s.ptr[i] < '0' || s.ptr[i] > '9') return false;
        n = n * 10 + (s.ptr[i] - '0');
    }
    *out = minus ? -n : n;
    return true;
}

[[nodiscard]] static bool str_to_int(Str s, int *out) {
    int64_t n;
    if (!str_to_int64(s, &n) || n < INT_MIN || n > INT_MAX) return false;
    *out = (int)n;
    return true;
}

// s as a finite number ("12.50", "-3", "1e3").
[[nodiscard]] static bool str_to_float(Str s, float *out) {
    char buf[64];
    if (s.len == 0 || s.len >= (ptrdiff_t)sizeof(buf)) return false;
    memcpy(buf, s.ptr, (size_t)s.len);
    buf[s.len] = 0;
    char *end;
    float f = strtof(buf, &end);
    if (end != buf + s.len || !isfinite(f)) return false;
    *out = f;
    return true;
}

// The next word of *s as a number: false if there's none.
[[nodiscard]] static bool str_chop_int(Str *s, int *out)       { return str_to_int(str_chop_word(s), out); }
[[nodiscard]] static bool str_chop_int64(Str *s, int64_t *out) { return str_to_int64(str_chop_word(s), out); }
[[nodiscard]] static bool str_chop_float(Str *s, float *out)   { return str_to_float(str_chop_word(s), out); }

// A copy of s as a C string, from malloc.
static char *str_dup(Str s) {
    char *c = malloc((size_t)s.len + 1);
    memcpy(c, s.ptr, (size_t)s.len);
    c[s.len] = 0;
    return c;
}

// The whole of the file at path, in arena a. False if it can't be read.
[[nodiscard]] static bool str_read_file(Arena *a, const char *path, Str *out) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    long size = fseek(f, 0, SEEK_END) == 0 ? ftell(f) : -1;
    if (size < 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return false;
    }
    char *text = arena_push(a, (size_t)size + 1);
    size_t got = fread(text, 1, (size_t)size, f);
    bool ok = !ferror(f);
    fclose(f);
    *out = (Str){ text, (ptrdiff_t)got };
    return ok;
}
