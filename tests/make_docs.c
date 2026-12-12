// Test documents, made with mupdf itself. #included from test.c, which
// calls make_docs() before running the tests; `./build/kakapo-test --docs
// DIR` writes them somewhere to look at.
//
// Every PDF is written with exact text positions (raw content streams in
// Helvetica), so tests can find words with mupdf's own text extraction
// and click on them. Coordinates here are top-down, like mupdf's page
// space (PDF's own run bottom-up; pdf_text flips them).
//
//   sample.pdf   12 Letter pages: links, a nested outline, metadata,
//                search words, paragraphs to copy, text across a page break
//   labels.pdf   8 pages labelled i, ii, iii, 1, 2, 3, 4, 5
//   wide.pdf     a very wide page between two Letter pages
//   toc.pdf      60 pages, each with an entry in a flat outline too long
//                for the sidebar to show at once
//   book.epub    3 chapters, nested nav, a link between chapters, Japanese text
//   images.pdf   one page of small images: plain, flipped, turned, cropped,
//                see-through and a stencil
//   scans.pdf    4 pages of text, each with 100 JPEG 2000 images of its own
//   images.epub  a paragraph, the same small image, a paragraph
//   broken.pdf   not a PDF at all
//   sub/nested.pdf, notes.dat   for the open dialog (the .dat isn't listed)

typedef struct {
    fz_context   *ctx;
    pdf_document *pdf;
    fz_font      *font;
    pdf_obj      *resources;
    fz_buffer    *content; // the page being written
    float         w, h;    // its size
} DocWriter;

// Width of s in Helvetica at `size`.
static float text_width(DocWriter *d, const char *s, float size) {
    float w = 0.0f;
    for (; *s; s++) w += fz_advance_glyph(d->ctx, d->font, fz_encode_character(d->ctx, d->font, (unsigned char)*s), 0);
    return w * size;
}

// Text with its baseline at (x, y), y from the top of the page.
static void pdf_text(DocWriter *d, float x, float y, float size, const char *s) {
    fz_append_printf(d->ctx, d->content, "BT /F1 %g Tf %g %g Td (", size, x, d->h - y);
    for (; *s; s++) {
        if (*s == '(' || *s == ')' || *s == '\\') fz_append_byte(d->ctx, d->content, '\\');
        fz_append_byte(d->ctx, d->content, *s);
    }
    fz_append_string(d->ctx, d->content, ") Tj ET\n");
}

// Text wrapped to `width`, starting at baseline y (moved past it).
// `indent` indents the first line. A '|' in a word marks where it may be
// hyphenated if it doesn't fit at the end of a line.
static void pdf_paragraph(DocWriter *d, float x, float *y, float width, float size, float indent, const char *text) {
    char line[512] = "";
    float line_x = x + indent, avail = width - indent;
    const char *s = text;
    while (*s) {
        while (*s == ' ') s++;
        const char *end = s;
        while (*end && *end != ' ') end++;
        char word[128];
        snprintf(word, sizeof(word), "%.*s", (int)(end - s), s);
        s = end;
        if (!word[0]) break;

        char whole[128];
        int n = 0;
        for (const char *c = word; *c; c++) if (*c != '|') whole[n++] = *c;
        whole[n] = 0;
        char attempt[640];
        snprintf(attempt, sizeof(attempt), "%s%s%s", line, line[0] ? " " : "", whole);
        if (text_width(d, attempt, size) <= avail) {
            snprintf(line, sizeof(line), "%s", attempt);
            continue;
        }
        // Doesn't fit: hyphenate at a '|' if the first part does.
        char *bar = strchr(word, '|');
        char rest[128] = "";
        if (bar && line[0]) {
            snprintf(attempt, sizeof(attempt), "%s %.*s-", line, (int)(bar - word), word);
            if (text_width(d, attempt, size) <= avail) {
                snprintf(line, sizeof(line), "%s", attempt);
                n = 0;
                for (const char *c = bar + 1; *c; c++) if (*c != '|') rest[n++] = *c;
                rest[n] = 0;
            }
        }
        pdf_text(d, line_x, *y, size, line);
        *y += size * 1.3f;
        line_x = x;
        avail = width;
        snprintf(line, sizeof(line), "%s", rest[0] ? rest : whole);
    }
    if (line[0]) {
        pdf_text(d, line_x, *y, size, line);
        *y += size * 1.3f;
    }
}

