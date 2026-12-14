// Fuzzy matching of what's typed against names: for the command palette
// (palette.c) and quick open (open_dialog.c), which rank what matches each
// in their own way. #included from main.c.

static bool fuzzy_is_alnum(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c >= 0x80;
}

static bool fuzzy_word_start(Str s, ptrdiff_t i) {
    if (i == 0) return true;
    unsigned char a = (unsigned char)s.ptr[i - 1], b = (unsigned char)s.ptr[i];
    if (!fuzzy_is_alnum(a) && fuzzy_is_alnum(b)) return true;
    if (a >= 'a' && a <= 'z' && b >= 'A' && b <= 'Z') return true; // camelCase
    if (!(a >= '0' && a <= '9') && b >= '0' && b <= '9') return true;
    return false;
}

static char fuzzy_lower(char c) {
    return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
}

// Whether q (lowercase) is anywhere in s, ignoring case.
static bool fuzzy_contains(Str s, Str q) {
    for (ptrdiff_t i = 0; i + q.len <= s.len; i++) {
        ptrdiff_t k = 0;
        while (k < q.len && fuzzy_lower(s.ptr[i + k]) == q.ptr[k]) k++;
        if (k == q.len) return true;
    }
    return false;
}

// How well `q` (lowercase, no spaces) matches `s`, or -1 if it doesn't. Each letter of q must be found in s in order, at
// the start of a word or right after the letter before it. Runs of
// letters score more than letters scattered over words, and starting at
// the very start of s more than anywhere else. If that fails, q anywhere
// in s scores 1.
static int fuzzy_score(Str s, Str q) {
    if (q.len == 0) return 0;
    if (q.len > s.len || s.len > 255) return -1;
    int m = (int)q.len, n = (int)s.len;

    // prev[j]: the best score with the previous letter of q at s[j] (-1: can't).
    int buf[2][256];
    int *prev = buf[0], *cur = buf[1];
    for (int k = 0; k < m; k++) {
        int best_before = -1; // best of prev[0 .. j-1]
        for (int j = 0; j < n; j++) {
            cur[j] = -1;
            if (fuzzy_lower(s.ptr[j]) == q.ptr[k]) {
                bool start = fuzzy_word_start(s, j);
                if (k == 0) {
                    if (start) cur[j] = j == 0 ? 3 : 2;
                } else {
                    if (j > 0 && prev[j - 1] >= 0) cur[j] = prev[j - 1] + 3;
                    if (start && best_before >= 0) cur[j] = SDL_max(cur[j], best_before + 2);
                }
            }
            if (k > 0) best_before = SDL_max(best_before, prev[j]);
        }
        int *t = prev; prev = cur; cur = t;
    }
    int best = -1;
    for (int j = 0; j < n; j++) best = SDL_max(best, prev[j]);
    if (best >= 0) return best;
    return fuzzy_contains(s, q) ? 1 : -1;
}

// Whether the letters of q (lowercase) are all in s in order, however far
// apart, the first one at the start of a word: "opdlg" in "open dialog".
static bool fuzzy_scattered(Str s, Str q) {
    ptrdiff_t k = 0;
    for (ptrdiff_t i = 0; i < s.len && k < q.len; i++) {
        if (fuzzy_lower(s.ptr[i]) == q.ptr[k] && (k > 0 || fuzzy_word_start(s, i))) k++;
    }
    return k == q.len;
}
