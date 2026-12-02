// Copying text with its lines joined into paragraphs (Ctrl+C; Ctrl+Shift+C
// copies the lines as they are on the page, see reader_copy_selection).
//
// A PDF only knows where each line sits, so a plain copy puts a newline
// after every line, even in the middle of a paragraph. Here every line
// break in the selection is one of:
//
// - A wrap: the line was full, because the next line's first word wouldn't
//   have fit in the space left at its end (up to its column's right edge).
//   Joined with a space. A hyphen at the end is dropped when there's a
//   letter before it and a lowercase letter after it ("commer-" "cial"),
//   and kept otherwise ("1846-" "47"), with no space either way.
// - A paragraph break: the line ended early and the next one starts a new
//   text block, or the next line is indented (a paragraph's first line),
//   which counts even after a full line. Becomes a blank line.
// - Anything else (a list, a poem, an address): kept as a newline.
//
// mupdf's text blocks are exact paragraphs in EPUBs. In PDFs they're its
// guess (a paragraph, several, or a column), which is why indentation
// counts too. A page break is always a newline; running headers and page
// numbers are copied along with the text.

// The page's text lines in reading order, each with its block. Structure
// blocks are walked into, the same order find_char_in_blocks uses.
typedef struct {
    fz_stext_block *block;
    fz_stext_line *line;
} PageLine;

typedef struct {
    PageLine *items;
    int count, cap;
    int chars; // in all the lines
} PageLines;

static void collect_lines(fz_context *ctx, PageLines *pl, fz_stext_block *block) {
    for (; block; block = block->next) {
        if (block->type == FZ_STEXT_BLOCK_STRUCT) {
            if (block->u.s.down) collect_lines(ctx, pl, block->u.s.down->first_block);
            continue;
        }
        if (block->type != FZ_STEXT_BLOCK_TEXT) continue;
        for (fz_stext_line *line = block->u.t.first_line; line; line = line->next) {
            if (pl->count == pl->cap) {
                pl->cap = pl->cap ? pl->cap * 2 : 256;
                pl->items = fz_realloc_array(ctx, pl->items, pl->cap, PageLine);
            }
            pl->items[pl->count++] = (PageLine){ block, line };
            for (fz_stext_char *ch = line->first_char; ch; ch = ch->next) pl->chars++;
        }
    }
}

// Which characters are selected, as indices in reading order: lo..hi,
// with *found false if none are. The page must have at most
// SELECT_CODE_COUNT. mupdf decides, so the copy matches the highlight
// exactly: every character is renumbered with a private-use code point
// (planes 15 and 16, 131072 of them), fz_copy_selection returns the
// selected ones, and their numbers are read back out of its text. The
// characters get their real values back before returning. False if mupdf
// failed (err says why).
constexpr int SELECT_CODE_BASE = 0xF0000;
constexpr int SELECT_CODE_COUNT = 0x110000 - SELECT_CODE_BASE;

[[nodiscard]] static bool selected_range(fz_context *ctx, fz_stext_page *stext, const PageLines *pl, fz_point a,
                                         fz_point b, bool *found, int *lo, int *hi, char *err, size_t err_size) {
    *found = false;
    if (pl->chars == 0) return true;
    int *saved = nullptr;
    char *text = nullptr;
    bool ok = true;
    fz_var(saved);
    fz_var(text);
    fz_var(ok);
    fz_try(ctx) {
        saved = fz_malloc_array(ctx, pl->chars, int);
        int k = 0;
        for (int i = 0; i < pl->count; i++) {
            for (fz_stext_char *ch = pl->items[i].line->first_char; ch; ch = ch->next, k++) {
                saved[k] = ch->c;
                ch->c = SELECT_CODE_BASE + k;
            }
        }
        text = fz_copy_selection(ctx, stext, a, b, 0);
    }
    fz_always(ctx) {
        if (saved) { // all renumbered, or none if this failed
            int k = 0;
            for (int i = 0; i < pl->count; i++) {
                for (fz_stext_char *ch = pl->items[i].line->first_char; ch; ch = ch->next, k++) ch->c = saved[k];
            }
            fz_free(ctx, saved);
        }
    }
    fz_catch(ctx) {
        snprintf(err, err_size, "%s", fz_caught_message(ctx));
        ok = false;
        fz_ignore_error(ctx); // passed on in err
    }
    if (!ok) return false;

    for (const char *s = text; *s;) {
        int c;
        s += fz_chartorune(&c, s);
        if (c < SELECT_CODE_BASE) continue; // the newlines it adds
        int k = c - SELECT_CODE_BASE;
        if (!*found) *lo = k;
        *hi = k;
        *found = true;
    }
    fz_free(ctx, text);
    return true;
}