static void pdf_begin_page(DocWriter *d, float w, float h) {
    d->content = fz_new_buffer(d->ctx, 1024);
    d->w = w;
    d->h = h;
}

static void pdf_end_page(DocWriter *d) {
    pdf_obj *page = pdf_add_page(d->ctx, d->pdf, fz_make_rect(0, 0, d->w, d->h), 0, d->resources, d->content);
    pdf_insert_page(d->ctx, d->pdf, -1, page);
    pdf_drop_obj(d->ctx, page);
    fz_drop_buffer(d->ctx, d->content);
    d->content = nullptr;
}

static DocWriter pdf_begin(fz_context *ctx) {
    DocWriter d = { .ctx = ctx };
    d.pdf  = pdf_create_document(ctx);
    d.font = fz_new_base14_font(ctx, "Helvetica");
    pdf_obj *font = pdf_add_simple_font(ctx, d.pdf, d.font, PDF_SIMPLE_ENCODING_LATIN);
    d.resources = pdf_new_dict(ctx, d.pdf, 1);
    pdf_obj *fonts = pdf_dict_put_dict(ctx, d.resources, PDF_NAME(Font), 1);
    pdf_dict_puts(ctx, fonts, "F1", font);
    pdf_drop_obj(ctx, font);
    return d;
}

static void pdf_finish(DocWriter *d, const char *path) {
    pdf_write_options opts = pdf_default_write_options;
    pdf_save_document(d->ctx, d->pdf, path, &opts);
    pdf_drop_obj(d->ctx, d->resources);
    fz_drop_font(d->ctx, d->font);
    pdf_drop_document(d->ctx, d->pdf);
}

// A link over the text drawn at (x, y) at `size`.
static void pdf_link_over(DocWriter *d, int page_index, float x, float y, float size, const char *text, const char *uri) {
    pdf_page *page = pdf_load_page(d->ctx, d->pdf, page_index);
    fz_rect r = { x - 1, y - size, x + text_width(d, text, size) + 1, y + size * 0.3f };
    fz_drop_link(d->ctx, pdf_create_link(d->ctx, page, r, uri));
    fz_drop_page(d->ctx, &page->super);
}

// The URI of an internal link to (x, y) on page `page_index` (top-down).
static char *pdf_dest(DocWriter *d, int page_index, float x, float y) {
    return fz_format_link_uri(d->ctx, &d->pdf->super, fz_make_link_dest_xyz(0, page_index, x, y, 0));
}

static void outline_insert(DocWriter *d, fz_outline_iterator *it, const char *title, int page, float y) {
    char *uri = pdf_dest(d, page, 0, y);
    fz_outline_item item = { .title = (char *)title, .uri = uri, .is_open = 1 };
    fz_outline_iterator_insert(d->ctx, it, &item);
    fz_free(d->ctx, uri);
}

// Words the tests look for, and where. Search finds "zebra" once on each
// of these pages (0-based).
static const int ZEBRA_PAGES[] = { 1, 4, 8 };