static float char_x0(const fz_stext_char *ch) { return SDL_min(ch->quad.ul.x, ch->quad.ll.x); }
static float char_x1(const fz_stext_char *ch) { return SDL_max(ch->quad.ur.x, ch->quad.lr.x); }

static bool is_space(int c) { return char_kind(c) == KIND_SPACE; }
static bool is_hyphen(int c) { return c == '-' || c == 0x2010 || c == 0x2011 || c == 0xAD; } // -, ‐, ‑, soft hyphen
static bool is_dash(int c) { return c >= 0x2012 && c <= 0x2015; } // ‒ – — ―
static bool is_letter(int c) { return fz_tolower(c) != fz_toupper(c); }
static bool is_lower(int c) { return fz_toupper(c) != c; }
// Chinese and Japanese don't put spaces between words, so a wrap joins
// with nothing.
static bool is_cjk(int c) {
    return char_kind(c) >= KIND_HAN || (c >= 0x3000 && c <= 0x303F) || (c >= 0xFF00 && c <= 0xFFEF);
}

// Width of the word a line starts with: up to the first space, or just
// the first character in Chinese/Japanese (a line can break after any).
static float first_word_width(const fz_stext_char *first) {
    float x1 = char_x1(first);
    if (!is_cjk(first->c)) {
        for (const fz_stext_char *ch = first->next; ch && !is_space(ch->c); ch = ch->next) x1 = char_x1(ch);
    }
    return x1 - char_x0(first);
}

// The right edge lines in a block wrap at. The block's own right edge if
// it has one, also when it's inset, like a block quote: two or more lines
// end there (justified text), or it's three or more lines that all but
// the last nearly reach it (ragged-right text; lists and poems vary more).
// Otherwise it's its column's: as far right as any block reaches that
// overlaps it horizontally. Blocks that reach past text beside this one
// (a full-width title or abstract above two columns) don't count.
static float column_right(const PageLines *pl, fz_stext_block *block) {
    fz_rect b = block->bbox;
    int lines = 0, at_edge = 0, long_lines = 0;
    for (fz_stext_line *l = block->u.t.first_line; l; l = l->next) {
        lines++;
        if (l->bbox.x1 > b.x1 - 1.0f) at_edge++;
        if (l->next && l->bbox.x1 - b.x0 >= 0.8f * (b.x1 - b.x0)) long_lines++;
    }
    if (at_edge >= 2 || (lines >= 3 && long_lines == lines - 1)) return b.x1;

    float limit = 1e30f;
    for (int i = 0; i < pl->count; i++) {
        fz_stext_block *d = pl->items[i].block;
        if (d == block || (i > 0 && d == pl->items[i - 1].block)) continue;
        if (d->bbox.x0 >= b.x1 - 1.0f && d->bbox.y0 < b.y1 && d->bbox.y1 > b.y0) limit = SDL_min(limit, d->bbox.x0);
    }
    float right = b.x1;
    for (int i = 0; i < pl->count; i++) {
        fz_stext_block *c = pl->items[i].block;
        if (i > 0 && c == pl->items[i - 1].block) continue;
        if (c->bbox.x0 < b.x1 && c->bbox.x1 > b.x0 && c->bbox.x1 <= limit) right = SDL_max(right, c->bbox.x1);
    }
    return right;
}