static void make_sample_pdf(fz_context *ctx, const char *path) {
    DocWriter d = pdf_begin(ctx);
    constexpr int PAGES = 12;
    for (int i = 0; i < PAGES; i++) {
        pdf_begin_page(&d, 612, 792);
        // Text is in reading order as it's written here, which is what
        // selecting goes by: page five starts with this line, page four
        // ends with its own (below).
        if (i == 4) pdf_text(&d, 72, 60, 12, "start of page five");
        char heading[64];
        snprintf(heading, sizeof(heading), "Page %d", i + 1);
        pdf_text(&d, 72, 90, 24, heading);
        // Filler, so pages have text to select and scroll past.
        for (int k = 0; k < 6; k++) {
            char filler[96];
            snprintf(filler, sizeof(filler), "Filler line %d of page %d, nothing to see.", k + 1, i + 1);
            pdf_text(&d, 72, 560 + 20 * k, 11, filler);
        }
        float y = 140;
        switch (i) {
        case 0:
            pdf_text(&d, 72, y, 14, "Kakapo test document");               y += 40;
            pdf_text(&d, 72, y, 12, "Internal link: go to page seven");     y += 30;
            pdf_text(&d, 72, y, 12, "Web link: example dot com");           y += 30;
            pdf_text(&d, 72, y, 12, "Mail link: write to us");              y += 30;
            pdf_text(&d, 72, y, 12, "File link: a local file");             y += 30;
            break;
        case 2:
            pdf_paragraph(&d, 72, &y, 468, 11, 0,
                "The kakapo is a large flightless nocturnal parrot of New Zealand. It was once common "
                "across both main islands, and its decline began with hunting and the land clearing "
                "of early settlement, then quickened with the arrival of stoats, cats and rats. A brief "
                "and very, very short lived com|mercial trade in skins and live birds made matters worse still, "
                "until only a few dozen birds remained on offshore islands.");
            y += 4;
            pdf_paragraph(&d, 72, &y, 468, 11, 20,
                "Every surviving bird now has a name, and rangers follow each nesting season closely. "
                "The recovery programme moved the remaining birds to predator free islands, where "
                "supplementary feeding helps the females breed when the rimu trees fruit.");
            y += 24;
            pdf_text(&d, 72, y, 11, "1. apples"); y += 15;
            pdf_text(&d, 72, y, 11, "2. pears");  y += 15;
            pdf_text(&d, 72, y, 11, "3. plums");  y += 15;
            break;
        case 5:
            pdf_text(&d, 72, 400, 14, "Section two point one starts here");
            break;
        case 6:
            pdf_text(&d, 72, y, 14, "Seven: you followed the link");
            break;
        }
        for (size_t k = 0; k < sizeof(ZEBRA_PAGES) / sizeof(ZEBRA_PAGES[0]); k++) {
            if (ZEBRA_PAGES[k] == i) pdf_text(&d, 300, 500, 12, "a zebra was seen here");
        }
        if (i == 3) pdf_text(&d, 72, 740, 12, "end of page four"); // last
        pdf_end_page(&d);
    }

    // Links on page 1, each over its whole line.
    char *seven = pdf_dest(&d, 6, 0, 100);
    pdf_link_over(&d, 0, 72, 180, 12, "Internal link: go to page seven", seven);
    fz_free(ctx, seven);
    pdf_link_over(&d, 0, 72, 210, 12, "Web link: example dot com", "https://example.com/kakapo");
    pdf_link_over(&d, 0, 72, 240, 12, "Mail link: write to us", "mailto:kakapo@example.com");
    pdf_link_over(&d, 0, 72, 270, 12, "File link: a local file", "file:///etc/hostname");

    // Outline:  Chapter One (1) > Section 1.1 (2), Section 1.2 (3)
    //           Chapter Two (5) > Section 2.1 (6, partway down)
    //           Appendix (11)
    fz_outline_iterator *it = fz_new_outline_iterator(ctx, &d.pdf->super);
    outline_insert(&d, it, "Chapter One", 0, 0);
    outline_insert(&d, it, "Chapter Two", 4, 0);
    outline_insert(&d, it, "Appendix", 10, 0);
    fz_outline_iterator_prev(ctx, it); // Appendix
    fz_outline_iterator_prev(ctx, it); // Chapter Two
    fz_outline_iterator_down(ctx, it);
    outline_insert(&d, it, "Section 2.1", 5, 380);
    fz_outline_iterator_up(ctx, it);
    fz_outline_iterator_prev(ctx, it); // Chapter One
    fz_outline_iterator_down(ctx, it);
    outline_insert(&d, it, "Section 1.1", 1, 0);
    outline_insert(&d, it, "Section 1.2", 2, 0);
    fz_drop_outline_iterator(ctx, it);

    fz_set_metadata(ctx, &d.pdf->super, FZ_META_INFO_TITLE, "Kakapo Test Document");
    fz_set_metadata(ctx, &d.pdf->super, FZ_META_INFO_AUTHOR, "Test Author");
    pdf_finish(&d, path);
}

static void make_labels_pdf(fz_context *ctx, const char *path) {
    DocWriter d = pdf_begin(ctx);
    for (int i = 0; i < 8; i++) {
        pdf_begin_page(&d, 612, 792);
        char text[64];
        snprintf(text, sizeof(text), "Labelled page %d", i + 1);
        pdf_text(&d, 72, 90, 24, text);
        pdf_end_page(&d);
    }
    pdf_set_page_labels(ctx, d.pdf, 0, PDF_PAGE_LABEL_ROMAN_LC, "", 1);
    pdf_set_page_labels(ctx, d.pdf, 3, PDF_PAGE_LABEL_DECIMAL, "", 1);
    pdf_finish(&d, path);
}

static void make_wide_pdf(fz_context *ctx, const char *path) {
    DocWriter d = pdf_begin(ctx);
    pdf_begin_page(&d, 612, 792);
    pdf_text(&d, 72, 90, 24, "Narrow page one");
    pdf_end_page(&d);
    pdf_begin_page(&d, 2000, 600);
    pdf_text(&d, 72, 90, 24, "Wide page two, left edge");
    pdf_text(&d, 1700, 300, 14, "faraway words on the right");
    pdf_end_page(&d);
    pdf_begin_page(&d, 612, 792);
    pdf_text(&d, 72, 90, 24, "Narrow page three");
    pdf_end_page(&d);
    pdf_finish(&d, path);
}

static void make_toc_pdf(fz_context *ctx, const char *path) {
    DocWriter d = pdf_begin(ctx);
    constexpr int PAGES = 60;
    for (int i = 0; i < PAGES; i++) {
        pdf_begin_page(&d, 612, 792);
        char text[64];
        snprintf(text, sizeof(text), "Entry page %d", i + 1);
        pdf_text(&d, 72, 90, 24, text);
        pdf_end_page(&d);
    }
    fz_outline_iterator *it = fz_new_outline_iterator(ctx, &d.pdf->super);
    for (int i = 0; i < PAGES; i++) {
        char title[96];
        snprintf(title, sizeof(title), "Entry %d, with a title long enough to run into the scrollbar", i + 1);
        outline_insert(&d, it, title, i, 0);
    }
    fz_drop_outline_iterator(ctx, it);
    pdf_finish(&d, path);
}

static void make_nested_pdf(fz_context *ctx, const char *path) {
    DocWriter d = pdf_begin(ctx);
    pdf_begin_page(&d, 612, 792);
    pdf_text(&d, 72, 90, 24, "Nested document");
    pdf_end_page(&d);
    pdf_finish(&d, path);
}

// 40x20 pixels: red, green over blue, yellow.
static fz_image *test_image(fz_context *ctx, fz_image *mask) {
    fz_pixmap *pix = fz_new_pixmap(ctx, fz_device_rgb(ctx), 40, 20, nullptr, 0);
    static const uint8_t colors[4][3] = { { 255, 0, 0 }, { 0, 255, 0 }, { 0, 0, 255 }, { 255, 255, 0 } };
    for (int y = 0; y < 20; y++) {
        for (int x = 0; x < 40; x++) memcpy(pix->samples + y * pix->stride + x * 3, colors[y / 10 * 2 + x / 20], 3);
    }
    fz_image *image = fz_new_image_from_pixmap(ctx, pix, mask);
    fz_drop_pixmap(ctx, pix);
    return image;
}

static void make_images_pdf(fz_context *ctx, const char *path) {
    DocWriter d = pdf_begin(ctx);
    // A soft mask: the left half opaque, the right half see-through.
    fz_pixmap *gray = fz_new_pixmap(ctx, fz_device_gray(ctx), 40, 20, nullptr, 0);
    for (int y = 0; y < 20; y++) {
        for (int x = 0; x < 40; x++) gray->samples[y * gray->stride + x] = x < 20 ? 255 : 0;
    }
    fz_image *mask = fz_new_image_from_pixmap(ctx, gray, nullptr);
    fz_image *images[] = { test_image(ctx, nullptr), test_image(ctx, mask) };
    pdf_obj *xobjects = pdf_dict_put_dict(ctx, d.resources, PDF_NAME(XObject), 2);
    for (int i = 0; i < 2; i++) {
        pdf_obj *ref = pdf_add_image(ctx, d.pdf, images[i]);
        pdf_dict_puts(ctx, xobjects, i == 0 ? "Plain" : "Masked", ref);
        pdf_drop_obj(ctx, ref);
        fz_drop_image(ctx, images[i]);
    }
    fz_drop_image(ctx, mask);
    fz_drop_pixmap(ctx, gray);

    pdf_begin_page(&d, 612, 792);
    pdf_text(&d, 72, 60, 24, "Images");
    // Bottom-up here: y is 792 minus the bottom's distance from the top.
    fz_append_string(ctx, d.content,
        "q 200 0 0 100 72 592 cm /Plain Do Q\n"                    // 72..272, 100..200 from the top
        "q 200 0 0 -100 320 692 cm /Plain Do Q\n"                  // upside down, 320..520, 100..200
        "q 72 392 100 100 re W n 200 0 0 100 72 392 cm /Plain Do Q\n" // its left half: 72..172, 300..400
        "q 0 200 -100 0 450 342 cm /Plain Do Q\n"                  // turned left, 350..450, 250..450
        "q 200 0 0 100 72 192 cm /Masked Do Q\n"                   // 72..272, 500..600
        // A stencil, 8x8, the left half painted: 350..450, 500..600.
        "q 1 0.6 0 rg 100 0 0 100 350 192 cm\n"
        "BI /W 8 /H 8 /IM true /BPC 1 /F /AHx ID 0F0F0F0F0F0F0F0F> EI Q\n");
    pdf_end_page(&d);
    pdf_finish(&d, path);
}