// Where most of a block's lines start (a paragraph's first line is
// indented from it; in a hanging indent, the first line sticks out). On
// a tie, the leftmost.
static float typical_left(fz_stext_block *block) {
    float best = block->bbox.x0;
    int best_n = 0;
    for (fz_stext_line *l = block->u.t.first_line; l; l = l->next) {
        int n = 0;
        for (fz_stext_line *m = block->u.t.first_line; m; m = m->next) {
            if (SDL_fabsf(m->bbox.x0 - l->bbox.x0) < 1.0f) n++;
        }
        if (n > best_n || (n == best_n && l->bbox.x0 < best)) {
            best_n = n;
            best = l->bbox.x0;
        }
    }
    return best;
}

// The font size most of a line's characters have (not a drop cap's or a
// footnote mark's).
static float line_size(const fz_stext_line *line) {
    float best = line->first_char ? line->first_char->size : 0;
    int best_n = 0;
    for (const fz_stext_char *a = line->first_char; a; a = a->next) {
        int n = 0;
        for (const fz_stext_char *b = line->first_char; b; b = b->next) {
            if (SDL_fabsf(a->size - b->size) < 0.1f) n++;
        }
        if (n > best_n) {
            best_n = n;
            best = a->size;
        }
    }
    return best;
}

// Whether a line starts like a list item: a bullet, or "1." "12)" "a)"
// "(iv)" followed by a space.
static bool starts_list_item(const fz_stext_char *ch) {
    int c = ch->c;
    if (c == 0x2022 || c == 0x2023 || c == 0x25E6 || c == 0x2043 || c == 0x25AA || c == 0x25CF) return true; // • ‣ ◦ ⁃ ▪ ●
    bool paren = c == '(';
    if (paren) ch = ch->next;
    if (!ch) return false;
    bool digits = ch->c >= '0' && ch->c <= '9';
    int n = 0;
    for (; ch; ch = ch->next, n++) {
        bool ok = digits ? (ch->c >= '0' && ch->c <= '9') : (ch->c >= 'a' && ch->c <= 'z');
        if (!ok) break;
    }
    // Up to two digits ("1846." is a year), and one letter unless in
    // parentheses ("(iv)", but not "word)").
    if (!ch || n == 0 || n > (digits ? 2 : paren ? 4 : 1)) return false;
    bool closes = ch->c == ')' || (digits && !paren && ch->c == '.');
    return closes && (!ch->next || is_space(ch->next->c));
}

static bool is_horizontal(const fz_stext_line *line) {
    return line->wmode == 0 && line->dir.x > 0.99f;
}

// One line of text as far as the selection goes, without the spaces at
// either end.
typedef struct {
    fz_stext_block *block;
    fz_stext_line *line;
    fz_stext_char *first, *last;
    int before_last; // the character before last, or 0
} Piece;

// Two pieces of one line on the page. mupdf splits a line at wide gaps
// (justified text) and at characters off the baseline (a raised √), and
// they belong together: the second starts after the first, and they're
// at mostly the same height, or touch and follow on closely.
static bool same_line(const Piece *p, const Piece *n) {
    if (!is_horizontal(p->line) || !is_horizontal(n->line)) return false;
    fz_rect a = p->line->bbox, b = n->line->bbox;
    float overlap = SDL_min(a.y1, b.y1) - SDL_max(a.y0, b.y0);
    float height = SDL_min(a.y1 - a.y0, b.y1 - b.y0);
    float gap = char_x0(n->first) - char_x1(p->last);
    float em = n->first->size;
    if (gap < -0.5f * em) return false;
    return overlap > 0.5f * height || (overlap > 0 && gap < em);
}