// Every image is an object of its own: mupdf keeps one it has read.
static void make_scans_pdf(fz_context *ctx, const char *path) {
    DocWriter d = pdf_begin(ctx);
    fz_image *image = test_image(ctx, nullptr);
    fz_buffer *jpx = fz_new_buffer_from_image_as_jpx(ctx, image, fz_default_color_params, 80);
    pdf_obj *xobjects = pdf_dict_put_dict(ctx, d.resources, PDF_NAME(XObject), 400);
    for (int page = 0; page < 4; page++) {
        pdf_begin_page(&d, 612, 792);
        pdf_text(&d, 72, 60, 24, "A scanned page");
        for (int i = 0; i < 100; i++) {
            pdf_obj *dict = pdf_new_dict(ctx, d.pdf, 6);
            pdf_dict_put(ctx, dict, PDF_NAME(Type), PDF_NAME(XObject));
            pdf_dict_put(ctx, dict, PDF_NAME(Subtype), PDF_NAME(Image));
            pdf_dict_put_int(ctx, dict, PDF_NAME(Width), 40);
            pdf_dict_put_int(ctx, dict, PDF_NAME(Height), 20);
            pdf_dict_put(ctx, dict, PDF_NAME(Filter), PDF_NAME(JPXDecode));
            pdf_obj *ref = pdf_add_stream(ctx, d.pdf, jpx, dict, 1);
            char name[16];
            snprintf(name, sizeof(name), "J%d", page * 100 + i);
            pdf_dict_puts(ctx, xobjects, name, ref);
            fz_append_printf(ctx, d.content, "q 40 0 0 20 %d %d cm /%s Do Q\n", 72 + i % 10 * 45, 600 - i / 10 * 25, name);
            pdf_drop_obj(ctx, ref);
            pdf_drop_obj(ctx, dict);
        }
        pdf_end_page(&d);
    }
    fz_drop_buffer(ctx, jpx);
    fz_drop_image(ctx, image);
    pdf_finish(&d, path);
}

static void zip_add(fz_context *ctx, fz_zip_writer *zip, const char *name, const char *text, bool compress) {
    fz_buffer *b = fz_new_buffer_from_copied_data(ctx, (const unsigned char *)text, strlen(text));
    fz_write_zip_entry(ctx, zip, name, b, compress);
    fz_drop_buffer(ctx, b);
}

static const char EPUB_FILLER[] =
    "<p>The kakapo walks rather than flies, climbing trees with its beak and feet and "
    "parachuting down with its short wings spread. It feeds at night on leaves, roots, "
    "seeds and fruit, leaving crescent shaped chew marks on the plants it browses.</p>\n";

static void make_book_epub(fz_context *ctx, const char *path) {
    fz_zip_writer *zip = fz_new_zip_writer(ctx, path);
    zip_add(ctx, zip, "mimetype", "application/epub+zip", false); // first, stored
    zip_add(ctx, zip, "META-INF/container.xml",
        "<?xml version=\"1.0\"?>\n"
        "<container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\">\n"
        "<rootfiles><rootfile full-path=\"OEBPS/content.opf\" media-type=\"application/oebps-package+xml\"/></rootfiles>\n"
        "</container>\n", true);
    zip_add(ctx, zip, "OEBPS/content.opf",
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\" unique-identifier=\"id\">\n"
        "<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">\n"
        "<dc:identifier id=\"id\">kakapo-test-book</dc:identifier>\n"
        "<dc:title>Kakapo Test Book</dc:title><dc:creator>Test Author</dc:creator><dc:language>en</dc:language>\n"
        "</metadata>\n"
        "<manifest>\n"
        "<item id=\"nav\" href=\"nav.xhtml\" media-type=\"application/xhtml+xml\" properties=\"nav\"/>\n"
        "<item id=\"ncx\" href=\"toc.ncx\" media-type=\"application/x-dtbncx+xml\"/>\n"
        "<item id=\"c1\" href=\"chapter1.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
        "<item id=\"c2\" href=\"chapter2.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
        "<item id=\"c3\" href=\"chapter3.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
        "</manifest>\n"
        "<spine toc=\"ncx\"><itemref idref=\"c1\"/><itemref idref=\"c2\"/><itemref idref=\"c3\"/></spine>\n"
        "</package>\n", true);
    zip_add(ctx, zip, "OEBPS/toc.ncx",
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<ncx xmlns=\"http://www.daisy.org/z3986/2005/ncx/\" version=\"2005-1\">\n"
        "<head/><docTitle><text>Kakapo Test Book</text></docTitle><navMap>\n"
        "<navPoint id=\"n1\"><navLabel><text>Chapter One</text></navLabel><content src=\"chapter1.xhtml\"/></navPoint>\n"
        "<navPoint id=\"n2\"><navLabel><text>Chapter Two</text></navLabel><content src=\"chapter2.xhtml\"/>\n"
        "  <navPoint id=\"n2a\"><navLabel><text>Japanese text</text></navLabel><content src=\"chapter2.xhtml#jp\"/></navPoint>\n"
        "</navPoint>\n"
        "<navPoint id=\"n3\"><navLabel><text>Chapter Three</text></navLabel><content src=\"chapter3.xhtml\"/></navPoint>\n"
        "</navMap></ncx>\n", true);
    zip_add(ctx, zip, "OEBPS/nav.xhtml",
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<html xmlns=\"http://www.w3.org/1999/xhtml\" xmlns:epub=\"http://www.idpf.org/2007/ops\"><head><title>Contents</title></head><body>\n"
        "<nav epub:type=\"toc\"><ol>\n"
        "<li><a href=\"chapter1.xhtml\">Chapter One</a></li>\n"
        "<li><a href=\"chapter2.xhtml\">Chapter Two</a><ol><li><a href=\"chapter2.xhtml#jp\">Japanese text</a></li></ol></li>\n"
        "<li><a href=\"chapter3.xhtml\">Chapter Three</a></li>\n"
        "</ol></nav></body></html>\n", true);

    char *ch = fz_malloc(ctx, 64 * 1024);
    const char *head = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                       "<html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>c</title></head><body>\n";
    int n = snprintf(ch, 64 * 1024, "%s<h1>Chapter One</h1>\n"
                     "<p>Follow <a href=\"chapter3.xhtml#target\">this link to the target</a> please.</p>\n", head);
    for (int i = 0; i < 12; i++) n += snprintf(ch + n, 64 * 1024 - n, "%s", EPUB_FILLER);
    snprintf(ch + n, 64 * 1024 - n, "</body></html>\n");
    zip_add(ctx, zip, "OEBPS/chapter1.xhtml", ch, true);

    n = snprintf(ch, 64 * 1024, "%s<h1>Chapter Two</h1>\n", head);
    for (int i = 0; i < 4; i++) n += snprintf(ch + n, 64 * 1024 - n, "%s", EPUB_FILLER);
    snprintf(ch + n, 64 * 1024 - n,
             "<p id=\"jp\">日本語の文章です。カタカナとひらがなを選びます。</p>\n</body></html>\n");
    zip_add(ctx, zip, "OEBPS/chapter2.xhtml", ch, true);

    n = snprintf(ch, 64 * 1024, "%s<h1>Chapter Three</h1>\n", head);
    for (int i = 0; i < 6; i++) n += snprintf(ch + n, 64 * 1024 - n, "%s", EPUB_FILLER);
    snprintf(ch + n, 64 * 1024 - n, "<p id=\"target\">The target paragraph is here.</p>\n</body></html>\n");
    zip_add(ctx, zip, "OEBPS/chapter3.xhtml", ch, true);
    fz_free(ctx, ch);

    fz_close_zip_writer(ctx, zip);
    fz_drop_zip_writer(ctx, zip);
}