// What goes between two pieces on different lines; see the top of the file.
static void append_line_break(fz_context *ctx, fz_buffer *buf, const PageLines *pl, const Piece *p, const Piece *n) {
    if (!is_horizontal(p->line) || !is_horizontal(n->line)) {
        fz_append_byte(ctx, buf, '\n');
        return;
    }
    // A line only wraps into one of about its size (not a heading into
    // the text under it) that doesn't start a list item.
    float size = line_size(p->line), next_size = line_size(n->line);
    float space_left = column_right(pl, p->block) - char_x1(p->last);
    bool wrapped = space_left < first_word_width(n->first) + 0.25f * size &&
                   SDL_fabsf(next_size - size) < 0.1f * size && !starts_list_item(n->first);
    // From the first visible character: Japanese indents with a wide space.
    bool indented = char_x0(n->first) > typical_left(n->block) + 0.5f * next_size;

    if (wrapped && !indented) {
        int c = p->last->c;
        if (is_hyphen(c)) {
            if (c == 0xAD || (is_letter(p->before_last) && is_lower(n->first->c))) {
                buf->len -= fz_runelen(c); // it was the last thing appended
            }
        } else if (!is_dash(c) && !is_cjk(c) && !is_cjk(n->first->c)) {
            fz_append_byte(ctx, buf, ' ');
        }
    } else if (n->block != p->block || indented) {
        fz_append_string(ctx, buf, "\n\n");
    } else {
        fz_append_byte(ctx, buf, '\n');
    }
}

// Append the selected text of one page to buf, its lines joined as above.
// Starts with a newline if buf already has text (an earlier page's).
// False if mupdf failed (err says why).
[[nodiscard]] static bool copy_page_joined(fz_context *ctx, fz_stext_page *stext, fz_point a, fz_point b,
                                           fz_buffer *buf, char *err, size_t err_size) {
    PageLines pl = {};
    bool ok = true;
    fz_var(pl); // collect_lines grows pl.items, which fz_always frees
    fz_var(ok);
    fz_try(ctx) {
        collect_lines(ctx, &pl, stext->first_block);
        if (pl.chars > SELECT_CODE_COUNT) { // too many to number: copy line for line
            char *text = fz_copy_selection(ctx, stext, a, b, 0);
            if (buf->len > 0 && text[0]) fz_append_byte(ctx, buf, '\n');
            fz_append_string(ctx, buf, text);
            fz_free(ctx, text);
            break;
        }
        bool found;
        int lo, hi;
        if (!selected_range(ctx, stext, &pl, a, b, &found, &lo, &hi, err, err_size)) {
            ok = false;
            break;
        }
        if (!found) break;

        Piece prev = {};
        int k = 0; // index of the line's first character
        for (int i = 0; i < pl.count && k <= hi; i++) {
            fz_stext_line *line = pl.items[i].line;
            Piece piece = { .block = pl.items[i].block, .line = line };
            int before = 0, j = k;
            for (fz_stext_char *ch = line->first_char; ch; ch = ch->next, j++) {
                if (j >= lo && j <= hi && !is_space(ch->c)) {
                    if (!piece.first) piece.first = ch;
                    piece.before_last = before;
                    piece.last = ch;
                }
                before = ch->c;
            }
            k = j;
            if (!piece.first) continue;

            if (!prev.first) {
                if (buf->len > 0) fz_append_byte(ctx, buf, '\n');
            } else if (same_line(&prev, &piece)) {
                if (char_x0(piece.first) - char_x1(prev.last) > 0.15f * piece.first->size) fz_append_byte(ctx, buf, ' ');
            } else {
                append_line_break(ctx, buf, &pl, &prev, &piece);
            }
            for (fz_stext_char *ch = piece.first;; ch = ch->next) {
                fz_append_rune(ctx, buf, ch->c < 32 ? FZ_REPLACEMENT_CHARACTER : ch->c);
                if (ch == piece.last) break;
            }
            prev = piece;
        }
    }
    fz_always(ctx) {
        fz_free(ctx, pl.items);
    }
    fz_catch(ctx) {
        snprintf(err, err_size, "%s", fz_caught_message(ctx));
        ok = false;
        fz_ignore_error(ctx); // passed on in err
    }
    return ok;
}