static void make_images_epub(fz_context *ctx, const char *path) {
    fz_zip_writer *zip = fz_new_zip_writer(ctx, path);
    zip_add(ctx, zip, "mimetype", "application/epub+zip", false); // first, stored
    zip_add(ctx, zip, "META-INF/container.xml",
        "<?xml version=\"1.0\"?>\n"
        "<container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\">\n"
        "<rootfiles><rootfile full-path=\"content.opf\" media-type=\"application/oebps-package+xml\"/></rootfiles>\n"
        "</container>\n", true);
    zip_add(ctx, zip, "content.opf",
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\" unique-identifier=\"id\">\n"
        "<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">\n"
        "<dc:identifier id=\"id\">kakapo-test-images</dc:identifier>\n"
        "<dc:title>Images</dc:title><dc:language>en</dc:language>\n"
        "</metadata>\n"
        "<manifest>\n"
        "<item id=\"c1\" href=\"c1.xhtml\" media-type=\"application/xhtml+xml\"/>\n"
        "<item id=\"i1\" href=\"i1.png\" media-type=\"image/png\"/>\n"
        "</manifest>\n"
        "<spine><itemref idref=\"c1\"/></spine>\n"
        "</package>\n", true);
    zip_add(ctx, zip, "c1.xhtml",
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>c</title></head><body>\n"
        "<p>Above</p><p><img src=\"i1.png\" alt=\"\"/></p><p>Below</p>\n</body></html>\n", true);
    fz_image *image = test_image(ctx, nullptr);
    fz_buffer *png = fz_new_buffer_from_image_as_png(ctx, image, fz_default_color_params);
    fz_write_zip_entry(ctx, zip, "i1.png", png, false);
    fz_drop_buffer(ctx, png);
    fz_drop_image(ctx, image);
    fz_close_zip_writer(ctx, zip);
    fz_drop_zip_writer(ctx, zip);
}

static void write_text_file(const char *path, const char *text) {
    FILE *f = fopen(path, "w");
    if (!f) { fprintf(stderr, "error: could not write '%s'\n", path); exit(1); }
    fputs(text, f);
    fclose(f);
}

// Write all the test documents into `dir` (created if needed).
static void make_docs(const char *dir) {
    char path[PATH_MAX];
    mkdir(dir, 0755);
    snprintf(path, sizeof(path), "%s/sub", dir);
    mkdir(path, 0755);

    fz_context *ctx = fz_new_context(nullptr, nullptr, FZ_STORE_DEFAULT);
    fz_try(ctx) {
        snprintf(path, sizeof(path), "%s/sample.pdf", dir);     make_sample_pdf(ctx, path);
        snprintf(path, sizeof(path), "%s/labels.pdf", dir);     make_labels_pdf(ctx, path);
        snprintf(path, sizeof(path), "%s/wide.pdf", dir);       make_wide_pdf(ctx, path);
        snprintf(path, sizeof(path), "%s/toc.pdf", dir);        make_toc_pdf(ctx, path);
        snprintf(path, sizeof(path), "%s/sub/nested.pdf", dir); make_nested_pdf(ctx, path);
        snprintf(path, sizeof(path), "%s/book.epub", dir);      make_book_epub(ctx, path);
        snprintf(path, sizeof(path), "%s/images.pdf", dir);     make_images_pdf(ctx, path);
        snprintf(path, sizeof(path), "%s/scans.pdf", dir);      make_scans_pdf(ctx, path);
        snprintf(path, sizeof(path), "%s/images.epub", dir);    make_images_epub(ctx, path);
    }
    fz_catch(ctx) {
        fprintf(stderr, "error: making test documents: %s\n", fz_caught_message(ctx));
        exit(1);
    }
    fz_drop_context(ctx);
    snprintf(path, sizeof(path), "%s/broken.pdf", dir);
    write_text_file(path, "This is not a PDF file.\n");
    snprintf(path, sizeof(path), "%s/notes.dat", dir);
    write_text_file(path, "Not a document either.\n");
}
