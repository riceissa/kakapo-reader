// Tests for Kakapo Reader: the real reader, driven like a user would.
//
//   ./test.sh              build, make the test documents, run every test
//   ./test.sh search tab   only the tests whose names contain "search" or "tab"
//   ./test.sh --list       list the tests
//
// One binary (build/kakapo-test) holds the reader (src/main.c is
// #included, its main renamed reader_main), the test documents
// (make_docs.c) and the tests. Run without --one, it's the runner: it
// writes the documents to build/test/docs and runs each test in a process
// of its own (several at once), with its own state, settings and runtime
// folders under build/test/out/<test>, so tests can't see each other or
// touch the user's real session, settings or running reader.
//
// A test runs on a second thread. It starts the reader (launch), which
// runs its real event loop on the main thread, and then pushes the events
// a user's keyboard and mouse would (key, type, click, drag, wheel, ...).
// Every input function waits until the reader has handled the events and
// drawn the result; the reader then waits, parked inside
// SDL_RenderPresent, while the test looks at its state (reader(), tabs,
// the session file) and at the frame it drew (pixel()). See step().
//
// Some of SDL is stood in for, by macros over the names in src/main.c:
// the mouse position and modifier keys are the test's (the offscreen
// video driver has no real mouse), SDL_SetCursor records which cursor is
// shown, and SDL_RenderPresent is where the reader parks.
//
// Links to web pages go to a fake xdg-open, which writes them to
// build/test/out/<test>/xdg-open.log instead of opening a browser.
//
// When a check fails, the test goes on, and the frame at that moment is
// saved to build/test/out/<test>/fail-<n>.png. screenshot("name") saves
// one on purpose. The output of each test is in its folder's log.
//
// A test that needs the reader started twice (to see what a restart
// restores) calls next_phase(): the test process starts over from the top
// with phase one higher, in the same folders.

#define _GNU_SOURCE // nftw, and what main.c wants
#include <SDL3/SDL.h>
#include <mupdf/fitz.h>
#include <mupdf/pdf.h>
#include <dirent.h>
#include <errno.h>
#include <ftw.h>
#include <limits.h>
#include <malloc.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static SDL_MouseButtonFlags test_GetMouseState(float *x, float *y);
static SDL_Keymod  test_GetModState(void);
static SDL_Window *test_GetMouseFocus(void);
static bool        test_RenderPresent(SDL_Renderer *renderer);
static SDL_Cursor *test_CreateSystemCursor(SDL_SystemCursor id);
static bool        test_SetCursor(SDL_Cursor *cursor);
static void        test_ShowOpenFolderDialog(SDL_DialogFileCallback callback, void *userdata, SDL_Window *window,
                                             const char *default_location, bool allow_many);
static bool        test_ShowSimpleMessageBox(SDL_MessageBoxFlags flags, const char *title, const char *message, SDL_Window *window);
static void        test_ShowOpenFileDialog(SDL_DialogFileCallback callback, void *userdata, SDL_Window *window,
                                           const SDL_DialogFileFilter *filters, int nfilters,
                                           const char *default_location, bool allow_many);
static void        test_run_display_list(fz_context *ctx, fz_display_list *list, fz_device *dev, fz_matrix ctm,
                                         fz_rect scissor, fz_cookie *cookie);
static fz_page    *test_load_page(fz_context *ctx, fz_document *doc, int number);
static DIR        *test_opendir(const char *path);

// Every MuPDF context (the reader's, the documents', the tests') gets an
// allocator that fills memory with 0x41 before freeing it, so code that
// uses memory MuPDF already freed reads garbage and crashes, instead of
// working by luck because nothing has reused the block yet.
//
// fz_allocs_left > 0 makes every allocation after that many fail (MuPDF
// retries a failed one after freeing what it can), on this thread only,
// until it's set to 0: to see how the reader copes when MuPDF fails.
static thread_local int fz_allocs_left;
static bool fz_alloc_fails(void) {
    if (fz_allocs_left == 1) return true;
    if (fz_allocs_left > 1) fz_allocs_left--;
    return false;
}
static void *test_fz_malloc(void *user, size_t size) { return fz_alloc_fails() ? nullptr : malloc(size); }
static void  test_fz_free(void *user, void *p) {
    if (p) memset(p, 0x41, malloc_usable_size(p));
    __asm__ volatile("" ::: "memory"); // or the compiler drops the memset as a dead store
    free(p);
}
static void *test_fz_realloc(void *user, void *old, size_t size) {
    if (fz_alloc_fails()) return nullptr;
    if (!old) return malloc(size);
    size_t old_size = malloc_usable_size(old);
    void  *p        = malloc(size);
    if (!p) return nullptr;
    memcpy(p, old, old_size < size ? old_size : size);
    test_fz_free(user, old);
    return p;
}
static fz_alloc_context test_fz_alloc = { nullptr, test_fz_malloc, test_fz_realloc, test_fz_free };
#undef fz_new_context
#define fz_new_context(alloc, locks, max_store) \
    fz_new_context_imp((alloc) ? (alloc) : &test_fz_alloc, locks, max_store, FZ_VERSION)

#define SDL_GetMouseState      test_GetMouseState
#define SDL_GetModState        test_GetModState
#define SDL_GetMouseFocus      test_GetMouseFocus
#define SDL_RenderPresent      test_RenderPresent
#define SDL_CreateSystemCursor test_CreateSystemCursor
#define SDL_SetCursor          test_SetCursor
#define SDL_ShowOpenFileDialog   test_ShowOpenFileDialog
#define SDL_ShowOpenFolderDialog test_ShowOpenFolderDialog
#define SDL_ShowSimpleMessageBox test_ShowSimpleMessageBox
#define fz_run_display_list    test_run_display_list
#define fz_load_page           test_load_page
#define opendir                test_opendir
#undef _DEFAULT_SOURCE // main.c defines it again
#define main reader_main
#include "../src/main.c"
#undef main
#undef SDL_GetMouseState
#undef SDL_GetModState
#undef SDL_GetMouseFocus
#undef SDL_RenderPresent
#undef SDL_CreateSystemCursor
#undef SDL_SetCursor
#undef SDL_ShowOpenFileDialog
#undef SDL_ShowOpenFolderDialog
#undef SDL_ShowSimpleMessageBox
#undef fz_run_display_list
#undef fz_load_page
#undef opendir

#include "make_docs.c"

constexpr int    STEP_TIMEOUT_MS = 20000; // the reader must handle an input within this
constexpr int    TEST_TIMEOUT_S  = 120;
constexpr Uint32 SYNC_EVENT      = SDL_EVENT_LAST - 1; // a user event no one registers

// Window size for every test (the offscreen screen is 1024 x 768).
constexpr int WINDOW_W = 1000;
constexpr int WINDOW_H = 740;

static struct {
    const char *name;  // the test running
    int  phase;
    char exe[PATH_MAX];
    char base[PATH_MAX];  // build/test
    char docs[PATH_MAX];  // the test documents: build/test/docs
    char out[PATH_MAX];   // this test's folder
    char runtime[64];     // its XDG_RUNTIME_DIR, short for the socket path

    // The mouse and modifiers as the reader sees them (logical pixels).
    float      mouse_x, mouse_y;
    SDL_Keymod mods;
    SDL_Cursor *cursors[SDL_SYSTEM_CURSOR_COUNT];
    SDL_SystemCursor cursor; // shown now
    float sidebar_w;         // the reader keeps it in main(); geometry() needs it

    // The system file picker (READER_FILE_PICKER=system): how often it was
    // shown, its first filter's pattern, and the file it answers with
    // (empty: Cancel).
    int  pickers;
    char picker_filter[256];
    char picker_folder[PATH_MAX]; // where it was last shown ("" for nowhere in particular)
    char pick[PATH_MAX];
    const char **pick_many;       // or these, ending in nullptr (if it takes several; else the first)
    bool picker_many;             // whether it last took several
    int  folder_pickers;          // how often the one for a folder was shown (it answers with T.pick)
    int  message_boxes;           // shown by the reader, and what the last one said
    char message_box[1024];

    // Handshake between the test thread and the reader's main thread.
    SDL_Semaphore *launch;  // test -> main: start the reader
    SDL_Semaphore *parked;  // main -> test: parked in present, or the reader quit
    SDL_Semaphore *resume;  // test -> main: go on
    SDL_AtomicInt want_park;
    bool launched, quit;
    int  argc;
    char *argv[16];
    SDL_Renderer *renderer;
    SDL_Surface  *frame;    // what the reader last drew, XRGB8888

    // Page rendering (render.c): while renders_held, pages wait to be
    // rendered (until no one wants them any more); with ignore_renders,
    // a step doesn't wait for the pages in view to be rendered.
    SDL_AtomicInt renders_held;
    bool ignore_renders;
    SDL_AtomicInt folders_held; // while set, reading a folder off the main thread waits, as on a slow disk
    bool ignore_finds; // a step doesn't wait for a search of many documents (find.c)
    SDL_AtomicInt pages_loaded; // how many times the reader loaded a page (any thread)

    int failures;
} T;

// --- Stand-ins for SDL -------------------------------------------------------

static SDL_MouseButtonFlags test_GetMouseState(float *x, float *y) {
    if (x) *x = T.mouse_x;
    if (y) *y = T.mouse_y;
    return 0;
}

static SDL_Keymod test_GetModState(void) {
    return T.mods;
}

static SDL_Window *test_GetMouseFocus(void) {
    return T.renderer ? SDL_GetRenderWindow(T.renderer) : nullptr;
}

static SDL_Cursor *test_CreateSystemCursor(SDL_SystemCursor id) {
    SDL_Cursor *c = SDL_CreateSystemCursor(id);
    if (!c) c = (SDL_Cursor *)(uintptr_t)(0x1000 + id); // offscreen has no cursors: any unique pointer
    T.cursors[id] = c;
    return c;
}

static bool test_SetCursor(SDL_Cursor *cursor) {
    for (int i = 0; i < SDL_SYSTEM_CURSOR_COUNT; i++) {
        if (T.cursors[i] == cursor) T.cursor = (SDL_SystemCursor)i;
    }
    if ((uintptr_t)cursor < 0x2000) return true;
    return SDL_SetCursor(cursor);
}

// The system file picker, answered at once with T.pick_many or T.pick (or Cancel).
static void test_ShowOpenFileDialog(SDL_DialogFileCallback callback, void *userdata, SDL_Window *window,
                                    const SDL_DialogFileFilter *filters, int nfilters,
                                    const char *default_location, bool allow_many) {
    T.pickers++;
    snprintf(T.picker_filter, sizeof(T.picker_filter), "%s", nfilters > 0 ? filters[0].pattern : "");
    snprintf(T.picker_folder, sizeof(T.picker_folder), "%s", default_location ? default_location : "");
    T.picker_many = allow_many;
    const char *files[] = { T.pick_many ? T.pick_many[0] : T.pick[0] ? T.pick : nullptr, nullptr };
    callback(userdata, T.pick_many && allow_many ? T.pick_many : files, 0);
}

static void test_ShowOpenFolderDialog(SDL_DialogFileCallback callback, void *userdata, SDL_Window *window,
                                      const char *default_location, bool allow_many) {
    T.folder_pickers++;
    snprintf(T.picker_folder, sizeof(T.picker_folder), "%s", default_location ? default_location : "");
    const char *files[] = { T.pick[0] ? T.pick : nullptr, nullptr };
    callback(userdata, files, -1);
}

static bool test_ShowSimpleMessageBox(SDL_MessageBoxFlags, const char *, const char *message, SDL_Window *) {
    T.message_boxes++;
    snprintf(T.message_box, sizeof(T.message_box), "%s", message);
    return true;
}

// Rendering a page (on the reader's render thread), unless the test holds
// renders back: then it waits, as a very slow page would, until it's let
// go or the reader stops wanting the page.
static void test_run_display_list(fz_context *ctx, fz_display_list *list, fz_device *dev, fz_matrix ctm,
                                  fz_rect scissor, fz_cookie *cookie) {
    // Pages only: not the interface's pictures (fairytale.c), drawn on ui.ctx.
    while (ctx != ui.ctx && SDL_GetAtomicInt(&T.renders_held) && !(cookie && cookie->abort)) SDL_Delay(1);
    fz_run_display_list(ctx, list, dev, ctm, scissor, cookie);
}

// Reading a folder: on a thread, not while the test holds that back.
static DIR *test_opendir(const char *path) {
    while (!SDL_IsMainThread() && SDL_GetAtomicInt(&T.folders_held)) SDL_Delay(1);
    return opendir(path);
}

// Loading a page (to measure it, render it, read its text or links): counted.
static fz_page *test_load_page(fz_context *ctx, fz_document *doc, int number) {
    SDL_AddAtomicInt(&T.pages_loaded, 1);
    return fz_load_page(ctx, doc, number);
}

// Whether r's search of many documents is still going on, or has found
// something since the list was last drawn.
static bool find_running(const Reader *r) {
    if (!r->find || !r->find->job) return false;
    SDL_LockMutex(find_lock);
    const FindJob *job = r->find->job;
    bool running = (job->threads > 0 && !job->cancelled) || r->find->seen_version != job->version; // or not all listed yet
    SDL_UnlockMutex(find_lock);
    return running;
}

// Whether the reader has more to do before what it shows is final.
static bool reader_busy(void) {
    if (tab_count == 0) return false;
    const Folder *f = tabs[active_tab].folder;
    if (f && f->listing && !SDL_GetAtomicInt(&T.folders_held)) return true;
    for (Pane *p = pane_first_leaf(tabs[active_tab].root); p; p = pane_next_leaf(p)) {
        if (search_scanning(p->reader) || (find_running(p->reader) && !T.ignore_finds)) return true;
        if (p->reader->pages_missing > 0 && !T.ignore_renders) return true; // pages still rendering
    }
    return false;
}

// Every frame ends here. When the test is waiting (want_park) and the
// reader has handled everything the test pushed (the sync event that
// came last is gone from the queue), keep this frame and wait for the
// test to go on.
static bool test_RenderPresent(SDL_Renderer *renderer) {
    T.renderer = renderer;
    if (SDL_GetAtomicInt(&T.want_park) && !SDL_HasEvent(SYNC_EVENT) && !reader_busy()) {
        SDL_SetAtomicInt(&T.want_park, 0);
        SDL_Surface *s = SDL_RenderReadPixels(renderer, nullptr);
        if (s) {
            SDL_DestroySurface(T.frame);
            T.frame = SDL_ConvertSurface(s, SDL_PIXELFORMAT_XRGB8888);
            SDL_DestroySurface(s);
        }
        SDL_SignalSemaphore(T.parked);
        SDL_WaitSemaphore(T.resume);
    }
    return SDL_RenderPresent(renderer);
}

// --- Checks ------------------------------------------------------------------

static void screenshot(const char *name);

static void fail(const char *file, int line, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fprintf(stdout, "%s:%d: FAIL: ", file, line);
    vfprintf(stdout, fmt, ap);
    fprintf(stdout, "\n");
    va_end(ap);
    fflush(stdout);
    T.failures++;
    char name[32];
    snprintf(name, sizeof(name), "fail-%d", T.failures);
    if (T.frame && !T.quit) screenshot(name);
}

#define CHECK(cond) \
    do { if (!(cond)) fail(__FILE__, __LINE__, "%s", #cond); } while (0)
#define CHECK_INT(a, b) \
    do { long long a_ = (a), b_ = (b); \
         if (a_ != b_) fail(__FILE__, __LINE__, "%s is %lld, expected %lld", #a, a_, b_); } while (0)
#define CHECK_NEAR(a, b, tol) \
    do { double a_ = (a), b_ = (b); \
         if (!(fabs(a_ - b_) <= (tol))) fail(__FILE__, __LINE__, "%s is %g, expected %g (+-%g)", #a, a_, b_, (double)(tol)); } while (0)
#define CHECK_STR(a, b) \
    do { const char *a_ = (a), *b_ = (b); \
         if (!a_ || strcmp(a_, b_) != 0) fail(__FILE__, __LINE__, "%s is \"%s\", expected \"%s\"", #a, a_ ? a_ : "(null)", b_); } while (0)
#define CHECK_CONTAINS(hay, needle) \
    do { const char *h_ = (hay), *n_ = (needle); \
         if (!h_ || !strstr(h_, n_)) fail(__FILE__, __LINE__, "%s is \"%s\", expected it to contain \"%s\"", #hay, h_ ? h_ : "(null)", n_); } while (0)
#define CHECK_LACKS(hay, needle) \
    do { const char *h_ = (hay), *n_ = (needle); \
         if (h_ && strstr(h_, n_)) fail(__FILE__, __LINE__, "%s is \"%s\", expected it not to contain \"%s\"", #hay, h_, n_); } while (0)

// Stop the test here: what follows can't work.
#define REQUIRE(cond) \
    do { if (!(cond)) { fail(__FILE__, __LINE__, "%s (required, stopping)", #cond); finish(); } } while (0)

[[noreturn]] static void finish(void);

// --- Driving the reader --------------------------------------------------------

// Let the reader handle what was pushed, and wait until it has drawn the
// result and parked again.
static void step(void) {
    if (!T.launched || T.quit) return;
    SDL_Event e = { .type = SYNC_EVENT };
    SDL_PushEvent(&e); // before want_park: see test_RenderPresent
    SDL_SetAtomicInt(&T.want_park, 1);
    SDL_SignalSemaphore(T.resume);
    if (!SDL_WaitSemaphoreTimeout(T.parked, STEP_TIMEOUT_MS)) {
        printf("FAIL: the reader didn't finish handling input within %d ms\n", STEP_TIMEOUT_MS);
        fflush(stdout);
        _exit(1);
    }
}

// Let the reader run on its own for a while (timers: tooltips, notices).
static void wait_ms(int ms) {
    if (!T.launched || T.quit) return;
    SDL_SignalSemaphore(T.resume);
    SDL_Delay(ms);
    // It may be anywhere now; take it back.
    SDL_Event e = { .type = SYNC_EVENT };
    SDL_PushEvent(&e);
    SDL_SetAtomicInt(&T.want_park, 1);
    if (!SDL_WaitSemaphoreTimeout(T.parked, STEP_TIMEOUT_MS)) {
        printf("FAIL: the reader didn't come back within %d ms\n", STEP_TIMEOUT_MS);
        fflush(stdout);
        _exit(1);
    }
}

static SDL_Window *window(void) {
    return SDL_GetRenderWindow(T.renderer);
}

static void push(SDL_Event e) {
    if (e.type >= SDL_EVENT_KEY_DOWN && e.type <= SDL_EVENT_KEY_UP) e.key.windowID = SDL_GetWindowID(window());
    SDL_PushEvent(&e);
}

// Start the reader with these files on its command line (a nullptr ends
// the list), and wait for its first frame.
#define launch(...) launch_args((const char *[]){ __VA_ARGS__ __VA_OPT__(,) nullptr })
static void launch_args(const char **files) {
    T.argc = 0;
    T.argv[T.argc++] = "kakapo-reader";
    for (int i = 0; files[i] && T.argc < 15; i++) T.argv[T.argc++] = strdup(files[i]);
    T.argv[T.argc] = nullptr;
    SDL_SetAtomicInt(&T.want_park, 1);
    T.launched = true;
    SDL_SignalSemaphore(T.launch);
    if (!SDL_WaitSemaphoreTimeout(T.parked, STEP_TIMEOUT_MS)) {
        printf("FAIL: the reader didn't start within %d ms\n", STEP_TIMEOUT_MS);
        _exit(1);
    }
}

// Quit the reader (as closing the window does) and wait until it has
// saved everything.
static void quit(void) {
    if (!T.launched || T.quit) return;
    push((SDL_Event){ .type = SDL_EVENT_QUIT });
    SDL_SignalSemaphore(T.resume);
    if (!SDL_WaitSemaphoreTimeout(T.parked, STEP_TIMEOUT_MS)) {
        printf("FAIL: the reader didn't quit within %d ms\n", STEP_TIMEOUT_MS);
        _exit(1);
    }
}

// The test's XDG_RUNTIME_DIR, in /tmp (see set_up_environment).
static void remove_runtime_dir(void) {
    if (!T.runtime[0]) return;
    char sock[128];
    snprintf(sock, sizeof(sock), "%s/%s.sock", T.runtime, APP_ID);
    unlink(sock);
    rmdir(T.runtime);
}

// Quit and run the test again from the top, with phase one higher (in
// the same folders, so what the reader saved is still there).
[[noreturn]] static void restart(void);
[[noreturn]] static void next_phase(void) {
    quit();
    restart();
}

// Run the test again from the top, with phase one higher, without
// quitting first: as if the reader had crashed or the power had gone, so
// it saves nothing more.
[[noreturn]] static void restart(void) {
    if (T.failures > 0) finish();
    remove_runtime_dir(); // the next phase makes its own
    char phase[16];
    snprintf(phase, sizeof(phase), "%d", T.phase + 1);
    fflush(stdout);
    execl(T.exe, T.exe, "--one", T.name, "--phase", phase, (char *)nullptr);
    printf("FAIL: could not restart: %s\n", strerror(errno));
    _exit(1);
}

// A key press and release. mods are held during it (Ctrl, Shift, ...).
static void key_events(SDL_Scancode sc, SDL_Keymod mods) {
    SDL_Keymod before = T.mods;
    T.mods = mods;
    SDL_Event e = { .type = SDL_EVENT_KEY_DOWN };
    e.key.scancode = sc;
    e.key.mod = mods;
    e.key.key = SDL_GetKeyFromScancode(sc, mods, false);
    e.key.down = true;
    push(e);
    e.type = SDL_EVENT_KEY_UP;
    e.key.down = false;
    push(e);
    T.mods = before;
}

static void key(SDL_Scancode sc, SDL_Keymod mods) {
    key_events(sc, mods);
    step();
}

static void ctrl(SDL_Scancode sc)  { key(sc, SDL_KMOD_LCTRL); }
static void shift(SDL_Scancode sc) { key(sc, SDL_KMOD_LSHIFT); }
static void alt(SDL_Scancode sc)   { key(sc, SDL_KMOD_LALT); }

// Type text: for each character, its key (if it has one) and the text
// it makes, as a real keyboard sends them. As in SDL's own key events,
// the key is the one on the key, without Shift: ":" is Shift+; and
// arrives as SDLK_SEMICOLON (only the text says ":").
static void type(const char *text) {
    for (const char *c = text; *c; ) {
        int rune;
        int len = fz_chartorune(&rune, c);
        SDL_Keymod mod = 0;
        SDL_Scancode sc = rune < 128 ? SDL_GetScancodeFromKey((SDL_Keycode)rune, &mod) : SDL_SCANCODE_UNKNOWN;
        SDL_Event e = { .type = SDL_EVENT_KEY_DOWN };
        if (sc != SDL_SCANCODE_UNKNOWN) {
            e.key.scancode = sc;
            e.key.mod = mod;
            e.key.key = SDL_GetKeyFromScancode(sc, mod, true);
            e.key.down = true;
            push(e);
        }
        char buf[8];
        memcpy(buf, c, len);
        buf[len] = 0;
        SDL_Event t = { .type = SDL_EVENT_TEXT_INPUT };
        t.text.text = SDL_strdup(buf); // the reader doesn't free it; leaked, like SDL's own
        push(t);
        if (sc != SDL_SCANCODE_UNKNOWN) {
            e.type = SDL_EVENT_KEY_UP;
            e.key.down = false;
            push(e);
        }
        c += len;
    }
    step();
}

// A key that types `text` on some other keyboard layout: the key sc,
// pressed with mods, then the text (e.g. "/" from Shift+7 on a German
// keyboard).
static void type_on_key(SDL_Scancode sc, SDL_Keymod mods, const char *text) {
    SDL_Keymod before = T.mods;
    T.mods = mods;
    SDL_Event e = { .type = SDL_EVENT_KEY_DOWN };
    e.key.scancode = sc;
    e.key.mod = mods;
    e.key.key = SDL_GetKeyFromScancode(sc, mods, true);
    e.key.down = true;
    push(e);
    SDL_Event t = { .type = SDL_EVENT_TEXT_INPUT };
    t.text.text = SDL_strdup(text); // leaked, like type()'s
    push(t);
    e.type = SDL_EVENT_KEY_UP;
    e.key.down = false;
    push(e);
    T.mods = before;
    step();
}

static void mouse_move(float x, float y) {
    T.mouse_x = x;
    T.mouse_y = y;
    SDL_Event e = { .type = SDL_EVENT_MOUSE_MOTION };
    e.motion.x = x;
    e.motion.y = y;
    push(e);
    step();
}

static void button_event(bool down, Uint8 button, float x, float y, int clicks) {
    T.mouse_x = x;
    T.mouse_y = y;
    SDL_Event e = { .type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP };
    e.button.button = button;
    e.button.down = down;
    e.button.clicks = (Uint8)clicks;
    e.button.x = x;
    e.button.y = y;
    push(e);
}

static void click_n(Uint8 button, float x, float y, int clicks) {
    button_event(true, button, x, y, clicks);
    button_event(false, button, x, y, clicks);
    step();
}

static void click(float x, float y)        { click_n(SDL_BUTTON_LEFT, x, y, 1); }
static void right_click(float x, float y)  { click_n(SDL_BUTTON_RIGHT, x, y, 1); }
static void middle_click(float x, float y) { click_n(SDL_BUTTON_MIDDLE, x, y, 1); }
static void click_at(SDL_FPoint p)         { click(p.x, p.y); }
static void click_rect(SDL_FRect r)        { click(r.x + r.w / 2.0f, r.y + r.h / 2.0f); }

static void double_click(SDL_FPoint p) {
    button_event(true, SDL_BUTTON_LEFT, p.x, p.y, 1);
    button_event(false, SDL_BUTTON_LEFT, p.x, p.y, 1);
    button_event(true, SDL_BUTTON_LEFT, p.x, p.y, 2);
    button_event(false, SDL_BUTTON_LEFT, p.x, p.y, 2);
    step();
}

static void triple_click(SDL_FPoint p) {
    for (int k = 1; k <= 3; k++) {
        button_event(true, SDL_BUTTON_LEFT, p.x, p.y, k);
        button_event(false, SDL_BUTTON_LEFT, p.x, p.y, k);
    }
    step();
}

// Press at a, move to b in a few steps (a frame each), release there.
static void drag(SDL_FPoint a, SDL_FPoint b) {
    button_event(true, SDL_BUTTON_LEFT, a.x, a.y, 1);
    step();
    for (int k = 1; k <= 4; k++) {
        float t = (float)k / 4.0f;
        mouse_move(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t);
    }
    button_event(false, SDL_BUTTON_LEFT, b.x, b.y, 1);
    step();
}

// The mouse wheel at (x, y): dy > 0 is away from you (scrolls up).
static void wheel_event(float x, float y, float dx, float dy, SDL_MouseWheelDirection direction) {
    T.mouse_x = x;
    T.mouse_y = y;
    SDL_Event e = { .type = SDL_EVENT_MOUSE_WHEEL };
    e.wheel.x = dx;
    e.wheel.y = dy;
    e.wheel.direction = direction;
    e.wheel.mouse_x = x;
    e.wheel.mouse_y = y;
    push(e);
    step();
}
static void wheel(float x, float y, float dx, float dy) {
    wheel_event(x, y, dx, dy, SDL_MOUSEWHEEL_NORMAL);
}

// Two fingers moving up a touchpad by `notches` (a touchpad's come in
// any fraction, a wheel's in 120ths), with natural scrolling on (GNOME's
// default): the compositor sends the turn reversed, marked FLIPPED.
static void touchpad_natural_up(float x, float y, float notches) {
    wheel_event(x, y, 0, -notches, SDL_MOUSEWHEEL_FLIPPED);
}

// --- Looking at the reader -----------------------------------------------------

static Reader *reader(void) {
    return tabs[active_tab].focus->reader;
}

static Tab *tab(void) {
    return &tabs[active_tab];
}

static void output_size(int *w, int *h) {
    SDL_GetRenderOutputSize(T.renderer, w, h);
}

// Where things are in the focused pane (output pixels; the pixel ratio is 1).
static PaneGeometry geometry_of(const Pane *p) {
    return pane_geometry(p, T.sidebar_w, 1.0f);
}

static PaneGeometry geometry(void) {
    return geometry_of(tab()->focus);
}

static ToolbarLayout toolbar(void) {
    int w, h;
    output_size(&w, &h);
    return toolbar_layout(w, (float)tab_bar_height(1.0f), 1.0f, reader()->page_count, reader()->is_pdf);
}

// The view's height in points (as the reader scrolls it).
static float view_h_pt(void) {
    return (float)geometry().view.h / reader()->scale;
}

// Where a point on page `page` (page space, points) is in the window now,
// in pane p.
static SDL_FPoint screen_point_in(const Pane *p, int page, fz_point pt) {
    const Reader *r = p->reader;
    PaneGeometry g = geometry_of(p);
    float strip_x = page_left(r, page) + (pt.x - r->page_bounds[page].x0);
    float strip_y = r->page_top[page] + (pt.y - r->page_bounds[page].y0);
    return (SDL_FPoint){ (float)g.view.x + (float)g.view.w / 2.0f + (strip_x - r->center_x) * r->scale,
                         (float)g.view.y + (strip_y - r->scroll_y) * r->scale };
}

static SDL_FPoint screen_point(int page, fz_point pt) {
    return screen_point_in(tab()->focus, page, pt);
}

// Where `needle` first appears on page `page`, in page space. Fails the
// test if it's not there.
static fz_quad find_text_at(const char *file, int line, int page, const char *needle) {
    Reader *r = reader();
    fz_quad q[8] = {};
    int n = 0;
    fz_stext_page *stext = reader_get_stext(r, page);
    if (stext) n = fz_search_stext_page(r->ctx, stext, needle, nullptr, q, 8);
    if (n == 0) fail(file, line, "\"%s\" isn't on page %d", needle, page + 1);
    if (n > 1) { // a match across lines: from its first quad's start to its last's end
        q[0].ur = q[n - 1].ur;
        q[0].lr = q[n - 1].lr;
    }
    return q[0];
}
#define find_text(page, needle) find_text_at(__FILE__, __LINE__, page, needle)

// The middle of a word (or any text) on screen, in the focused pane.
#define text_point(page, needle) quad_middle(page, find_text(page, needle))
static SDL_FPoint quad_middle(int page, fz_quad q) {
    fz_rect r = fz_rect_from_quad(q);
    return screen_point(page, (fz_point){ (r.x0 + r.x1) / 2.0f, (r.y0 + r.y1) / 2.0f });
}

// Just before / after a piece of text, on screen.
#define text_start(page, needle) quad_start(page, find_text(page, needle))
#define text_end(page, needle) quad_end(page, find_text(page, needle))
static SDL_FPoint quad_start(int page, fz_quad q) {
    fz_rect r = fz_rect_from_quad(q);
    return screen_point(page, (fz_point){ r.x0 - 1.0f, (r.y0 + r.y1) / 2.0f });
}
static SDL_FPoint quad_end(int page, fz_quad q) {
    fz_rect r = fz_rect_from_quad(q);
    return screen_point(page, (fz_point){ r.x1 + 1.0f, (r.y0 + r.y1) / 2.0f });
}

// Scroll (directly, not as a user would) so page y of page `page` is at
// the top of the view. For getting somewhere before testing something else.
static void show(int page, float y) {
    Reader *r = reader();
    r->scroll_y = r->page_top[page] + y;
    step();
}

static int current_page(void) {
    return reader_current_page(reader());
}

static const char *window_title(void) {
    return SDL_GetWindowTitle(window());
}

// The clipboard's text (a copy that stays until the next call).
static const char *clipboard(void) {
    static char *text;
    SDL_free(text);
    text = SDL_GetClipboardText();
    return text;
}

static void set_clipboard(const char *text) {
    SDL_SetClipboardText(text);
}

// The color of a pixel of the last frame, 0xRRGGBB (0 if outside it).
static uint32_t pixel(float fx, float fy) {
    int x = (int)fx, y = (int)fy;
    if (!T.frame || x < 0 || y < 0 || x >= T.frame->w || y >= T.frame->h) return 0;
    const Uint8 *row = (const Uint8 *)T.frame->pixels + (size_t)y * (size_t)T.frame->pitch;
    return ((const uint32_t *)row)[x] & 0xFFFFFF;
}

// Whether two colors are within `tol` of each other in every channel.
static bool color_near(uint32_t a, uint32_t b, int tol) {
    for (int s = 0; s < 24; s += 8) {
        int d = (int)((a >> s) & 0xFF) - (int)((b >> s) & 0xFF);
        if (d < -tol || d > tol) return false;
    }
    return true;
}

static bool is_dark(uint32_t c)  { return color_near(c, 0x000000, 0x50); }

#define CHECK_COLOR(x, y, rgb) \
    do { uint32_t c_ = pixel(x, y), w_ = (rgb); \
         if (!color_near(c_, w_, 2)) fail(__FILE__, __LINE__, "pixel at (%d, %d) is #%06X, expected #%06X", (int)(x), (int)(y), c_, w_); } while (0)

// How many pixels in a rectangle of the last frame `match` says yes to.
static int count_pixels(SDL_FRect r, bool (*match)(uint32_t)) {
    int n = 0;
    for (int y = (int)r.y; y < (int)(r.y + r.h); y++) {
        for (int x = (int)r.x; x < (int)(r.x + r.w); x++) n += match(pixel((float)x, (float)y));
    }
    return n;
}

// A copy of a rectangle of the last frame, to compare with a later one.
typedef struct { SDL_FRect r; uint32_t *px; } Patch;

static Patch patch_take(SDL_FRect r) {
    Patch p = { r, calloc((size_t)(r.w * r.h) + 1, sizeof(uint32_t)) };
    int i = 0;
    for (int y = (int)r.y; y < (int)(r.y + r.h); y++) {
        for (int x = (int)r.x; x < (int)(r.x + r.w); x++) p.px[i++] = pixel((float)x, (float)y);
    }
    return p;
}

// How many pixels changed since the patch was taken.
static int patch_changed(Patch p) {
    int i = 0, n = 0;
    for (int y = (int)p.r.y; y < (int)(p.r.y + p.r.h); y++) {
        for (int x = (int)p.r.x; x < (int)(p.r.x + p.r.w); x++) n += p.px[i++] != pixel((float)x, (float)y);
    }
    return n;
}

static void screenshot(const char *name) {
    if (!T.frame) return;
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/%s.png", T.out, name);
    SDL_Surface *rgb = SDL_ConvertSurface(T.frame, SDL_PIXELFORMAT_RGB24);
    if (!rgb) return;
    fz_context *ctx = fz_new_context(nullptr, nullptr, FZ_STORE_DEFAULT);
    fz_try(ctx) {
        fz_pixmap *pm = fz_new_pixmap_with_data(ctx, fz_device_rgb(ctx), rgb->w, rgb->h, nullptr, 0, rgb->pitch,
                                                rgb->pixels);
        fz_save_pixmap_as_png(ctx, pm, path);
        fz_drop_pixmap(ctx, pm);
    }
    fz_catch(ctx) {
        printf("note: could not save %s: %s\n", path, fz_caught_message(ctx));
    }
    fz_drop_context(ctx);
    SDL_DestroySurface(rgb);
    printf("screenshot: %s\n", path);
}

// --- Files ---------------------------------------------------------------------

static const char *doc(const char *name) {
    static char paths[8][PATH_MAX];
    static int next;
    char *p = paths[next++ % 8];
    snprintf(p, PATH_MAX, "%s/%s", T.docs, name);
    return p;
}

// A file in this test's folder: "state/kakapo-reader/session", ...
static const char *out_file(const char *name) {
    static char paths[4][PATH_MAX];
    static int next;
    char *p = paths[next++ % 4];
    snprintf(p, PATH_MAX, "%s/%s", T.out, name);
    return p;
}

static const char *session_file(void)  { return out_file("state/kakapo-reader/session"); }
static const char *history_file(void)  { return out_file("state/kakapo-reader/history"); }
static const char *settings_file(void) { return out_file("config/kakapo-reader/settings"); }

// A whole file (a copy that stays until the next call), or "" if it can't be read.
static const char *read_file(const char *path) {
    static char *text;
    free(text);
    text = nullptr;
    FILE *f = fopen(path, "rb");
    if (!f) return "";
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    text = calloc((size_t)n + 1, 1);
    if (fread(text, 1, (size_t)n, f) != (size_t)n) text[0] = 0;
    fclose(f);
    return text;
}

static void write_file(const char *path, const char *text) {
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s", path);
    for (char *p = dir + 1; *p; p++) {
        if (*p == '/') { *p = 0; mkdir(dir, 0755); *p = '/'; }
    }
    write_text_file(path, text);
}

// A symlink at `path` to `target`, making the folders on the way.
static void make_link(const char *path, const char *target) {
    char dir[PATH_MAX * 2];
    snprintf(dir, sizeof(dir), "%s", path);
    for (char *p = dir + 1; *p; p++) {
        if (*p == '/') { *p = 0; mkdir(dir, 0755); *p = '/'; }
    }
    unlink(path);
    if (symlink(target, path) != 0) printf("note: could not link %s: %s\n", path, strerror(errno));
}

// --- Menus, tabs, the sidebar ----------------------------------------------------
//
// The reader keeps its menu in main(), out of reach, so to find an entry
// these build the same menu (with menu.c's own functions) and ask where
// it is.

// Pick `item` in the menu that's open, built like `m`.
static void menu_pick_in(const char *file, int line, Menu *m, enum menu_item item) {
    int w, h;
    output_size(&w, &h);
    SDL_FRect rect = menu_rect(m, toolbar().menu_button, w, h, 1.0f);
    float y = rect.y + 4.0f;
    for (int i = 0; i < m->row_count; i++) {
        float row_h = menu_row_h(m, i, 1.0f);
        if (m->rows[i].item == item) {
            if (m->rows[i].disabled) fail(file, line, "menu entry \"%s\" is dimmed", m->rows[i].label);
            click(rect.x + 30.0f, y + row_h / 2.0f);
            return;
        }
        y += row_h;
    }
    fail(file, line, "the menu has no entry %d", (int)item);
}

// Open the toolbar menu and pick `item`.
#define toolbar_menu(item) toolbar_menu_at(__FILE__, __LINE__, item)
static void toolbar_menu_at(const char *file, int line, enum menu_item item) {
    click_rect(toolbar().menu_button);
    Menu m = {};
    menu_open_toolbar(&m, reader()->doc != nullptr);
    menu_pick_in(file, line, &m, item);
}

// Build into m the right-click menu the reader opens at p (as main() does).
// Don't copy m after: its search entry's label points into it.
static void context_menu_at(Menu *m, SDL_FPoint p) {
    Reader *r = reader();
    PaneGeometry g = geometry();
    bool on_page = false;
    TextPos pos = reader_hit_test(r, p.x - (float)g.view.x, p.y - (float)g.view.y, g.view.w, &on_page);
    char *selected = reader_selection_text_or_log(r, false);
    fz_link *link = on_page ? reader_link_at(r, pos) : nullptr;
    bool image = on_page && reader_has_image_at(r, pos);
    menu_open_context(m, p.x, p.y, r, selected, link, image ? &pos : nullptr, tab()->root->split != SPLIT_NONE);
    free(selected);
}

// Right-click at p and pick `item`.
#define context_menu(p, item) context_menu_pick(__FILE__, __LINE__, p, item)
static void context_menu_pick(const char *file, int line, SDL_FPoint p, enum menu_item item) {
    right_click(p.x, p.y);
    Menu m = {};
    context_menu_at(&m, p);
    menu_pick_in(file, line, &m, item);
}

// Whether the right-click menu at p would offer `item` (and not dimmed).
static bool context_menu_has(SDL_FPoint p, enum menu_item item) {
    Menu m = {};
    context_menu_at(&m, p);
    return menu_item_enabled(&m, item);
}

// Tab i in the tab bar: its middle, and its close button.
static SDL_FPoint tab_point(int i) {
    int w, h;
    output_size(&w, &h);
    float tw = tab_width(w, 1.0f, tab_count);
    return (SDL_FPoint){ ((float)i + 0.4f) * tw, (float)tab_bar_height(1.0f) / 2.0f };
}

static SDL_FRect tab_close_button(int i) {
    int w, h;
    output_size(&w, &h);
    return tab_close_rect(w, 1.0f, tab_count, i);
}

static const char *tab_name(int i) {
    return tab_title(tabs[i].focus->reader);
}

// The sidebar row showing the outline entry called `title` (on screen),
// for a click on its title, or on its triangle.
#define sidebar_row(title) sidebar_row_at(__FILE__, __LINE__, title, false)
#define sidebar_triangle(title) sidebar_row_at(__FILE__, __LINE__, title, true)
static SDL_FPoint sidebar_row_at(const char *file, int line, const char *title, bool triangle) {
    Reader *r = reader();
    for (int k = 0; k < r->outline_visible_count; k++) {
        const OutlineItem *it = &r->outline[r->outline_visible[k]];
        if (strcmp(it->title, title) != 0) continue;
        float row_h = SIDEBAR_ROW_PX;
        float y = (float)geometry().view.y + ((float)k - r->outline_scroll + 0.5f) * row_h;
        float x = triangle ? 6.0f + (float)it->depth * SIDEBAR_INDENT + SIDEBAR_INDENT / 2.0f
                           : 6.0f + (float)(it->depth + 1) * SIDEBAR_INDENT + 20.0f;
        return (SDL_FPoint){ (float)tab()->focus->rect.x + x, y };
    }
    fail(file, line, "no sidebar row \"%s\"", title);
    return (SDL_FPoint){};
}

// Press a key until `cond` holds (at most `max` times).
#define press_until(cond, sc, mods, max) \
    do { for (int k_ = 0; k_ < (max) && !(cond); k_++) key(sc, mods); } while (0)

// Poll a file until it contains `needle` (another process writes it).
static bool wait_for_file_text(const char *path, const char *needle, int ms) {
    for (int t = 0; t < ms; t += 50) {
        if (strstr(read_file(path), needle)) return true;
        SDL_Delay(50);
    }
    return false;
}

// =============================================================================
// Tests
// =============================================================================

#define TEST(name) static void test_##name(void)

TEST(opens_pdf_from_command_line) {
    launch(doc("sample.pdf"));
    CHECK_INT(tab_count, 1);
    Reader *r = reader();
    CHECK_INT(r->page_count, 12);
    CHECK(r->is_pdf);
    CHECK_INT(current_page(), 0);
    CHECK_INT(zoom_percent(r->zoom), 100);
    CHECK_STR(window_title(), "sample.pdf");

    // The page is drawn: white paper, dark text, the gray window around it.
    PaneGeometry g = geometry();
    CHECK_COLOR(g.view.x + 5, g.view.y + 300, THEME_LIGHT.window_bg);
    SDL_FPoint margin = screen_point(0, (fz_point){ 20, 20 });
    CHECK_COLOR(margin.x, margin.y, 0xFFFFFF);
    fz_rect heading = fz_rect_from_quad(find_text(0, "Page 1"));
    SDL_FPoint a = screen_point(0, (fz_point){ heading.x0, heading.y0 });
    SDL_FPoint b = screen_point(0, (fz_point){ heading.x1, heading.y1 });
    CHECK(count_pixels((SDL_FRect){ a.x, a.y, b.x - a.x, b.y - a.y }, is_dark) > 50);
}

// --- Opening -------------------------------------------------------------------

TEST(epub_is_laid_out_once_at_a_fixed_page_size) {
    launch(doc("book.epub"));
    Reader *r = reader();
    CHECK(!r->is_pdf);
    CHECK_INT(r->page_count, 4);
    CHECK_NEAR(r->page_bounds[0].x1 - r->page_bounds[0].x0, REFLOW_PAGE_W, 0.5);
    CHECK_NEAR(r->page_bounds[0].y1 - r->page_bounds[0].y0, REFLOW_PAGE_H, 0.5);
    // Zooming and resizing the window don't lay it out again.
    for (int i = 0; i < 3; i++) type("+");
    SDL_SetWindowSize(window(), 700, 600);
    step();
    CHECK_INT(zoom_percent(r->zoom), 150);
    CHECK_INT(r->page_count, 4);
    CHECK_NEAR(r->page_bounds[0].x1 - r->page_bounds[0].x0, REFLOW_PAGE_W, 0.5);
    find_text(0, "Chapter One");
}

TEST(no_files_and_no_session_start_with_the_open_dialog) {
    launch();
    CHECK_INT(tab_count, 1);
    CHECK(reader()->doc == nullptr);
    CHECK_STR(window_title(), "New tab");
    // The dialog has the keyboard: Esc closes it, and its blank tab, which quits.
    key(SDL_SCANCODE_ESCAPE, 0);
    CHECK(T.quit);
}

TEST(files_that_cant_be_opened_are_skipped) {
    launch(doc("broken.pdf"), doc("missing.pdf"), doc("sample.pdf"));
    CHECK_INT(tab_count, 1);
    CHECK_STR(tab_name(0), "sample.pdf");
}

// A file (in folders) whose path has a line break followed by what reads
// as a session line of its own, reopening labels.pdf. Security audit F8.
static const char *path_with_a_line_break(const char *line) {
    static char path[PATH_MAX * 2];
    snprintf(path, sizeof(path), "%s/x\n%s%s", T.out, line, doc("labels.pdf"));
    make_link(path, doc("sample.pdf"));
    return path;
}

TEST(file_names_with_line_breaks_are_refused) {
    if (T.phase == 0) {
        launch(path_with_a_line_break("tab 100 0 0 0 sidebar=0 "), doc("sample.pdf"));
        CHECK_INT(tab_count, 1);
        CHECK_STR(tab_name(0), "sample.pdf");
        quit();
        CHECK_LACKS(read_file(session_file()), "labels.pdf");
        CHECK_LACKS(read_file(history_file()), "labels.pdf");
        next_phase();
    }
    launch();
    CHECK_INT(tab_count, 1);
    CHECK_STR(tab_name(0), "sample.pdf");
}

TEST(opening_an_open_file_again_switches_to_it) {
    launch(doc("sample.pdf"), doc("labels.pdf"), doc("sample.pdf"));
    CHECK_INT(tab_count, 2);
    CHECK_INT(active_tab, 0);
    CHECK_STR(tab_name(0), "sample.pdf");
}

// --- Scrolling and moving around -----------------------------------------------

TEST(arrows_and_j_k_scroll_a_little) {
    launch(doc("sample.pdf"));
    float step_pt = (float)SCROLL_STEP_PX / reader()->scale;
    key(SDL_SCANCODE_DOWN, 0);
    CHECK_NEAR(reader()->scroll_y, step_pt, 0.01);
    key(SDL_SCANCODE_J, 0);
    CHECK_NEAR(reader()->scroll_y, 2 * step_pt, 0.01);
    key(SDL_SCANCODE_UP, 0);
    CHECK_NEAR(reader()->scroll_y, step_pt, 0.01);
    key(SDL_SCANCODE_K, 0);
    CHECK_NEAR(reader()->scroll_y, 0, 0.01);
    key(SDL_SCANCODE_K, 0); // not past the top
    CHECK_NEAR(reader()->scroll_y, 0, 0.01);
}

TEST(page_down_page_up_and_space_scroll_a_screen) {
    launch(doc("sample.pdf"));
    float screen = 0.9f * view_h_pt();
    key(SDL_SCANCODE_PAGEDOWN, 0);
    CHECK_NEAR(reader()->scroll_y, screen, 0.01);
    key(SDL_SCANCODE_SPACE, 0);
    CHECK_NEAR(reader()->scroll_y, 2 * screen, 0.01);
    shift(SDL_SCANCODE_SPACE);
    CHECK_NEAR(reader()->scroll_y, screen, 0.01);
    key(SDL_SCANCODE_PAGEUP, 0);
    CHECK_NEAR(reader()->scroll_y, 0, 0.01);
}

TEST(home_and_end_go_to_the_ends) {
    launch(doc("sample.pdf"));
    Reader *r = reader();
    key(SDL_SCANCODE_END, 0);
    CHECK_NEAR(r->scroll_y, r->doc_h - view_h_pt(), 0.01);
    CHECK_INT(current_page(), 11);
    CHECK_STR(window_title(), "sample.pdf");
    key(SDL_SCANCODE_HOME, 0);
    CHECK_NEAR(r->scroll_y, 0, 0.01);
}

TEST(left_right_h_l_go_by_page) {
    launch(doc("sample.pdf"));
    Reader *r = reader();
    key(SDL_SCANCODE_RIGHT, 0);
    CHECK_NEAR(r->scroll_y, r->page_top[1], 0.01);
    key(SDL_SCANCODE_L, 0);
    CHECK_NEAR(r->scroll_y, r->page_top[2], 0.01);
    key(SDL_SCANCODE_H, 0);
    CHECK_NEAR(r->scroll_y, r->page_top[1], 0.01);
    key(SDL_SCANCODE_DOWN, 0); // partway down page 2: Left goes to page 1's top
    key(SDL_SCANCODE_LEFT, 0);
    CHECK_NEAR(r->scroll_y, 0, 0.01);
    key(SDL_SCANCODE_LEFT, 0); // not before the first
    CHECK_NEAR(r->scroll_y, 0, 0.01);
    // Right on the last page: the end, and it stays there.
    key(SDL_SCANCODE_END, 0);
    key(SDL_SCANCODE_RIGHT, 0);
    CHECK_NEAR(r->scroll_y, r->doc_h - view_h_pt(), 0.01);
    CHECK_INT(current_page(), 11);
}

TEST(mouse_wheel_scrolls) {
    launch(doc("sample.pdf"));
    Reader *r = reader();
    PaneGeometry g = geometry();
    float notch = WHEEL_STEP_PX / r->scale;
    wheel(g.view.x + 300, g.view.y + 300, 0, -1);
    CHECK_NEAR(r->scroll_y, notch, 0.01);
    wheel(g.view.x + 300, g.view.y + 300, 0, -0.5f); // a high-resolution wheel's half notch
    CHECK_NEAR(r->scroll_y, 1.5f * notch, 0.01);
    wheel(g.view.x + 300, g.view.y + 300, 0, 1.5f);
    CHECK_NEAR(r->scroll_y, 0, 0.01);
}

// The desktop chooses the direction: with natural scrolling on, fingers
// moving up the touchpad move the content up, so the view goes down the page.
TEST(touchpad_scrolls_the_way_the_desktop_says) {
    launch(doc("sample.pdf"));
    Reader *r = reader();
    PaneGeometry g = geometry();
    float notch = TOUCHPAD_STEP_PX / r->scale;
    touchpad_natural_up(g.view.x + 300, g.view.y + 300, 0.53125f);
    CHECK_NEAR(r->scroll_y, 0.53125f * notch, 0.01);
    touchpad_natural_up(g.view.x + 300, g.view.y + 300, 1.0390625f);
    CHECK_NEAR(r->scroll_y, (0.53125f + 1.0390625f) * notch, 0.01);
}

// A touchpad scrolls slower than a wheel.
TEST(touchpad_scrolls_slower_than_a_wheel) {
    launch(doc("sample.pdf"));
    Reader *r = reader();
    PaneGeometry g = geometry();
    float x = g.view.x + 300, y = g.view.y + 300;
    touchpad_natural_up(x, y, 0.4140625f);
    float swiped = r->scroll_y;
    CHECK_NEAR(swiped, 0.4140625f * TOUCHPAD_STEP_PX / r->scale, 0.01);
    wheel(x, y, 0, -0.5f); // a high-resolution wheel's half notch
    CHECK_NEAR(r->scroll_y, swiped + 0.5f * WHEEL_STEP_PX / r->scale, 0.01);
    CHECK(TOUCHPAD_STEP_PX < WHEEL_STEP_PX);
}

TEST(shift_wheel_scrolls_sideways_when_zoomed_in) {
    launch(doc("sample.pdf"));
    Reader *r = reader();
    for (int i = 0; i < 5; i++) type("+");
    CHECK_INT(zoom_percent(r->zoom), 200);
    float before = r->center_x, y = r->scroll_y;
    PaneGeometry g = geometry();
    T.mods = SDL_KMOD_LSHIFT;
    wheel(g.view.x + 300, g.view.y + 300, 0, -1);
    T.mods = 0;
    CHECK_NEAR(r->center_x, before + WHEEL_STEP_PX / r->scale, 0.01);
    CHECK_NEAR(r->scroll_y, y, 0.01);
}

// --- Zoom ------------------------------------------------------------------------

TEST(plus_minus_and_ctrl_keys_zoom) {
    launch(doc("sample.pdf"));
    Reader *r = reader();
    show(3, 0);
    float middle = r->scroll_y + view_h_pt() / 2.0f;
    type("+");
    CHECK_INT(zoom_percent(r->zoom), 110);
    CHECK_NEAR(r->scale, PIXELS_PER_POINT * 1.1f, 0.001);
    CHECK_NEAR(r->scroll_y + view_h_pt() / 2.0f, middle, 0.5); // the middle stays put
    CHECK_STR(window_title(), "sample.pdf");
    type("-");
    CHECK_INT(zoom_percent(r->zoom), 100);
    type("-");
    CHECK_INT(zoom_percent(r->zoom), 90);
    ctrl(SDL_SCANCODE_EQUALS);
    CHECK_INT(zoom_percent(r->zoom), 100);
    ctrl(SDL_SCANCODE_EQUALS);
    CHECK_INT(zoom_percent(r->zoom), 110);
    ctrl(SDL_SCANCODE_MINUS);
    ctrl(SDL_SCANCODE_MINUS);
    CHECK_INT(zoom_percent(r->zoom), 90);
    ctrl(SDL_SCANCODE_0);
    CHECK_INT(zoom_percent(r->zoom), 100);
    CHECK_NEAR(r->scroll_y + view_h_pt() / 2.0f, middle, 0.5);
}

TEST(zoom_stops_at_the_ends_of_its_range) {
    launch(doc("sample.pdf"));
    press_until(zoom_percent(reader()->zoom) == 25, SDL_SCANCODE_MINUS, 0, 20);
    type("-");
    CHECK_INT(zoom_percent(reader()->zoom), 25);
    press_until(zoom_percent(reader()->zoom) == 400, SDL_SCANCODE_EQUALS, 0, 20);
    type("+");
    CHECK_INT(zoom_percent(reader()->zoom), 400);
}

TEST(toolbar_zoom_buttons_and_box) {
    launch(doc("sample.pdf"));
    Reader *r = reader();
    click_rect(toolbar().zoom_in);
    CHECK_INT(zoom_percent(r->zoom), 110);
    click_rect(toolbar().zoom_out);
    click_rect(toolbar().zoom_out);
    CHECK_INT(zoom_percent(r->zoom), 90);
    // Type a percentage: it replaces what the box showed.
    click_rect(toolbar().zoom_box);
    type("250");
    CHECK_INT(zoom_percent(r->zoom), 90); // not until Enter
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_INT(zoom_percent(r->zoom), 250);
    // Letters don't go in; out of range is clamped.
    click_rect(toolbar().zoom_box);
    type("x999");
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_INT(zoom_percent(r->zoom), (int)(ZOOM_MAX * 100));
    // Esc forgets what was typed.
    click_rect(toolbar().zoom_box);
    type("50");
    key(SDL_SCANCODE_ESCAPE, 0);
    CHECK_INT(zoom_percent(r->zoom), (int)(ZOOM_MAX * 100));
    // And keys work as usual again.
    key(SDL_SCANCODE_HOME, 0);
    type("-");
    CHECK(zoom_percent(r->zoom) < (int)(ZOOM_MAX * 100));
}

// --- Rendering pages -----------------------------------------------------------------

// Whether page i is rendered, for how it's shown now, in the focused pane.
static bool rendered(int page) {
    PageTexture *t = cache_find(reader(), page, true);
    return t && t->texture;
}

// Hold back renders, as if every page were very slow; steps don't wait for them.
static void hold_renders(void) {
    SDL_SetAtomicInt(&T.renders_held, 1);
    T.ignore_renders = true;
}

// Let them go, and wait until the pages in view are rendered.
static void release_renders(void) {
    SDL_SetAtomicInt(&T.renders_held, 0);
    T.ignore_renders = false;
    step();
}

// How many dark (text) pixels page i's "Page N" heading has on screen.
static int heading_ink(int page) {
    char heading[16];
    snprintf(heading, sizeof(heading), "Page %d", page + 1);
    // Its first match: search ignores case, and the filler lines below
    // say "page N" too.
    fz_quad quad = {};
    fz_stext_page *stext = reader_get_stext(reader(), page);
    CHECK(stext && fz_search_stext_page(reader()->ctx, stext, heading, nullptr, &quad, 1) == 1);
    fz_rect q = fz_rect_from_quad(quad);
    SDL_FPoint a = screen_point(page, (fz_point){ q.x0, q.y0 });
    SDL_FPoint b = screen_point(page, (fz_point){ q.x1, q.y1 });
    return count_pixels((SDL_FRect){ a.x, a.y, b.x - a.x, b.y - a.y }, is_dark);
}

TEST(pages_before_and_after_the_view_are_rendered_ahead) {
    launch(doc("sample.pdf"));
    Reader *r = reader();
    CHECK(r->render != nullptr); // on the render thread
    // Only page 1 is in view (a page is taller than the window).
    CHECK(rendered(0));
    CHECK(rendered(1));
    CHECK(!rendered(2));
    show(5, 0);
    CHECK_INT(current_page(), 5);
    CHECK(rendered(4));
    CHECK(rendered(5));
    CHECK(rendered(6));
    // Two pages in view: one more each way.
    show(8, 600);
    CHECK(rendered(7));
    CHECK(rendered(8));
    CHECK(rendered(9));
    CHECK(rendered(10));
    // Not past the ends.
    key(SDL_SCANCODE_END, 0);
    CHECK(rendered(10));
    CHECK(rendered(11));
}

TEST(a_page_not_rendered_yet_is_blank_and_scrolling_goes_on) {
    launch(doc("sample.pdf"));
    Reader *r = reader();
    hold_renders();
    // Far from the pages rendered so far: the reader moves there at once,
    // without waiting for the page, and shows it blank.
    show(8, 0);
    CHECK_INT(current_page(), 8);
    CHECK(!rendered(8));
    CHECK(r->pages_missing > 0);
    CHECK_INT(heading_ink(8), 0);
    SDL_FPoint margin = screen_point(8, (fz_point){ 20, 20 });
    CHECK_COLOR(margin.x, margin.y, 0xFFFFFF); // a blank page, not the window behind it
    // And keeps going while it's still rendering.
    key(SDL_SCANCODE_RIGHT, 0);
    CHECK_INT(current_page(), 9);
    CHECK_INT(heading_ink(9), 0);
    // Once it's rendered, it shows.
    release_renders();
    CHECK(rendered(9));
    CHECK(heading_ink(9) > 50);
    CHECK_INT(r->pages_missing, 0);
}

TEST(a_blank_page_is_dark_in_the_dark_theme) {
    setenv("READER_THEME", "dark", 1);
    launch(doc("sample.pdf"));
    hold_renders();
    show(8, 0);
    SDL_FPoint margin = screen_point(8, (fz_point){ 20, 20 });
    CHECK_COLOR(margin.x, margin.y, THEME_DARK.paper);
    release_renders();
    CHECK_COLOR(margin.x, margin.y, THEME_DARK.paper);
}

TEST(zooming_shows_the_old_page_stretched_until_the_new_one_is_rendered) {
    launch(doc("sample.pdf"));
    Reader *r = reader();
    show(3, 0);
    hold_renders();
    type("+");
    CHECK_INT(zoom_percent(r->zoom), 110);
    CHECK(!rendered(3));
    CHECK(heading_ink(3) > 50); // not blank
    release_renders();
    CHECK(rendered(3));
    CHECK(heading_ink(3) > 50);
    // The old one is gone once it's not needed.
    int textures = 0;
    for (int k = 0; k < PAGE_CACHE_MAX; k++) textures += r->cache[k].page == 3;
    CHECK_INT(textures, 1);
}

TEST(pages_no_longer_wanted_stop_rendering) {
    launch(doc("labels.pdf"), doc("sample.pdf"));
    CHECK_INT(tab_count, 2);
    Reader *r = reader();
    CHECK(r->page_count == 12); // sample.pdf
    hold_renders();
    show(8, 0);
    CHECK(r->pages_missing > 0);
    // Away from it again: page 9 isn't wanted any more, so the render
    // waiting on it stops (a held render goes on only once it's stopped).
    show(0, 0);
    CHECK_INT(r->pages_missing, 0);
    // A tab put away stops its renders too, and closing one with a render
    // under way doesn't wait for it.
    show(8, 0);
    ctrl(SDL_SCANCODE_W);
    CHECK_INT(tab_count, 1);
    release_renders();
}

TEST(many_small_pages_in_view_all_get_rendered) {
    launch(doc("sample.pdf"));
    Reader *r = reader();
    click_rect(toolbar().zoom_box);
    type("10");
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_INT(zoom_percent(r->zoom), 10);
    // From the middle of a page, at 10%: more pages wanted (in view and
    // one each way) than the cache usually keeps. They all get rendered
    // (the step would time out if they pushed each other out for good).
    show(3, 600);
    int first = current_page(), last = first;
    while (last + 1 < r->page_count && r->page_top[last + 1] < r->scroll_y + view_h_pt()) last++;
    CHECK(last - first + 3 > PAGE_CACHE_SLOTS);
    for (int i = first - 1; i <= last + 1; i++) CHECK(rendered(i));
    CHECK_INT(r->pages_missing, 0);
}

// --- Scrollbars ------------------------------------------------------------------

TEST(scrollbar_track_click_jumps_and_thumb_drags) {
    launch(doc("sample.pdf"));
    Reader *r = reader();
    PaneGeometry g = geometry();
    float sb_x = (float)g.sb_x + (float)g.sb_w / 2.0f;
    // The track near the bottom: there (thumb centered on the click).
    click(sb_x, (float)(g.view.y + g.view.h) - 3.0f);
    CHECK(r->scroll_y > r->doc_h * 0.9f);
    float far = r->scroll_y;
    // A jump that far is remembered: Back returns.
    alt(SDL_SCANCODE_LEFT);
    CHECK_NEAR(r->scroll_y, 0, 0.01);
    alt(SDL_SCANCODE_RIGHT);
    CHECK_NEAR(r->scroll_y, far, 0.01);

    // Drag the thumb down by 100 pixels from the top.
    key(SDL_SCANCODE_HOME, 0);
    ScrollbarGeometry sg = scrollbar_geometry(r, (float)g.view.y, (float)g.view.h, 1.0f);
    SDL_FPoint grab = { sb_x, sg.thumb_pos + 5.0f };
    drag(grab, (SDL_FPoint){ grab.x, grab.y + 100.0f });
    float expected = 100.0f / (sg.track_len - sg.thumb_len) * sg.max_scroll;
    CHECK_NEAR(r->scroll_y, expected, 1.0);
    // The thumb is drawn where it now is (lit up: the mouse is on it).
    ScrollbarGeometry now = scrollbar_geometry(r, (float)g.view.y, (float)g.view.h, 1.0f);
    CHECK_COLOR(sb_x, now.thumb_pos + now.thumb_len / 2.0f, THEME_LIGHT.scroll_hover);
    CHECK_COLOR(sb_x, (float)(g.view.y + g.view.h) - 3.0f, THEME_LIGHT.scroll_track);
}

TEST(horizontal_scrollbar_when_pages_are_wider_than_the_pane) {
    launch(doc("sample.pdf"));
    Reader *r = reader();
    CHECK_INT(geometry().hb_h, 0); // the page fits at 100%
    click_rect(toolbar().zoom_box);
    type("200");
    key(SDL_SCANCODE_RETURN, 0);
    PaneGeometry g = geometry();
    CHECK(g.hb_h > 0);
    CHECK_COLOR(g.view.x + 3, g.hb_y + g.hb_h / 2, THEME_LIGHT.scroll_track);
    // Left/Right and H/L now scroll sideways instead of by page.
    float x0 = r->center_x, y0 = r->scroll_y, step_pt = (float)SCROLL_STEP_PX / r->scale;
    key(SDL_SCANCODE_L, 0);
    CHECK_NEAR(r->center_x, x0 + step_pt, 0.01);
    key(SDL_SCANCODE_RIGHT, 0);
    CHECK_NEAR(r->center_x, x0 + 2 * step_pt, 0.01);
    key(SDL_SCANCODE_H, 0);
    key(SDL_SCANCODE_LEFT, 0);
    CHECK_NEAR(r->center_x, x0, 0.01);
    CHECK_NEAR(r->scroll_y, y0, 0.01);
    // Many steps stop at the edge.
    for (int i = 0; i < 40; i++) key_events(SDL_SCANCODE_L, 0);
    step();
    CHECK_NEAR(r->center_x, r->doc_w - (float)g.view.w / r->scale / 2.0f, 0.01);
    // Drag the thumb back to the left end.
    ScrollbarGeometry hg = hscrollbar_geometry(r, (float)g.view.x, (float)g.view.w, 1.0f);
    SDL_FPoint grab = { hg.thumb_pos + 5.0f, (float)g.hb_y + (float)g.hb_h / 2.0f };
    drag(grab, (SDL_FPoint){ (float)g.view.x - 50.0f, grab.y });
    CHECK_NEAR(r->center_x, (float)g.view.w / r->scale / 2.0f, 0.01);
    // Back at 100% the bar goes, and L turns pages again.
    ctrl(SDL_SCANCODE_0);
    CHECK_INT(geometry().hb_h, 0);
    key(SDL_SCANCODE_L, 0);
    CHECK_NEAR(r->scroll_y, r->page_top[current_page()], 0.01);
    CHECK(current_page() >= 1);
}

TEST(a_wide_page_makes_the_whole_document_scroll_sideways) {
    launch(doc("wide.pdf"));
    Reader *r = reader();
    CHECK_NEAR(r->doc_w, 2000, 0.5);
    CHECK(geometry().hb_h > 0);
    // Narrow pages sit in the middle of the strip.
    CHECK_NEAR(page_left(r, 0), (2000 - 612) / 2.0f, 0.5);
    CHECK_NEAR(r->center_x, 1000, 0.5);
}

// --- Page boxes --------------------------------------------------------------------

TEST(page_box_goes_to_a_page) {
    launch(doc("sample.pdf"));
    Reader *r = reader();
    click_rect(toolbar().page_box);
    type("7");
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_INT(current_page(), 6);
    CHECK_NEAR(r->scroll_y, r->page_top[6], 0.01);
    // Past the end: the last page.
    click_rect(toolbar().page_box);
    type("99");
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_INT(current_page(), 11);
    // Typing in the box doesn't scroll (j, space) or zoom (+).
    click_rect(toolbar().page_box);
    float before = r->scroll_y;
    type("j +");
    key(SDL_SCANCODE_ESCAPE, 0);
    CHECK_NEAR(r->scroll_y, before, 0.01);
    CHECK_INT(zoom_percent(r->zoom), 100);
    // Each jump is remembered.
    alt(SDL_SCANCODE_LEFT);
    CHECK_INT(current_page(), 6);
    alt(SDL_SCANCODE_LEFT);
    CHECK_NEAR(r->scroll_y, 0, 0.01);
}

TEST(book_page_box_uses_the_pdfs_page_labels) {
    launch(doc("labels.pdf"));
    Reader *r = reader();
    char label[64];
    reader_book_page(r, current_page(), label, sizeof(label));
    CHECK_STR(label, "i");
    click_rect(toolbar().book_box);
    type("3");
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_INT(current_page(), 5); // i ii iii 1 2 [3]
    click_rect(toolbar().book_box);
    type("ii");
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_INT(current_page(), 1);
    // No such label: nothing happens.
    click_rect(toolbar().book_box);
    type("xx");
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_INT(current_page(), 1);
}

TEST(book_page_box_learns_the_books_numbering) {
    launch(doc("sample.pdf"));
    Reader *r = reader();
    if (T.phase == 0) {
        show(4, 0);
        CHECK(!r->has_book_offset);
        // "This page is book page 1."
        click_rect(toolbar().book_box);
        type("1");
        key(SDL_SCANCODE_RETURN, 0);
        CHECK(r->has_book_offset);
        CHECK_INT(r->book_offset, -4);
        char label[64];
        reader_book_page(r, 6, label, sizeof(label));
        CHECK_STR(label, "3");
        // Now the box takes book pages.
        click_rect(toolbar().book_box);
        type("3");
        key(SDL_SCANCODE_RETURN, 0);
        CHECK_INT(current_page(), 6);
        // Empty and Enter forgets the numbering; then it's set again.
        click_rect(toolbar().book_box);
        key(SDL_SCANCODE_BACKSPACE, 0);
        key(SDL_SCANCODE_RETURN, 0);
        CHECK(!r->has_book_offset);
        show(4, 0);
        click_rect(toolbar().book_box);
        type("1");
        key(SDL_SCANCODE_RETURN, 0);
        // It's kept in the file history, for next time.
        ctrl(SDL_SCANCODE_W);
        CHECK(T.quit);
        CHECK_CONTAINS(read_file(history_file()), "book=-4 ");
        next_phase();
    }
    CHECK(r->has_book_offset);
    CHECK_INT(r->book_offset, -4);
}

// --- Search ------------------------------------------------------------------------

static bool is_current_match(uint32_t c) { // orange over white paper
    int r = (int)(c >> 16), g = (int)((c >> 8) & 0xFF), b = (int)(c & 0xFF);
    return r > 230 && g > 170 && g < 220 && b > 100 && b < 150;
}

static bool is_other_match(uint32_t c) { // yellow over white paper
    int r = (int)(c >> 16), g = (int)((c >> 8) & 0xFF), b = (int)(c & 0xFF);
    return r > 230 && g > 225 && b > 130 && b < 180;
}

// The current match's rectangle on screen.
static SDL_FRect current_match_rect(void) {
    const Search *s = &reader()->search;
    if (s->current < 0 || s->current >= s->hit_count) return (SDL_FRect){};
    const SearchHit *h = &s->hits[s->current];
    fz_rect q = fz_rect_from_quad(s->quads[h->first_quad]);
    SDL_FPoint a = screen_point(h->page, (fz_point){ q.x0, q.y0 });
    SDL_FPoint b = screen_point(h->page, (fz_point){ q.x1, q.y1 });
    return (SDL_FRect){ a.x, a.y, b.x - a.x, b.y - a.y };
}

TEST(search_finds_matches_and_steps_through_them) {
    launch(doc("sample.pdf"));
    Reader *r = reader();
    Search *s = &r->search;
    ctrl(SDL_SCANCODE_F);
    type("zebra");
    CHECK_STR(s->query, "zebra");
    CHECK_INT(s->hit_count, 3);
    CHECK_INT(s->current, 0);
    CHECK_INT(s->hits[0].page, ZEBRA_PAGES[0]);
    // The view moved so the match is a third of the way down.
    CHECK_NEAR(r->scroll_y, s->hits[0].y - view_h_pt() / 3.0f, 0.5);
    CHECK(count_pixels(current_match_rect(), is_current_match) > 20);

    // In the box: Enter / Shift+Enter, wrapping around at the ends.
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_INT(s->current, 1);
    CHECK_INT(s->hits[1].page, ZEBRA_PAGES[1]);
    shift(SDL_SCANCODE_RETURN);
    CHECK_INT(s->current, 0);
    shift(SDL_SCANCODE_RETURN);
    CHECK_INT(s->current, 2);
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_INT(s->current, 0);
    // The buttons right of the box.
    click_rect(toolbar().search_next);
    CHECK_INT(s->current, 1);
    click_rect(toolbar().search_prev);
    CHECK_INT(s->current, 0);
    // Out of the box: N / Shift+N, Ctrl+G / Ctrl+Shift+G, F3 / Shift+F3.
    key(SDL_SCANCODE_ESCAPE, 0);
    key(SDL_SCANCODE_N, 0);
    CHECK_INT(s->current, 1);
    shift(SDL_SCANCODE_N);
    CHECK_INT(s->current, 0);
    ctrl(SDL_SCANCODE_G);
    CHECK_INT(s->current, 1);
    key(SDL_SCANCODE_G, SDL_KMOD_LCTRL | SDL_KMOD_LSHIFT);
    CHECK_INT(s->current, 0);
    key(SDL_SCANCODE_F3, 0);
    CHECK_INT(s->current, 1);
    shift(SDL_SCANCODE_F3);
    CHECK_INT(s->current, 0);
    // Back returns to where the search started, not to each match.
    alt(SDL_SCANCODE_LEFT);
    CHECK_NEAR(r->scroll_y, 0, 0.01);
}

TEST(escape_hides_the_search_highlights) {
    launch(doc("sample.pdf"));
    Reader *r = reader();
    ctrl(SDL_SCANCODE_F);
    type("zebra");
    show(ZEBRA_PAGES[0], 300); // the current match is there
    SDL_FRect m = current_match_rect();
    CHECK(count_pixels(m, is_current_match) > 20);
    key(SDL_SCANCODE_ESCAPE, 0);
    CHECK(!r->search.visible);
    CHECK_INT(count_pixels(m, is_current_match), 0);
    CHECK_INT(count_pixels(m, is_other_match), 0);
    CHECK_STR(r->search.query, "zebra"); // still there for N
    // The other matches are yellow.
    key(SDL_SCANCODE_N, 0);
    show(ZEBRA_PAGES[0], 300);
    CHECK(r->search.visible);
    CHECK(count_pixels(m, is_other_match) > 20);
}

TEST(slash_starts_a_search_and_keys_type_into_the_box) {
    launch(doc("sample.pdf"));
    Reader *r = reader();
    Search *s = &r->search;
    type("/"); // its own text event doesn't go in the box
    CHECK_STR(s->query, "");
    type("zebra");
    CHECK_STR(s->query, "zebra");
    float y = r->scroll_y;
    type("j k");
    CHECK_STR(s->query, "zebraj k");
    CHECK_NEAR(r->scroll_y, y, 0.01); // the keys didn't scroll
    key(SDL_SCANCODE_BACKSPACE, 0);
    CHECK_STR(s->query, "zebraj ");
    ctrl(SDL_SCANCODE_BACKSPACE); // a word at a time
    CHECK_STR(s->query, "");
    type("big zebra");
    ctrl(SDL_SCANCODE_BACKSPACE);
    CHECK_STR(s->query, "big ");
    // Ctrl+A selects it: typing replaces it.
    ctrl(SDL_SCANCODE_A);
    type("z");
    CHECK_STR(s->query, "z");
    set_clipboard("ebra");
    ctrl(SDL_SCANCODE_V);
    CHECK_STR(s->query, "zebra");
    CHECK_INT(s->hit_count, 3);
    // Opening the box again selects what's there.
    key(SDL_SCANCODE_ESCAPE, 0);
    type("/");
    type("unicorn");
    CHECK_STR(s->query, "unicorn");
    // Where / is Shift+7 (German keyboards): it's the text that counts.
    key(SDL_SCANCODE_ESCAPE, 0);
    type_on_key(SDL_SCANCODE_7, SDL_KMOD_LSHIFT, "/");
    type("x");
    CHECK_STR(s->query, "x");
}

// Where the reader told the input method the text box is (for its
// candidate window), in window coordinates; w == 0 when there's none.
static SDL_Rect ime_area_now(int *caret) {
    SDL_Rect r = {};
    int c = 0;
    SDL_GetTextInputArea(window(), &r, &c);
    if (caret) *caret = c;
    return r;
}

static PaletteLayout palette_at(void);

static bool rect_inside(SDL_Rect r, SDL_FRect outer) {
    return r.w > 0 && r.x >= outer.x - 1 && r.y >= outer.y - 1 && r.x + r.w <= outer.x + outer.w + 1 &&
           r.y + r.h <= outer.y + outer.h + 1;
}

TEST(the_input_method_is_told_where_the_text_box_is) {
    launch(doc("sample.pdf"));
    CHECK_INT(ime_area_now(nullptr).w, 0); // no box has focus
    // The search box, with the caret moving along as text goes in.
    type("/");
    SDL_FRect box = toolbar().search_box;
    int caret0, caret1;
    SDL_Rect a = ime_area_now(&caret0);
    CHECK_INT(a.x, (int)box.x);
    CHECK_INT(a.y, (int)box.y);
    CHECK_INT(a.w, (int)box.w);
    CHECK_INT(a.h, (int)box.h);
    CHECK(caret0 > 0 && caret0 < 20);
    type("zebra");
    ime_area_now(&caret1);
    CHECK(caret1 > caret0 + 20);
    key(SDL_SCANCODE_ESCAPE, 0);
    CHECK_INT(ime_area_now(nullptr).w, 0);
    // The page box.
    click_rect(toolbar().page_box);
    CHECK(rect_inside(ime_area_now(nullptr), toolbar().page_box));
    key(SDL_SCANCODE_ESCAPE, 0);
    CHECK_INT(ime_area_now(nullptr).w, 0);
    // The palette's query box, over the toolbar.
    ctrl(SDL_SCANCODE_K);
    PaletteLayout pl = palette_at();
    a = ime_area_now(&caret0);
    CHECK(rect_inside(a, pl.panel));
    CHECK(a.y < pl.panel.y + pl.list_y); // the query, not the list under it
    type("zoom");
    ime_area_now(&caret1);
    CHECK(caret1 > caret0 + 20);
    key(SDL_SCANCODE_ESCAPE, 0);
    CHECK_INT(ime_area_now(nullptr).w, 0);
    // The open dialog's input box, in the dialog's top part.
    ctrl(SDL_SCANCODE_O);
    a = ime_area_now(nullptr);
    int w, h;
    output_size(&w, &h);
    CHECK(a.w > 100 && a.x > 0 && a.x + a.w < w);
    CHECK(a.y > 0 && a.y < h / 3);
    key(SDL_SCANCODE_ESCAPE, 0);
    CHECK_INT(ime_area_now(nullptr).w, 0);
}

// An input method composing `text` (not typed yet), its cursor `cursor`
// characters in, as SDL_EVENT_TEXT_EDITING says.
static void compose(const char *text, int cursor) {
    SDL_Event e = { .type = SDL_EVENT_TEXT_EDITING };
    e.edit.text = SDL_strdup(text); // leaked, like type()'s
    e.edit.start = cursor;
    e.edit.length = 0;
    push(e);
    step();
}

// The input method committing `text`: it's typed, and nothing is being
// composed any more (in the order SDL sends them on Wayland).
static void commit(const char *text) {
    push((SDL_Event){ .text = { .type = SDL_EVENT_TEXT_INPUT, .text = SDL_strdup(text) } });
    push((SDL_Event){ .edit = { .type = SDL_EVENT_TEXT_EDITING, .text = SDL_strdup(""), .start = -1, .length = -1 } });
    step();
}

TEST(composing_text_shows_in_the_search_box_until_it_is_committed) {
    launch(doc("sample.pdf"));
    Reader *r = reader();
    type("/");
    SDL_FRect box = toolbar().search_box;
    Patch empty = patch_take(box);
    // Kana being composed: drawn in the box, but not searched for yet.
    compose("\u306B\u307B\u3093", 3); // にほん
    CHECK_STR(r->search.query, "");
    CHECK(patch_changed(empty) > 50);
    int caret_end, caret_mid;
    ime_area_now(&caret_end);
    compose("\u306B\u307B\u3093", 1); // the IME's cursor after に
    ime_area_now(&caret_mid);
    CHECK(caret_mid < caret_end - 10);
    // Keys while composing are the IME's: not Backspace or Esc for the box.
    compose("\u65E5\u672C", 2); // 日本
    Patch composing = patch_take(box);
    key(SDL_SCANCODE_BACKSPACE, 0);
    key(SDL_SCANCODE_ESCAPE, 0);
    CHECK(ime_area_now(nullptr).w > 0); // the box still has focus
    CHECK_STR(r->search.query, "");
    CHECK_INT(patch_changed(composing), 0);
    // Committed: typed into the box and searched for; the same text, but
    // no longer underlined.
    commit("\u65E5\u672C");
    CHECK_STR(r->search.query, "\u65E5\u672C");
    int changed = patch_changed(composing);
    CHECK(changed > 0 && changed < 60);
    // Keys work again.
    key(SDL_SCANCODE_BACKSPACE, 0);
    CHECK_STR(r->search.query, "\u65E5");
    // When typing would replace the box's text, composing shows only
    // the new text, and cancelling brings the old back (still selected).
    key(SDL_SCANCODE_ESCAPE, 0);
    type("/"); // selects what's there
    Patch selected = patch_take(box);
    compose("\u3042", 1); // あ
    CHECK(patch_changed(selected) > 50);
    compose("", -1);
    CHECK_INT(patch_changed(selected), 0);
    CHECK_STR(r->search.query, "\u65E5");
    compose("\u3042", 1);
    commit("\u3042");
    CHECK_STR(r->search.query, "\u3042");
}

TEST(composing_text_goes_in_at_the_caret_of_the_palette_and_open_dialog) {
    launch(doc("sample.pdf"));
    ctrl(SDL_SCANCODE_K);
    type("zm");
    key(SDL_SCANCODE_LEFT, 0);
    int caret0, caret1;
    ime_area_now(&caret0);
    compose("oo", 2);
    ime_area_now(&caret1);
    CHECK(caret1 > caret0 + 8); // after the composed text, before the m
    CHECK_STR(palette.query, "zm");
    commit("oo");
    CHECK_STR(palette.query, "zoom");
    key(SDL_SCANCODE_ESCAPE, 0);
    // The open dialog: Enter while composing is the IME's; once the
    // text is committed, it filters as if typed.
    ctrl(SDL_SCANCODE_O);
    ime_area_now(&caret0);
    compose("SUB", 3);
    ime_area_now(&caret1);
    CHECK(caret1 > caret0 + 10);
    shift(SDL_SCANCODE_RETURN);
    CHECK(ime_area_now(nullptr).w > 0); // still open
    commit("SUB");
    shift(SDL_SCANCODE_RETURN); // into sub/
    shift(SDL_SCANCODE_RETURN); // its only document
    CHECK_STR(tab_name(0), "nested.pdf");
}

TEST(moving_the_focus_drops_the_composing_text) {
    launch(doc("sample.pdf"));
    type("/");
    compose("\u306B", 1); // に
    click_rect(toolbar().page_box);
    step(); // the reader clears it with an event of its own
    CHECK(!ui_ime_composing());
    // The page box shows nothing of it, and keys reach it.
    type("3");
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_INT(current_page(), 2);
    CHECK_STR(reader()->search.query, "");
}

TEST(search_without_matches_stays_put) {
    launch(doc("sample.pdf"));
    Reader *r = reader();
    show(2, 0);
    float y = r->scroll_y;
    ctrl(SDL_SCANCODE_F);
    type("unicorn");
    CHECK_INT(r->search.hit_count, 0);
    CHECK_INT(r->search.scanned, r->page_count);
    CHECK_NEAR(r->scroll_y, y, 0.01);
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_NEAR(r->scroll_y, y, 0.01);
}

TEST(search_scrolls_sideways_to_a_match) {
    launch(doc("wide.pdf"));
    Reader *r = reader();
    ctrl(SDL_SCANCODE_F);
    type("faraway");
    CHECK_INT(r->search.hit_count, 1);
    SDL_FRect m = current_match_rect();
    PaneGeometry g = geometry();
    CHECK(m.x >= (float)g.view.x && m.x + m.w <= (float)(g.view.x + g.view.w));
    CHECK(count_pixels(m, is_current_match) > 20);
}

TEST(search_starts_from_where_you_are) {
    launch(doc("sample.pdf"));
    Reader *r = reader();
    show(3, 0); // past the first zebra
    ctrl(SDL_SCANCODE_F);
    type("zebra");
    CHECK_INT(r->search.current, 1);
}

// --- Selecting and copying -------------------------------------------------------

static const char PARAGRAPH_ONE[] =
    "The kakapo is a large flightless nocturnal parrot of New Zealand. It was once common across both main "
    "islands, and its decline began with hunting and the land clearing of early settlement, then quickened "
    "with the arrival of stoats, cats and rats. A brief and very, very short lived commercial trade in skins "
    "and live birds made matters worse still, until only a few dozen birds remained on offshore islands.";

TEST(ctrl_c_copies_lines_joined_into_paragraphs) {
    launch(doc("sample.pdf"));
    show(2, 0);
    drag(text_start(2, "The kakapo"), text_end(2, "offshore islands."));
    CHECK(reader()->has_selection);
    set_clipboard("");
    ctrl(SDL_SCANCODE_C);
    CHECK_STR(clipboard(), PARAGRAPH_ONE);
    // Ctrl+Shift+C: line for line, as on the page.
    key(SDL_SCANCODE_C, SDL_KMOD_LCTRL | SDL_KMOD_LSHIFT);
    CHECK_CONTAINS(clipboard(), "short lived com-\nmercial trade");
    CHECK_CONTAINS(clipboard(), "common across\nboth");

    // Paragraphs are kept apart, and so are the lines of a list.
    drag(text_start(2, "The kakapo"), text_end(2, "3. plums"));
    ctrl(SDL_SCANCODE_C);
    const char *text = clipboard();
    CHECK_CONTAINS(text, "offshore islands.\n\nEvery surviving bird");
    CHECK_CONTAINS(text, "closely. The recovery");
    CHECK_CONTAINS(text, "trees fruit.\n\n1. apples\n2. pears\n3. plums");
}

// When MuPDF fails partway through (here: running out of memory at each
// allocation in turn), getting the selected text says so, instead of
// looking like nothing is selected, and leaves the page's text as it was.
TEST(getting_the_selected_text_reports_mupdf_errors) {
    launch(doc("sample.pdf"));
    Reader *r = reader();
    char *text;
    char err[256] = "";
    CHECK(reader_selection_text(r, false, &text, err, sizeof(err)));
    CHECK(text == nullptr); // nothing selected: not an error

    show(2, 0);
    drag(text_start(2, "The kakapo"), text_end(2, "offshore islands."));
    for (int raw = 0; raw <= 1; raw++) {
        int failures = 0;
        for (int n = 1; n < 10000; n++) {
            err[0] = 0;
            fz_allocs_left = n;
            bool ok = reader_selection_text(r, raw, &text, err, sizeof(err));
            fz_allocs_left = 0;
            if (ok) break;
            failures++;
            CHECK(text == nullptr);
            CHECK(err[0] != 0);
        }
        CHECK(failures > 1); // it allocates more than its buffer
        CHECK(text != nullptr);
        if (!raw) CHECK_STR(text, PARAGRAPH_ONE); // the characters were put back
        else CHECK_CONTAINS(text, "short lived com-\nmercial trade");
        free(text);
    }
}

static bool is_selected(uint32_t c) { // the translucent blue over white paper
    int r = (int)(c >> 16), g = (int)((c >> 8) & 0xFF), b = (int)(c & 0xFF);
    return b > 230 && r < 230 && r > 150 && g > 170 && g < 240;
}

TEST(double_click_selects_a_word_and_triple_click_a_line) {
    launch(doc("sample.pdf"));
    Reader *r = reader();
    show(ZEBRA_PAGES[0], 300);
    SDL_FPoint p = text_point(ZEBRA_PAGES[0], "zebra");
    double_click(p);
    CHECK(r->has_selection);
    ctrl(SDL_SCANCODE_C);
    CHECK_STR(clipboard(), "zebra");
    fz_rect word = fz_rect_from_quad(find_text(ZEBRA_PAGES[0], "zebra"));
    SDL_FPoint a = screen_point(ZEBRA_PAGES[0], (fz_point){ word.x0, word.y0 });
    SDL_FPoint b = screen_point(ZEBRA_PAGES[0], (fz_point){ word.x1, word.y1 });
    CHECK(count_pixels((SDL_FRect){ a.x, a.y, b.x - a.x, b.y - a.y }, is_selected) > 20);
    triple_click(p);
    ctrl(SDL_SCANCODE_C);
    CHECK_STR(clipboard(), "a zebra was seen here");
    // A click elsewhere clears it.
    SDL_FPoint margin = screen_point(ZEBRA_PAGES[0], (fz_point){ 30, 400 });
    click_at(margin);
    CHECK(!r->has_selection);
    CHECK_INT(count_pixels((SDL_FRect){ a.x, a.y, b.x - a.x, b.y - a.y }, is_selected), 0);
}

TEST(selection_goes_across_pages) {
    launch(doc("sample.pdf"));
    show(3, 600);
    drag(text_start(3, "end of page four"), text_end(4, "start of page five"));
    ctrl(SDL_SCANCODE_C);
    CHECK_STR(clipboard(), "end of page four\nstart of page five");
}

TEST(dragging_off_the_text_pans) {
    launch(doc("sample.pdf"));
    Reader *r = reader();
    for (int i = 0; i < 5; i++) type("+"); // 200%: wider than the pane, so it pans sideways too
    r->center_x = 0; // to the left edge (clamped)
    show(2, 0);
    drag(text_start(2, "The kakapo"), text_start(2, "It was once"));
    CHECK(r->has_selection);

    // From a margin: the page follows the mouse, and the selection stays.
    float x0 = r->center_x, y0 = r->scroll_y;
    SDL_FPoint a = screen_point(2, (fz_point){ 30, 150 }); // left of the text
    button_event(true, SDL_BUTTON_LEFT, a.x, a.y, 1);
    step();
    mouse_move(a.x - 50, a.y - 40);
    CHECK_INT(T.cursor, SDL_SYSTEM_CURSOR_MOVE);
    mouse_move(a.x - 100, a.y - 80);
    button_event(false, SDL_BUTTON_LEFT, a.x - 100, a.y - 80, 1);
    step();
    CHECK_NEAR(r->center_x, x0 + 100 / r->scale, 0.01);
    CHECK_NEAR(r->scroll_y, y0 + 80 / r->scale, 0.01);
    CHECK(r->has_selection);
    CHECK(!r->selecting);

    // Beside the pages too, and a double click there doesn't select.
    ctrl(SDL_SCANCODE_0);
    PaneGeometry g = geometry();
    y0 = r->scroll_y;
    drag((SDL_FPoint){ g.view.x + 5, g.view.y + 300 }, (SDL_FPoint){ g.view.x + 5, g.view.y + 200 });
    CHECK_NEAR(r->scroll_y, y0 + 100 / r->scale, 0.01);
    CHECK(r->has_selection);
    // A click off the text, without a drag, still clears the selection.
    click_at(screen_point(2, (fz_point){ 30, 400 }));
    CHECK(!r->has_selection);
    double_click((SDL_FPoint){ g.view.x + 5, g.view.y + 300 });
    CHECK(!r->has_selection);
}

// A pan belongs to the pane it started in: switching tabs with the button
// held ends it, so the mouse doesn't move (or hit-test) another tab's
// page, or the blank page of a new one.
TEST(switching_tabs_mid_pan_ends_the_pan) {
    launch(doc("sample.pdf"), doc("labels.pdf"));
    alt(SDL_SCANCODE_1);
    SDL_FPoint a = screen_point(0, (fz_point){ 30, 150 }); // left of the text
    button_event(true, SDL_BUTTON_LEFT, a.x, a.y, 1);
    step();
    alt(SDL_SCANCODE_2);
    Reader *other = reader();
    REQUIRE(other == tabs[1].focus->reader);
    float y0 = other->scroll_y;
    mouse_move(a.x, a.y - 80);
    button_event(false, SDL_BUTTON_LEFT, a.x, a.y - 80, 1);
    step();
    CHECK_NEAR(other->scroll_y, y0, 0.01);

    // Into a new tab opened from the open dialog.
    alt(SDL_SCANCODE_1);
    button_event(true, SDL_BUTTON_LEFT, a.x, a.y, 1);
    step();
    ctrl(SDL_SCANCODE_T);
    type("wide");
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_INT(tab_count, 3);
    other = reader();
    REQUIRE(other == tabs[2].focus->reader);
    y0 = other->scroll_y;
    mouse_move(a.x, a.y - 80);
    button_event(false, SDL_BUTTON_LEFT, a.x, a.y - 80, 1);
    step();
    CHECK_NEAR(other->scroll_y, y0, 0.01);
}

TEST(double_click_selects_japanese_words_by_kind_of_character) {
    launch(doc("book.epub"));
    show(2, 0);
    double_click(text_point(2, "カタカナ"));
    ctrl(SDL_SCANCODE_C);
    CHECK_STR(clipboard(), "カタカナ");
    double_click(text_point(2, "本"));
    ctrl(SDL_SCANCODE_C);
    CHECK_STR(clipboard(), "日本語");
    double_click(text_point(2, "ひらがな"));
    ctrl(SDL_SCANCODE_C);
    CHECK_STR(clipboard(), "とひらがなを"); // hiragana runs include the particles
}

// --- Links, back and forward ---------------------------------------------------------

// Where the link to page seven goes: a little above its target.
static float link_target_y(void) {
    return reader()->page_top[6] + 100.0f - LINK_TARGET_GAP_PT;
}

TEST(clicking_a_link_jumps_and_back_forward_return) {
    launch(doc("sample.pdf"));
    Reader *r = reader();
    SDL_FPoint link = text_point(0, "go to page seven");
    mouse_move(link.x, link.y);
    CHECK_INT(T.cursor, SDL_SYSTEM_CURSOR_POINTER);
    click_at(link);
    CHECK_NEAR(r->scroll_y, link_target_y(), 0.01);
    CHECK_INT(current_page(), 6);
    // Alt+Left / Alt+Right.
    alt(SDL_SCANCODE_LEFT);
    CHECK_NEAR(r->scroll_y, 0, 0.01);
    alt(SDL_SCANCODE_RIGHT);
    CHECK_NEAR(r->scroll_y, link_target_y(), 0.01);
    // The toolbar's arrows.
    click_rect(toolbar().back);
    CHECK_NEAR(r->scroll_y, 0, 0.01);
    click_rect(toolbar().forward);
    CHECK_NEAR(r->scroll_y, link_target_y(), 0.01);
    // The mouse's back and forward buttons.
    PaneGeometry g = geometry();
    click_n(SDL_BUTTON_X1, g.view.x + 100, g.view.y + 100, 1);
    CHECK_NEAR(r->scroll_y, 0, 0.01);
    click_n(SDL_BUTTON_X2, g.view.x + 100, g.view.y + 100, 1);
    CHECK_NEAR(r->scroll_y, link_target_y(), 0.01);
    // Nothing further forward.
    alt(SDL_SCANCODE_RIGHT);
    CHECK_NEAR(r->scroll_y, link_target_y(), 0.01);
    // A new jump after going back drops what was forward.
    alt(SDL_SCANCODE_LEFT);
    key(SDL_SCANCODE_END, 0);
    CHECK(reader_history_peek(r, +1) == nullptr);
}

TEST(the_cursor_says_what_a_click_does) {
    launch(doc("sample.pdf"));
    SDL_FPoint p = text_point(0, "go to page seven");
    mouse_move(p.x, p.y);
    CHECK_INT(T.cursor, SDL_SYSTEM_CURSOR_POINTER);
    p = text_point(0, "Kakapo test document");
    mouse_move(p.x, p.y);
    CHECK_INT(T.cursor, SDL_SYSTEM_CURSOR_TEXT);
    p = screen_point(0, (fz_point){ 30, 400 });
    mouse_move(p.x, p.y);
    CHECK_INT(T.cursor, SDL_SYSTEM_CURSOR_DEFAULT);
    SDL_FRect box = toolbar().search_box;
    mouse_move(box.x + 10, box.y + 5);
    CHECK_INT(T.cursor, SDL_SYSTEM_CURSOR_TEXT);
}

TEST(web_and_mail_links_open_outside_and_others_dont) {
    launch(doc("sample.pdf"));
    const char *log = out_file("xdg-open.log");
    click_at(text_point(0, "example dot com"));
    CHECK(wait_for_file_text(log, "https://example.com/kakapo\n", 3000));
    click_at(text_point(0, "write to us"));
    CHECK(wait_for_file_text(log, "mailto:kakapo@example.com\n", 3000));
    click_at(text_point(0, "a local file"));
    SDL_Delay(500);
    CHECK_LACKS(read_file(log), "file:");
    CHECK_NEAR(reader()->scroll_y, 0, 0.01); // none of them moved the view
}

TEST(ctrl_click_opens_a_link_in_a_new_split) {
    launch(doc("sample.pdf"));
    SDL_FPoint link = text_point(0, "go to page seven");
    T.mods = SDL_KMOD_LCTRL;
    mouse_move(link.x, link.y);
    click_at(link);
    T.mods = 0;
    CHECK_INT(pane_count(tab()->root), 2);
    CHECK_INT(tab()->root->split, SPLIT_V);
    CHECK(tab()->focus == tab()->root->child[1]);
    CHECK_NEAR(reader()->scroll_y, link_target_y(), 0.01);
    CHECK(!reader()->sidebar_open);
    CHECK_NEAR(tab()->root->child[0]->reader->scroll_y, 0, 0.01); // this one stays
    ctrl(SDL_SCANCODE_W);
    CHECK_INT(pane_count(tab()->root), 1);

    // Ctrl+Shift: below.
    link = text_point(0, "go to page seven");
    T.mods = SDL_KMOD_LCTRL | SDL_KMOD_LSHIFT;
    click_at(link);
    T.mods = 0;
    CHECK_INT(tab()->root->split, SPLIT_H);
    CHECK_NEAR(reader()->scroll_y, link_target_y(), 0.01);
}

TEST(epub_links_go_to_other_chapters) {
    launch(doc("book.epub"));
    click_at(text_point(0, "this link to the target"));
    CHECK_INT(current_page(), 3);
    find_text(3, "The target paragraph");
    alt(SDL_SCANCODE_LEFT);
    CHECK_NEAR(reader()->scroll_y, 0, 0.01);
}

TEST(m_marks_a_spot_to_come_back_to) {
    launch(doc("sample.pdf"));
    Reader *r = reader();
    show(2, 100);
    float mark = r->scroll_y;
    PaneGeometry g = geometry();
    SDL_FRect notice_area = { (float)g.view.x, (float)g.view.y, 300, 40 };
    Patch before = patch_take(notice_area);
    key(SDL_SCANCODE_M, 0);
    CHECK(patch_changed(before) > 50); // "Marked: ..."
    // Scrolling isn't a jump, so Back would have nowhere to go but for the mark.
    for (int i = 0; i < 5; i++) key(SDL_SCANCODE_PAGEDOWN, 0);
    float later = r->scroll_y;
    alt(SDL_SCANCODE_LEFT);
    CHECK_NEAR(r->scroll_y, mark, 0.01);
    alt(SDL_SCANCODE_RIGHT);
    CHECK_NEAR(r->scroll_y, later, 0.01);
    // The toolbar's anchor does the same.
    click_rect(toolbar().mark);
    key(SDL_SCANCODE_HOME, 0);
    alt(SDL_SCANCODE_LEFT);
    CHECK_NEAR(r->scroll_y, later, 0.01);
    // The notice goes away by itself.
    wait_ms(NOTICE_MS + 300);
    Patch after = patch_take(notice_area);
    key(SDL_SCANCODE_M, 0);
    CHECK(patch_changed(after) > 50);
}

TEST(back_goes_to_the_previous_document) {
    launch(doc("sample.pdf"));
    show(5, 0);
    float y = reader()->scroll_y;
    ctrl(SDL_SCANCODE_O);
    type("labels");
    shift(SDL_SCANCODE_RETURN); // in this pane
    CHECK_STR(tab_name(0), "labels.pdf");
    CHECK_INT(tab_count, 1);
    alt(SDL_SCANCODE_LEFT);
    CHECK_STR(tab_name(0), "sample.pdf");
    CHECK_NEAR(reader()->scroll_y, y, 0.01);
    alt(SDL_SCANCODE_RIGHT);
    CHECK_STR(tab_name(0), "labels.pdf");
}

// --- The right-click menu ------------------------------------------------------------

TEST(right_click_menu_copies_and_searches_the_selection) {
    launch(doc("sample.pdf"));
    Reader *r = reader();
    show(ZEBRA_PAGES[0], 300);
    SDL_FPoint p = text_point(ZEBRA_PAGES[0], "zebra");
    double_click(p);
    set_clipboard("");
    context_menu(p, MENU_COPY_RAW);
    CHECK_STR(clipboard(), "zebra");
    CHECK(r->has_selection);
    set_clipboard("");
    context_menu(p, MENU_COPY_CLEAN);
    CHECK_STR(clipboard(), "zebra");
    context_menu(p, MENU_SEARCH_SELECTION);
    CHECK_STR(r->search.query, "zebra");
    CHECK_INT(r->search.hit_count, 3);
    CHECK_INT(r->search.current, 0); // the selected one
    // A right click outside the selection clears it first: no copy entries.
    key(SDL_SCANCODE_ESCAPE, 0);
    SDL_FPoint margin = screen_point(ZEBRA_PAGES[0], (fz_point){ 30, 400 });
    right_click(margin.x, margin.y);
    CHECK(!r->has_selection);
    CHECK(!context_menu_has(margin, MENU_COPY_CLEAN));
    CHECK(context_menu_has(margin, MENU_MARK));
    // Keys close the menu; Esc does nothing else, others work as usual.
    float y = r->scroll_y;
    key(SDL_SCANCODE_ESCAPE, 0);
    CHECK_NEAR(r->scroll_y, y, 0.01);
    right_click(margin.x, margin.y);
    key(SDL_SCANCODE_HOME, 0);
    CHECK_NEAR(r->scroll_y, 0, 0.01);
}

TEST(right_click_menu_on_links) {
    launch(doc("sample.pdf"));
    Reader *r = reader();
    SDL_FPoint internal = text_point(0, "go to page seven");
    SDL_FPoint web = text_point(0, "example dot com");
    SDL_FPoint file = text_point(0, "a local file");
    // Web links: open (not for file:) and copy the address.
    CHECK(context_menu_has(web, MENU_LINK_OPEN));
    CHECK(!context_menu_has(file, MENU_LINK_OPEN));
    CHECK(!context_menu_has(web, MENU_LINK_SPLIT_V));
    context_menu(web, MENU_LINK_COPY);
    CHECK_STR(clipboard(), "https://example.com/kakapo");
    context_menu(web, MENU_LINK_OPEN);
    CHECK(wait_for_file_text(out_file("xdg-open.log"), "https://example.com/kakapo", 3000));
    // Internal ones: split below, to the right, or go there.
    context_menu(internal, MENU_LINK_SPLIT_H);
    CHECK_INT(tab()->root->split, SPLIT_H);
    CHECK_NEAR(reader()->scroll_y, link_target_y(), 0.01);
    ctrl(SDL_SCANCODE_W);
    context_menu(internal, MENU_LINK_SPLIT_V);
    CHECK_INT(tab()->root->split, SPLIT_V);
    ctrl(SDL_SCANCODE_W);
    CHECK_INT(pane_count(tab()->root), 1);
    context_menu(internal, MENU_LINK_OPEN);
    CHECK_NEAR(r->scroll_y, link_target_y(), 0.01);
}

// The image on the clipboard, as RGBA. nullptr if there's none.
static SDL_Surface *clipboard_image(void) {
    size_t size = 0;
    void *png = SDL_GetClipboardData("image/png", &size);
    if (!png || size == 0) { SDL_free(png); return nullptr; }
    fz_context *ctx = reader()->ctx;
    fz_image  *image = nullptr;
    fz_pixmap *pix = nullptr;
    SDL_Surface *s = nullptr;
    fz_buffer *buf = fz_new_buffer_from_copied_data(ctx, png, size);
    fz_try(ctx) {
        image = fz_new_image_from_buffer(ctx, buf);
        pix = fz_get_unscaled_pixmap_from_image(ctx, image);
        s = SDL_CreateSurface(pix->w, pix->h, SDL_PIXELFORMAT_RGBA32);
        for (int y = 0; y < pix->h; y++) {
            for (int x = 0; x < pix->w; x++) {
                const uint8_t *p = pix->samples + y * pix->stride + x * pix->n;
                SDL_WriteSurfacePixel(s, x, y, p[0], p[1], p[2], pix->alpha ? p[3] : 255);
            }
        }
    }
    fz_always(ctx) {
        fz_drop_pixmap(ctx, pix);
        fz_drop_image(ctx, image);
        fz_drop_buffer(ctx, buf);
        SDL_free(png);
    }
    fz_catch(ctx) fz_report_error(ctx);
    return s;
}

// Its colors at the middles of the four quarters (as 0xRRGGBBAA): top
// left, top right, bottom left, bottom right. And its size. Each channel is
// rounded to a doubled hex digit (00, 11, ... ff): MuPDF's painting can be
// off by one or two.
static const char *clipboard_quarters(void) {
    static char text[128];
    SDL_Surface *s = clipboard_image();
    if (!s) return "no image";
    uint32_t c[4];
    for (int k = 0; k < 4; k++) {
        Uint8 r, g, b, a;
        SDL_ReadSurfacePixel(s, (k % 2 ? 3 : 1) * s->w / 4, (k / 2 ? 3 : 1) * s->h / 4, &r, &g, &b, &a);
        r = (Uint8)((r + 8) / 17 * 17);
        g = (Uint8)((g + 8) / 17 * 17);
        b = (Uint8)((b + 8) / 17 * 17);
        a = (Uint8)((a + 8) / 17 * 17);
        c[k] = (uint32_t)r << 24 | (uint32_t)g << 16 | (uint32_t)b << 8 | a;
    }
    snprintf(text, sizeof(text), "%dx%d %08x %08x %08x %08x", s->w, s->h, c[0], c[1], c[2], c[3]);
    SDL_DestroySurface(s);
    return text;
}

static const char *copied_image(SDL_FPoint p) {
    set_clipboard("");
    context_menu(p, MENU_IMAGE_COPY);
    return clipboard_quarters();
}

// The images are 40x20: red, green over blue, yellow (see make_docs.c).
TEST(right_click_menu_copies_an_image_from_a_pdf) {
    launch(doc("images.pdf"));
    // Not beside an image, on text, or where its crop hides it.
    CHECK(!context_menu_has(screen_point(0, (fz_point){ 30, 110 }), MENU_IMAGE_COPY));
    CHECK(!context_menu_has(text_point(0, "Images"), MENU_IMAGE_COPY));
    CHECK(!context_menu_has(screen_point(0, (fz_point){ 250, 350 }), MENU_IMAGE_COPY));
    // At its own size, not the size it's shown at.
    SDL_FPoint plain = screen_point(0, (fz_point){ 150, 150 });
    CHECK_STR(copied_image(plain), "40x20 ff0000ff 00ff00ff 0000ffff ffff00ff");
    CHECK_STR(clipboard(), "");
    // As the page shows it: upside down, and on its side.
    CHECK_STR(copied_image(screen_point(0, (fz_point){ 400, 150 })), "40x20 0000ffff ffff00ff ff0000ff 00ff00ff");
    CHECK_STR(copied_image(screen_point(0, (fz_point){ 400, 350 })), "20x40 00ff00ff ffff00ff ff0000ff 0000ffff");
    // Cropped to its left half.
    CHECK_STR(copied_image(screen_point(0, (fz_point){ 120, 350 })), "20x20 ff0000ff ff0000ff 0000ffff 0000ffff");
    show(0, 300);
    // See-through on the right (a soft mask); a stencil painted orange.
    CHECK_STR(copied_image(screen_point(0, (fz_point){ 120, 550 })), "40x20 ff0000ff 00000000 0000ffff 00000000");
    CHECK_STR(copied_image(screen_point(0, (fz_point){ 400, 550 })), "8x8 ff9900ff 00000000 ff9900ff 00000000");
    // The same in the dark theme and at another zoom.
    toolbar_menu(MENU_DOC_DARK);
    ctrl(SDL_SCANCODE_EQUALS);
    show(0, 0);
    CHECK_STR(copied_image(screen_point(0, (fz_point){ 150, 150 })), "40x20 ff0000ff 00ff00ff 0000ffff ffff00ff");
    // Copying text replaces it.
    double_click(text_point(0, "Images"));
    ctrl(SDL_SCANCODE_C);
    CHECK_STR(clipboard(), "Images");
    CHECK_STR(clipboard_quarters(), "no image");
}

TEST(right_click_menu_copies_an_image_from_an_epub) {
    launch(doc("images.epub"));
    Reader *r = reader();
    fz_quad above = find_text(0, "Above"), below = find_text(0, "Below");
    fz_point p = { above.ll.x + 10, (above.ll.y + below.ul.y) / 2 };
    CHECK_STR(copied_image(screen_point(0, p)), "40x20 ff0000ff 00ff00ff 0000ffff ffff00ff");
    CHECK(!context_menu_has(text_point(0, "Below"), MENU_IMAGE_COPY));
    CHECK(!r->has_selection);
}

TEST(right_click_menu_back_forward_mark_and_panes) {
    launch(doc("sample.pdf"));
    Reader *r = reader();
    show(1, 0);
    SDL_FPoint p = screen_point(1, (fz_point){ 30, 400 });
    CHECK(!context_menu_has(p, MENU_BACK));
    context_menu(p, MENU_MARK);
    for (int i = 0; i < 3; i++) key(SDL_SCANCODE_PAGEDOWN, 0);
    float later = r->scroll_y;
    CHECK(context_menu_has(p, MENU_BACK));
    CHECK(!context_menu_has(p, MENU_FORWARD));
    context_menu(p, MENU_BACK);
    CHECK_NEAR(r->scroll_y, r->page_top[1], 0.01);
    context_menu(p, MENU_FORWARD);
    CHECK_NEAR(r->scroll_y, later, 0.01);
    // Panes: only offered in a split tab.
    CHECK(!context_menu_has(p, MENU_PANE_CLOSE));
    ctrl(SDL_SCANCODE_RETURN);
    ctrl(SDL_SCANCODE_RETURN);
    CHECK_INT(pane_count(tab()->root), 3);
    PaneGeometry g = geometry();
    SDL_FPoint q = { (float)g.view.x + 20, (float)g.view.y + 200 };
    context_menu(q, MENU_PANE_CLOSE_OTHERS);
    CHECK_INT(pane_count(tab()->root), 1);
    ctrl(SDL_SCANCODE_RETURN);
    g = geometry();
    q = (SDL_FPoint){ (float)g.view.x + 20, (float)g.view.y + 200 };
    context_menu(q, MENU_PANE_CLOSE);
    CHECK_INT(pane_count(tab()->root), 1);
    CHECK_INT(tab_count, 1);
}

// --- Themes --------------------------------------------------------------------------

// Spots whose color says which theme is showing: the page's paper, the
// window background beside the page, the toolbar.
static uint32_t paper_color(void) {
    // Right of the text, and below where a notice shows.
    SDL_FPoint p = screen_point(current_page(), (fz_point){ 560, 420 });
    if (p.y < (float)geometry().view.y + 60) p = screen_point(current_page() + 1, (fz_point){ 560, 420 });
    return pixel(p.x, p.y);
}
static uint32_t window_bg_color(void) {
    PaneGeometry g = geometry();
    return pixel((float)g.view.x + 5, (float)g.view.y + 300);
}
static uint32_t toolbar_color(void) {
    SDL_FRect z = toolbar().zoom_in;
    return pixel(z.x + z.w + 40, (float)tab_bar_height(1.0f) + 3);
}

#define CHECK_THEMES(ui, doc_) \
    do { const Theme *u_ = (ui) ? &THEME_DARK : &THEME_LIGHT; \
         CHECK_INT(theme.dark, (ui)); CHECK_INT(doc_theme.dark, (doc_)); \
         if (!color_near(window_bg_color(), u_->window_bg, 2)) fail(__FILE__, __LINE__, "window background is #%06X, expected #%06X", window_bg_color(), u_->window_bg); \
         if (!color_near(toolbar_color(), u_->panel, 2)) fail(__FILE__, __LINE__, "toolbar is #%06X, expected #%06X", toolbar_color(), u_->panel); \
         uint32_t p_ = (doc_) ? THEME_DARK.paper : 0xFFFFFF; \
         if (!color_near(paper_color(), p_, 3)) fail(__FILE__, __LINE__, "paper is #%06X, expected #%06X", paper_color(), p_); \
    } while (0)

static bool is_dark_theme_ink(uint32_t c) { return color_near(c, THEME_DARK.ink, 0x10); }

// The margin left of the page, where a notice shows; the document theme
// doesn't change its color, so only a notice does.
static SDL_FRect notice_margin(void) {
    PaneGeometry g = geometry();
    return (SDL_FRect){ (float)g.view.x + 10, (float)g.view.y + 12, 60, 14 };
}

TEST(i_switches_the_document_theme) {
    launch(doc("sample.pdf"));
    CHECK_THEMES(false, false);
    Patch before = patch_take(notice_margin());
    key(SDL_SCANCODE_I, 0);
    CHECK_THEMES(false, true);
    CHECK(patch_changed(before) > 20); // "Document theme: Dark"
    CHECK_CONTAINS(read_file(settings_file()), "document_theme dark\n");
    CHECK_CONTAINS(read_file(settings_file()), "interface_theme auto\n");
    // Text is light on dark now.
    fz_rect heading = fz_rect_from_quad(find_text(0, "Page 1"));
    SDL_FPoint a = screen_point(0, (fz_point){ heading.x0, heading.y0 });
    SDL_FPoint b = screen_point(0, (fz_point){ heading.x1, heading.y1 });
    SDL_FRect r = { a.x, a.y, b.x - a.x, b.y - a.y };
    CHECK(count_pixels(r, is_dark_theme_ink) > 50);
    // And back.
    key(SDL_SCANCODE_I, 0);
    CHECK_THEMES(false, false);
    CHECK_CONTAINS(read_file(settings_file()), "document_theme light\n");
}

TEST(toolbar_menu_sets_both_themes) {
    launch(doc("sample.pdf"));
    Patch before = patch_take(notice_margin());
    toolbar_menu(MENU_DOC_DARK);
    CHECK_THEMES(false, true);
    CHECK_INT(patch_changed(before), 0); // no notice: the menu says what it is
    toolbar_menu(MENU_UI_DARK);
    CHECK_THEMES(true, true);
    CHECK_CONTAINS(read_file(settings_file()), "interface_theme dark\n");
    toolbar_menu(MENU_DOC_LIGHT);
    CHECK_THEMES(true, false);
    toolbar_menu(MENU_UI_AUTO); // the desktop is light (READER_THEME)
    toolbar_menu(MENU_DOC_AUTO);
    CHECK_THEMES(false, false);
    CHECK_CONTAINS(read_file(settings_file()), "interface_theme auto\ndocument_theme auto\n");
}

TEST(auto_themes_follow_the_desktop_live) {
    launch(doc("sample.pdf"));
    CHECK_THEMES(false, false);
    setenv("READER_THEME", "dark", 1);
    push((SDL_Event){ .type = SDL_EVENT_SYSTEM_THEME_CHANGED });
    step();
    CHECK_THEMES(true, true);
    setenv("READER_THEME", "light", 1);
    push((SDL_Event){ .type = SDL_EVENT_SYSTEM_THEME_CHANGED });
    step();
    CHECK_THEMES(false, false);
}

TEST(themes_are_read_from_the_settings_file) {
    write_file(settings_file(), "interface_theme dark\ndocument_theme light\n");
    launch(doc("sample.pdf"));
    CHECK_THEMES(true, false);
    // A dark desktop doesn't change a theme that isn't Auto.
    setenv("READER_THEME", "dark", 1);
    push((SDL_Event){ .type = SDL_EVENT_SYSTEM_THEME_CHANGED });
    step();
    CHECK_THEMES(true, false);
}

// --- Document properties ---------------------------------------------------------------

// Copy the open properties (Ctrl+C), once the fonts are all found.
static const char *copy_properties(void) {
    for (int i = 0; i < 40; i++) {
        set_clipboard("");
        ctrl(SDL_SCANCODE_C);
        const char *text = clipboard();
        if (text && strstr(text, "Fonts (") && !strstr(text, "looking")) return text;
        wait_ms(50);
    }
    return clipboard();
}

TEST(document_properties_show_metadata_and_fonts) {
    launch(doc("sample.pdf"));
    ctrl(SDL_SCANCODE_D);
    const char *text = copy_properties();
    CHECK_CONTAINS(text, "File: sample.pdf\n");
    CHECK_CONTAINS(text, "Title: Kakapo Test Document\n");
    CHECK_CONTAINS(text, "Author: Test Author\n");
    CHECK_CONTAINS(text, "Pages: 12\n");
    CHECK_CONTAINS(text, "Page size: 8.50 \xC3\x97 11.00 in");
    CHECK_CONTAINS(text, "Fonts (1)\n  Helvetica");
    // It has the keyboard until Esc.
    float y = reader()->scroll_y;
    key(SDL_SCANCODE_J, 0);
    CHECK_NEAR(reader()->scroll_y, y, 0.01);
    key(SDL_SCANCODE_ESCAPE, 0);
    key(SDL_SCANCODE_J, 0);
    CHECK(reader()->scroll_y > y);
    // From the toolbar menu too; Ctrl+D closes it, as does a click outside.
    toolbar_menu(MENU_PROPERTIES);
    CHECK_CONTAINS(copy_properties(), "Title: Kakapo Test Document\n");
    ctrl(SDL_SCANCODE_D);
    y = reader()->scroll_y;
    key(SDL_SCANCODE_J, 0);
    CHECK(reader()->scroll_y > y);
    ctrl(SDL_SCANCODE_D);
    click(5, 700);
    y = reader()->scroll_y;
    key(SDL_SCANCODE_J, 0);
    CHECK(reader()->scroll_y > y);
}

TEST(document_properties_of_an_epub) {
    launch(doc("book.epub"));
    ctrl(SDL_SCANCODE_D);
    const char *text = copy_properties();
    CHECK_CONTAINS(text, "Title: Kakapo Test Book\n");
    CHECK_CONTAINS(text, "Author: Test Author\n");
    CHECK_CONTAINS(text, "Pages: 4\n");
    CHECK_LACKS(text, "Fonts (0)");
}

TEST(about_box_says_which_reader_this_is) {
    launch(doc("sample.pdf"));
    toolbar_menu(MENU_ABOUT);
    set_clipboard("");
    ctrl(SDL_SCANCODE_C);
    const char *text = clipboard();
    char want[256];
    snprintf(want, sizeof(want), "Version: %s\n", APP_VERSION);
    CHECK_CONTAINS(text, want);
    // build.sh's commit (test.sh passes the same): a hash, its date.
    snprintf(want, sizeof(want), "Commit: %s\n", KAKAPO_COMMIT);
    CHECK_CONTAINS(text, want);
    CHECK(strcmp(KAKAPO_COMMIT, "unknown") != 0);
    CHECK_CONTAINS(text, in_flatpak() ? "Build: Flatpak" : "Build: Native, ");
    CHECK_CONTAINS(text, "MuPDF: " FZ_VERSION "\n");
    CHECK_CONTAINS(text, "SDL: 3.");
    CHECK_CONTAINS(text, "Display: offscreen, ");
    CHECK_CONTAINS(text, out_file("config/kakapo-reader/settings"));
    CHECK_CONTAINS(text, out_file("state/kakapo-reader/session"));
    snprintf(want, sizeof(want), "History: %s\n", out_file("state/kakapo-reader/history"));
    CHECK_CONTAINS(text, want);
    CHECK_LACKS(text, "Fonts");
    // It has the keyboard until Esc, like the document properties.
    float y = reader()->scroll_y;
    key(SDL_SCANCODE_J, 0);
    CHECK_NEAR(reader()->scroll_y, y, 0.01);
    key(SDL_SCANCODE_ESCAPE, 0);
    key(SDL_SCANCODE_J, 0);
    CHECK(reader()->scroll_y > y);

    // From the palette too.
    ctrl(SDL_SCANCODE_K);
    type("about");
    key(SDL_SCANCODE_RETURN, 0);
    set_clipboard("");
    ctrl(SDL_SCANCODE_C);
    CHECK_CONTAINS(clipboard(), "Version: ");
}

// APP_VERSION is the newest release in the metainfo file (what GNOME
// Software shows for the Flatpak).
TEST(version_matches_the_metainfo_file) {
    const char *xml = read_file("flatpak/io.github.riceissa.kakapo-reader.metainfo.xml");
    const char *release = strstr(xml, "<release version=\"");
    REQUIRE(release);
    char want[64];
    snprintf(want, sizeof(want), "<release version=\"%s\"", APP_VERSION);
    CHECK(strncmp(release, want, strlen(want)) == 0);
}

// --- The table of contents -------------------------------------------------------------

TEST(sidebar_shows_the_table_of_contents) {
    launch(doc("sample.pdf"));
    Reader *r = reader();
    key(SDL_SCANCODE_F12, 0);
    CHECK(r->sidebar_open);
    CHECK_INT(r->outline_count, 6);
    PaneGeometry g = geometry();
    CHECK_INT(g.side_w, (int)SIDEBAR_W_PX);
    CHECK_COLOR(10, g.view.y + g.view.h - 10, THEME_LIGHT.sidebar);
    // The view moved over to make room, and the page no longer fits across.
    CHECK_INT(g.view.x, (int)SIDEBAR_W_PX);
    CHECK(g.hb_h > 0);

    click_at(sidebar_row("Chapter Two"));
    CHECK_NEAR(r->scroll_y, r->page_top[4], 0.01);
    // Collapse and expand a chapter with its triangle.
    int rows = r->outline_visible_count;
    bool open = r->outline[0].open;
    click_at(sidebar_triangle("Chapter One"));
    CHECK_INT(r->outline[0].open, !open);
    CHECK_INT(r->outline_visible_count, rows + (open ? -2 : 2));
    if (r->outline[3].open == false) click_at(sidebar_triangle("Chapter Two"));
    click_at(sidebar_row("Section 2.1"));
    CHECK_NEAR(r->scroll_y, r->page_top[5] + 380 - SIDEBAR_HEADING_GAP_PT, 0.01);
    // Jumps from the sidebar are remembered.
    alt(SDL_SCANCODE_LEFT);
    CHECK_NEAR(r->scroll_y, r->page_top[4], 0.01);
    // The toolbar button closes it too.
    click_rect(toolbar().sidebar_button);
    CHECK(!r->sidebar_open);
    CHECK_INT(geometry().side_w, 0);
}

static bool is_not_panel(uint32_t c) { return !color_near(c, THEME_LIGHT.sidebar, 8); }

TEST(sidebar_says_when_there_is_no_table_of_contents) {
    launch(doc("labels.pdf"));
    key(SDL_SCANCODE_F12, 0);
    CHECK_INT(reader()->outline_count, 0);
    PaneGeometry g = geometry();
    CHECK(count_pixels((SDL_FRect){ 5, (float)g.view.y + 5, (float)g.side_w - 20, 30 }, is_not_panel) > 30);
}

TEST(sidebar_for_an_epub) {
    launch(doc("book.epub"));
    key(SDL_SCANCODE_F12, 0);
    CHECK_INT(reader()->outline_count, 4);
    click_at(sidebar_row("Chapter Three"));
    CHECK_INT(current_page(), 3);
    if (!reader()->outline[1].open) click_at(sidebar_triangle("Chapter Two"));
    click_at(sidebar_row("Japanese text"));
    CHECK_INT(current_page(), 2);
    find_text(2, "カタカナ");
}

TEST(sidebar_is_per_pane_and_its_edge_drags) {
    launch(doc("sample.pdf"));
    key(SDL_SCANCODE_F12, 0);
    // Drag its edge 100 pixels to the right.
    PaneGeometry g = geometry();
    float edge = (float)g.side_w;
    drag((SDL_FPoint){ edge, 300 }, (SDL_FPoint){ edge + 100, 300 });
    T.sidebar_w = SIDEBAR_W_PX + 100;
    CHECK_INT(geometry().side_w, (int)SIDEBAR_W_PX + 100);
    // A new pane gets the sidebar too, but each pane opens and closes its own.
    ctrl(SDL_SCANCODE_RETURN);
    CHECK(reader()->sidebar_open);
    key(SDL_SCANCODE_F12, 0);
    CHECK(!reader()->sidebar_open);
    CHECK(tab()->root->child[0]->reader->sidebar_open);
    quit();
    CHECK_CONTAINS(read_file(session_file()), "sidebar_width 360\n");
}

// The focused pane's sidebar scrollbar, and its strip.
static ScrollbarGeometry sidebar_bar(SDL_FRect *strip) {
    const Pane *p = tab()->focus;
    PaneGeometry g = geometry();
    return sidebar_scrollbar(p->reader, p->rect.x, g.view.y, g.side_w, p->rect.h, 1.0f, strip);
}

TEST(sidebar_scrollbar_when_the_contents_do_not_fit) {
    launch(doc("sample.pdf"), doc("toc.pdf"));
    Reader *r = reader();
    key(SDL_SCANCODE_F12, 0);
    CHECK_INT(r->outline_count, 60);
    SDL_FRect strip;
    ScrollbarGeometry sg = sidebar_bar(&strip);
    CHECK(sg.scrollable);
    float bar_x = strip.x + strip.w / 2.0f;
    int max_scroll = 60 - sidebar_rows_fit(strip.h, 1.0f);
    CHECK_COLOR(bar_x, sg.thumb_pos + 10.0f, THEME_LIGHT.scroll_thumb);
    CHECK_COLOR(bar_x, strip.y + strip.h - 3.0f, THEME_LIGHT.scroll_track);
    // Long titles stop short of it (the second row: the first is highlighted).
    CHECK_INT(count_pixels((SDL_FRect){ strip.x - 4.0f, strip.y + SIDEBAR_ROW_PX, 4.0f, SIDEBAR_ROW_PX }, is_not_panel), 0);
    // Over it the cursor is an arrow, not the edge's resize one.
    mouse_move(strip.x + strip.w - 2.0f, 300);
    CHECK_INT(T.cursor, SDL_SYSTEM_CURSOR_DEFAULT);

    // Drag the thumb down 100 pixels: the list follows.
    SDL_FPoint grab = { bar_x, sg.thumb_pos + 5.0f };
    drag(grab, (SDL_FPoint){ grab.x, grab.y + 100.0f });
    CHECK_NEAR(r->outline_scroll, 100.0f / (sg.track_len - sg.thumb_len) * sg.max_scroll, 0.01);
    ScrollbarGeometry now = sidebar_bar(&strip);
    CHECK_COLOR(bar_x, now.thumb_pos + now.thumb_len / 2.0f, THEME_LIGHT.scroll_hover); // the mouse is on it
    // The track near the bottom: all the way down, where the last entry shows.
    click(bar_x, strip.y + strip.h - 3.0f);
    CHECK_NEAR(r->outline_scroll, max_scroll, 0.01);
    click_at(sidebar_row("Entry 60, with a title long enough to run into the scrollbar"));
    CHECK_INT(current_page(), 59);
    // The track near the top: back up. The wheel still scrolls it too.
    click(bar_x, strip.y + 3.0f);
    CHECK_NEAR(r->outline_scroll, 0, 0.01);
    wheel(50, 300, 0, -1);
    CHECK_NEAR(r->outline_scroll, 3, 0.01);

    // The edge still drags, just right of the scrollbar.
    float edge = (float)geometry().side_w;
    drag((SDL_FPoint){ edge + 2.0f, 300 }, (SDL_FPoint){ edge + 52.0f, 300 });
    T.sidebar_w = SIDEBAR_W_PX + 50;
    CHECK_INT(geometry().side_w, (int)SIDEBAR_W_PX + 50);

    // A table of contents that fits has no scrollbar: the panel goes up
    // to the divider.
    ctrl(SDL_SCANCODE_PAGEDOWN);
    key(SDL_SCANCODE_F12, 0);
    CHECK_INT(reader()->outline_count, 6);
    CHECK(!sidebar_bar(&strip).scrollable);
    CHECK_COLOR(strip.x + strip.w / 2.0f, strip.y + strip.h - 30.0f, THEME_LIGHT.sidebar);
}

// --- Tabs ------------------------------------------------------------------------------

TEST(tabs_switch_with_keys) {
    launch(doc("sample.pdf"), doc("labels.pdf"), doc("wide.pdf"), doc("book.epub"));
    CHECK_INT(tab_count, 4);
    CHECK_INT(active_tab, 3); // the last one opened
    CHECK_STR(window_title(), "book.epub");
    ctrl(SDL_SCANCODE_PAGEDOWN);
    CHECK_INT(active_tab, 0);
    CHECK_STR(window_title(), "sample.pdf");
    ctrl(SDL_SCANCODE_PAGEUP);
    CHECK_INT(active_tab, 3);
    ctrl(SDL_SCANCODE_PAGEUP);
    CHECK_INT(active_tab, 2);
    alt(SDL_SCANCODE_1);
    CHECK_INT(active_tab, 0);
    alt(SDL_SCANCODE_2);
    CHECK_INT(active_tab, 1);
    alt(SDL_SCANCODE_9); // the last
    CHECK_INT(active_tab, 3);
    alt(SDL_SCANCODE_8); // no tab 8
    CHECK_INT(active_tab, 3);
    // Each tab keeps its own place.
    key(SDL_SCANCODE_PAGEDOWN, 0);
    float y = reader()->scroll_y;
    alt(SDL_SCANCODE_1);
    CHECK_NEAR(reader()->scroll_y, 0, 0.01);
    alt(SDL_SCANCODE_4);
    CHECK_NEAR(reader()->scroll_y, y, 0.01);
}

// Ctrl+Tab `n` times while holding Ctrl, then let go of it.
static void ctrl_tab(int n) {
    for (int i = 0; i < n; i++) key(SDL_SCANCODE_TAB, SDL_KMOD_LCTRL);
    T.mods = 0;
    SDL_Event e = { .type = SDL_EVENT_KEY_UP };
    e.key.scancode = SDL_SCANCODE_LCTRL;
    e.key.key = SDLK_LCTRL;
    push(e);
    step();
}

TEST(ctrl_tab_goes_back_through_recently_used_tabs) {
    launch(doc("sample.pdf"), doc("labels.pdf"), doc("wide.pdf"));
    CHECK_INT(active_tab, 2); // used: wide, labels, sample
    ctrl_tab(1);
    CHECK_INT(active_tab, 1);
    ctrl_tab(1); // back where we were
    CHECK_INT(active_tab, 2);
    ctrl_tab(2); // two back: sample
    CHECK_INT(active_tab, 0);
    ctrl_tab(1); // used: sample, wide, labels
    CHECK_INT(active_tab, 2);
}

// How many rendered pages tab i's panes hold.
static int tab_textures(int i) {
    int n = 0;
    for (Pane *p = pane_first_leaf(tabs[i].root); p; p = pane_next_leaf(p)) {
        for (int k = 0; k < PAGE_CACHE_MAX; k++) n += p->reader->cache[k].texture != nullptr;
    }
    return n;
}

TEST(switching_back_to_a_recent_tab_shows_its_pages_at_once) {
    launch(doc("sample.pdf"), doc("labels.pdf"), doc("wide.pdf"), doc("book.epub"), doc("toc.pdf"));
    CHECK_INT(tab_count, 5);
    alt(SDL_SCANCODE_1);
    show(3, 0);
    int ink = heading_ink(3);
    CHECK(ink > 50);
    alt(SDL_SCANCODE_2);
    // Every page from here on is very slow: the first tab's pages are
    // still there, so it shows them without rendering them again.
    hold_renders();
    alt(SDL_SCANCODE_1);
    CHECK_INT(reader()->pages_missing, 0);
    CHECK(rendered(3) && rendered(4));
    CHECK_INT(heading_ink(3), ink);
    release_renders();
    // Used: sample, labels, then three more. The four most recent keep
    // theirs; sample, fifth, drops its.
    alt(SDL_SCANCODE_2);
    alt(SDL_SCANCODE_3);
    alt(SDL_SCANCODE_4);
    CHECK(tab_textures(0) > 0);
    alt(SDL_SCANCODE_5);
    CHECK_INT(tab_textures(0), 0);
    for (int i = 1; i < 5; i++) CHECK(tab_textures(i) > 0);
    // Back to it, it renders them again.
    alt(SDL_SCANCODE_1);
    CHECK(rendered(3));
    CHECK_INT(tab_textures(1), 0); // now labels is fifth
}

TEST(ctrl_tab_cycling_past_old_tabs_keeps_only_recent_ones_rendered) {
    launch(doc("sample.pdf"), doc("labels.pdf"), doc("wide.pdf"), doc("book.epub"), doc("toc.pdf"));
    for (int i = 0; i < 5; i++) alt(SDL_SCANCODE_1 + i); // used: toc, book, wide, labels, sample
    CHECK_INT(tab_textures(0), 0);
    // Holding Ctrl down to the oldest tab and back to the newest renders
    // each one shown on the way, but keeps only the recent four's pages.
    for (int i = 0; i < 4; i++) key(SDL_SCANCODE_TAB, SDL_KMOD_LCTRL);
    CHECK_INT(active_tab, 0);
    CHECK(tab_textures(0) > 0);
    key(SDL_SCANCODE_TAB, SDL_KMOD_LCTRL); // wraps around to toc
    CHECK_INT(active_tab, 4);
    CHECK_INT(tab_textures(0), 0);
    ctrl_tab(0);
    for (int i = 1; i < 5; i++) CHECK(tab_textures(i) > 0);
}

TEST(tabs_restored_but_not_looked_at_render_nothing) {
    if (T.phase == 0) {
        launch(doc("sample.pdf"), doc("labels.pdf"), doc("wide.pdf"), doc("book.epub"));
        for (int i = 0; i < 4; i++) alt(SDL_SCANCODE_1 + i);
        quit();
        next_phase();
    }
    launch();
    CHECK_INT(tab_count, 4);
    CHECK_INT(active_tab, 3);
    CHECK(tab_textures(3) > 0);
    for (int i = 0; i < 3; i++) CHECK_INT(tab_textures(i), 0);
    // Only the ones switched to.
    alt(SDL_SCANCODE_2);
    CHECK(tab_textures(1) > 0 && tab_textures(3) > 0);
    CHECK_INT(tab_textures(0), 0);
    CHECK_INT(tab_textures(2), 0);
}

TEST(tab_bar_clicks_close_and_drags) {
    launch(doc("sample.pdf"), doc("labels.pdf"), doc("wide.pdf"), doc("book.epub"));
    click_at(tab_point(1));
    CHECK_INT(active_tab, 1);
    // Drag the first tab to the third place.
    drag(tab_point(0), tab_point(2));
    CHECK_STR(tab_name(0), "labels.pdf");
    CHECK_STR(tab_name(1), "wide.pdf");
    CHECK_STR(tab_name(2), "sample.pdf");
    CHECK_INT(active_tab, 2);
    // Middle click closes; so does the X.
    middle_click(tab_point(0).x, tab_point(0).y);
    CHECK_INT(tab_count, 3);
    CHECK_STR(tab_name(0), "wide.pdf");
    click_rect(tab_close_button(2));
    CHECK_INT(tab_count, 2);
    CHECK_STR(tab_name(0), "wide.pdf");
    CHECK_STR(tab_name(1), "sample.pdf");
    // The X lights up under the mouse.
    SDL_FRect x = tab_close_button(0);
    Patch before = patch_take(x);
    mouse_move(x.x + x.w / 2, x.y + x.h / 2);
    CHECK(patch_changed(before) > 20);
}

TEST(ctrl_w_closes_tabs_and_the_last_one_quits) {
    launch(doc("sample.pdf"), doc("labels.pdf"));
    ctrl(SDL_SCANCODE_W);
    CHECK_INT(tab_count, 1);
    CHECK_STR(tab_name(0), "sample.pdf");
    ctrl(SDL_SCANCODE_W);
    CHECK(T.quit);
}

TEST(ctrl_o_and_ctrl_t_open_a_file_in_a_new_tab) {
    launch(doc("sample.pdf"));
    show(3, 0);
    type("+"); // 110% here; a file not read before starts at 100% anyway
    // Esc closes the dialog, and nothing else changes.
    ctrl(SDL_SCANCODE_T);
    key(SDL_SCANCODE_ESCAPE, 0);
    CHECK_INT(tab_count, 1);
    // The dialog starts in the document's folder: type a name, Enter.
    ctrl(SDL_SCANCODE_T);
    type("labels");
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_INT(tab_count, 2);
    CHECK_INT(active_tab, 1);
    CHECK_STR(tab_name(1), "labels.pdf");
    CHECK_INT(zoom_percent(reader()->zoom), 100);
    // Ctrl+O does the same; the tab goes at the end.
    alt(SDL_SCANCODE_1);
    ctrl(SDL_SCANCODE_O);
    type("wide");
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_INT(tab_count, 3);
    CHECK_INT(active_tab, 2);
    CHECK_STR(tab_name(2), "wide.pdf");
    // The first tab is as it was.
    CHECK_STR(tab_name(0), "sample.pdf");
    CHECK_INT(reader_current_page(tabs[0].focus->reader), 3);
    // A file already open gets a tab of its own too.
    ctrl(SDL_SCANCODE_O);
    type("sample");
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_INT(tab_count, 4);
    CHECK_STR(tab_name(3), "sample.pdf");
    CHECK(tabs[3].focus->reader != tabs[0].focus->reader);
}

TEST(enter_with_modifiers_opens_the_file_here_or_in_a_split) {
    launch(doc("sample.pdf"));
    show(3, 0);
    type("+"); // 110%: the files opened below weren't read before, so 100%
    Reader *first = reader();
    // Ctrl+Enter: a new pane to the right, which gets focus.
    ctrl(SDL_SCANCODE_O);
    type("labels");
    ctrl(SDL_SCANCODE_RETURN);
    CHECK_INT(tab_count, 1);
    Pane *root = tab()->root;
    REQUIRE(pane_count(root) == 2);
    CHECK_INT(root->split, SPLIT_V);
    CHECK(root->child[0]->reader == first);
    CHECK(tab()->focus == root->child[1]);
    CHECK_STR(reader()->path, doc("labels.pdf"));
    CHECK_INT(zoom_percent(reader()->zoom), 100);
    CHECK_INT(reader_current_page(first), 3); // the other pane is as it was
    CHECK_INT(zoom_percent(first->zoom), 110);
    // Ctrl+Shift+Enter: a new pane below this one.
    ctrl(SDL_SCANCODE_O);
    type("wide");
    key(SDL_SCANCODE_RETURN, SDL_KMOD_LCTRL | SDL_KMOD_LSHIFT);
    REQUIRE(pane_count(root) == 3);
    CHECK_INT(root->child[1]->split, SPLIT_H);
    CHECK_STR(reader()->path, doc("wide.pdf"));
    CHECK(tab()->focus == root->child[1]->child[1]);
    // Shift+Enter: in this pane, replacing its document (Back returns).
    Reader *here = reader();
    type("+");
    ctrl(SDL_SCANCODE_O);
    type("book");
    shift(SDL_SCANCODE_RETURN);
    CHECK_INT(tab_count, 1);
    CHECK_INT(pane_count(root), 3);
    CHECK(reader() == here);
    CHECK_STR(reader()->path, doc("book.epub"));
    CHECK_INT(zoom_percent(reader()->zoom), 100);
    alt(SDL_SCANCODE_LEFT);
    CHECK_STR(reader()->path, doc("wide.pdf"));
    CHECK_INT(zoom_percent(reader()->zoom), 110); // as it was left
    // A pane too small to split: the dialog says so and stays.
    for (int i = 0; i < 4; i++) ctrl(SDL_SCANCODE_RETURN); // split until it can't
    int panes = pane_count(root);
    ctrl(SDL_SCANCODE_O);
    type("labels");
    ctrl(SDL_SCANCODE_RETURN);
    CHECK_INT(pane_count(root), panes);
    float y = reader()->scroll_y;
    key(SDL_SCANCODE_PAGEDOWN, 0); // the dialog still has the keyboard
    CHECK_NEAR(reader()->scroll_y, y, 0.01);
    key(SDL_SCANCODE_ESCAPE, 0);
    // Quick open (Ctrl+P) goes by the same keys.
    tab_close_other_panes(tab());
    step();
    ctrl(SDL_SCANCODE_P);
    type("labels");
    ctrl(SDL_SCANCODE_RETURN);
    CHECK_INT(pane_count(tab()->root), 2);
    CHECK_STR(reader()->path, doc("labels.pdf"));
    ctrl(SDL_SCANCODE_P);
    type("sample");
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_INT(tab_count, 2);
    CHECK_STR(tab_name(1), "sample.pdf");
}

// The blank tab the reader starts with (no session, no files) takes the
// file however Enter is pressed: no tab or split is left blank.
TEST(the_first_blank_tab_takes_the_file_opened) {
    launch();
    REQUIRE(reader()->doc == nullptr);
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/", T.docs);
    set_clipboard(path);
    for (int i = 0; i < 64; i++) key_events(SDL_SCANCODE_BACKSPACE, SDL_KMOD_LCTRL);
    step();
    ctrl(SDL_SCANCODE_V);
    type("labels");
    ctrl(SDL_SCANCODE_RETURN);
    CHECK_INT(tab_count, 1);
    CHECK_INT(pane_count(tab()->root), 1);
    CHECK_STR(tab_name(0), "labels.pdf");
}

static void ctrl_shift(SDL_Scancode sc) { key(sc, SDL_KMOD_LCTRL | SDL_KMOD_LSHIFT); }

TEST(ctrl_shift_t_reopens_closed_tabs_where_they_were) {
    launch(doc("sample.pdf"), doc("labels.pdf"), doc("wide.pdf"), doc("book.epub"));
    // Tab 1: scrolled, split, the divider moved, the left pane focused.
    alt(SDL_SCANCODE_2);
    show(3, 0);
    ctrl(SDL_SCANCODE_RETURN);
    Pane *root = tab()->root, *left = root->child[0], *right = root->child[1];
    key(SDL_SCANCODE_PAGEDOWN, 0);
    root->ratio = 0.3f;
    PaneGeometry lg = geometry_of(left);
    click((float)lg.view.x + 10, (float)lg.view.y + 200);
    CHECK(tab()->focus == left);
    float left_y = left->reader->scroll_y, right_y = right->reader->scroll_y;

    // Close it (middle click), then the last tab (Ctrl+W).
    middle_click(tab_point(1).x, tab_point(1).y);
    CHECK_INT(tab_count, 3);
    alt(SDL_SCANCODE_9);
    ctrl(SDL_SCANCODE_W);
    CHECK_INT(tab_count, 2);
    // An open dialog cancelled with Esc is nothing to reopen.
    ctrl(SDL_SCANCODE_T);
    key(SDL_SCANCODE_ESCAPE, 0);
    CHECK_INT(tab_count, 2);
    alt(SDL_SCANCODE_1);

    // The last closed comes back first, at the end where it was.
    ctrl_shift(SDL_SCANCODE_T);
    CHECK_INT(tab_count, 3);
    CHECK_INT(active_tab, 2);
    CHECK_STR(tab_name(2), "book.epub");
    // Then the split one, second again, as it was.
    ctrl_shift(SDL_SCANCODE_T);
    CHECK_INT(tab_count, 4);
    CHECK_INT(active_tab, 1);
    CHECK_STR(tab_name(0), "sample.pdf");
    CHECK_STR(tab_name(1), "labels.pdf");
    CHECK_STR(tab_name(2), "wide.pdf");
    CHECK_STR(tab_name(3), "book.epub");
    CHECK(tab()->root == root);
    CHECK_INT(pane_count(root), 2);
    CHECK_INT(root->split, SPLIT_V);
    CHECK_NEAR(root->ratio, 0.3f, 0.001);
    CHECK(tab()->focus == left);
    CHECK_NEAR(left->reader->scroll_y, left_y, 0.01);
    CHECK_NEAR(right->reader->scroll_y, right_y, 0.01);
    CHECK_NEAR(left->rect.w, 0.3f * (float)(root->rect.w - pane_divider_width(1.0f)), 2);
    CHECK_INT(reader_current_page(reader()), 3); // and it draws
    // Nothing more to reopen.
    ctrl_shift(SDL_SCANCODE_T);
    CHECK_INT(tab_count, 4);
    // Ctrl+T without Shift still opens a file in a new tab.
    ctrl(SDL_SCANCODE_T);
    type("sample");
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_INT(tab_count, 5);
    CHECK_STR(tab_name(4), "sample.pdf");
}

// --- Split panes ------------------------------------------------------------------------

TEST(ctrl_enter_splits_and_each_pane_scrolls_on_its_own) {
    launch(doc("sample.pdf"));
    show(2, 0);
    ctrl(SDL_SCANCODE_RETURN);
    Pane *root = tab()->root;
    CHECK_INT(pane_count(root), 2);
    CHECK_INT(root->split, SPLIT_V);
    Pane *left = root->child[0], *right = root->child[1];
    CHECK(tab()->focus == right); // the new one
    CHECK_STR(right->reader->path, left->reader->path);
    CHECK_NEAR(right->reader->scroll_y, left->reader->scroll_y, 0.01);
    CHECK(left->rect.x + left->rect.w < right->rect.x);
    // Keys scroll the focused pane only.
    float y = left->reader->scroll_y;
    key(SDL_SCANCODE_PAGEDOWN, 0);
    CHECK(right->reader->scroll_y > y);
    CHECK_NEAR(left->reader->scroll_y, y, 0.01);
    // A click focuses a pane.
    PaneGeometry lg = geometry_of(left);
    click((float)lg.view.x + 10, (float)lg.view.y + 200);
    CHECK(tab()->focus == left);
    key(SDL_SCANCODE_END, 0);
    CHECK_INT(reader_current_page(left->reader), 11);
    CHECK(reader_current_page(right->reader) < 11);
    // The wheel scrolls the pane under the mouse, focused or not.
    PaneGeometry rg = geometry_of(right);
    float ry = right->reader->scroll_y;
    wheel((float)rg.view.x + 100, (float)rg.view.y + 100, 0, -1);
    CHECK(right->reader->scroll_y > ry);
    CHECK(tab()->focus == left);
    // Ctrl+Shift+Enter: below.
    key(SDL_SCANCODE_RETURN, SDL_KMOD_LCTRL | SDL_KMOD_LSHIFT);
    CHECK_INT(pane_count(tab()->root), 3);
    CHECK_INT(tab()->root->child[0]->split, SPLIT_H);
    // Ctrl+W closes panes, the focused one first; the one beside it gets focus.
    ctrl(SDL_SCANCODE_W);
    CHECK_INT(pane_count(tab()->root), 2);
    CHECK(tab()->focus == tab()->root->child[0]);
    ctrl(SDL_SCANCODE_W);
    CHECK_INT(pane_count(tab()->root), 1);
    CHECK_INT(tab_count, 1);
}

TEST(a_split_shows_the_pages_already_rendered_at_once) {
    launch(doc("sample.pdf"));
    show(2, 100);
    Reader *first = reader();
    // Every page from here on is very slow: the new pane has the ones the
    // first already rendered, and doesn't render them again.
    hold_renders();
    ctrl(SDL_SCANCODE_RETURN);
    Pane *left = tab()->root->child[0];
    Reader *r = reader();
    CHECK(left->reader == first && r != first);
    CHECK_INT(r->pages_missing, 0);
    CHECK(rendered(2) && rendered(3));
    // Shown, not blank, and just as in the first pane (the panes are the
    // same width, give or take the divider).
    SDL_Rect lv = geometry_of(left).view, rv = geometry().view;
    int w = SDL_min(lv.w, rv.w);
    int ink_left  = count_pixels((SDL_FRect){ (float)lv.x, (float)lv.y, (float)w, (float)lv.h }, is_dark);
    int ink_right = count_pixels((SDL_FRect){ (float)rv.x, (float)rv.y, (float)w, (float)rv.h }, is_dark);
    CHECK(ink_right > 1000);
    CHECK_NEAR(ink_right, ink_left, ink_left / 20);
    release_renders();
    CHECK_INT(r->pages_missing, 0);
}

// A new pane takes the first one's page layout instead of loading every
// page to measure it again, which on a PDF with thousands of links takes
// a while.
TEST(a_split_takes_the_page_layout_without_loading_pages) {
    launch(doc("labels.pdf"));
    show(4, 0);
    Reader *first = reader();
    SDL_SetAtomicInt(&T.pages_loaded, 0);
    ctrl(SDL_SCANCODE_RETURN);
    Reader *r = reader();
    REQUIRE(r != first);
    CHECK_INT(SDL_GetAtomicInt(&T.pages_loaded), 0);
    CHECK_INT(r->page_count, first->page_count);
    CHECK(memcmp(r->page_bounds, first->page_bounds, r->page_count * sizeof(*r->page_bounds)) == 0);
    CHECK(memcmp(r->page_top, first->page_top, r->page_count * sizeof(*r->page_top)) == 0);
    CHECK_NEAR(r->doc_h, first->doc_h, 0.0);
    CHECK_INT(current_page(), 4);
    // The labels are its own, still there once the first pane is closed.
    Pane *left = tab()->root->child[0];
    click(left->rect.x + left->rect.w / 2.0f, left->rect.y + left->rect.h / 2.0f);
    REQUIRE(reader() == first);
    ctrl(SDL_SCANCODE_W);
    REQUIRE(reader() == r);
    char label[64];
    reader_book_page(r, current_page(), label, sizeof(label));
    CHECK_STR(label, "2"); // i ii iii 1 [2]
}

TEST(dragging_a_divider_resizes_panes) {
    launch(doc("sample.pdf"));
    ctrl(SDL_SCANCODE_RETURN);
    Pane *root = tab()->root;
    float x = (float)(root->child[0]->rect.x + root->child[0]->rect.w) + 1.0f;
    mouse_move(x, 300);
    CHECK_INT(T.cursor, SDL_SYSTEM_CURSOR_EW_RESIZE);
    drag((SDL_FPoint){ x, 300 }, (SDL_FPoint){ x + 100, 300 });
    CHECK_NEAR(root->ratio, (float)(root->child[0]->rect.w) / (float)(root->rect.w - pane_divider_width(1.0f)), 0.01);
    CHECK_NEAR(root->child[0]->rect.w, 599, 2);
    // Not smaller than PANE_MIN_PX.
    x = (float)(root->child[0]->rect.x + root->child[0]->rect.w) + 1.0f;
    drag((SDL_FPoint){ x, 300 }, (SDL_FPoint){ 900, 300 });
    CHECK_NEAR(root->child[1]->rect.w, PANE_MIN_PX, 2);
}

TEST(panes_too_small_to_share_dont_split) {
    launch(doc("sample.pdf"));
    for (int i = 0; i < 6; i++) ctrl(SDL_SCANCODE_RETURN);
    CHECK_INT(pane_count(tab()->root), 4); // 1000 -> 499 -> 249 -> 124: too small
    for (Pane *p = pane_first_leaf(tab()->root); p; p = pane_next_leaf(p)) CHECK(p->rect.w >= PANE_MIN_PX);
}

// --- Opening files: the open dialog and recent files ---------------------------------------

TEST(open_dialog_lists_folders_then_documents) {
    launch(doc("sample.pdf"));
    // It starts in the document's folder, listing sub/ first, then the
    // documents by name (not notes.dat): sub/ book broken images (epub, pdf)
    // labels sample scans toc wide.
    ctrl(SDL_SCANCODE_O);
    for (int i = 0; i < 9; i++) key(SDL_SCANCODE_DOWN, 0);
    shift(SDL_SCANCODE_RETURN); // in this pane (Enter: a new tab)
    CHECK_STR(tab_name(0), "wide.pdf");
    CHECK_INT(tab_count, 1);
    // Tab / Shift+Tab move too; Up from the top wraps to the bottom.
    ctrl(SDL_SCANCODE_O);
    for (int i = 0; i < 6; i++) key(SDL_SCANCODE_TAB, 0);
    shift(SDL_SCANCODE_TAB);
    shift(SDL_SCANCODE_RETURN);
    CHECK_STR(tab_name(0), "labels.pdf");
    ctrl(SDL_SCANCODE_O);
    key(SDL_SCANCODE_UP, 0);
    shift(SDL_SCANCODE_RETURN);
    CHECK_STR(tab_name(0), "wide.pdf");
}

TEST(open_dialog_filters_and_goes_into_folders) {
    launch(doc("sample.pdf"));
    ctrl(SDL_SCANCODE_O);
    type("SUB"); // case doesn't matter
    shift(SDL_SCANCODE_RETURN); // into sub/ (any Enter goes into a folder)
    shift(SDL_SCANCODE_RETURN); // its only document, in this pane
    CHECK_STR(tab_name(0), "nested.pdf");
    // Ctrl+Backspace goes up a folder; filters match anywhere in the name.
    ctrl(SDL_SCANCODE_O);
    ctrl(SDL_SCANCODE_BACKSPACE);
    type("mpl");
    shift(SDL_SCANCODE_RETURN);
    CHECK_STR(tab_name(0), "sample.pdf");
    // A whole path can be pasted in (after clearing the input a folder at a time).
    ctrl(SDL_SCANCODE_O);
    for (int i = 0; i < 64; i++) key_events(SDL_SCANCODE_BACKSPACE, SDL_KMOD_LCTRL);
    step();
    set_clipboard(doc("book.epub"));
    ctrl(SDL_SCANCODE_V);
    shift(SDL_SCANCODE_RETURN);
    CHECK_STR(tab_name(0), "book.epub");
    CHECK_INT(tab_count, 1);
}

TEST(open_dialog_keeps_the_document_when_a_file_wont_open) {
    launch(doc("sample.pdf"));
    show(3, 0);
    ctrl(SDL_SCANCODE_O);
    type("broken");
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_STR(tab_name(0), "sample.pdf");
    CHECK_INT(current_page(), 3);
    // The dialog stays (with the error) and has the keyboard...
    float y = reader()->scroll_y;
    key(SDL_SCANCODE_PAGEDOWN, 0);
    CHECK_NEAR(reader()->scroll_y, y, 0.01);
    // ...until Esc.
    key(SDL_SCANCODE_ESCAPE, 0);
    key(SDL_SCANCODE_PAGEDOWN, 0);
    CHECK(reader()->scroll_y > y);
}

// Replacing a document whose links were loaded (hovering a link loads its
// page's) frees them without touching freed memory: they used to be
// dropped after the context they belong to.
TEST(opening_another_file_after_hovering_a_link) {
    launch(doc("sample.pdf"));
    SDL_FPoint link = text_point(0, "go to page seven");
    mouse_move(link.x, link.y);
    REQUIRE(reader()->links_loaded[0]);
    ctrl(SDL_SCANCODE_O);
    type("book.epub");
    shift(SDL_SCANCODE_RETURN); // in this pane
    CHECK_STR(tab_name(0), "book.epub");
}

// The system picker (the Flatpak's) offers Markdown only when MuPDF can
// open it, which is since 1.28.
TEST(file_picker_offers_markdown_when_mupdf_opens_it) {
    bool markdown = FZ_VERSION_MAJOR > 1 || FZ_VERSION_MINOR >= 28;
    setenv("READER_FILE_PICKER", "system", 1);
    if (markdown) {
        snprintf(T.pick, sizeof(T.pick), "%s/notes.md", T.out);
        write_text_file(T.pick, "# Notes\n\nSome *Markdown* text.\n");
    }
    launch(doc("sample.pdf"));
    ctrl(SDL_SCANCODE_O);
    step(); // the picker's answer comes back as an event
    CHECK_INT(T.pickers, 1);
    CHECK_CONTAINS(T.picker_filter, "pdf;epub");
    if (markdown) {
        CHECK_CONTAINS(T.picker_filter, ";md");
        CHECK_STR(tab_name(active_tab), "notes.md");
    } else {
        CHECK_LACKS(T.picker_filter, ";md");
        CHECK_STR(tab_name(0), "sample.pdf");
    }
}

// A file opens only as one of the formats the reader means to open, what
// MuPDF finds in it notwithstanding: MuPDF picks a handler by content
// first, so these used to open as HTML, SVG, an image and plain text
// (security audit F1). The open dialog and the system picker don't offer
// those formats either.
TEST(only_the_formats_the_reader_supports_open) {
    const char *html = "<html><body><p>Not a PDF.</p></body></html>\n";
    const char *svg  = "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"100\" height=\"100\">"
                       "<rect width=\"100\" height=\"100\"/></svg>\n";
    write_file(out_file("files/html.pdf"), html);
    write_file(out_file("files/page.html"), html);
    write_file(out_file("files/svg.pdf"), svg);
    write_file(out_file("files/picture.svg"), svg);
    write_file(out_file("files/text.pdf"), "Some plain text.\n");
    write_file(out_file("files/notes.txt"), "Some plain text.\n");
    fz_context *ctx = fz_new_context(nullptr, nullptr, FZ_STORE_DEFAULT);
    fz_pixmap *pix = fz_new_pixmap(ctx, fz_device_rgb(ctx), 8, 8, nullptr, 0);
    fz_clear_pixmap_with_value(ctx, pix, 0x80);
    fz_save_pixmap_as_png(ctx, pix, out_file("files/png.pdf"));
    fz_save_pixmap_as_png(ctx, pix, out_file("files/picture.png"));
    fz_drop_pixmap(ctx, pix);
    fz_drop_context(ctx);
    make_link(out_file("files/sample.pdf"), doc("sample.pdf"));

    static const char *names[] = { "html.pdf", "svg.pdf", "png.pdf", "text.pdf", "page.html",
                                   "picture.svg", "picture.png", "notes.txt", "sample.pdf" };
    static char paths[SDL_arraysize(names)][PATH_MAX];
    for (size_t i = 0; i < SDL_arraysize(names); i++) snprintf(paths[i], PATH_MAX, "%s/files/%s", T.out, names[i]);
    setenv("READER_FILE_PICKER", "system", 1); // for the end
    launch(paths[0], paths[1], paths[2], paths[3], paths[4], paths[5], paths[6], paths[7], paths[8]);
    CHECK_INT(tab_count, 1);
    CHECK_STR(tab_name(0), "sample.pdf");

    // The open dialog's listing (the reader is parked: ui.ctx is free).
    static OpenDialog d;
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s/files/", T.out);
    open_dialog_list_dir(&d, dir);
    char listed[1024] = "";
    for (int i = 0; i < d.entry_count; i++) {
        size_t n = strlen(listed);
        snprintf(listed + n, sizeof(listed) - n, "%s ", d.entries[i].name);
    }
    CHECK_STR(listed, "html.pdf png.pdf sample.pdf svg.pdf text.pdf ");

    ctrl(SDL_SCANCODE_O);
    step();
    CHECK_INT(T.pickers, 1);
    CHECK_STR(T.picker_filter, (FZ_VERSION_MAJOR > 1 || FZ_VERSION_MINOR >= 28) ? "pdf;epub;xps;oxps;cbz;fb2;mobi;md"
                                                                                 : "pdf;epub;xps;oxps;cbz;fb2;mobi");
}

// The glyph MuPDF draws 近 with in `language`. Its Japanese and Chinese
// forms differ, and are different glyphs of the same built-in font.
static int kanji_glyph(fz_context *ctx, fz_font *base, fz_text_language language) {
    fz_font *font = nullptr;
    return fz_encode_character_with_fallback(ctx, base, 0x8FD1, 0, language, &font);
}

TEST(kanji_are_japanese_unless_marked_otherwise) {
    launch(doc("book.epub"));
    // A context without the reader's font hook, for MuPDF's own choices.
    fz_context *plain = fz_new_context(nullptr, nullptr, FZ_STORE_DEFAULT);
    fz_font *base = fz_new_base14_font(plain, "Helvetica");
    int ja   = kanji_glyph(plain, base, FZ_LANG_ja);
    int hans = kanji_glyph(plain, base, FZ_LANG_zh_Hans);
    int hant = kanji_glyph(plain, base, FZ_LANG_zh_Hant);
    int zh   = kanji_glyph(plain, base, FZ_LANG_zh);
    CHECK(ja > 0 && ja != hans && ja != hant);
    fz_drop_font(plain, base);
    fz_drop_context(plain);

    // The interface (the reader is parked: ui.ctx is free): the pixels of
    // text drawn as the sidebar and the tabs draw theirs.
    fz_pixmap *pix[3];
    for (int i = 0; i < 3; i++) {
        pix[i] = fz_new_pixmap(ui.ctx, fz_device_rgb(ui.ctx), 64, 64, nullptr, 0);
        fz_clear_pixmap_with_value(ui.ctx, pix[i], 0xFF);
        fz_device *dev = fz_new_draw_device(ui.ctx, fz_identity, pix[i]);
        if (i == 0) {
            ui_draw_text(dev, "近", -1, 4, 52, 56, 0x000000);
        } else {
            float black[3] = {};
            fz_text *text = fz_new_text(ui.ctx);
            fz_show_string(ui.ctx, text, ui.font, fz_make_matrix(56, 0, 0, -56, 4, 52), "近", 0, 0, FZ_BIDI_LTR,
                           i == 1 ? FZ_LANG_ja : FZ_LANG_zh_Hant);
            fz_fill_text(ui.ctx, dev, text, fz_identity, fz_device_rgb(ui.ctx), black, 1.0f, fz_default_color_params);
            fz_drop_text(ui.ctx, text);
        }
        fz_close_device(ui.ctx, dev);
        fz_drop_device(ui.ctx, dev);
    }
    size_t size = (size_t)pix[0]->stride * 64;
    CHECK(memcmp(pix[0]->samples, pix[1]->samples, size) == 0);
    CHECK(memcmp(pix[0]->samples, pix[2]->samples, size) != 0);
    for (int i = 0; i < 3; i++) fz_drop_pixmap(ui.ctx, pix[i]);

    // Documents: text in no language or a wrong one, and text that says
    // it's Chinese.
    fz_context *ctx = reader()->ctx;
    base = fz_new_base14_font(ctx, "Helvetica");
    CHECK_INT(kanji_glyph(ctx, base, FZ_LANG_UNSET), ja);
    CHECK_INT(kanji_glyph(ctx, base, fz_text_language_from_string("en")), ja);
    CHECK_INT(kanji_glyph(ctx, base, FZ_LANG_zh_Hans), hans);
    CHECK_INT(kanji_glyph(ctx, base, FZ_LANG_zh_Hant), hant);
    fz_drop_font(ctx, base);

    // A document all in plain "zh" keeps MuPDF's choice.
    ctx = fz_new_context(nullptr, nullptr, FZ_STORE_DEFAULT);
    prefer_japanese_kanji(ctx);
    base = fz_new_base14_font(ctx, "Helvetica");
    CHECK_INT(kanji_glyph(ctx, base, FZ_LANG_zh), zh);
    fz_drop_font(ctx, base);
    fz_drop_context(ctx);
}

// The Flatpak's MuPDF is built without what a reader never uses (see the
// manifest; security audit F4): PDF JavaScript, the Office and plain-text
// handlers, and DOCX output. The system's MuPDF (the native build) has
// them all, so there the checks are the other way round. test.sh
// --flatpak defines KAKAPO_TEST_FLATPAK_MUPDF.
TEST(flatpak_mupdf_leaves_out_what_a_reader_never_uses) {
#ifdef KAKAPO_TEST_FLATPAK_MUPDF
    bool trimmed = true;
#else
    bool trimmed = false;
#endif
    fz_context *ctx = fz_new_context(nullptr, nullptr, FZ_STORE_DEFAULT);
    fz_register_document_handlers(ctx);
    CHECK((fz_recognize_document(ctx, "x.docx") == nullptr) == trimmed);
    CHECK((fz_recognize_document(ctx, "x.txt") == nullptr) == trimmed);
    CHECK(fz_recognize_document(ctx, "x.svg") != nullptr); // the Fairytale skin's pictures need SVG

    // JavaScript stays off even when asked for.
    fz_document *d = fz_open_document(ctx, doc("sample.pdf"));
    pdf_document *pdf = pdf_specifics(ctx, d);
    REQUIRE(pdf);
    pdf_enable_js(ctx, pdf);
    CHECK(pdf_js_supported(ctx, pdf) == !trimmed);
    fz_drop_document(ctx, d);

    bool docx = false;
    fz_document_writer *w = nullptr;
    fz_var(docx);
    fz_var(w);
    char out[PATH_MAX];
    snprintf(out, sizeof(out), "%s/out.docx", T.out);
    fz_try(ctx) {
        w = fz_new_document_writer(ctx, out, "docx", nullptr);
        docx = true;
        fz_close_document_writer(ctx, w);
    }
    fz_always(ctx) fz_drop_document_writer(ctx, w);
    fz_catch(ctx) {}
    CHECK(docx == !trimmed);
}

TEST(open_dialog_dims_the_document_behind_it) {
    launch(doc("sample.pdf"));
    uint32_t before = window_bg_color();
    ctrl(SDL_SCANCODE_O);
    uint32_t after = window_bg_color();
    CHECK(after != before);
    CHECK((after & 0xFF) < (before & 0xFF));
    key(SDL_SCANCODE_ESCAPE, 0);
    CHECK(window_bg_color() == before);
}

// The footer names whole shortcuts (not "Shift: this pane"), and they fit
// beside the position in a long list: it's left out when they don't.
TEST(open_dialog_spells_out_the_keys_that_open_a_file) {
    launch(doc("sample.pdf"));
    static OpenDialog d; // (the reader is parked: ui.ctx is free)
    ui_init();
    for (int in_folder = 0; in_folder <= 1; in_folder++) {
        d.in_folder = in_folder; // with nothing selected, as for one of the folder's
        const char *hint = open_dialog_hint(&d);
        CHECK(strstr(hint, in_folder ? "Enter: this pane " : "Enter: new tab ") == hint);
        CHECK(strstr(hint, in_folder ? " Shift+Enter: new tab " : " Shift+Enter: this pane "));
        CHECK(strstr(hint, " Ctrl+Enter: split right "));
        CHECK(strstr(hint, " Ctrl+Shift+Enter: split down"));
        float room = OPEN_MAX_WIDTH_PX - ui_text_width("1000 of 1000", -1, OPEN_FONT_PX) - 60.0f;
        CHECK(ui_text_width(hint, -1, OPEN_FONT_PX * 0.85f) < room);
    }
}

TEST(ctrl_p_quick_opens_recently_read_files) {
    launch(doc("sample.pdf"));
    show(5, 0);
    ctrl(SDL_SCANCODE_O);
    type("labels");
    shift(SDL_SCANCODE_RETURN);
    CHECK_STR(tab_name(0), "labels.pdf");
    // The list leaves out the document already here: just sample.pdf.
    ctrl(SDL_SCANCODE_P);
    shift(SDL_SCANCODE_RETURN);
    CHECK_STR(tab_name(0), "sample.pdf");
    CHECK_INT(current_page(), 5); // where it was left
    CHECK_INT(tab_count, 1); // in this pane, with Shift
    // Typing filters it; nothing matching, Enter does nothing.
    ctrl(SDL_SCANCODE_P);
    type("zzz");
    shift(SDL_SCANCODE_RETURN);
    key(SDL_SCANCODE_ESCAPE, 0);
    CHECK_STR(tab_name(0), "sample.pdf");
    // Ctrl+P in the dialog switches to folders and back.
    ctrl(SDL_SCANCODE_P);
    ctrl(SDL_SCANCODE_P); // folders
    type("wide");
    shift(SDL_SCANCODE_RETURN);
    CHECK_STR(tab_name(0), "wide.pdf");
    ctrl(SDL_SCANCODE_O);
    ctrl(SDL_SCANCODE_P); // recent: wide is here, so sample, labels
    type("lab");
    shift(SDL_SCANCODE_RETURN);
    CHECK_STR(tab_name(0), "labels.pdf");
    // Ctrl+R no longer does it (kept free for later): Enter opens nothing.
    ctrl(SDL_SCANCODE_R);
    shift(SDL_SCANCODE_RETURN);
    CHECK_STR(tab_name(0), "labels.pdf");
    // Ctrl+Shift+P is still the command palette, where it's "Quick open".
    key(SDL_SCANCODE_P, SDL_KMOD_LCTRL | SDL_KMOD_LSHIFT);
    CHECK(palette.open);
    type("quick open");
    key(SDL_SCANCODE_RETURN, 0);
    CHECK(!palette.open);
    key(SDL_SCANCODE_RETURN, 0); // the newest other file, wide, in a new tab
    CHECK_INT(tab_count, 2);
    CHECK_STR(tab_name(1), "wide.pdf");
    CHECK_STR(tab_name(0), "labels.pdf");
}

// The middle of a row of the open dialog's list (0: the first shown).
static SDL_FPoint open_dialog_row(int row) {
    int w, h;
    output_size(&w, &h);
    OpenDialogLayout l = open_dialog_layout(false, w, h, 1.0f);
    return (SDL_FPoint){ (float)l.panel.x + 60, (float)l.panel.y + l.list_y + ((float)row + 0.5f) * l.row_h };
}

TEST(open_dialog_works_with_the_mouse) {
    launch(doc("sample.pdf"));
    // Hovering shades the match, fainter than the selected one, but
    // doesn't select it: Enter still opens the first.
    ctrl(SDL_SCANCODE_O);
    type(".pdf"); // broken images labels sample scans toc wide
    SDL_FPoint p = open_dialog_row(2);
    SDL_FPoint first = open_dialog_row(0);
    CHECK(pixel(p.x + 400, p.y) == THEME_LIGHT.panel);
    mouse_move(p.x, p.y);
    CHECK(pixel(p.x + 400, p.y) != THEME_LIGHT.panel);
    CHECK(pixel(p.x + 400, p.y) != THEME_LIGHT.selected);
    CHECK(pixel(first.x + 400, first.y) == THEME_LIGHT.selected);
    mouse_move(5, p.y);
    CHECK(pixel(p.x + 400, p.y) == THEME_LIGHT.panel);
    key(SDL_SCANCODE_ESCAPE, 0);
    ctrl(SDL_SCANCODE_O);
    type("a"); // images.epub images.pdf labels sample scans
    p = open_dialog_row(4);
    mouse_move(p.x, p.y);
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_INT(tab_count, 2);
    CHECK(strncmp(tab_name(1), "images", 6) == 0);
    // A click opens the file in a new tab, as Enter does...
    ctrl(SDL_SCANCODE_O);
    type("labels");
    click_at(open_dialog_row(0));
    CHECK_INT(tab_count, 3);
    CHECK_STR(tab_name(2), "labels.pdf");
    // ...and the same with Shift (this pane) and Ctrl (a split).
    ctrl(SDL_SCANCODE_O);
    type("wide");
    T.mods = SDL_KMOD_LSHIFT;
    click_at(open_dialog_row(0));
    T.mods = 0;
    CHECK_INT(tab_count, 3);
    CHECK_STR(tab_name(2), "wide.pdf");
    ctrl(SDL_SCANCODE_O);
    type("toc");
    T.mods = SDL_KMOD_LCTRL;
    click_at(open_dialog_row(0));
    T.mods = 0;
    CHECK_INT(tab_count, 3);
    CHECK_INT(pane_count(tab()->root), 2);
    CHECK_STR(reader()->path, doc("toc.pdf"));
    // Clicks in the dialog but off the matches, and other buttons, do
    // nothing: the dialog stays.
    ctrl(SDL_SCANCODE_O);
    type("sample");
    p = open_dialog_row(0);
    click_at(open_dialog_row(1));
    click_at(open_dialog_row(-1));
    right_click(p.x, p.y);
    middle_click(p.x, p.y);
    CHECK_INT(tab_count, 3);
    click_at(p);
    CHECK_INT(tab_count, 4);
    CHECK_STR(tab_name(3), "sample.pdf");
    // A folder is gone into, once: a double click doesn't open what's then
    // under the mouse.
    ctrl(SDL_SCANCODE_O);
    double_click(open_dialog_row(0)); // sub/
    CHECK_INT(tab_count, 4);
    click_at(open_dialog_row(0)); // its only document
    CHECK_INT(tab_count, 5);
    CHECK_STR(tab_name(4), "nested.pdf");
    // In a scrolled list (12 rows fit), it's the file shown there that opens.
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s", out_file("long"));
    REQUIRE(mkdir(dir, 0755) == 0);
    for (int i = 0; i < 20; i++) {
        char link[PATH_MAX + 16];
        snprintf(link, sizeof(link), "%s/f%02d.pdf", dir, i);
        make_link(link, doc("sample.pdf"));
    }
    ctrl(SDL_SCANCODE_O);
    for (int i = 0; i < 64; i++) key_events(SDL_SCANCODE_BACKSPACE, SDL_KMOD_LCTRL);
    step();
    set_clipboard(dir);
    ctrl(SDL_SCANCODE_V);
    type("/");
    key(SDL_SCANCODE_UP, 0); // the last, f19, at the bottom: f08 is at the top
    click_at(open_dialog_row(1));
    CHECK_INT(tab_count, 6);
    CHECK_STR(tab_name(5), "f09.pdf");
    // The wheel scrolls the list (3 rows a notch, also in small steps, as
    // a touchpad's), not the document, and stops at the ends.
    show(3, 0);
    float y = reader()->scroll_y;
    ctrl(SDL_SCANCODE_O); // in long/ still
    p = open_dialog_row(1);
    wheel(p.x, p.y, 0, -1);
    for (int i = 0; i < 4; i++) wheel(p.x, p.y, 0, -0.25f);
    CHECK_NEAR(reader()->scroll_y, y, 0.01);
    click_at(p);
    CHECK_INT(tab_count, 7);
    CHECK_STR(tab_name(6), "f07.pdf");
    ctrl(SDL_SCANCODE_O);
    wheel(p.x, p.y, 0, -50);
    wheel(p.x, p.y, 0, 1);
    click_at(p); // f08 was at the top, then f05
    CHECK_STR(tab_name(7), "f06.pdf");
}

TEST(a_click_outside_the_open_dialog_closes_it) {
    launch(doc("sample.pdf"));
    uint32_t before = window_bg_color();
    PaneGeometry g = geometry();
    SDL_FPoint outside = { (float)g.view.x + 20, (float)(g.view.y + g.view.h) - 20 };
    ctrl(SDL_SCANCODE_O);
    CHECK(window_bg_color() != before);
    click_at(outside);
    CHECK(window_bg_color() == before);
    CHECK(!reader()->has_selection);
    CHECK_INT(tab_count, 1);
    key(SDL_SCANCODE_PAGEDOWN, 0); // the document has the keyboard again
    CHECK(reader()->scroll_y > 0);
    ctrl(SDL_SCANCODE_P);
    CHECK(window_bg_color() != before);
    click_at(outside);
    CHECK(window_bg_color() == before);
}

// With no document behind it, there's nothing to go back to: a click
// outside doesn't quit, as Esc does.
TEST(a_click_outside_the_first_open_dialog_does_not_quit) {
    launch(nullptr);
    int w, h;
    output_size(&w, &h);
    click(20, (float)h - 20);
    REQUIRE(tab_count == 1);
    for (int i = 0; i < 64; i++) key_events(SDL_SCANCODE_BACKSPACE, SDL_KMOD_LCTRL);
    step();
    type(doc("sample.pdf")); // the dialog is still there
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_STR(tab_name(0), "sample.pdf");
}

// What d (a dialog of the test's own) lists for `query`: the names, in order.
static const char *quick_open_names(OpenDialog *d, const char *query) {
    static char out[4096];
    size_t n = 0;
    out[0] = 0;
    open_dialog_set_input(d, query);
    for (int i = 0; i < d->match_count; i++) {
        n += (size_t)snprintf(out + n, sizeof(out) - n, "%s|", strrchr(d->recent_shown[d->matches[i]], '/') + 1);
    }
    return out;
}

// Typing in quick open: words in any order, the best match first.
TEST(quick_open_matches_words_in_any_order) {
    launch(doc("sample.pdf"));
    static OpenDialog d; // (the reader is parked: ui.ctx is free)
    static const char *paths[] = {
        "/b/maths/Particle Physics.pdf",
        "/b/art/Birds of New Zealand.epub",
        "/b/Knuth - The Art of Computer Programming.pdf",
        "/b/1998knuth_tex.pdf",
        "/b/open_dialog.pdf",
    };
    open_dialog_set_recent(&d, paths, nullptr, SDL_arraysize(paths));
    open_dialog_begin_recent(&d, "", false, false);
    const char *all = "Particle Physics.pdf|Birds of New Zealand.epub|Knuth - The Art of Computer Programming.pdf|"
                      "1998knuth_tex.pdf|open_dialog.pdf|";
    CHECK_STR(quick_open_names(&d, ""), all);
    CHECK_STR(quick_open_names(&d, "  "), all);
    CHECK_STR(quick_open_names(&d, "art KNUTH"), "Knuth - The Art of Computer Programming.pdf|");
    // A word, then inside one, then in the folder's name.
    CHECK_STR(quick_open_names(&d, "art"),
              "Knuth - The Art of Computer Programming.pdf|Particle Physics.pdf|Birds of New Zealand.epub|");
    CHECK_STR(quick_open_names(&d, "knuth"), "Knuth - The Art of Computer Programming.pdf|1998knuth_tex.pdf|");
    CHECK_STR(quick_open_names(&d, "art/birds of"), "Birds of New Zealand.epub|");
    // Words' first letters, and letters left out.
    CHECK_STR(quick_open_names(&d, "bonz"), "Birds of New Zealand.epub|");
    CHECK_STR(quick_open_names(&d, "opdlg"), "open_dialog.pdf|");
    CHECK_STR(quick_open_names(&d, "knuth zebra"), "");
    // In a folder's tab its documents go first, but not when they only
    // match loosely and another has just what's typed.
    static const char *in_folder[] = { "/f/The Old Cat.pdf", "/f/x/my birds.pdf", "/b/toc.pdf", "/b/Birds.pdf" };
    static const char *shown[]     = { "f/The Old Cat.pdf",  "f/x/my birds.pdf",  "/b/toc.pdf", "/b/Birds.pdf" };
    open_dialog_set_recent(&d, in_folder, shown, 4);
    d.folder_count = 2;
    open_dialog_begin_recent(&d, "", true, false);
    CHECK_STR(quick_open_names(&d, "birds"), "my birds.pdf|Birds.pdf|");
    CHECK_STR(quick_open_names(&d, "toc"), "toc.pdf|The Old Cat.pdf|");
    CHECK_STR(quick_open_names(&d, "f/"), ""); // the folder itself isn't matched
    CHECK_STR(quick_open_names(&d, "x/"), "my birds.pdf|");
    open_dialog_toggle_only_folder(&d);
    CHECK_STR(quick_open_names(&d, "toc"), "The Old Cat.pdf|");
}

TEST(quick_open_works_with_the_mouse) {
    launch(doc("sample.pdf"));
    ctrl(SDL_SCANCODE_O);
    type("labels");
    shift(SDL_SCANCODE_RETURN);
    ctrl(SDL_SCANCODE_O);
    type("wide");
    shift(SDL_SCANCODE_RETURN);
    // Newest first, without the document here: labels, sample.
    ctrl(SDL_SCANCODE_P);
    SDL_FPoint p = open_dialog_row(1);
    mouse_move(p.x, p.y);
    key(SDL_SCANCODE_RETURN, 0); // hovering sample didn't select it
    CHECK_INT(tab_count, 2);
    CHECK_STR(tab_name(1), "labels.pdf");
    ctrl(SDL_SCANCODE_W);
    ctrl(SDL_SCANCODE_P);
    click_at(p);
    CHECK_INT(tab_count, 2);
    CHECK_STR(tab_name(1), "sample.pdf");
}

// --- What's kept between runs ----------------------------------------------------------------

TEST(session_restores_tabs_panes_and_places) {
    if (T.phase == 0) {
        launch(doc("sample.pdf"), doc("labels.pdf"), doc("book.epub"));
        alt(SDL_SCANCODE_1);
        type("+++");
        click_rect(toolbar().page_box);
        type("8");
        key(SDL_SCANCODE_RETURN, 0);
        key(SDL_SCANCODE_F12, 0);
        alt(SDL_SCANCODE_2);
        ctrl(SDL_SCANCODE_RETURN);
        alt(SDL_SCANCODE_1);
        SDL_SetWindowSize(window(), 800, 600);
        step();
        quit();
        const char *session = read_file(session_file());
        CHECK_CONTAINS(session, "window 800 600 0\n");
        CHECK_CONTAINS(session, "active 0\n");
        CHECK_CONTAINS(session, "tab split v 0.5000 focus=1\n");
        next_phase();
    }
    launch();
    CHECK_INT(tab_count, 3);
    CHECK_INT(active_tab, 0);
    CHECK_STR(tab_name(0), "sample.pdf");
    CHECK_STR(tab_name(1), "labels.pdf");
    CHECK_STR(tab_name(2), "book.epub");
    // Only the active tab's document is open, until another is shown.
    CHECK(!tabs[1].root->child[0]->reader->doc && !tabs[1].root->child[1]->reader->doc);
    CHECK(!tabs[2].focus->reader->doc);
    Reader *r = reader();
    CHECK_INT(zoom_percent(r->zoom), 150);
    CHECK_INT(current_page(), 7);
    CHECK(r->sidebar_open);
    CHECK_INT(pane_count(tabs[1].root), 2);
    CHECK_INT(tabs[1].root->split, SPLIT_V);
    CHECK(tabs[1].focus == tabs[1].root->child[1]);
    int w, h;
    SDL_GetWindowSize(window(), &w, &h);
    CHECK_INT(w, 800);
    CHECK_INT(h, 600);
    // The recently-used order too: Ctrl+Tab goes to labels.
    ctrl_tab(1);
    CHECK_INT(active_tab, 1);
    CHECK(tabs[1].root->child[0]->reader->doc && tabs[1].root->child[1]->reader->doc); // both panes
    CHECK(!tabs[2].focus->reader->doc);
}

// A tab from the session that's never looked at is saved as it was, and
// opens where the session says (the file may be open in two tabs, at
// different places), with the book page numbering from the history. A file
// that's there but can't be opened is found out when its tab is shown.
TEST(session_tabs_open_when_first_shown) {
    char text[PATH_MAX * 5], unseen[PATH_MAX + 64];
    snprintf(unseen, sizeof(unseen), "tab 150 5 10.00 306.00 sidebar=1 %s\n", doc("sample.pdf"));
    if (T.phase == 0) {
        size_t n = (size_t)snprintf(text, sizeof(text), "window %d %d 0\nactive 0\ntab 100 0 0.00 306.00 sidebar=0 %s\n%s",
                                    WINDOW_W, WINDOW_H, doc("labels.pdf"), unseen);
        snprintf(text + n, sizeof(text) - n, "tab 100 0 0.00 306.00 sidebar=0 %s\n", doc("broken.pdf"));
        write_file(session_file(), text);
        snprintf(text, sizeof(text), "file 1 100 2 0.00 306.00 sidebar=0 book=-3 %s\n", doc("sample.pdf"));
        write_file(history_file(), text);
        launch();
        CHECK_INT(tab_count, 3);
        CHECK(reader()->doc);
        quit();
        CHECK_CONTAINS(read_file(session_file()), unseen);
        CHECK_CONTAINS(read_file(history_file()), "file 1 100 2 0.00 306.00 sidebar=0 book=-3 "); // not read since
        next_phase();
    }
    if (T.phase == 1) {
        launch();
        CHECK(!tabs[1].focus->reader->doc);
        char label[64];
        tab_label(tabs[2].focus->reader, label, sizeof(label));
        CHECK_STR(label, "broken.pdf");
        alt(SDL_SCANCODE_2);
        CHECK(reader()->doc);
        CHECK_INT(current_page(), 5);
        CHECK_INT(zoom_percent(reader()->zoom), 150);
        CHECK(reader()->sidebar_open);
        CHECK(reader()->has_book_offset);
        CHECK_INT(reader()->book_offset, -3);
        alt(SDL_SCANCODE_3);
        CHECK(reader()->missing);
        CHECK_STR(window_title(), "Missing: broken.pdf");
        alt(SDL_SCANCODE_1);
        quit();
        next_phase();
    }
    // A file on the command line that's in a tab not opened yet: that tab.
    launch(doc("sample.pdf"));
    CHECK_INT(tab_count, 3);
    CHECK_INT(active_tab, 1);
    CHECK(reader()->doc);
    CHECK_INT(current_page(), 5);
    CHECK(!tabs[0].focus->reader->doc); // the session's active tab, not shown
}

// The session and history are saved a moment after each change, not only
// on quit, so a crash or power cut doesn't lose them.
TEST(places_are_saved_while_reading_and_survive_a_crash) {
    if (T.phase == 0) {
        launch(doc("sample.pdf"), doc("labels.pdf"));
        alt(SDL_SCANCODE_1);
        click_rect(toolbar().page_box);
        type("8");
        key(SDL_SCANCODE_RETURN, 0);
        type("+");
        alt(SDL_SCANCODE_2);
        wait_ms((int)SAVE_AFTER_MS + 1000);
        const char *session = read_file(session_file());
        CHECK_CONTAINS(session, "active 1\n");
        CHECK_CONTAINS(session, "tab 110 7 ");
        CHECK_CONTAINS(read_file(history_file()), " 110 7 ");
        restart(); // without quitting
    }
    launch();
    CHECK_INT(tab_count, 2);
    CHECK_INT(active_tab, 1);
    CHECK_STR(tab_name(0), "sample.pdf");
    alt(SDL_SCANCODE_1);
    const Reader *r = reader();
    CHECK_INT(reader_current_page(r), 7);
    CHECK_INT(zoom_percent(r->zoom), 110);
}

// The inode of a file (a save makes a new file and renames it over the
// old one), or 0 if there's none.
static ino_t file_inode(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 ? st.st_ino : 0;
}

TEST(saving_while_reading_skips_files_that_havent_changed) {
    launch(doc("sample.pdf"));
    key(SDL_SCANCODE_PAGEDOWN, 0);
    wait_ms((int)SAVE_AFTER_MS + 1000);
    ino_t session = file_inode(session_file()), history = file_inode(history_file());
    REQUIRE(session != 0 && history != 0);
    // Events that change nothing that's saved.
    mouse_move(300, 300);
    mouse_move(400, 350);
    wait_ms((int)SAVE_AFTER_MS + 1000);
    CHECK(file_inode(session_file()) == session);
    CHECK(file_inode(history_file()) == history);
    // A change is saved again.
    key(SDL_SCANCODE_PAGEDOWN, 0);
    wait_ms((int)SAVE_AFTER_MS + 1000);
    CHECK(file_inode(session_file()) != session);
    CHECK(file_inode(history_file()) != history);
}

// Files edited by hand (or on Windows): "\r\n" line ends, paths with
// spaces, extra spaces, and damaged lines, which are skipped.
TEST(hand_edited_session_history_and_settings_files_are_read) {
    const char *spaced = out_file("my books/a  b.pdf"); // two spaces
    make_link(spaced, doc("sample.pdf"));
    char text[PATH_MAX * 8];
    snprintf(text, sizeof(text),
             "# edited by hand\r\n"
             "window 700 500 0\r\n"
             "active 3\r\n"
             "mru 3 1 2\r\n"
             "tab 100 2x 0.00 306.00 sidebar=0 %s\r\n"    // damaged: tab 0 is skipped
             "tab 100 0 0.00 306.00 sidebar=0 %s\r\n"     // 1: labels
             "tab split h 0.3000 focus=1\r\n"             // 2: a split
             "pane 100 1 0.00 306.00 sidebar=0 %s\r\n"
             "pane 100 2 0.00 306.00 %s\r\n"              // no sidebar=, as saved by old versions
             "tab  150   3 10.00 306.00  sidebar=1  %s\r\n", // 3: the spaced path
             doc("sample.pdf"), doc("labels.pdf"), doc("sample.pdf"), doc("labels.pdf"), spaced);
    write_file(session_file(), text);
    snprintf(text, sizeof(text),
             "file 2000 125 nan 0.00 0.00 sidebar=0 %s\r\n"        // damaged, though the most recent
             "file 1000 200 2 0.00 0.00 sidebar=1 book=-3 %s\r\n",
             doc("wide.pdf"), doc("wide.pdf"));
    write_file(history_file(), text);
    write_file(settings_file(), "interface_theme dark\r\ndocument_theme light\r\nskin nonsense\r\n");

    launch(doc("wide.pdf"));
    CHECK(theme.dark);
    CHECK(!doc_theme.dark);
    CHECK_INT(theme_skin, SKIN_DEFAULT); // the unknown one is ignored
    CHECK_INT(tab_count, 4);
    int w, h;
    SDL_GetWindowSize(window(), &w, &h);
    CHECK_INT(w, 700);
    CHECK_INT(h, 500);

    // wide.pdf, from the history's good line.
    CHECK_STR(tab_name(active_tab), "wide.pdf");
    CHECK_INT(current_page(), 2);
    CHECK_INT(zoom_percent(reader()->zoom), 200);
    CHECK(reader()->sidebar_open);
    CHECK(reader()->has_book_offset);
    CHECK_INT(reader()->book_offset, -3);

    CHECK_STR(tab_name(0), "labels.pdf");
    CHECK_INT(pane_count(tabs[1].root), 2);
    CHECK_INT(tabs[1].root->split, SPLIT_H);
    CHECK(tabs[1].focus == tabs[1].root->child[1]);
    alt(SDL_SCANCODE_2);
    CHECK_STR(reader()->path, doc("labels.pdf"));
    CHECK_INT(current_page(), 2);

    alt(SDL_SCANCODE_3);
    CHECK_STR(tab_name(2), "a  b.pdf");
    CHECK_STR(reader()->path, spaced);
    CHECK(!reader()->missing);
    CHECK_INT(current_page(), 3);
    CHECK_INT(zoom_percent(reader()->zoom), 150);
    CHECK(reader()->sidebar_open);
}

// --- Documents missing at startup ------------------------------------------------
//
// A file in the session that can't be opened (on a drive that isn't
// plugged in) keeps its tab or pane, as a missing one, until it opens again.

// drive/sample.pdf in the test's folder: a file on a drive that isn't
// plugged in until plug_in_drive().
static const char *drive_doc(void) { return out_file("drive/sample.pdf"); }
static void plug_in_drive(void)    { make_link(drive_doc(), doc("sample.pdf")); }

// The session line the missing document is saved with (and written back as).
static const char *missing_line(const char *what) {
    static char line[PATH_MAX + 64];
    snprintf(line, sizeof(line), "%s 150 5 10.00 306.00 sidebar=1 %s\n", what, drive_doc());
    return line;
}

// A session of two tabs: labels.pdf, and the missing drive/sample.pdf
// (at page 6, 150%, with its sidebar open). Tab `active` is active.
static void write_session_with_a_missing_tab(int active) {
    char text[PATH_MAX * 3];
    snprintf(text, sizeof(text), "window %d %d 0\nactive %d\ntab 100 0 0.00 306.00 sidebar=0 %s\n%s",
             WINDOW_W, WINDOW_H, active, doc("labels.pdf"), missing_line("tab"));
    write_file(session_file(), text);
}

// The missing document opened, where it was left.
#define CHECK_BACK_WHERE_IT_WAS() \
    do { \
        CHECK(!reader()->missing); \
        CHECK(reader()->doc != nullptr); \
        CHECK_INT(current_page(), 5); \
        CHECK_INT(zoom_percent(reader()->zoom), 150); \
        CHECK(reader()->sidebar_open); \
        CHECK_STR(window_title(), "sample.pdf"); \
    } while (0)

TEST(a_file_missing_at_startup_keeps_its_tab_until_ctrl_r_opens_it) {
    if (T.phase == 0) {
        write_session_with_a_missing_tab(1);
        launch();
        CHECK_INT(tab_count, 2);
        CHECK_INT(active_tab, 1);
        CHECK(reader()->missing);
        CHECK(reader()->doc == nullptr);
        CHECK_STR(tab_name(1), "sample.pdf");
        CHECK_STR(window_title(), "Missing: sample.pdf");
        // The pane says so (a box over the window's background).
        PaneGeometry g = geometry();
        CHECK(pixel((float)(g.view.x + g.view.w / 2), (float)(g.view.y + g.view.h / 3)) != theme.window_bg);
        CHECK_COLOR((float)(g.view.x + 3), (float)(g.view.y + g.view.h / 3), theme.window_bg);
        // Still not there: trying again, or going away and back, changes nothing.
        ctrl(SDL_SCANCODE_R);
        CHECK(reader()->missing);
        CHECK_INT(T.pickers, 0); // (no file picker: see a_file_lent_until_logout_is_chosen_again_with_ctrl_r)
        alt(SDL_SCANCODE_1);
        alt(SDL_SCANCODE_2);
        CHECK(reader()->missing);
        // And it's saved as it was.
        quit();
        const char *session = read_file(session_file());
        CHECK_CONTAINS(session, missing_line("tab"));
        CHECK_CONTAINS(session, "active 1\n");
        next_phase();
    }
    // Restarted, still without the drive: still kept.
    launch();
    CHECK_INT(tab_count, 2);
    CHECK_INT(active_tab, 1);
    CHECK(reader()->missing);
    plug_in_drive();
    ctrl(SDL_SCANCODE_R);
    CHECK_BACK_WHERE_IT_WAS();
}

TEST(switching_to_a_missing_tab_tries_it_again) {
    write_session_with_a_missing_tab(0);
    launch();
    CHECK_INT(active_tab, 0);
    CHECK(tabs[1].focus->reader->missing);
    CHECK_STR(tab_name(1), "sample.pdf");
    char label[64]; // already said in the tab bar, before it's shown
    tab_label(tabs[1].focus->reader, label, sizeof(label));
    CHECK_STR(label, "Missing: sample.pdf");
    plug_in_drive();
    alt(SDL_SCANCODE_2);
    CHECK_BACK_WHERE_IT_WAS();
}

TEST(a_missing_pane_keeps_its_place_in_a_split_until_f5_opens_it) {
    if (T.phase == 0) {
        char text[PATH_MAX * 3];
        snprintf(text, sizeof(text), "window %d %d 0\ntab split v 0.3000 focus=1\npane 100 0 0.00 306.00 sidebar=0 %s\n%s",
                 WINDOW_W, WINDOW_H, doc("labels.pdf"), missing_line("pane"));
        write_file(session_file(), text);
        launch();
        CHECK_INT(tab_count, 1);
        CHECK_INT(pane_count(tab()->root), 2);
        CHECK_INT(tab()->root->split, SPLIT_V);
        CHECK(tab()->focus == tab()->root->child[1]);
        CHECK(reader()->missing);
        CHECK(tab()->root->child[0]->reader->doc != nullptr);
        quit();
        const char *session = read_file(session_file());
        CHECK_CONTAINS(session, "tab split v 0.3000 focus=1\n");
        CHECK_CONTAINS(session, missing_line("pane"));
        next_phase();
    }
    launch();
    CHECK_INT(pane_count(tab()->root), 2);
    CHECK(reader()->missing);
    plug_in_drive();
    key(SDL_SCANCODE_F5, 0);
    CHECK_BACK_WHERE_IT_WAS();
    CHECK_INT(pane_count(tab()->root), 2);
}

TEST(a_missing_tab_closes_with_ctrl_w) {
    write_session_with_a_missing_tab(1);
    launch();
    // Cancelling the open dialog closes the blank tab the reader starts
    // with, not a missing one.
    ctrl(SDL_SCANCODE_O);
    key(SDL_SCANCODE_ESCAPE, 0);
    CHECK_INT(tab_count, 2);
    CHECK(reader()->missing);
    ctrl(SDL_SCANCODE_W);
    CHECK_INT(tab_count, 1);
    CHECK_STR(tab_name(0), "labels.pdf");
    // Ctrl+Shift+T brings it back, still missing.
    key(SDL_SCANCODE_T, SDL_KMOD_LCTRL | SDL_KMOD_LSHIFT);
    CHECK_INT(tab_count, 2);
    CHECK(reader()->missing);
    ctrl(SDL_SCANCODE_W);
    quit();
    CHECK_LACKS(read_file(session_file()), "drive/");
}

// In a Flatpak, a file opened from the file manager (flatpak run
// --file-forwarding) is lent to the reader through the document portal
// until logout: then its /run/user/<uid>/doc/<id>/ path is gone, though
// the file is still there. Its tab comes back missing, the note names the
// real file (the history recorded it), and Ctrl+R opens the file picker in
// its folder: choosing it brings the tab back where it was, under its new
// portal path. Portal files are stood in for by files with the portal's
// xattr.

// A copy of sample.pdf at `path` as the document portal shows it, lent
// from `host`.
static void make_portal_file(const char *path, const char *host) {
    write_file(path, "");
    FILE *in = fopen(doc("sample.pdf"), "rb"), *out = fopen(path, "wb");
    REQUIRE(in && out);
    char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) fwrite(buf, 1, n, out);
    fclose(in);
    fclose(out);
    REQUIRE(setxattr(path, "user.document-portal.host-path", host, strlen(host), 0) == 0);
}

TEST(a_file_lent_until_logout_is_chosen_again_with_ctrl_r) {
    setenv("READER_FILE_PICKER", "system", 1);
    char host[PATH_MAX], folder[PATH_MAX], old_path[PATH_MAX], new_path[PATH_MAX];
    snprintf(host, sizeof(host), "%s", out_file("home/sample.pdf"));
    snprintf(folder, sizeof(folder), "%s", out_file("home/"));
    snprintf(old_path, sizeof(old_path), "%s", out_file("doc/1111/sample.pdf")); // gone at logout
    snprintf(new_path, sizeof(new_path), "%s", out_file("doc/2222/sample.pdf")); // lent again
    make_portal_file(new_path, host);
    char text[PATH_MAX * 3];
    snprintf(text, sizeof(text), "window %d %d 0\nactive 0\ntab 150 5 10.00 306.00 sidebar=1 %s\n",
             WINDOW_W, WINDOW_H, old_path);
    write_file(session_file(), text);
    snprintf(text, sizeof(text), "file 1 150 5 10.00 306.00 sidebar=1 %s\nhost %s\n", old_path, host);
    write_file(history_file(), text);

    launch();
    CHECK(reader()->missing);
    CHECK_STR(history_host(reader()->path), host); // what the note shows
    // Cancel: still missing.
    ctrl(SDL_SCANCODE_R);
    step(); // the picker's answer comes back as an event
    CHECK_INT(T.pickers, 1);
    CHECK_STR(T.picker_folder, folder);
    CHECK(!T.picker_many); // just that file
    CHECK_INT(tab_count, 1);
    CHECK(reader()->missing);
    // Another file opens as usual, in a new tab.
    snprintf(T.pick, sizeof(T.pick), "%s", doc("labels.pdf"));
    ctrl(SDL_SCANCODE_R);
    step();
    CHECK_INT(T.pickers, 2);
    CHECK_INT(tab_count, 2);
    CHECK_STR(tab_name(1), "labels.pdf");
    CHECK(tabs[0].focus->reader->missing);
    // The file itself comes back in its tab, where it was.
    alt(SDL_SCANCODE_1);
    snprintf(T.pick, sizeof(T.pick), "%s", new_path);
    key(SDL_SCANCODE_F5, 0);
    step();
    CHECK_INT(T.pickers, 3);
    CHECK_INT(tab_count, 2);
    CHECK_INT(active_tab, 0);
    CHECK_BACK_WHERE_IT_WAS();
    CHECK_STR(reader()->path, new_path);
    // Saved under its new path, and the history's entry moved to it.
    quit();
    CHECK_CONTAINS(read_file(session_file()), new_path);
    CHECK_LACKS(read_file(session_file()), old_path);
    const char *history_text = read_file(history_file());
    CHECK_CONTAINS(history_text, new_path);
    CHECK_LACKS(history_text, old_path);
}

// --- Reloading a changed file (Ctrl+R, F5) -----------------------------------------

// rebuilt.pdf in the test's folder, a link to `target`: changing the
// target is the file being rebuilt.
static const char *rebuilt_doc(void) { return out_file("rebuilt.pdf"); }
static void rebuild_as(const char *target) { make_link(rebuilt_doc(), doc(target)); }

TEST(ctrl_r_and_f5_reload_a_changed_file_where_it_was) {
    rebuild_as("sample.pdf");
    launch(rebuilt_doc());
    type("++");
    key(SDL_SCANCODE_F12, 0);
    ctrl(SDL_SCANCODE_F);
    type("zebra");
    click_rect(toolbar().page_box);
    type("6");
    key(SDL_SCANCODE_RETURN, 0);
    Reader *r = reader();
    CHECK_INT(r->page_count, 12);
    CHECK_INT(current_page(), 5);
    int back = r->back_count;
    CHECK(back > 0);
    const fz_document *before = r->doc;

    rebuild_as("labels.pdf"); // 8 pages
    ctrl(SDL_SCANCODE_R);
    CHECK(r->doc != nullptr && r->doc != before);
    CHECK(!r->missing);
    CHECK_INT(r->page_count, 8);
    CHECK_INT(current_page(), 5);
    CHECK_INT(zoom_percent(r->zoom), 125);
    CHECK(r->sidebar_open);
    CHECK_STR(r->search.query, "zebra");
    CHECK_INT(r->back_count, back);
    CHECK_STR(window_title(), "rebuilt.pdf");

    // F5 too. The search runs again in the new text, without moving the view.
    rebuild_as("sample.pdf");
    key(SDL_SCANCODE_F5, 0);
    CHECK_INT(r->page_count, 12);
    for (int k = 0; k < 50 && search_scanning(r); k++) step();
    CHECK_INT(r->search.hit_count, 3);
    CHECK_INT(current_page(), 5);

    // Gone (or half written): the open copy stays.
    before = r->doc;
    unlink(rebuilt_doc());
    ctrl(SDL_SCANCODE_R);
    CHECK(r->doc == before);
    CHECK(!r->missing);
    CHECK_INT(r->page_count, 12);
    CHECK_INT(current_page(), 5);
}

TEST(reloading_a_file_reloads_every_pane_showing_it) {
    rebuild_as("sample.pdf");
    launch(rebuilt_doc(), doc("labels.pdf"));
    alt(SDL_SCANCODE_1);
    ctrl(SDL_SCANCODE_RETURN); // a second pane of it
    CHECK_INT(pane_count(tab()->root), 2);
    const fz_document *other = tabs[1].focus->reader->doc;

    rebuild_as("wide.pdf"); // 3 pages
    ctrl(SDL_SCANCODE_R);
    for (Pane *p = pane_first_leaf(tab()->root); p; p = pane_next_leaf(p)) CHECK_INT(p->reader->page_count, 3);
    CHECK(tabs[1].focus->reader->doc == other); // another file: left alone
}

TEST(reopening_a_file_comes_back_where_it_was_left) {
    launch(doc("sample.pdf"));
    if (T.phase == 0) {
        click_rect(toolbar().page_box);
        type("9");
        key(SDL_SCANCODE_RETURN, 0);
        type("++");
        key(SDL_SCANCODE_F12, 0);
        ctrl(SDL_SCANCODE_W); // the last tab: quits, with nothing in the session
        CHECK(T.quit);
        CHECK_LACKS(read_file(session_file()), "tab ");
        CHECK_CONTAINS(read_file(history_file()), " 125 8 ");
        next_phase();
    }
    CHECK_INT(current_page(), 8);
    CHECK_INT(zoom_percent(reader()->zoom), 125);
    CHECK(reader()->sidebar_open);
}

TEST(a_second_launch_hands_its_files_to_the_running_reader) {
    launch(doc("sample.pdf"));
    pid_t pid;
    char *argv[] = { T.exe, "--reader", (char *)doc("labels.pdf"), nullptr };
    extern char **environ;
    REQUIRE(posix_spawn(&pid, T.exe, nullptr, nullptr, argv, environ) == 0);
    int status = 0;
    waitpid(pid, &status, 0);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0); // it went right away
    for (int i = 0; i < 60 && tab_count < 2; i++) {
        SDL_Delay(50);
        step();
    }
    CHECK_INT(tab_count, 2);
    CHECK_STR(tab_name(active_tab), "labels.pdf");
}

TEST(a_second_launch_doesnt_pass_on_file_names_with_line_breaks) {
    launch(doc("sample.pdf"));
    pid_t pid;
    char *argv[] = { T.exe, "--reader", (char *)path_with_a_line_break("open "), (char *)doc("book.epub"), nullptr };
    extern char **environ;
    REQUIRE(posix_spawn(&pid, T.exe, nullptr, nullptr, argv, environ) == 0);
    int status = 0;
    waitpid(pid, &status, 0);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    for (int i = 0; i < 60 && strcmp(tab_name(active_tab), "book.epub") != 0; i++) {
        SDL_Delay(50);
        step();
    }
    CHECK_STR(tab_name(active_tab), "book.epub");
    CHECK_INT(tab_count, 2); // not labels.pdf
}

// --- The command palette ------------------------------------------------------------------

// The palette's entries, best match first, as they are now.
static const PaletteItem *palette_item(int i) {
    return i < palette.match_count ? &palette.items[palette.matches[i].item] : nullptr;
}

// Where entry `name` is in the palette's list now, or -1.
static int palette_find(const char *name) {
    for (int i = 0; i < palette.match_count; i++) {
        if (strcmp(palette_item(i)->name, name) == 0) return i;
    }
    return -1;
}

static const char *palette_first(void) {
    return palette.match_count > 0 ? palette_item(0)->name : "(nothing)";
}

// Open the palette, type `query` and press Enter.
static void palette_run(const char *query) {
    ctrl(SDL_SCANCODE_K);
    type(query);
    key(SDL_SCANCODE_RETURN, 0);
}

static PaletteLayout palette_at(void) {
    int w, h;
    output_size(&w, &h);
    return palette_layout(&palette, w, tab_bar_height(1.0f) + toolbar_height(1.0f), 1.0f);
}

TEST(ctrl_k_ctrl_shift_p_colon_and_alt_x_open_the_palette) {
    launch(doc("sample.pdf"));
    SDL_FRect area = { 300, 120, 400, 60 }; // under the toolbar, in the middle
    Patch none = patch_take(area);
    ctrl(SDL_SCANCODE_K);
    CHECK(palette.open);
    CHECK(patch_changed(none) > 50);
    key(SDL_SCANCODE_ESCAPE, 0);
    CHECK(!palette.open);
    CHECK_INT(patch_changed(none), 0);
    // The others; each of them closes it again, as Esc does.
    key(SDL_SCANCODE_P, SDL_KMOD_LCTRL | SDL_KMOD_LSHIFT);
    CHECK(palette.open);
    key(SDL_SCANCODE_P, SDL_KMOD_LCTRL | SDL_KMOD_LSHIFT);
    CHECK(!palette.open);
    alt(SDL_SCANCODE_X);
    CHECK(palette.open);
    CHECK_STR(palette.query, "");
    alt(SDL_SCANCODE_X);
    CHECK(!palette.open);
    type(":"); // Shift+;
    CHECK(palette.open);
    CHECK_STR(palette.query, ""); // the : isn't typed into it
    key(SDL_SCANCODE_ESCAPE, 0);
    type_on_key(SDL_SCANCODE_PERIOD, SDL_KMOD_LSHIFT, ":"); // where : is Shift+. (German keyboards)
    CHECK(palette.open);
    CHECK_STR(palette.query, "");
    type("zoom");
    CHECK_STR(palette.query, "zoom");
    ctrl(SDL_SCANCODE_K);
    CHECK(!palette.open);
    // In the search box, : is just typed.
    ctrl(SDL_SCANCODE_F);
    type("a:b");
    CHECK(!palette.open);
    CHECK_STR(reader()->search.query, "a:b");
    // Ctrl+K works from there too, and leaves the box.
    ctrl(SDL_SCANCODE_K);
    CHECK(palette.open);
    // While it's open, keys are for it, not the document.
    float y = reader()->scroll_y;
    type("j");
    key(SDL_SCANCODE_SPACE, 0);
    CHECK_NEAR(reader()->scroll_y, y, 0.01);
    CHECK_STR(palette.query, "j"); // (Space types nothing: key() sends no text)
    // Closed, keys are the document's again (not the search box's).
    key(SDL_SCANCODE_ESCAPE, 0);
    type("j");
    CHECK(reader()->scroll_y > y);
    CHECK_STR(reader()->search.query, "a:b");
}

TEST(palette_runs_commands_and_shows_their_keys) {
    launch(doc("sample.pdf"));
    ctrl(SDL_SCANCODE_K);
    type("zoom in");
    CHECK_STR(palette_first(), "Zoom in");
    CHECK_STR(palette_item(0)->keys, "+, Ctrl++");
    key(SDL_SCANCODE_RETURN, 0);
    CHECK(!palette.open);
    CHECK_INT(zoom_percent(reader()->zoom), 110);
    palette_run("split right");
    CHECK_INT(pane_count(tab()->root), 2);
    CHECK(tab()->root->split == SPLIT_V);
    palette_run("split down");
    CHECK_INT(pane_count(tab()->root), 3);
    palette_run("close other panes");
    CHECK_INT(pane_count(tab()->root), 1);
    palette_run("new tab"); // the open dialog
    type("labels");
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_INT(tab_count, 2);
    CHECK_STR(tab_name(1), "labels.pdf");
    ctrl(SDL_SCANCODE_W);
    CHECK_INT(tab_count, 1);
    palette_run("document theme dark");
    CHECK(doc_theme.dark);
    CHECK_CONTAINS(read_file(settings_file()), "dark");
    palette_run("table of contents");
    CHECK(reader()->sidebar_open);
    ctrl(SDL_SCANCODE_K);
    CHECK(palette_find("Hide table of contents") >= 0);
    key(SDL_SCANCODE_ESCAPE, 0);
    palette_run("go to last page");
    CHECK_INT(current_page(), 11);
    palette_run("quit");
    CHECK(T.quit);
}

TEST(ctrl_shift_t_reopens_closed_panes_in_their_split) {
    launch(doc("sample.pdf"), doc("labels.pdf"));
    alt(SDL_SCANCODE_1);
    // [A | [B / C]], C focused.
    ctrl(SDL_SCANCODE_RETURN);
    ctrl_shift(SDL_SCANCODE_RETURN);
    Pane *root = tab()->root;
    Pane *a = root->child[0], *bc = root->child[1];
    Pane *b = bc->child[0], *c = bc->child[1];
    CHECK(tab()->focus == c);
    key(SDL_SCANCODE_END, 0);
    float c_y = c->reader->scroll_y;
    // Close C, then A.
    ctrl(SDL_SCANCODE_W);
    CHECK_INT(pane_count(tab()->root), 2);
    CHECK(tab()->focus == b);
    PaneGeometry ag = geometry_of(a);
    click((float)ag.view.x + 10, (float)ag.view.y + 200);
    ctrl(SDL_SCANCODE_W);
    CHECK(tab()->root == b);
    // From the other tab: reopening goes back to this one.
    alt(SDL_SCANCODE_2);
    ctrl_shift(SDL_SCANCODE_T);
    CHECK_INT(active_tab, 0);
    CHECK(tab()->root == root);
    CHECK(root->child[0] == a && root->child[1] == b);
    CHECK(tab()->focus == a);
    ctrl_shift(SDL_SCANCODE_T);
    CHECK(root->child[1] == bc);
    CHECK(bc->child[0] == b && bc->child[1] == c);
    CHECK_INT(bc->split, SPLIT_H);
    CHECK(tab()->focus == c);
    CHECK_NEAR(c->reader->scroll_y, c_y, 0.01);
    CHECK_INT(pane_count(tab()->root), 3);

    // "Close other panes" comes back in one go, around the pane kept.
    PaneGeometry bg = geometry_of(b);
    click((float)bg.view.x + 10, (float)bg.view.y + 100);
    palette_run("close other panes");
    CHECK(tab()->root == b);
    ctrl(SDL_SCANCODE_RETURN); // b splits again meanwhile: what's beside it comes back beside that
    Pane *b2 = tab()->focus;
    ctrl_shift(SDL_SCANCODE_T);
    CHECK_INT(pane_count(tab()->root), 4);
    CHECK(tab()->root == root);
    CHECK(root->child[0] == a && root->child[1] == bc);
    CHECK(bc->child[0] == b && bc->child[1] == c);
    CHECK(b->split == SPLIT_V && b->child[1] == b2);
    CHECK(tab()->focus == b->child[0]); // the pane kept (its reader moved down with the split)
    // A tab and its panes in one stack: closing the tab and reopening
    // brings back all four.
    ctrl(SDL_SCANCODE_W); // b's leaf
    palette_run("close tab");
    CHECK_INT(tab_count, 1);
    ctrl_shift(SDL_SCANCODE_T);
    CHECK_INT(tab_count, 2);
    CHECK_INT(pane_count(tab()->root), 3);
    ctrl_shift(SDL_SCANCODE_T);
    CHECK_INT(pane_count(tab()->root), 4);
}

// Whether the reader has a file open whose name ends in `name`.
static bool file_is_open(const char *name) {
    DIR *dp = opendir("/proc/self/fd");
    REQUIRE(dp);
    bool found = false;
    struct dirent *de;
    while ((de = readdir(dp))) {
        char target[PATH_MAX];
        ssize_t n = readlinkat(dirfd(dp), de->d_name, target, sizeof(target) - 1);
        if (n < 0) continue;
        target[n] = 0;
        size_t len = strlen(name);
        if ((size_t)n >= len && strcmp(target + n - len, name) == 0) found = true;
    }
    closedir(dp);
    return found;
}

// So that an external drive can be removed once its tabs are closed.
TEST(closing_a_tab_or_pane_lets_go_of_its_file) {
    launch(doc("labels.pdf"), doc("sample.pdf"));
    CHECK(file_is_open("/sample.pdf"));
    // Read at 110%, with a jump to go back from, in two panes.
    key(SDL_SCANCODE_EQUALS, SDL_KMOD_LCTRL);
    float start_y = reader()->scroll_y;
    key(SDL_SCANCODE_END, 0);
    key(SDL_SCANCODE_F12, 0);
    float y = reader()->scroll_y, zoom = reader()->zoom;
    int back = reader()->back_count;
    CHECK(y > 0.0f);
    CHECK(back > 0);
    ctrl(SDL_SCANCODE_RETURN);
    ctrl(SDL_SCANCODE_W);
    CHECK_INT(closed_count, 1);
    CHECK(closed[0].gone->reader->doc == nullptr);
    CHECK(file_is_open("/sample.pdf")); // in the other pane
    ctrl(SDL_SCANCODE_W);
    CHECK_INT(tab_count, 1);
    CHECK(!file_is_open("/sample.pdf"));
    CHECK(file_is_open("/labels.pdf"));

    // Ctrl+Shift+T opens it again, as it was.
    ctrl_shift(SDL_SCANCODE_T);
    CHECK(file_is_open("/sample.pdf"));
    CHECK(reader()->doc && !reader()->missing);
    CHECK_STR(window_title(), "sample.pdf");
    CHECK_NEAR(reader()->scroll_y, y, 0.01);
    CHECK_NEAR(reader()->zoom, zoom, 0.001);
    CHECK(reader()->sidebar_open);
    CHECK_INT(reader()->back_count, back);
    alt(SDL_SCANCODE_LEFT);
    CHECK_NEAR(reader()->scroll_y, start_y, 0.01);
    ctrl_shift(SDL_SCANCODE_T);
    CHECK_INT(pane_count(tab()->root), 2);
    CHECK(reader()->doc != nullptr);
    CHECK_NEAR(reader()->scroll_y, y, 0.01);

    // "Close other panes" lets go of them too.
    palette_run("close other panes");
    CHECK(closed[closed_count - 1].gone->reader->doc == nullptr);
    ctrl_shift(SDL_SCANCODE_T);
    for (Pane *p = pane_first_leaf(tab()->root); p; p = pane_next_leaf(p)) CHECK(p->reader->doc != nullptr);
}

// The drive was removed after closing the tab: it comes back missing, and
// where it was once the drive is back.
TEST(ctrl_shift_t_after_the_drive_is_gone_brings_back_a_missing_tab) {
    plug_in_drive();
    launch(doc("labels.pdf"), drive_doc());
    key(SDL_SCANCODE_END, 0);
    float y = reader()->scroll_y;
    ctrl(SDL_SCANCODE_W);
    unlink(drive_doc());
    ctrl_shift(SDL_SCANCODE_T);
    CHECK_INT(tab_count, 2);
    CHECK(reader()->missing);
    CHECK_STR(window_title(), "Missing: sample.pdf");
    plug_in_drive();
    ctrl(SDL_SCANCODE_R);
    CHECK(!reader()->missing);
    CHECK_NEAR(reader()->scroll_y, y, 0.01);
}

TEST(ctrl_shift_t_remembers_the_last_twenty_closed) {
    launch(doc("sample.pdf"));
    for (int i = 0; i < CLOSED_MAX + 1; i++) {
        ctrl(SDL_SCANCODE_RETURN);
        ctrl(SDL_SCANCODE_W);
    }
    CHECK_INT(closed_count, CLOSED_MAX);
    for (int i = 0; i < CLOSED_MAX + 1; i++) ctrl_shift(SDL_SCANCODE_T);
    CHECK_INT(pane_count(tab()->root), CLOSED_MAX + 1);
    CHECK_INT(closed_count, 0);
}

TEST(palette_lists_only_what_can_be_done_now) {
    launch(doc("sample.pdf"));
    ctrl(SDL_SCANCODE_K);
    CHECK(palette_find("Zoom in") >= 0);
    CHECK(palette_find("Find in document") >= 0);
    CHECK(palette_find("Close tab") >= 0);
    CHECK_STR(palette_item(palette_find("Close tab"))->keys, "Ctrl+W");
    CHECK_INT(palette_find("Reset zoom to 100%"), -1); // it is 100%
    CHECK_INT(palette_find("Back"), -1);               // nowhere to go back to
    CHECK_INT(palette_find("Next match"), -1);         // no search
    CHECK_INT(palette_find("Copy"), -1);               // nothing selected
    CHECK_INT(palette_find("Close pane"), -1);         // one pane
    CHECK_INT(palette_find("Next tab"), -1);           // one tab
    CHECK_INT(palette_find("Reopen closed tab"), -1);  // nothing closed
    CHECK_INT(palette_find("Document theme: Auto"), -1); // what it is now
    CHECK(palette_find("Document theme: Dark") >= 0);
    CHECK_STR(palette_item(palette_find("Document theme: Dark"))->keys, "I");
    key(SDL_SCANCODE_ESCAPE, 0);

    // Something selected: Copy.
    double_click(text_point(0, "Kakapo"));
    ctrl(SDL_SCANCODE_K);
    CHECK(palette_find("Copy") >= 0);
    CHECK(palette_find("Copy raw text") >= 0);
    key(SDL_SCANCODE_ESCAPE, 0);
    palette_run("copy");
    CHECK_STR(clipboard(), "Kakapo");

    // After a jump, zoomed, in two panes: Back, Reset zoom, Close pane.
    key(SDL_SCANCODE_END, 0);
    ctrl(SDL_SCANCODE_EQUALS);
    ctrl(SDL_SCANCODE_RETURN);
    ctrl(SDL_SCANCODE_K);
    CHECK(palette_find("Back") >= 0);
    CHECK(palette_find("Close pane") >= 0);
    CHECK_STR(palette_item(palette_find("Close pane"))->keys, "Ctrl+W");
    CHECK_STR(palette_item(palette_find("Close tab"))->keys, ""); // Ctrl+W closes the pane
    key(SDL_SCANCODE_ESCAPE, 0);
    palette_run("zoom res"); // in the new pane
    CHECK_INT(zoom_percent(reader()->zoom), 100);
    ctrl(SDL_SCANCODE_W);
    ctrl(SDL_SCANCODE_K);
    CHECK_STR(palette_item(palette_find("Reopen closed tab"))->keys, "Ctrl+Shift+T");
    key(SDL_SCANCODE_ESCAPE, 0);

    // With nothing open: only what makes sense without a document.
    static Palette p;
    Reader blank = { .zoom = ZOOM_DEFAULT };
    palette_begin(&p, &blank, nullptr, false, 1, false);
    bool ok = true;
    for (int i = 0; i < p.match_count; i++) {
        enum command c = p.items[p.matches[i].item].cmd;
        if (c == CMD_ZOOM_IN || c == CMD_FIND || c == CMD_MARK || c == CMD_PROPERTIES || c == CMD_SPLIT_RIGHT ||
            c == CMD_GOTO_PAGE || c == CMD_SIDEBAR) ok = false;
    }
    CHECK(ok);
    bool has_open = false;
    for (int i = 0; i < p.match_count; i++) has_open |= p.items[p.matches[i].item].cmd == CMD_OPEN;
    CHECK(has_open);
}

TEST(palette_matches_fuzzily_and_by_other_words) {
    launch(doc("sample.pdf"));
    ctrl(SDL_SCANCODE_RETURN); // two panes, for Close pane
    ctrl(SDL_SCANCODE_K);
    type("zi");
    CHECK_STR(palette_first(), "Zoom in");
    key(SDL_SCANCODE_BACKSPACE, SDL_KMOD_LCTRL);
    type("clp");
    CHECK_STR(palette_first(), "Close pane");
    key(SDL_SCANCODE_BACKSPACE, SDL_KMOD_LCTRL);
    type("pane close"); // words in any order
    CHECK_STR(palette_first(), "Close pane");
    key(SDL_SCANCODE_BACKSPACE, SDL_KMOD_LCTRL);
    key(SDL_SCANCODE_BACKSPACE, SDL_KMOD_LCTRL);
    type("ZOOM OUT"); // case doesn't matter
    CHECK_STR(palette_first(), "Zoom out");
    key(SDL_SCANCODE_BACKSPACE, SDL_KMOD_LCTRL);
    key(SDL_SCANCODE_BACKSPACE, SDL_KMOD_LCTRL);
    CHECK_STR(palette.query, "");
    // Other words for things, and which one matched is shown.
    type("bookmark");
    CHECK_STR(palette_first(), "Mark this spot");
    CHECK(str_eq(palette.matches[0].why, S("bookmark")));
    key(SDL_SCANCODE_HOME, 0);
    key(SDL_SCANCODE_DELETE, 0); // "ookmark": a substring of "bookmark"
    CHECK_STR(palette_first(), "Mark this spot");
    key(SDL_SCANCODE_END, 0);
    for (int i = 0; i < 7; i++) key(SDL_SCANCODE_BACKSPACE, 0);
    type("save location");
    CHECK_STR(palette_first(), "Mark this spot");
    for (int i = 0; i < 13; i++) key(SDL_SCANCODE_BACKSPACE, 0);
    type("magnify");
    CHECK_STR(palette_first(), "Zoom in");
    for (int i = 0; i < 7; i++) key(SDL_SCANCODE_BACKSPACE, 0);
    type("night mode");
    CHECK_STR(palette_first(), "Document theme: Dark");
    key(SDL_SCANCODE_DOWN, 0);
    CHECK_STR(palette_item(palette.selected)->name, "Interface theme: Dark");
    for (int i = 0; i < 10; i++) key(SDL_SCANCODE_BACKSPACE, 0);
    type("outline");
    CHECK_STR(palette_first(), "Show table of contents");
    for (int i = 0; i < 7; i++) key(SDL_SCANCODE_BACKSPACE, 0);
    // Nothing matches: says so, and Enter does nothing.
    type("qqqq");
    CHECK_INT(palette.match_count, 0);
    key(SDL_SCANCODE_RETURN, 0);
    CHECK(palette.open);
}

TEST(palette_goes_to_a_page) {
    launch(doc("sample.pdf"));
    palette_run("7");
    CHECK_INT(current_page(), 6);
    palette_run("page 3");
    CHECK_INT(current_page(), 2);
    palette_run("go to 10");
    CHECK_INT(current_page(), 9);
    // Back returns from it, like from the page box.
    alt(SDL_SCANCODE_LEFT);
    CHECK_INT(current_page(), 2);
    // Past the end: no such entry.
    ctrl(SDL_SCANCODE_K);
    type("13");
    CHECK_INT(palette_find("Go to page 13"), -1);
    key(SDL_SCANCODE_ESCAPE, 0);
    // "Go to page…" with no number puts you in the page box.
    palette_run("go to page");
    type("4");
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_INT(current_page(), 3);
}

TEST(palette_opens_recent_files) {
    launch(doc("sample.pdf"));
    show(5, 0);
    ctrl(SDL_SCANCODE_O);
    type("labels");
    shift(SDL_SCANCODE_RETURN);
    CHECK_STR(tab_name(0), "labels.pdf");
    ctrl(SDL_SCANCODE_K);
    type("sample");
    int i = palette_find("sample.pdf");
    REQUIRE(i >= 0);
    CHECK_INT(palette_item(i)->cmd, CMD_OPEN_RECENT_FILE);
    CHECK_INT(palette_find("labels.pdf"), -1); // already here
    palette_select(&palette, i);
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_INT(tab_count, 2); // in a new tab, as Ctrl+P does
    CHECK_STR(tab_name(1), "sample.pdf");
    CHECK_INT(current_page(), 5); // where it was left
    // Shift+Enter: in this pane; Ctrl+Enter: in a split.
    ctrl(SDL_SCANCODE_K);
    type("labels");
    palette_select(&palette, palette_find("labels.pdf"));
    shift(SDL_SCANCODE_RETURN);
    CHECK_INT(tab_count, 2);
    CHECK_STR(tab_name(1), "labels.pdf");
    ctrl(SDL_SCANCODE_K);
    type("sample");
    palette_select(&palette, palette_find("sample.pdf"));
    ctrl(SDL_SCANCODE_RETURN);
    CHECK_INT(pane_count(tab()->root), 2);
    CHECK_STR(reader()->path, doc("sample.pdf"));
    // Ctrl+Enter on a command does nothing (it's no file to split).
    ctrl(SDL_SCANCODE_K);
    type("zoom in");
    ctrl(SDL_SCANCODE_RETURN);
    CHECK(palette.open);
    key(SDL_SCANCODE_ESCAPE, 0);
}

// Where a portal file really is: its real folder in the properties (with
// the portal path too), in the palette's and Ctrl+P's recent files, which
// also find it by its real path.
// (make_portal_file: see a_file_lent_until_logout_is_chosen_again_with_ctrl_r.)
TEST(a_portal_file_shows_its_real_path) {
    char host[PATH_MAX], folder[PATH_MAX], portal[PATH_MAX];
    snprintf(host, sizeof(host), "%s", out_file("home/Books/sample.pdf"));
    snprintf(folder, sizeof(folder), "%s", out_file("home/Books"));
    snprintf(portal, sizeof(portal), "%s", out_file("doc/3333/sample.pdf"));
    make_portal_file(portal, host);
    launch(portal, doc("labels.pdf"));
    alt(SDL_SCANCODE_1);
    CHECK_STR(reader()->path, portal);
    ctrl(SDL_SCANCODE_D);
    const char *text = copy_properties();
    char want[PATH_MAX + 32];
    CHECK_CONTAINS(text, "File: sample.pdf\n");
    snprintf(want, sizeof(want), "Folder: %s\n", folder);
    CHECK_CONTAINS(text, want);
    snprintf(want, sizeof(want), "Portal path: %s\n", portal);
    CHECK_CONTAINS(text, want);
    CHECK_CONTAINS(text, "Size: ");
    key(SDL_SCANCODE_ESCAPE, 0);

    // An ordinary file has no portal path.
    alt(SDL_SCANCODE_2);
    ctrl(SDL_SCANCODE_D);
    CHECK_LACKS(copy_properties(), "Portal path");
    key(SDL_SCANCODE_ESCAPE, 0);

    // The palette: its real folder, and "Books" (only in the real path) finds it.
    ctrl(SDL_SCANCODE_K);
    type("Books");
    int i = palette_find("sample.pdf");
    REQUIRE(i >= 0);
    CHECK_INT(palette_item(i)->cmd, CMD_OPEN_RECENT_FILE);
    CHECK_STR(palette_item(i)->path, portal); // what it opens
    CHECK_CONTAINS(palette_item(i)->keys, "home/Books");
    CHECK_LACKS(palette_item(i)->keys, "doc/3333");
    key(SDL_SCANCODE_ESCAPE, 0);

    // Ctrl+P finds it by its real path too.
    alt(SDL_SCANCODE_1);
    ctrl(SDL_SCANCODE_W); // (so it isn't open, and isn't left out of the list)
    CHECK_INT(tab_count, 1);
    CHECK_STR(tab_name(0), "labels.pdf");
    ctrl(SDL_SCANCODE_P);
    type("Books");
    shift(SDL_SCANCODE_RETURN);
    CHECK_STR(reader()->path, portal);
}

// --- Folder tabs (folder.c) ---------------------------------------------------------

static const Folder *folder(void) { return tab()->folder; }

// The row called `name` in the active tab's folder tree: for a click on it.
#define tree_row(name) tree_row_at(__FILE__, __LINE__, name)
static SDL_FPoint tree_row_at(const char *file, int line, const char *name) {
    const Folder *f = folder();
    for (int k = 0; f && k < f->visible_count; k++) {
        if (strcmp(f->visible[k]->name, name) != 0) continue;
        return (SDL_FPoint){ 80.0f, (float)(tab_bar_height(1.0f) + toolbar_height(1.0f)) +
                                    ((float)k - f->scroll + 0.5f) * SIDEBAR_ROW_PX };
    }
    fail(file, line, "no row \"%s\" in the folder tree", name);
    return (SDL_FPoint){};
}

// The tree's rows, in order, with a space for each level and a '/' after folders.
static const char *tree_text(void) {
    static char out[4096];
    size_t n = 0;
    out[0] = 0;
    for (int k = 0; k < folder()->visible_count; k++) {
        const TreeNode *node = folder()->visible[k];
        n += (size_t)snprintf(out + n, sizeof(out) - n, "%*s%s%s|", node->depth, "", node->name, node->is_dir ? "/" : "");
    }
    return out;
}

static const char *bar_label(int i) {
    static char label[PATH_MAX];
    tab_bar_label(&tabs[i], label, sizeof(label));
    return label;
}

// home/My Books, with documents, other files and subfolders; its path.
static const char *make_books(void) {
    static char books[PATH_MAX];
    snprintf(books, sizeof(books), "%s", out_file("home/My Books"));
    make_link(out_file("home/My Books/wide.pdf"), doc("wide.pdf"));
    make_link(out_file("home/My Books/Sample.pdf"), doc("sample.pdf"));
    make_link(out_file("home/My Books/broken.pdf"), doc("broken.pdf"));
    make_link(out_file("home/My Books/papers/labels.pdf"), doc("labels.pdf"));
    make_link(out_file("home/My Books/papers/old/toc.pdf"), doc("toc.pdf"));
    write_file(out_file("home/My Books/notes.xyz"), "not a document");
    write_file(out_file("home/My Books/.hidden.pdf"), "");
    make_link(out_file("home/My Books/papers/loop"), books); // a folder in itself
    return books;
}

// Open `path` with the palette's "Open folder…".
static void open_folder(const char *path) {
    snprintf(T.pick, sizeof(T.pick), "%s", path);
    palette_run("open folder");
    step(); // the picker's answer comes back as an event
    T.pick[0] = 0;
}

// "Open folder…" gives the folder a tab with its tree. Nothing is open in
// it until a document is clicked, which opens in the tab; another click
// replaces it, and Back returns to it.
TEST(a_folder_opens_in_one_tab_with_its_tree) {
    const char *books = make_books();
    launch(doc("labels.pdf"));
    // Cancel: nothing happens.
    open_folder("");
    CHECK_INT(T.folder_pickers, 1);
    CHECK_STR(T.picker_folder, doc("")); // it starts in the document's folder
    CHECK_INT(tab_count, 1);
    open_folder(books);
    CHECK_INT(T.folder_pickers, 2);
    CHECK_INT(T.pickers, 0);
    CHECK_INT(tab_count, 2);
    CHECK_INT(active_tab, 1);
    REQUIRE(folder());
    CHECK_STR(bar_label(1), "My Books");
    CHECK_STR(window_title(), "My Books");
    CHECK(!reader()->doc);
    CHECK_STR(tree_text(), "papers/|broken.pdf|Sample.pdf|wide.pdf|"); // folders first; not notes.xyz or the hidden one
    // It's drawn, left of the pane.
    CHECK_INT(tab()->focus->rect.x, (int)SIDEBAR_W_PX);
    SDL_FPoint below = tree_row("wide.pdf");
    CHECK_COLOR(below.x, below.y + 3 * SIDEBAR_ROW_PX, theme.sidebar);

    // A folder expands and collapses.
    click_at(tree_row("papers"));
    CHECK_STR(tree_text(), "papers/| loop/| old/| labels.pdf|broken.pdf|Sample.pdf|wide.pdf|");
    click_at(tree_row("papers"));
    CHECK_STR(tree_text(), "papers/|broken.pdf|Sample.pdf|wide.pdf|");

    // A document opens in the tab, and is highlighted.
    click_at(tree_row("Sample.pdf"));
    CHECK_INT(tab_count, 2);
    CHECK_STR(bar_label(1), "My Books: Sample.pdf");
    CHECK(reader()->doc);
    SDL_FPoint row = tree_row("Sample.pdf");
    CHECK_COLOR(3.0f, row.y, theme.selected);
    palette_run("3"); // go to page 3
    CHECK_INT(current_page(), 2);
    click_at(row); // open already: stays where it is
    CHECK_INT(current_page(), 2);
    click_at(tree_row("wide.pdf"));
    CHECK_STR(bar_label(1), "My Books: wide.pdf");
    CHECK_INT(tab_count, 2);
    // Back to the other: by Back, and (from the history) by clicking it again.
    alt(SDL_SCANCODE_LEFT);
    CHECK_STR(bar_label(1), "My Books: Sample.pdf");
    CHECK_INT(current_page(), 2);
    click_at(tree_row("wide.pdf"));
    click_at(tree_row("Sample.pdf"));
    CHECK_INT(current_page(), 2);
    // One that can't be opened changes nothing.
    click_at(tree_row("broken.pdf"));
    CHECK_STR(bar_label(1), "My Books: Sample.pdf");
    CHECK(reader()->doc);

    // The document beside the tree works as ever: a double click selects the word under it.
    key(SDL_SCANCODE_HOME, 0);
    double_click(text_point(0, "Kakapo"));
    ctrl(SDL_SCANCODE_C);
    CHECK_STR(clipboard(), "Kakapo");

    // Ctrl+O opens in a tab of its own, not the folder's.
    ctrl(SDL_SCANCODE_O);
    key(SDL_SCANCODE_ESCAPE, 0);
    CHECK_INT(tab_count, 2);
}

// Ctrl+click in the tree opens a document in a new pane. The focused
// pane's document is the one highlighted, its folders expanded.
TEST(ctrl_click_in_a_folder_tree_splits) {
    const char *books = make_books();
    launch(doc("labels.pdf"));
    open_folder(books);
    T.mods = SDL_KMOD_LCTRL; // in the empty pane: there
    click_at(tree_row("Sample.pdf"));
    CHECK_INT(pane_count(tab()->root), 1);
    CHECK_STR(reader()->path, out_file("home/My Books/Sample.pdf"));
    click_at(tree_row("wide.pdf"));
    T.mods = 0;
    CHECK_INT(pane_count(tab()->root), 2);
    CHECK_INT(tab()->root->split, SPLIT_V);
    CHECK_STR(tab_name(1), "wide.pdf");
    CHECK_INT(tab()->root->rect.x, (int)SIDEBAR_W_PX);
    // A click goes to the focused pane.
    click_at(tree_row("papers"));
    click_at(tree_row("labels.pdf"));
    CHECK_STR(tab()->root->child[1]->reader->path, out_file("home/My Books/papers/labels.pdf"));
    CHECK_STR(tab()->root->child[0]->reader->path, out_file("home/My Books/Sample.pdf"));
    // Collapsed, the folder is highlighted in its place.
    click_at(tree_row("papers"));
    CHECK_COLOR(3.0f, tree_row("papers").y, theme.selected);
    // Ctrl+W closes the pane, then the tab, folder and all. Ctrl+Shift+T undoes both.
    ctrl(SDL_SCANCODE_W);
    CHECK_INT(pane_count(tab()->root), 1);
    CHECK(folder());
    ctrl(SDL_SCANCODE_W);
    CHECK_INT(tab_count, 1);
    CHECK(!folder());
    key(SDL_SCANCODE_T, SDL_KMOD_LCTRL | SDL_KMOD_LSHIFT);
    REQUIRE(folder());
    CHECK_STR(bar_label(1), "My Books: Sample.pdf");
    key(SDL_SCANCODE_T, SDL_KMOD_LCTRL | SDL_KMOD_LSHIFT);
    CHECK_INT(pane_count(tab()->root), 2);
}

// Pick `item` in the menu a right click on row `name` of the tree opens
// (built here as main() does; `here`, `splits`: what isn't dimmed).
#define tree_menu(name, item, here, splits) tree_menu_at(__FILE__, __LINE__, name, item, here, splits)
static void tree_menu_at(const char *file, int line, const char *name, enum menu_item item, bool here, bool splits) {
    SDL_FPoint p = tree_row_at(file, line, name);
    right_click(p.x, p.y);
    Menu m = {};
    menu_open_file(&m, p.x, p.y, "", here, true, splits, splits);
    menu_pick_in(file, line, &m, item);
}

// A right click on a document in the tree: ways to open it.
TEST(right_click_in_a_folder_tree_offers_ways_to_open) {
    const char *books = make_books();
    launch(doc("labels.pdf"));
    open_folder(books);
    // On a folder: no menu, and it isn't expanded. A left click after goes to the tree, not a menu.
    SDL_FPoint p = tree_row("papers");
    right_click(p.x, p.y);
    CHECK_STR(tree_text(), "papers/|broken.pdf|Sample.pdf|wide.pdf|");
    click_at(tree_row("papers"));
    CHECK_CONTAINS(tree_text(), " labels.pdf|");
    click_at(tree_row("papers"));

    // Nothing open yet: a split is dimmed (picking it leaves the menu open), this pane isn't.
    p = tree_row("Sample.pdf");
    right_click(p.x, p.y);
    CHECK(!reader()->doc); // the right click itself opens nothing
    Menu m = {};
    menu_open_file(&m, p.x, p.y, "", true, true, true, true);
    menu_pick_in(__FILE__, __LINE__, &m, MENU_FILE_SPLIT_V);
    CHECK_INT(pane_count(tab()->root), 1);
    CHECK(!reader()->doc);
    menu_pick_in(__FILE__, __LINE__, &m, MENU_FILE_OPEN);
    CHECK_STR(bar_label(1), "My Books: Sample.pdf");

    tree_menu("wide.pdf", MENU_FILE_SPLIT_V, true, true);
    CHECK_INT(pane_count(tab()->root), 2);
    CHECK_INT(tab()->root->split, SPLIT_V);
    CHECK_STR(bar_label(1), "My Books: wide.pdf");
    ctrl(SDL_SCANCODE_W);
    tree_menu("wide.pdf", MENU_FILE_SPLIT_H, true, true);
    CHECK_INT(pane_count(tab()->root), 2);
    CHECK_INT(tab()->root->split, SPLIT_H);
    ctrl(SDL_SCANCODE_W);
    CHECK_STR(bar_label(1), "My Books: Sample.pdf");

    // Esc closes it; a right click on another row moves it there.
    p = tree_row("wide.pdf");
    right_click(p.x, p.y);
    key(SDL_SCANCODE_ESCAPE, 0);
    CHECK_STR(bar_label(1), "My Books: Sample.pdf");
    right_click(p.x, p.y);
    tree_menu("Sample.pdf", MENU_FILE_TAB, false, true);
    CHECK_INT(tab_count, 3);
    CHECK_INT(active_tab, 2);
    CHECK_STR(bar_label(2), "Sample.pdf");
    CHECK(!folder());
    CHECK_STR(bar_label(1), "My Books: Sample.pdf"); // as it was
}

// Ctrl+P in a folder's tab: the folder's documents come first and open in
// the tab; the others read recently come after, and open in a new one.
TEST(ctrl_p_in_a_folder_tab_lists_its_documents_first) {
    const char *books = make_books();
    launch(doc("labels.pdf"), doc("sample.pdf"));
    open_folder(books);
    CHECK_INT(tab_count, 3);
    click_at(tree_row("wide.pdf"));
    click_at(tree_row("Sample.pdf"));
    // Read in the folder (but not the one here), the rest of it, the others.
    static OpenDialog d; // (the reader is parked: ui.ctx is free)
    quick_open_begin(&d, reader(), tab()->folder, false);
    CHECK_INT(d.folder_count, 4);
    const char *listed = quick_open_names(&d, "");
    CHECK(strncmp(listed, "wide.pdf|toc.pdf|labels.pdf|broken.pdf|", 39) == 0);
    CHECK_INT(d.recent_count, 6);
    CHECK_CONTAINS(listed + 39, "sample.pdf|");
    CHECK_CONTAINS(listed + 39, "labels.pdf|");
    CHECK_STR(d.recent_shown[0], "My Books/wide.pdf");

    ctrl(SDL_SCANCODE_P);
    key(SDL_SCANCODE_RETURN, 0); // the one before, in this pane
    CHECK_INT(tab_count, 3);
    CHECK_STR(bar_label(2), "My Books: wide.pdf");
    // Both labels.pdf match: the folder's is first.
    ctrl(SDL_SCANCODE_P);
    type("labels");
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_INT(tab_count, 3);
    CHECK_STR(reader()->path, out_file("home/My Books/papers/labels.pdf"));
    // The other one, by Enter: a new tab, and the folder's is as it was.
    ctrl(SDL_SCANCODE_P);
    type("labels");
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_INT(tab_count, 4);
    CHECK_STR(reader()->path, doc("labels.pdf"));
    CHECK(!folder());
    CHECK_STR(bar_label(2), "My Books: labels.pdf");
    // By a click, the same for each.
    alt(SDL_SCANCODE_3);
    ctrl(SDL_SCANCODE_P);
    type("sample");
    click_at(open_dialog_row(0));
    CHECK_INT(tab_count, 4);
    CHECK_STR(bar_label(2), "My Books: Sample.pdf");
    ctrl(SDL_SCANCODE_P);
    type("sample");
    click_at(open_dialog_row(0)); // (the one here isn't listed)
    CHECK_INT(tab_count, 5);
    CHECK_STR(reader()->path, doc("sample.pdf"));
    // Shift swaps them: one from elsewhere in this pane, the folder's in a new tab.
    alt(SDL_SCANCODE_3);
    ctrl(SDL_SCANCODE_P);
    type("sample");
    shift(SDL_SCANCODE_RETURN);
    CHECK_INT(tab_count, 5);
    CHECK_STR(reader()->path, doc("sample.pdf"));
    CHECK(folder());
    ctrl(SDL_SCANCODE_P);
    type("toc");
    shift(SDL_SCANCODE_RETURN);
    CHECK_INT(tab_count, 6);
    CHECK_STR(reader()->path, out_file("home/My Books/papers/old/toc.pdf"));
    CHECK(!folder());
    // In a tab with no folder, its documents are only listed if they've
    // been read, and open in a new tab as any other.
    ctrl(SDL_SCANCODE_P);
    type("broken");
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_INT(tab_count, 6);
    key(SDL_SCANCODE_ESCAPE, 0);
    ctrl(SDL_SCANCODE_P);
    type("my books/wide");
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_INT(tab_count, 7);
    CHECK(!folder());
    // Ctrl+P again lists folders, and once more is back to the folder's tab's list.
    alt(SDL_SCANCODE_3);
    ctrl(SDL_SCANCODE_P);
    ctrl(SDL_SCANCODE_P);
    ctrl(SDL_SCANCODE_P);
    type("old/toc");
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_INT(tab_count, 7);
    CHECK_STR(bar_label(2), "My Books: toc.pdf");
}

// The checkbox in a folder's tab leaves out the documents that aren't in
// the folder. It's off each time the list comes up.
TEST(quick_open_can_show_only_the_folders_documents) {
    const char *books = make_books();
    launch(doc("scans.pdf"));
    open_folder(books);
    int w, h;
    output_size(&w, &h);
    OpenDialogLayout l = open_dialog_layout(true, w, h, 1.0f);
    SDL_FPoint box = { (float)l.panel.x + 60, (float)l.panel.y + l.box_y + l.row_h * 0.5f };
    float blank = (float)(l.panel.x + l.panel.w) - 60.0f;

    ctrl(SDL_SCANCODE_P);
    CHECK_COLOR(blank, box.y, theme.panel);
    mouse_move(box.x, box.y);
    CHECK_COLOR(blank, box.y, ui_hover_color());
    type("scans");
    click_at(box);
    key(SDL_SCANCODE_RETURN, 0); // nothing's listed
    CHECK_INT(tab_count, 2);
    click_at(box); // right after: not taken for a double click
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_INT(tab_count, 3);
    CHECK_STR(tab_name(2), "scans.pdf");
    // The same with Ctrl+F; what's typed stays.
    alt(SDL_SCANCODE_2);
    ctrl(SDL_SCANCODE_P);
    type("scans");
    ctrl(SDL_SCANCODE_F);
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_INT(tab_count, 3);
    key(SDL_SCANCODE_ESCAPE, 0);
    ctrl(SDL_SCANCODE_P); // off again
    type("scans");
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_INT(tab_count, 4);
    // "Find file in folder…" has it on.
    alt(SDL_SCANCODE_2);
    palette_run("find file in");
    type("scans");
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_INT(tab_count, 4);
    ctrl(SDL_SCANCODE_F);
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_INT(tab_count, 5);
    // There's none in a tab with no folder: Ctrl+F does nothing.
    ctrl(SDL_SCANCODE_P);
    type("scans");
    ctrl(SDL_SCANCODE_F);
    key(SDL_SCANCODE_ESCAPE, 0);
    CHECK_INT(tab_count, 5);
}

// Reading a big folder can take seconds (through a Flatpak's portal), so
// Ctrl+P never waits for it: it shows what was there the last time, and
// changes if that has.
TEST(ctrl_p_does_not_wait_for_a_slow_folder) {
    const char *books = make_books();
    launch(doc("labels.pdf"));
    // The first time it's listed: until then there are the recent files.
    SDL_SetAtomicInt(&T.folders_held, 1);
    open_folder(books);
    CHECK(!folder()->listed);
    ctrl(SDL_SCANCODE_P);
    type("toc");
    key(SDL_SCANCODE_RETURN, 0); // not found yet: the dialog stays
    CHECK(!reader()->doc);
    SDL_SetAtomicInt(&T.folders_held, 0);
    step();
    CHECK_INT(folder()->files.count, 5);
    key(SDL_SCANCODE_RETURN, 0); // now it is; what was typed is still there
    CHECK_STR(bar_label(1), "My Books: toc.pdf");
    // From then on it's all there at once.
    SDL_SetAtomicInt(&T.folders_held, 1);
    make_link(out_file("home/My Books/a new sample.pdf"), doc("sample.pdf"));
    ctrl(SDL_SCANCODE_P);
    CHECK(folder()->listing);
    type("wide");
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_STR(bar_label(1), "My Books: wide.pdf");
    // The new file comes in above the selected one, which stays selected.
    ctrl(SDL_SCANCODE_P);
    type("pdf"); // toc (read here last), labels, broken, Sample, then labels (elsewhere)
    key(SDL_SCANCODE_DOWN, 0);
    key(SDL_SCANCODE_DOWN, 0);
    key(SDL_SCANCODE_DOWN, 0);
    SDL_SetAtomicInt(&T.folders_held, 0);
    step();
    CHECK_INT(folder()->files.count, 6);
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_STR(bar_label(1), "My Books: Sample.pdf");
    ctrl(SDL_SCANCODE_P);
    type("a new");
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_STR(bar_label(1), "My Books: a new sample.pdf");
    // The tab can be closed, and the reader quit, while it's being read.
    SDL_SetAtomicInt(&T.folders_held, 1);
    ctrl(SDL_SCANCODE_P);
    key(SDL_SCANCODE_ESCAPE, 0);
    CHECK(folder()->listing);
    Folder *f = folder_new(books);
    folder_list_start(f);
    folder_free(f);
    SDL_SetAtomicInt(&T.folders_held, 0);
    wait_ms(50);
    SDL_SetAtomicInt(&T.folders_held, 1);
    ctrl(SDL_SCANCODE_P);
    key(SDL_SCANCODE_ESCAPE, 0);
    quit();
    SDL_SetAtomicInt(&T.folders_held, 0);
}

// "Find file in folder…" lists every document in the folder, subfolders
// too (but not round in circles through a link to a folder).
TEST(find_file_in_folder_lists_all_its_documents) {
    const char *books = make_books();
    launch(doc("wide.pdf"));
    ctrl(SDL_SCANCODE_K);
    CHECK_INT(palette_find("Find file in folder…"), -1); // not in a folder's tab
    key(SDL_SCANCODE_ESCAPE, 0);
    open_folder(books);
    FolderFiles files = folder_files(ui.ctx, folder()); // (the reader is parked: ui.ctx is free)
    CHECK_INT(files.count, 5);
    CHECK_STR(((const char **)files.shown.base)[0], "My Books/papers/old/toc.pdf");
    CHECK(!files.partial);
    palette_run("find file in");
    type("old/");
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_INT(tab_count, 2);
    CHECK_STR(bar_label(1), "My Books: toc.pdf");
    // The tree shows where that is.
    CHECK_STR(tree_text(), "papers/| loop/| old/|  toc.pdf| labels.pdf|broken.pdf|Sample.pdf|wide.pdf|");
    // Shift+Enter: in a new tab.
    palette_run("find file in");
    type("sample");
    shift(SDL_SCANCODE_RETURN);
    CHECK_INT(tab_count, 3);
    CHECK_STR(bar_label(2), "Sample.pdf");
    CHECK(!folder());
    // Esc in the list, with no document open, doesn't close the folder's tab.
    char papers[PATH_MAX];
    snprintf(papers, sizeof(papers), "%s/papers", books);
    open_folder(papers);
    CHECK_INT(tab_count, 4);
    palette_run("find file in");
    key(SDL_SCANCODE_ESCAPE, 0);
    ctrl(SDL_SCANCODE_O);
    key(SDL_SCANCODE_ESCAPE, 0);
    CHECK_INT(tab_count, 4);
    CHECK_STR(bar_label(3), "papers");
}

// The palette lists the folders opened, after a restart too, while they're
// there; picking one that has a tab switches to it. The session keeps a
// folder's tab, with a document or none, its tree's width and whether
// it's shown.
TEST(folders_are_remembered_and_their_tabs_restored) {
    const char *books = make_books();
    if (T.phase == 0) {
        launch(doc("sample.pdf"));
        char with_slash[PATH_MAX];
        snprintf(with_slash, sizeof(with_slash), "%s/", books);
        open_folder(with_slash); // the same folder, with or without the '/'
        click_at(tree_row("papers"));
        click_at(tree_row("labels.pdf"));
        palette_run("2"); // go to page 2
        char papers[PATH_MAX];
        snprintf(papers, sizeof(papers), "%s/papers", books);
        open_folder(papers);
        CHECK_INT(tab_count, 3);
        palette_run("hide folder tree");
        CHECK_INT(tab()->focus->rect.x, 0);
        alt(SDL_SCANCODE_1);
        palette_run("my books"); // typing finds the folder; it's open: its tab
        CHECK_INT(tab_count, 3);
        CHECK_INT(active_tab, 1);
        drag((SDL_FPoint){ SIDEBAR_W_PX, 400.0f }, (SDL_FPoint){ SIDEBAR_W_PX + 60.0f, 400.0f }); // the tree's edge
        CHECK_INT(tab()->focus->rect.x, (int)SIDEBAR_W_PX + 60);
        quit();
        const char *session = read_file(session_file());
        CHECK_CONTAINS(session, "folder_width 320\n");
        CHECK_CONTAINS(session, "home/My Books\ntab 100 1 ");
        CHECK_CONTAINS(session, "folder tree=0 ");
        CHECK_CONTAINS(session, "home/My Books/papers\ntab blank\n");
        next_phase();
    }
    if (T.phase == 1) {
        launch();
        CHECK_INT(tab_count, 3);
        CHECK_INT(active_tab, 1);
        REQUIRE(folder());
        CHECK_STR(bar_label(1), "My Books: labels.pdf");
        CHECK_INT(current_page(), 1);
        CHECK_INT(tab()->focus->rect.x, (int)SIDEBAR_W_PX + 60);
        CHECK_CONTAINS(tree_text(), "papers/| loop/| old/| labels.pdf|"); // expanded to show it
        CHECK(!tabs[2].folder->root); // not read until it's shown
        alt(SDL_SCANCODE_3);
        CHECK_STR(bar_label(2), "papers");
        CHECK(!reader()->doc);
        CHECK_INT(tab()->focus->rect.x, 0);
        palette_run("show folder tree");
        click_at(tree_row("labels.pdf"));
        CHECK_STR(bar_label(2), "papers: labels.pdf");
        ctrl(SDL_SCANCODE_W);
        alt(SDL_SCANCODE_2);
        ctrl(SDL_SCANCODE_W);
        CHECK_INT(tab_count, 1);
        // Closed, it's opened again, without asking for it.
        palette_run("my books");
        CHECK_INT(tab_count, 2);
        CHECK_STR(bar_label(1), "My Books");
        CHECK_INT(T.folder_pickers, 0);
        quit();
        char moved[PATH_MAX];
        snprintf(moved, sizeof(moved), "%s", out_file("home/Moved"));
        REQUIRE(rename(books, moved) == 0);
        next_phase();
    }
    // Gone: its tab says so, and the palette doesn't list it. (make_books
    // above made it again.)
    REQUIRE(rename(books, out_file("home/Moved2")) == 0);
    launch();
    CHECK_INT(tab_count, 2);
    REQUIRE(folder());
    CHECK(folder()->unreadable);
    CHECK_INT(folder()->visible_count, 0);
    ctrl(SDL_SCANCODE_K);
    CHECK_INT(palette_find("My Books/"), -1);
    CHECK(palette_find("Open folder…") >= 0);
    key(SDL_SCANCODE_ESCAPE, 0);
    // The last HISTORY_MAX_FOLDERS are kept, the latest first. (The reader is parked.)
    for (int i = 0; i < HISTORY_MAX_FOLDERS + 2; i++) {
        char name[32];
        snprintf(name, sizeof(name), "/f%d", i);
        history_remember_folder(name);
    }
    history_remember_folder("/f5");
    CHECK_INT(history_folder_count, HISTORY_MAX_FOLDERS);
    CHECK_STR(history_folders[0], "/f5");
    CHECK_STR(history_folders[1], "/f11");
    CHECK_STR(history_folders[HISTORY_MAX_FOLDERS - 1], "/f2");
}

// Files that came or went are seen when the window gets focus again, with
// what was expanded still expanded. A long tree scrolls, by itself to the
// document opened, and by its scrollbar and the wheel.
TEST(a_folder_tree_follows_the_folder_and_scrolls) {
    const char *books = make_books();
    launch(doc("sample.pdf"));
    open_folder(books);
    click_at(tree_row("papers"));
    for (int i = 0; i < 60; i++) {
        char path[PATH_MAX];
        snprintf(path, sizeof(path), "%s/papers/p%02d.pdf", books, i);
        make_link(path, doc("sample.pdf"));
    }
    unlink(out_file("home/My Books/broken.pdf"));
    SDL_Event e = { .type = SDL_EVENT_WINDOW_FOCUS_GAINED };
    SDL_PushEvent(&e);
    step();
    CHECK_INT(folder()->visible_count, 4 + 60 + 2);
    CHECK_LACKS(tree_text(), "broken.pdf");

    palette_run("find file in");
    type("p50");
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_STR(tab_name(1), "p50.pdf");
    CHECK(folder()->scroll > 0.0f);
    SDL_FPoint p = tree_row("p50.pdf");
    int w, h;
    output_size(&w, &h);
    CHECK(p.y < (float)h);
    CHECK_COLOR(3.0f, p.y, theme.selected);
    // The wheel over the tree scrolls it, not the document.
    float scroll = folder()->scroll, scroll_y = reader()->scroll_y;
    wheel(p.x, p.y, 0.0f, 1.0f);
    CHECK(folder()->scroll < scroll);
    CHECK(reader()->scroll_y == scroll_y);
    // Dragging its scrollbar's thumb to the top.
    SDL_FRect strip;
    int top = tab_bar_height(1.0f) + toolbar_height(1.0f);
    ScrollbarGeometry g = list_scrollbar(folder()->scroll, folder()->visible_count, 0, top, (int)SIDEBAR_W_PX, h - top, 1.0f, &strip);
    REQUIRE(g.scrollable);
    drag((SDL_FPoint){ strip.x + strip.w / 2.0f, g.thumb_pos + 5.0f }, (SDL_FPoint){ strip.x + strip.w / 2.0f, (float)top - 20.0f });
    CHECK(folder()->scroll == 0.0f);
    click_at(tree_row("papers")); // and rows are still where they're drawn
    CHECK_STR(tree_text(), "papers/|Sample.pdf|wide.pdf|");
}

// A folder given to the Flatpak through the document portal: the palette
// shows where it really is. Stood in for by a folder with the portal's xattr.
TEST(a_portal_folder_is_listed_by_its_real_path) {
    setenv("READER_FILE_PICKER", "system", 1);
    char host[PATH_MAX], portal[PATH_MAX], want[PATH_MAX + 32], path[PATH_MAX + 32];
    snprintf(host, sizeof(host), "%s", out_file("home/Books")); // not there, as in the sandbox
    snprintf(portal, sizeof(portal), "%s", out_file("doc/4444/Books"));
    snprintf(path, sizeof(path), "%s/sample.pdf", portal);
    snprintf(want, sizeof(want), "%s/sample.pdf", host);
    make_portal_file(path, want);
    REQUIRE(setxattr(portal, "user.document-portal.host-path", host, strlen(host), 0) == 0);
    snprintf(T.pick, sizeof(T.pick), "%s", doc("labels.pdf")); // for the picker the reader starts with
    launch();
    step();
    open_folder(portal);
    CHECK_STR(bar_label(1), "Books");
    click_at(tree_row("sample.pdf"));
    CHECK_STR(reader()->path, path);
    ctrl(SDL_SCANCODE_K);
    int i = palette_find("Books/");
    REQUIRE(i >= 0);
    CHECK_STR(palette_item(i)->path, portal);
    CHECK_LACKS(palette_item(i)->keys, "doc/4444");
    CHECK_CONTAINS(palette_item(i)->keys, "home");
    key(SDL_SCANCODE_ESCAPE, 0);
    // The same document opened on its own has another portal path. Ctrl+P
    // in the folder's tab still knows it's the folder's, and lists it once.
    char other[PATH_MAX], other_host[PATH_MAX + 32], alone[PATH_MAX];
    snprintf(other, sizeof(other), "%s", out_file("doc/4444/Books/other.pdf"));
    snprintf(other_host, sizeof(other_host), "%s/other.pdf", host);
    make_portal_file(other, other_host);
    snprintf(alone, sizeof(alone), "%s", out_file("doc/5555/other.pdf"));
    make_portal_file(alone, other_host);
    static Reader r; // (the reader is parked)
    REQUIRE(reader_open(&r, alone));
    history_remember(&r);
    ctrl(SDL_SCANCODE_P); // lists the folder again
    key(SDL_SCANCODE_ESCAPE, 0);
    CHECK_INT(folder()->files.count, 2);
    static OpenDialog d;
    quick_open_begin(&d, reader(), tab()->folder, false);
    CHECK_STR(quick_open_names(&d, "other"), "other.pdf|");
    CHECK_INT(d.folder_count, 1);
    CHECK_STR(d.recent[0], other);
    // Opening one from there, the picker starts in the document's real folder.
    open_folder("");
    snprintf(want, sizeof(want), "%s/", host);
    CHECK_STR(T.picker_folder, want);
}

// --- Searching many documents (find.c) ------------------------------------------------

static Find *matches(void) { return reader()->find; }

// The rows of the list of matches: "Sample.pdf 3| 2 …before[match]after|",
// each match's text cut to a few characters around it, the selected row with a '>'.
static const char *matches_text(void) {
    static char out[8192];
    size_t n = 0;
    out[0] = 0;
    const Find *f = matches();
    for (int row = 0; f && row < f->row_count && n < sizeof(out) - 256; row++) {
        int d = 0, h = 0;
        if (!find_at_row(f->job, row, &d, &h)) break;
        const FindDoc *found = &f->job->docs[d];
        const char *mark = d == f->sel_doc && h == f->sel_hit ? ">" : "";
        if (h < 0) {
            n += (size_t)snprintf(out + n, sizeof(out) - n, "%s%s %d|", mark, found->name, found->listed);
        } else {
            const FindHit *hit = &found->hits[h];
            size_t len = strlen(hit->before);
            n += (size_t)snprintf(out + n, sizeof(out) - n, "%s %d %s[%s]%.6s|", mark, hit->page + 1,
                                  hit->before + (len > 5 ? len - 5 : 0), hit->match, hit->after);
        }
    }
    return out;
}

static const char *matches_status(void) {
    static char title[PATH_MAX + 300], status[300];
    find_status(matches(), title, sizeof(title), status, sizeof(status));
    return status;
}

// Where row `row` of the list is, for a click on it.
static SDL_FPoint match_row(int row) {
    SDL_Rect l = find_list_rect(tab()->focus->rect, 1.0f);
    return (SDL_FPoint){ (float)l.x + 120.0f, (float)l.y + ((float)row - matches()->scroll + 0.5f) * SIDEBAR_ROW_PX };
}

// Pick `item` in the menu a right click on row `row` opens (built here as
// main() does: `open` is what a click does, or nullptr).
#define match_menu(row, item, open) match_menu_at(__FILE__, __LINE__, row, item, open)
static void match_menu_at(const char *file, int line, int row, enum menu_item item, const char *open) {
    SDL_FPoint p = match_row(row);
    right_click(p.x, p.y);
    Menu m = {};
    menu_open_match(&m, p.x, p.y, open, true, true, true);
    menu_pick_in(file, line, &m, item);
}

// Whether the view shows the current match of `query`, which is number
// `nth` (from 0) in the document.
#define CHECK_AT_MATCH(query_, nth) \
    do { const Search *s_ = &reader()->search; \
         CHECK_STR(s_->query, query_); \
         CHECK_INT(s_->current, nth); \
         CHECK(s_->visible); \
         if (s_->current >= 0) { \
             float down_ = (s_->hits[s_->current].y - reader()->scroll_y) / view_h_pt(); \
             CHECK(down_ > 0.0f && down_ < 1.0f); \
         } } while (0)

// Ctrl+Shift+F in a folder's tab searches all its documents when Enter is
// pressed, into a new tab. A click on a match opens it in the folder's tab.
TEST(search_folder_lists_matches_and_opens_them_in_the_folders_tab) {
    const char *books = make_books();
    make_link(out_file("home/My Books/papers/book.epub"), doc("book.epub"));
    launch(doc("labels.pdf"));
    open_folder(books);
    click_at(tree_row("wide.pdf"));
    ctrl_shift(SDL_SCANCODE_F);
    CHECK_INT(tab_count, 3);
    CHECK_INT(active_tab, 2);
    REQUIRE(matches());
    CHECK_STR(matches()->folder, books);
    CHECK_STR(bar_label(2), "Search");
    CHECK_STR(window_title(), "Search");
    CHECK_CONTAINS(matches_status(), "press Enter");
    screenshot("empty");
    type("zebra"); // into the box, which has focus
    CHECK_STR(reader()->search.query, "zebra");
    CHECK(!matches()->job); // not before Enter
    SDL_FPoint named = tab_point(2);
    Patch name = patch_take((SDL_FRect){ named.x - 40.0f, named.y - 8.0f, 60.0f, 16.0f });
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_STR(matches_text(), "Sample.pdf 3|> 2 e. a [zebra] was s| 5 e. a [zebra] was s| 9 e. a [zebra] was s|");
    CHECK_STR(matches_status(), "3 matches in 1 document; searched 6 documents (1 couldn't be read)");
    CHECK_STR(bar_label(2), "Search: zebra");
    CHECK(patch_changed(name) > 10); // and the tab bar shows it
    CHECK_COLOR(3.0f, match_row(1).y, theme.selected);
    mouse_move(match_row(2).x, match_row(2).y);
    CHECK_INT(T.cursor, SDL_SYSTEM_CURSOR_POINTER);
    screenshot("zebra");

    // Into the folder's tab, in place of wide.pdf. The other tabs stay.
    click_at(match_row(2));
    CHECK_INT(tab_count, 3);
    CHECK_INT(active_tab, 1);
    CHECK_STR(bar_label(1), "My Books: Sample.pdf");
    CHECK_AT_MATCH("zebra", 1);
    key(SDL_SCANCODE_N, 0); // on to the next one in it
    CHECK_AT_MATCH("zebra", 2);
    alt(SDL_SCANCODE_LEFT); // back before that, then to where it was opened, then to the other document
    for (int i = 0; i < 4 && strcmp(tab_name(1), "wide.pdf") != 0; i++) alt(SDL_SCANCODE_LEFT);
    CHECK_STR(bar_label(1), "My Books: wide.pdf");

    // The list is as it was. A subfolder's document, with a line break in a match.
    alt(SDL_SCANCODE_3);
    CHECK_INT(matches()->sel_hit, 1);
    ctrl(SDL_SCANCODE_F);
    type("the target");
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_CONTAINS(matches_text(), "book.epub 2|> 1 k to [the target] pleas|");
    CHECK_STR(matches()->job->docs[matches()->sel_doc].folder, "My Books/papers");
    key(SDL_SCANCODE_DOWN, 0);
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_STR(bar_label(1), "My Books: book.epub");
    CHECK_AT_MATCH("the target", 1);

    // Without its tab, the folder's documents open in a new one.
    click_rect(tab_close_button(1));
    CHECK_INT(tab_count, 2);
    alt(SDL_SCANCODE_2);
    REQUIRE(matches());
    click_at(match_row(1));
    CHECK_INT(tab_count, 3);
    CHECK(!folder());
    CHECK_STR(tab_name(active_tab), "book.epub");
    CHECK_AT_MATCH("the target", 0);
}

// "Search all open documents…" searches every tab and pane, also those the
// session brought back that haven't been looked at, without opening them.
// A click goes to where the document is open.
TEST(search_all_open_documents_finds_them_in_any_tab_or_pane) {
    if (T.phase == 0) {
        launch(doc("labels.pdf"), doc("sample.pdf"), doc("book.epub"));
        ctrl(SDL_SCANCODE_RETURN); // book.epub twice
        alt(SDL_SCANCODE_1);
        next_phase();
    }
    launch();
    CHECK_INT(tab_count, 3);
    CHECK(!tabs[1].focus->reader->doc);
    ctrl_shift(SDL_SCANCODE_F);
    REQUIRE(matches());
    CHECK_STR(matches()->folder, "");
    type("parrot");
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_STR(matches_text(), "sample.pdf 1|> 3 rnal [parrot] of Ne|");
    CHECK_STR(matches_status(), "1 match in 1 document; searched 3 documents"); // each once
    CHECK(tabs[1].focus->reader->untried);
    CHECK(tabs[2].focus->reader->untried);
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_INT(tab_count, 4);
    CHECK_INT(active_tab, 1);
    CHECK(reader()->doc);
    CHECK_AT_MATCH("parrot", 0);

    // From a document, the list starts with what it's searched for.
    ctrl_shift(SDL_SCANCODE_F);
    CHECK_INT(tab_count, 5);
    CHECK_STR(matches()->job->query, "parrot");
    CHECK_INT(matches()->row_count, 2);
    type("trees with"); // replaces it
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_CONTAINS(matches_text(), "book.epub 22|> 1 bing [trees with] its b|");
    // Open in two panes: the focused one goes there.
    const Reader *focused = tabs[2].focus->reader;
    const Reader *other = tabs[2].root->child[focused == tabs[2].root->child[0]->reader]->reader;
    click_at(match_row(4));
    CHECK_INT(active_tab, 2);
    CHECK(reader() == focused);
    CHECK_AT_MATCH("trees with", 3);
    CHECK_STR(other->search.query, "");
    // The very match, not just the first on its line or page.
    ctrl_shift(SDL_SCANCODE_F);
    type("e");
    key(SDL_SCANCODE_RETURN, 0);
    const Find *f = matches();
    int book = find_row_of(f->job, 2, -1);
    CHECK_STR(f->job->docs[2].name, "book.epub");
    f->job->docs[0].collapsed = f->job->docs[1].collapsed = true;
    step();
    book = find_row_of(f->job, 2, -1);
    click_at(match_row(book + 1 + 13));
    CHECK_AT_MATCH("e", 13);
}

// The right-click menu on a match, and Ctrl+click: beside the list, below
// it, or in a new tab. Once it's open beside the list, clicks go there.
TEST(matches_open_beside_the_list_or_in_a_new_tab) {
    const char *books = make_books();
    launch(doc("labels.pdf"));
    open_folder(books);
    ctrl_shift(SDL_SCANCODE_F);
    type("zebra");
    key(SDL_SCANCODE_RETURN, 0);
    match_menu(2, MENU_MATCH_TAB, "Open in the folder's tab");
    CHECK_INT(tab_count, 4);
    CHECK_INT(active_tab, 3);
    CHECK_STR(bar_label(3), "Sample.pdf");
    CHECK_AT_MATCH("zebra", 1);
    ctrl(SDL_SCANCODE_W);
    alt(SDL_SCANCODE_3);
    REQUIRE(matches());

    right_click(match_row(3).x, match_row(3).y);
    screenshot("menu");
    key(SDL_SCANCODE_ESCAPE, 0);
    match_menu(3, MENU_MATCH_SPLIT_V, "Open in the folder's tab");
    CHECK_INT(tab_count, 3);
    CHECK_INT(active_tab, 2);
    REQUIRE(tab()->root->split == SPLIT_V);
    CHECK(tab()->root->child[0]->reader->find);
    CHECK_STR(reader()->path, out_file("home/My Books/Sample.pdf"));
    CHECK_AT_MATCH("zebra", 2);
    screenshot("split");
    // Now it's open here.
    tab()->focus = tab()->root->child[0];
    step();
    match_menu(1, MENU_MATCH_OPEN, "Go to where it's open");
    CHECK_INT(active_tab, 2);
    CHECK_INT(pane_count(tab()->root), 2);
    CHECK(tab()->focus == tab()->root->child[1]);
    CHECK_AT_MATCH("zebra", 0);
    ctrl(SDL_SCANCODE_W);
    REQUIRE(matches());

    T.mods = SDL_KMOD_LCTRL | SDL_KMOD_LSHIFT;
    click_at(match_row(1));
    T.mods = 0;
    CHECK_INT(tab()->root->split, SPLIT_H);
    CHECK_AT_MATCH("zebra", 0);
    ctrl(SDL_SCANCODE_W);
    ctrl(SDL_SCANCODE_RETURN);
    CHECK_INT(tab()->root->split, SPLIT_V);
    CHECK_AT_MATCH("zebra", 0);
    CHECK_STR(bar_label(1), "My Books"); // the folder's tab is as it was
}

// Moving in the list with the keys, the wheel and the scrollbar, and
// collapsing a document's matches.
TEST(a_list_of_matches_scrolls_and_collapses) {
    launch(doc("sample.pdf"), doc("toc.pdf"));
    ctrl_shift(SDL_SCANCODE_F);
    type("page");
    key(SDL_SCANCODE_RETURN, 0);
    Find *f = matches();
    REQUIRE(f);
    CHECK_INT(f->job->docs[1].listed, 60);
    int first_doc = f->job->docs[0].listed;
    CHECK_INT(f->row_count, 2 + first_doc + 60);
    screenshot("long");
    key(SDL_SCANCODE_END, 0);
    CHECK_INT(find_selected_row(f), f->row_count - 1);
    SDL_FPoint last = match_row(f->row_count - 1);
    CHECK(last.y < (float)WINDOW_H);
    CHECK_COLOR(3.0f, last.y, theme.selected);
    key(SDL_SCANCODE_PAGEUP, 0);
    CHECK(find_selected_row(f) < f->row_count - 10);
    key(SDL_SCANCODE_HOME, 0);
    CHECK_INT(find_selected_row(f), 0);
    CHECK_NEAR(f->scroll, 0.0f, 0.0f);
    shift(SDL_SCANCODE_N); // around to the last match, and on to the first
    CHECK_INT(find_selected_row(f), f->row_count - 1);
    key(SDL_SCANCODE_N, 0);
    CHECK_INT(find_selected_row(f), 1);
    CHECK_NEAR(f->scroll, 0.0f, 0.0f);

    wheel(300, 400, 0, -2);
    CHECK_NEAR(f->scroll, 6.0f, 0.01f);
    SDL_FRect strip;
    ScrollbarGeometry g = find_scrollbar(f, tab()->focus->rect, 1.0f, &strip);
    REQUIRE(g.scrollable);
    float x = strip.x + strip.w / 2.0f;
    drag((SDL_FPoint){ x, g.thumb_pos + 5.0f }, (SDL_FPoint){ x, (float)WINDOW_H });
    CHECK_NEAR(f->scroll, (float)(f->row_count - sidebar_rows_fit((float)find_list_rect(tab()->focus->rect, 1.0f).h, 1.0f)), 0.1f);
    CHECK_INT(tab_count, 3); // the drag opened nothing

    // A click on a heading; Left and Right.
    key(SDL_SCANCODE_HOME, 0);
    click_at(match_row(0));
    CHECK_INT(f->row_count, 2 + 60);
    CHECK_CONTAINS(matches_text(), "|toc.pdf 60|");
    click_at(match_row(0));
    CHECK_INT(f->row_count, 2 + first_doc + 60);
    key(SDL_SCANCODE_DOWN, 0);
    key(SDL_SCANCODE_DOWN, 0);
    key(SDL_SCANCODE_LEFT, 0);
    CHECK_INT(f->row_count, 2 + 60);
    CHECK_INT(find_selected_row(f), 0);
    key(SDL_SCANCODE_RIGHT, 0);
    CHECK_INT(f->row_count, 2 + first_doc + 60);
    CHECK_INT(active_tab, 2);
}

// A list of matches closes, reopens and searches again like a document
// reloads; opening a document doesn't replace it; it isn't in the session.
TEST(a_list_of_matches_is_a_pane_like_others_but_not_saved) {
    if (T.phase == 0) {
        launch(doc("sample.pdf"));
        ctrl_shift(SDL_SCANCODE_F);
        key(SDL_SCANCODE_RETURN, 0); // nothing typed: nothing to look for
        CHECK(!matches()->job);
        type("zebra");
        key(SDL_SCANCODE_RETURN, 0);
        CHECK_INT(matches()->row_count, 4);
        ctrl(SDL_SCANCODE_W);
        CHECK_INT(tab_count, 1);
        ctrl_shift(SDL_SCANCODE_T);
        REQUIRE(matches());
        CHECK_INT(matches()->row_count, 4);
        CHECK_STR(bar_label(1), "Search: zebra");

        // The open dialog: Esc leaves the list alone, Shift+Enter ("in this pane") doesn't replace it.
        ctrl(SDL_SCANCODE_O);
        key(SDL_SCANCODE_ESCAPE, 0);
        CHECK_INT(tab_count, 2);
        ctrl(SDL_SCANCODE_P);
        type("sample");
        shift(SDL_SCANCODE_RETURN);
        CHECK_INT(tab_count, 3);
        CHECK(tabs[1].focus->reader->find);
        ctrl(SDL_SCANCODE_W);

        // Open documents have changed: F5 looks again, for the same.
        alt(SDL_SCANCODE_1);
        ctrl(SDL_SCANCODE_W);
        REQUIRE(matches());
        key(SDL_SCANCODE_F5, 0);
        CHECK_INT(matches()->row_count, 0);
        CHECK_STR(matches_status(), "No matches; searched 0 documents");
        key(SDL_SCANCODE_RETURN, 0); // nothing to go to
        key(SDL_SCANCODE_DOWN, 0);
        key(SDL_SCANCODE_F12, 0); // no table of contents
        CHECK(!reader()->sidebar_open);
        ctrl(SDL_SCANCODE_P);
        type("sample");
        ctrl(SDL_SCANCODE_RETURN); // beside it
        CHECK_INT(pane_count(tab()->root), 2);
        CHECK_STR(tab_name(0), "sample.pdf");
        next_phase();
    }
    launch();
    CHECK_INT(tab_count, 1);
    CHECK_INT(pane_count(tab()->root), 1);
    CHECK_STR(tab_name(0), "sample.pdf");
    CHECK(reader()->doc);
}

// The search goes on while other things happen: another search, the tab
// closing, the reader quitting.
TEST(searching_many_documents_can_be_interrupted) {
    for (int i = 0; i < 60; i++) {
        char name[64];
        snprintf(name, sizeof(name), "home/Many/doc %02d.pdf", i);
        make_link(out_file(name), doc(i % 2 ? "toc.pdf" : "sample.pdf"));
    }
    launch(doc("labels.pdf"));
    open_folder(out_file("home/Many"));
    ctrl_shift(SDL_SCANCODE_F);
    T.ignore_finds = true;
    type("page");
    // Enter twice before the next frame: the second has nothing to go to yet.
    key_events(SDL_SCANCODE_RETURN, 0);
    key_events(SDL_SCANCODE_RETURN, 0);
    step();
    REQUIRE(matches());
    ctrl(SDL_SCANCODE_F);
    type("zebra");
    key(SDL_SCANCODE_RETURN, 0); // another one instead
    ctrl(SDL_SCANCODE_W);        // closed: it stops, and says so when it's back
    ctrl_shift(SDL_SCANCODE_T);
    REQUIRE(matches());
    CHECK(!find_running(reader()));
    CHECK(matches()->job->threads == 0 || strstr(matches_status(), "F5 searches again"));
    T.ignore_finds = false;
    key(SDL_SCANCODE_F5, 0);
    CHECK_STR(matches_status(), "90 matches in 30 documents; searched 60 documents");
    // In the folder's order, whichever was searched first.
    CHECK_INT(find_row_of(matches()->job, 2, -1), 4);
    CHECK_CONTAINS(matches_text(), "doc 00.pdf 3|> 2 e. a [zebra] was s| 5 e. a [zebra] was s| 9 e. a [zebra] was s|doc 02.pdf 3|");

    // While matches come in above it, what's in view stays there.
    T.ignore_finds = true;
    Find *f = matches();
    key(SDL_SCANCODE_END, 0);
    int d = f->top_doc, h = f->top_hit;
    SDL_LockMutex(find_lock);
    FindDoc *first = &f->job->docs[0];
    first->hits = realloc(first->hits, 8 * sizeof(*first->hits));
    for (int i = 3; i < 8; i++) first->hits[i] = first->hits[0];
    first->hit_count = first->hit_cap = 8;
    find_notify(f->job);
    SDL_UnlockMutex(find_lock);
    key(SDL_SCANCODE_LSHIFT, 0);
    CHECK_INT(f->row_count, 30 + 90 + 5);
    CHECK_INT(f->top_doc, d);
    CHECK_INT(f->top_hit, h);

    ctrl(SDL_SCANCODE_F);
    type("page");
    key(SDL_SCANCODE_RETURN, 0);
    quit(); // in the middle of it
}

// Several threads reading JPEG 2000 images at once: the OpenJPEG in the
// Flatpak's MuPDF can't do that without a lock (so this only crashed there).
TEST(searching_a_folder_of_jpeg_2000_scans) {
    for (int i = 0; i < 40; i++) {
        char name[64];
        snprintf(name, sizeof(name), "home/Scans/scan %02d.pdf", i);
        make_link(out_file(name), doc("scans.pdf"));
    }
    launch(doc("labels.pdf"));
    char scans[PATH_MAX];
    snprintf(scans, sizeof(scans), "%s", out_file("home/Scans"));
    open_folder(scans);
    ctrl_shift(SDL_SCANCODE_F);
    type("scanned");
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_STR(matches_status(), "160 matches in 40 documents; searched 40 documents");
}

// Listing a folder can take seconds (one from the portal, in a Flatpak).
// Enter shows that the search is on right away all the same.
TEST(searching_a_slow_folder_shows_at_once_that_it_is_searching) {
    const char *books = make_books();
    launch(doc("labels.pdf"));
    open_folder(books);
    ctrl_shift(SDL_SCANCODE_F);
    type("zebra");
    Patch top = patch_take((SDL_FRect){ 0, (float)geometry().view.y, 400, FIND_HEAD_PX });
    T.ignore_finds = true;
    SDL_SetAtomicInt(&T.folders_held, 1);
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_STR(matches_status(), "Looking for documents in the folder…");
    CHECK_STR(bar_label(2), "Search: zebra");
    CHECK(patch_changed(top) > 100);
    screenshot("looking");
    // The reader goes on meanwhile: other tabs, and stopping it.
    alt(SDL_SCANCODE_1);
    CHECK_STR(window_title(), "labels.pdf");
    alt(SDL_SCANCODE_3);
    key(SDL_SCANCODE_DOWN, 0);
    ctrl(SDL_SCANCODE_W);
    ctrl_shift(SDL_SCANCODE_T);
    CHECK_STR(matches_status(), "Stopped. F5 searches again");
    key(SDL_SCANCODE_F5, 0);
    CHECK_STR(matches_status(), "Looking for documents in the folder…");
    SDL_SetAtomicInt(&T.folders_held, 0);
    T.ignore_finds = false;
    step();
    CHECK_STR(matches_status(), "3 matches in 1 document; searched 5 documents (1 couldn't be read)");
}

// The palette offers each search where it makes sense.
TEST(palette_offers_searching_many_documents) {
    const char *books = make_books();
    launch(doc("sample.pdf"));
    ctrl(SDL_SCANCODE_K);
    CHECK_INT(palette_find("Search folder…"), -1);
    CHECK(palette_find("Search all open documents…") >= 0);
    key(SDL_SCANCODE_ESCAPE, 0);
    open_folder(books);
    palette_run("search folder");
    REQUIRE(matches());
    CHECK_STR(matches()->folder, books);
    type("zebra");
    key(SDL_SCANCODE_RETURN, 0);
    palette_run("search again");
    CHECK_INT(matches()->row_count, 4);
    alt(SDL_SCANCODE_2);
    palette_run("search all open"); // in a folder's tab too
    REQUIRE(matches());
    CHECK_STR(matches()->folder, "");
    // In dark, and in a narrow pane.
    toolbar_menu(MENU_UI_DARK);
    ctrl(SDL_SCANCODE_F);
    type("kakapo");
    key(SDL_SCANCODE_RETURN, 0);
    CHECK_INT(matches()->row_count, 3);
    screenshot("dark");
}

// The system picker (the Flatpak's): the file picked opens in a new tab,
// or in the blank tab the reader starts with, which Cancel closes.
TEST(file_picker_opens_the_file_in_a_new_tab) {
    setenv("READER_FILE_PICKER", "system", 1);
    if (T.phase == 0) {
        snprintf(T.pick, sizeof(T.pick), "%s", doc("labels.pdf"));
        launch(doc("sample.pdf"));
        ctrl(SDL_SCANCODE_T);
        step(); // the picker's answer comes back as an event
        CHECK_INT(T.pickers, 1);
        CHECK_INT(tab_count, 2);
        CHECK_STR(tab_name(1), "labels.pdf");
        T.pick[0] = 0; // Cancel: nothing changes
        ctrl(SDL_SCANCODE_O);
        step();
        CHECK_INT(T.pickers, 2);
        CHECK_INT(tab_count, 2);
        CHECK_STR(tab_name(0), "sample.pdf");
        quit();
        remove(session_file());
        next_phase();
    }
    if (T.phase == 1) {
        snprintf(T.pick, sizeof(T.pick), "%s", doc("wide.pdf"));
        launch();
        step();
        CHECK_INT(tab_count, 1);
        CHECK_STR(tab_name(0), "wide.pdf");
        quit();
        remove(session_file());
        next_phase();
    }
    T.pick[0] = 0;
    launch();
    step();
    CHECK(T.quit);
}

// Several files picked at once: a tab each, the first shown, the others
// not opened until they're switched to. Unopened ones are kept in the
// session, and go where they were left if they were read before.
TEST(file_picker_opens_several_files_in_tabs_of_their_own) {
    setenv("READER_FILE_PICKER", "system", 1);
    static char labels[PATH_MAX], wide[PATH_MAX], toc[PATH_MAX], broken[PATH_MAX];
    snprintf(labels, sizeof(labels), "%s", doc("labels.pdf"));
    snprintf(wide, sizeof(wide), "%s", doc("wide.pdf"));
    snprintf(toc, sizeof(toc), "%s", doc("toc.pdf"));
    snprintf(broken, sizeof(broken), "%s", doc("broken.pdf"));
    if (T.phase == 0) {
        char text[PATH_MAX * 2];
        snprintf(text, sizeof(text), "file 1 150 1 10.00 306.00 sidebar=0 %s\n", toc);
        write_file(history_file(), text);
        static const char *files[] = { labels, wide, toc, broken, nullptr };
        T.pick_many = files;
        launch(doc("sample.pdf"));
        ctrl(SDL_SCANCODE_O);
        step(); // the picker's answer comes back as an event
        CHECK(T.picker_many);
        CHECK_INT(tab_count, 5);
        CHECK_INT(active_tab, 1);
        CHECK_STR(tab_name(1), "labels.pdf");
        CHECK(reader()->doc);
        for (int i = 2; i < 5; i++) CHECK(!tabs[i].focus->reader->doc);
        char label[64];
        tab_label(tabs[2].focus->reader, label, sizeof(label));
        CHECK_STR(label, "wide.pdf"); // not "Missing: "
        CHECK_LACKS(read_file(history_file()), "wide.pdf"); // not read yet

        alt(SDL_SCANCODE_4); // read before: where it was
        step();
        CHECK(reader()->doc && !reader()->missing);
        CHECK_STR(tab_name(3), "toc.pdf");
        CHECK_INT(reader_current_page(reader()), 1);
        CHECK_INT(zoom_percent(reader()->zoom), 150);
        CHECK(!tabs[2].focus->reader->doc);

        alt(SDL_SCANCODE_5); // can't be opened: says so in its tab
        step();
        CHECK(reader()->missing && !reader()->untried);
        tab_label(reader(), label, sizeof(label));
        CHECK_STR(label, "Missing: broken.pdf");
        CHECK_INT(T.message_boxes, 0);
        ctrl(SDL_SCANCODE_W);
        CHECK_INT(tab_count, 4);
        quit();
        CHECK_CONTAINS(read_file(session_file()), wide);
        next_phase();
    }
    // The one never looked at is back, in the middle as a new file would be.
    launch();
    CHECK_INT(tab_count, 4);
    alt(SDL_SCANCODE_3);
    step();
    CHECK_STR(tab_name(2), "wide.pdf");
    CHECK(reader()->doc);
    key(SDL_SCANCODE_HOME, 0);
    CHECK(SDL_fabsf(reader()->center_x - reader()->doc_w / 2.0f) < 1.0f);
    CHECK_INT(zoom_percent(reader()->zoom), 100);
}

TEST(file_picker_fills_the_blank_tab_with_the_first_of_several) {
    setenv("READER_FILE_PICKER", "system", 1);
    static char labels[PATH_MAX], wide[PATH_MAX];
    snprintf(labels, sizeof(labels), "%s", doc("labels.pdf"));
    snprintf(wide, sizeof(wide), "%s", doc("wide.pdf"));
    static const char *files[] = { labels, wide, nullptr };
    T.pick_many = files;
    launch();
    step();
    CHECK_INT(tab_count, 2);
    CHECK_INT(active_tab, 0);
    CHECK_STR(tab_name(0), "labels.pdf");
    CHECK(reader()->doc);
    CHECK(!tabs[1].focus->reader->doc);
    // Closing the first shows, so opens, the second.
    ctrl(SDL_SCANCODE_W);
    step();
    CHECK_STR(tab_name(0), "wide.pdf");
    CHECK(reader()->doc);
}

TEST(file_picker_says_which_of_several_files_were_left_out) {
    setenv("READER_FILE_PICKER", "system", 1);
    static char labels[PATH_MAX];
    snprintf(labels, sizeof(labels), "%s", doc("labels.pdf"));
    static const char *files[MAX_TABS + 3]; // one bad name, then one more than fits beside sample.pdf
    files[0] = "/tmp/two\nlines.pdf";
    for (int i = 1; i <= MAX_TABS; i++) files[i] = labels;
    T.pick_many = files;
    launch(doc("sample.pdf"));
    ctrl(SDL_SCANCODE_O);
    step();
    CHECK_INT(tab_count, MAX_TABS);
    CHECK_INT(active_tab, 1);
    CHECK(reader()->doc);
    CHECK_INT(T.message_boxes, 1);
    CHECK_CONTAINS(T.message_box, "1 with line breaks");
    CHECK_CONTAINS(T.message_box, "1 with no room");
}

TEST(palette_puts_recently_used_commands_first) {
    launch(doc("sample.pdf"));
    palette_run("mark this");
    ctrl(SDL_SCANCODE_K);
    CHECK_STR(palette_first(), "Mark this spot");
    key(SDL_SCANCODE_ESCAPE, 0);
    palette_run("zoom out");
    ctrl(SDL_SCANCODE_K);
    CHECK_STR(palette_first(), "Zoom out");
    CHECK_STR(palette_item(1)->name, "Mark this spot");
    // What can't be done now is left out, used or not.
    key(SDL_SCANCODE_ESCAPE, 0);
    palette_run("zoom res");
    palette_run("mark this");
    ctrl(SDL_SCANCODE_K);
    CHECK_STR(palette_first(), "Mark this spot");
    CHECK_STR(palette_item(1)->name, "Zoom out"); // Reset zoom is gone at 100%
}

TEST(palette_works_with_the_mouse) {
    launch(doc("sample.pdf"));
    ctrl(SDL_SCANCODE_K);
    type("zoom");
    PaletteLayout l = palette_at();
    int i = palette_find("Zoom out");
    REQUIRE(i >= 0);
    float x = l.panel.x + 50, y = l.panel.y + l.list_y + ((float)i + 0.5f) * l.row_h;
    // Hovering shades the entry, but doesn't select it.
    REQUIRE(i > 0);
    Patch row = patch_take((SDL_FRect){ x, y - 8, 200, 16 });
    mouse_move(x, y);
    CHECK_INT(palette.selected, 0);
    CHECK_INT(palette.hover, i);
    CHECK(patch_changed(row) > 0);
    click(x, y);
    CHECK(!palette.open);
    CHECK_INT(zoom_percent(reader()->zoom), 90);
    // A click elsewhere closes it and does nothing else.
    ctrl(SDL_SCANCODE_K);
    PaneGeometry g = geometry();
    click((float)g.view.x + 20, (float)(g.view.y + g.view.h) - 20);
    CHECK(!palette.open);
    CHECK(!reader()->has_selection);
    // The wheel scrolls a long list.
    ctrl(SDL_SCANCODE_K);
    l = palette_at();
    wheel(l.panel.x + 50, l.panel.y + l.list_y + 20, 0, -1);
    CHECK(palette.list_scroll > 0);
    // So does a touchpad with natural scrolling, fingers going up.
    int was = palette.list_scroll;
    touchpad_natural_up(l.panel.x + 50, l.panel.y + l.list_y + 20, 1.0f);
    CHECK(palette.list_scroll > was);
    key(SDL_SCANCODE_ESCAPE, 0);
    // A recent file opens where the modifiers say, as with Enter.
    ctrl(SDL_SCANCODE_O);
    type("labels");
    shift(SDL_SCANCODE_RETURN);
    ctrl(SDL_SCANCODE_K);
    type("sample.pdf");
    i = palette_find("sample.pdf");
    REQUIRE(i >= 0);
    l = palette_at();
    T.mods = SDL_KMOD_LCTRL;
    click(l.panel.x + 50, l.panel.y + l.list_y + ((float)i + 0.5f) * l.row_h);
    T.mods = 0;
    CHECK_INT(tab_count, 1);
    CHECK_INT(pane_count(tab()->root), 2);
    CHECK_STR(reader()->path, doc("sample.pdf"));
}

// --- Skins -----------------------------------------------------------------------------

#define CHECK_COLOR_NEAR_PAPER(rgb) \
    do { uint32_t w_ = (rgb); \
         if (!color_near(paper_color(), w_, 3)) fail(__FILE__, __LINE__, "paper is #%06X, expected #%06X", paper_color(), w_); \
    } while (0)

#define CHECK_UI_COLORS(t) \
    do { const Theme *t_ = (t); \
         if (!color_near(window_bg_color(), t_->window_bg, 2)) fail(__FILE__, __LINE__, "window background is #%06X, expected #%06X", window_bg_color(), t_->window_bg); \
         if (!color_near(toolbar_color(), t_->panel, 2)) fail(__FILE__, __LINE__, "toolbar is #%06X, expected #%06X", toolbar_color(), t_->panel); \
    } while (0)

TEST(toolbar_menu_sets_the_skin_which_leaves_the_pages_alone) {
    launch(doc("sample.pdf"));
    toolbar_menu(MENU_SKIN_FAIRYTALE);
    CHECK_INT(theme.skin, SKIN_FAIRYTALE);
    CHECK_UI_COLORS(&THEME_FAIRYTALE_LIGHT);
    CHECK_COLOR_NEAR_PAPER(0xFFFFFF);
    CHECK_CONTAINS(read_file(settings_file()), "skin fairytale\n");
    // Its dark look; dark pages are recolored as in the default skin.
    toolbar_menu(MENU_UI_DARK);
    CHECK_UI_COLORS(&THEME_FAIRYTALE_DARK);
    toolbar_menu(MENU_DOC_DARK);
    CHECK_COLOR_NEAR_PAPER(THEME_DARK.paper);
    toolbar_menu(MENU_SKIN_DEFAULT);
    CHECK_INT(theme.skin, SKIN_DEFAULT);
    CHECK_UI_COLORS(&THEME_DARK);
    CHECK_COLOR_NEAR_PAPER(THEME_DARK.paper);
    CHECK_CONTAINS(read_file(settings_file()), "skin default\n");
}

TEST(palette_sets_the_skin_and_the_settings_file_keeps_it) {
    write_file(settings_file(), "skin fairytale\n");
    launch(doc("sample.pdf"));
    CHECK_INT(theme.skin, SKIN_FAIRYTALE);
    CHECK_UI_COLORS(&THEME_FAIRYTALE_LIGHT);
    // Only the other skins are offered.
    ctrl(SDL_SCANCODE_K);
    type("skin");
    CHECK(palette_find("Skin: Default") >= 0);
    CHECK(palette_find("Skin: Tropical") >= 0);
    CHECK_INT(palette_find("Skin: Fairytale"), -1);
    key(SDL_SCANCODE_ESCAPE, 0);
    palette_run("skin default");
    CHECK_INT(theme.skin, SKIN_DEFAULT);
    CHECK_UI_COLORS(&THEME_LIGHT);
    palette_run("pink");
    CHECK_INT(theme.skin, SKIN_FAIRYTALE);
    CHECK_CONTAINS(read_file(settings_file()), "skin fairytale\n");
}

static bool is_tropical_river(uint32_t c) { return color_near(c, theme.dark ? 0x1F7F86 : 0x35B3BF, 4); }
static bool is_alligator(uint32_t c)      { return color_near(c, theme.dark ? 0x4C8A4A : 0x5FA552, 4); }
static bool is_tropical_sun(uint32_t c)   { return color_near(c, theme.dark ? 0xFFB347 : 0xFFD34D, 4); }

// The Tropical skin's pictures in the tab bar and toolbar: the river all
// along the bottom of the toolbar, the alligator, the sun. Or none of them.
static void check_tropical_pictures(const char *file, int line, bool there) {
    int w, h;
    output_size(&w, &h);
    float tabs_h = (float)tab_bar_height(1.0f), bar_h = (float)toolbar_height(1.0f);
    int river = count_pixels((SDL_FRect){ 0, tabs_h + bar_h - 1, (float)w, 1 }, is_tropical_river);
    int gator = count_pixels((SDL_FRect){ 0, tabs_h, (float)w, bar_h }, is_alligator);
    int sun   = count_pixels((SDL_FRect){ (float)w - 200, 0, 200, tabs_h }, is_tropical_sun);
    if (there ? river != w || gator < 100 || sun < 50 : river + gator + sun > 0) {
        fail(file, line, "river %d of %d, alligator %d, sun %d pixels", river, w, gator, sun);
    }
}
#define CHECK_TROPICAL_PICTURES(there) check_tropical_pictures(__FILE__, __LINE__, there)

TEST(the_tropical_skin_has_a_river_light_and_dark) {
    launch(doc("sample.pdf"));
    CHECK_TROPICAL_PICTURES(false);
    toolbar_menu(MENU_SKIN_TROPICAL);
    CHECK_INT(theme.skin, SKIN_TROPICAL);
    CHECK_UI_COLORS(&THEME_TROPICAL_LIGHT);
    CHECK_COLOR_NEAR_PAPER(0xFFFFFF);
    CHECK_TROPICAL_PICTURES(true);
    CHECK_CONTAINS(read_file(settings_file()), "skin tropical\n");
    toolbar_menu(MENU_UI_DARK);
    CHECK_UI_COLORS(&THEME_TROPICAL_DARK);
    CHECK_COLOR_NEAR_PAPER(0xFFFFFF); // the pages are the document theme's
    CHECK_TROPICAL_PICTURES(true);
    toolbar_menu(MENU_DOC_DARK);
    CHECK_COLOR_NEAR_PAPER(THEME_DARK.paper);
    // Straight to another skin and back, from the palette.
    palette_run("skin fairytale");
    CHECK_UI_COLORS(&THEME_FAIRYTALE_DARK);
    CHECK_TROPICAL_PICTURES(false);
    palette_run("jungle");
    CHECK_INT(theme.skin, SKIN_TROPICAL);
    CHECK_UI_COLORS(&THEME_TROPICAL_DARK);
}

// Where the alligator starts in the toolbar: the first column of its green, or -1.
static int alligator_x(void) {
    int w, h;
    output_size(&w, &h);
    float tabs_h = (float)tab_bar_height(1.0f), bar_h = (float)toolbar_height(1.0f);
    for (int x = 0; x < w; x++) {
        if (count_pixels((SDL_FRect){ (float)x, tabs_h, 1, bar_h }, is_alligator) > 0) return x;
    }
    return -1;
}

TEST(the_toolbar_picture_stays_put_while_searching) {
    write_file(settings_file(), "skin tropical\n");
    launch(doc("book.epub"), doc("sample.pdf"));
    int x = alligator_x();
    CHECK(x >= 0);
    // Whatever the match count says, and however wide that is.
    ctrl(SDL_SCANCODE_F);
    for (const char *c = "the zzz"; *c; c++) {
        type((char[]){ *c, 0 });
        CHECK_INT(alligator_x(), x);
    }
    CHECK_INT(reader()->search.hit_count, 0);
    key(SDL_SCANCODE_ESCAPE, 0);
    CHECK_INT(alligator_x(), x);
    // And in a document without the book page box.
    ctrl(SDL_SCANCODE_TAB);
    CHECK_STR(reader()->path, doc("book.epub"));
    CHECK_INT(alligator_x(), x);
}

TEST(the_tropical_skin_is_read_from_the_settings_file) {
    write_file(settings_file(), "skin tropical\n");
    launch(doc("sample.pdf"));
    CHECK_UI_COLORS(&THEME_TROPICAL_LIGHT);
    CHECK_TROPICAL_PICTURES(true);
    ctrl(SDL_SCANCODE_K);
    type("skin");
    CHECK_INT(palette_find("Skin: Tropical"), -1); // what it is now
    CHECK(palette_find("Skin: Default") >= 0);
    CHECK(palette_find("Skin: Fairytale") >= 0);
    key(SDL_SCANCODE_ESCAPE, 0);
    // The sidebar is light green, not the toolbar's sand.
    key(SDL_SCANCODE_F12, 0);
    PaneGeometry g = geometry();
    CHECK_COLOR(10, g.view.y + g.view.h - 10, 0xE6F5DC);
}

// Whether the goose's pink bow shows anywhere along the bottom of the window.
static bool goose_bow_showing(void) {
    int w, h;
    output_size(&w, &h);
    for (int y = h - 130; y < h; y += 2) {
        for (int x = 0; x < w; x += 2) {
            if (color_near(pixel((float)x, (float)y), 0xFF8CC2, 4)) return true;
        }
    }
    return false;
}

TEST(honk_calls_the_goose_only_in_the_fairytale_skin) {
    launch(doc("sample.pdf"));
    ctrl(SDL_SCANCODE_K);
    type("honk");
    CHECK_INT(palette_find("Honk!"), -1); // a secret of the Fairytale skin
    key(SDL_SCANCODE_ESCAPE, 0);

    toolbar_menu(MENU_SKIN_FAIRYTALE);
    ctrl(SDL_SCANCODE_K);
    type("hon");
    CHECK_INT(palette_find("Honk!"), -1); // the whole word
    type("k");
    CHECK_STR(palette_first(), "Honk!");
    key(SDL_SCANCODE_ESCAPE, 0);
    CHECK(!goose_bow_showing());
    palette_run("Goose");
    CHECK(goose_flight.active);
    // She waddles in; keys and clicks don't stop her.
    wait_ms(2400);
    CHECK(goose_bow_showing());
    key(SDL_SCANCODE_ESCAPE, 0);
    key(SDL_SCANCODE_J, 0);
    click(500, 400);
    CHECK(goose_flight.active);
    // ...and she's off.
    for (int i = 0; i < 160 && goose_flight.active; i++) wait_ms(100);
    CHECK(!goose_flight.active);
    CHECK(!goose_bow_showing());
    // She isn't listed among the recently used commands.
    ctrl(SDL_SCANCODE_K);
    CHECK_INT(palette_find("Honk!"), -1);
}

// --- Little things ------------------------------------------------------------------------

TEST(toolbar_buttons_have_tooltips) {
    launch(doc("sample.pdf"));
    SDL_FRect z = toolbar().zoom_in;
    SDL_FRect below = { z.x, z.y + z.h + 2, 150, 26 };
    Patch none = patch_take(below);
    mouse_move(z.x + z.w / 2, z.y + z.h / 2);
    CHECK_INT(patch_changed(none), 0); // not yet
    wait_ms(TOOLTIP_DELAY_MS + 200);
    CHECK(patch_changed(none) > 50);
    // It goes when the mouse does.
    mouse_move(500, 400);
    CHECK_INT(patch_changed(none), 0);
}

TEST(hovering_a_link_says_where_it_goes) {
    launch(doc("sample.pdf"));
    PaneGeometry g = geometry();
    SDL_FRect corner = { (float)g.view.x, (float)(g.view.y + g.view.h) - 40, 200, 40 };
    Patch none = patch_take(corner);
    SDL_FPoint p = text_point(0, "go to page seven");
    mouse_move(p.x, p.y);
    CHECK(patch_changed(none) > 50); // "Page 7"
    p = text_point(0, "Kakapo test document");
    mouse_move(p.x, p.y);
    CHECK_INT(patch_changed(none), 0);
}

// =============================================================================
// The list
// =============================================================================

typedef struct {
    const char *name;
    void (*fn)(void);
} Test;

#define T_(name) { #name, test_##name }
static const Test TESTS[] = {
    T_(opens_pdf_from_command_line),
    T_(epub_is_laid_out_once_at_a_fixed_page_size),
    T_(no_files_and_no_session_start_with_the_open_dialog),
    T_(files_that_cant_be_opened_are_skipped),
    T_(file_names_with_line_breaks_are_refused),
    T_(opening_an_open_file_again_switches_to_it),
    T_(arrows_and_j_k_scroll_a_little),
    T_(page_down_page_up_and_space_scroll_a_screen),
    T_(home_and_end_go_to_the_ends),
    T_(left_right_h_l_go_by_page),
    T_(mouse_wheel_scrolls),
    T_(touchpad_scrolls_the_way_the_desktop_says),
    T_(touchpad_scrolls_slower_than_a_wheel),
    T_(shift_wheel_scrolls_sideways_when_zoomed_in),
    T_(plus_minus_and_ctrl_keys_zoom),
    T_(zoom_stops_at_the_ends_of_its_range),
    T_(toolbar_zoom_buttons_and_box),
    T_(pages_before_and_after_the_view_are_rendered_ahead),
    T_(a_page_not_rendered_yet_is_blank_and_scrolling_goes_on),
    T_(a_blank_page_is_dark_in_the_dark_theme),
    T_(zooming_shows_the_old_page_stretched_until_the_new_one_is_rendered),
    T_(pages_no_longer_wanted_stop_rendering),
    T_(many_small_pages_in_view_all_get_rendered),
    T_(scrollbar_track_click_jumps_and_thumb_drags),
    T_(horizontal_scrollbar_when_pages_are_wider_than_the_pane),
    T_(a_wide_page_makes_the_whole_document_scroll_sideways),
    T_(page_box_goes_to_a_page),
    T_(book_page_box_uses_the_pdfs_page_labels),
    T_(book_page_box_learns_the_books_numbering),
    T_(search_finds_matches_and_steps_through_them),
    T_(escape_hides_the_search_highlights),
    T_(slash_starts_a_search_and_keys_type_into_the_box),
    T_(the_input_method_is_told_where_the_text_box_is),
    T_(composing_text_shows_in_the_search_box_until_it_is_committed),
    T_(composing_text_goes_in_at_the_caret_of_the_palette_and_open_dialog),
    T_(moving_the_focus_drops_the_composing_text),
    T_(search_without_matches_stays_put),
    T_(search_scrolls_sideways_to_a_match),
    T_(search_starts_from_where_you_are),
    T_(ctrl_c_copies_lines_joined_into_paragraphs),
    T_(getting_the_selected_text_reports_mupdf_errors),
    T_(double_click_selects_a_word_and_triple_click_a_line),
    T_(selection_goes_across_pages),
    T_(dragging_off_the_text_pans),
    T_(switching_tabs_mid_pan_ends_the_pan),
    T_(double_click_selects_japanese_words_by_kind_of_character),
    T_(clicking_a_link_jumps_and_back_forward_return),
    T_(the_cursor_says_what_a_click_does),
    T_(web_and_mail_links_open_outside_and_others_dont),
    T_(ctrl_click_opens_a_link_in_a_new_split),
    T_(epub_links_go_to_other_chapters),
    T_(m_marks_a_spot_to_come_back_to),
    T_(back_goes_to_the_previous_document),
    T_(right_click_menu_copies_and_searches_the_selection),
    T_(right_click_menu_on_links),
    T_(right_click_menu_copies_an_image_from_a_pdf),
    T_(right_click_menu_copies_an_image_from_an_epub),
    T_(right_click_menu_back_forward_mark_and_panes),
    T_(i_switches_the_document_theme),
    T_(toolbar_menu_sets_both_themes),
    T_(toolbar_menu_sets_the_skin_which_leaves_the_pages_alone),
    T_(palette_sets_the_skin_and_the_settings_file_keeps_it),
    T_(the_tropical_skin_has_a_river_light_and_dark),
    T_(the_toolbar_picture_stays_put_while_searching),
    T_(the_tropical_skin_is_read_from_the_settings_file),
    T_(honk_calls_the_goose_only_in_the_fairytale_skin),
    T_(auto_themes_follow_the_desktop_live),
    T_(themes_are_read_from_the_settings_file),
    T_(document_properties_show_metadata_and_fonts),
    T_(document_properties_of_an_epub),
    T_(about_box_says_which_reader_this_is),
    T_(version_matches_the_metainfo_file),
    T_(sidebar_shows_the_table_of_contents),
    T_(sidebar_says_when_there_is_no_table_of_contents),
    T_(sidebar_for_an_epub),
    T_(sidebar_is_per_pane_and_its_edge_drags),
    T_(sidebar_scrollbar_when_the_contents_do_not_fit),
    T_(tabs_switch_with_keys),
    T_(ctrl_tab_goes_back_through_recently_used_tabs),
    T_(switching_back_to_a_recent_tab_shows_its_pages_at_once),
    T_(ctrl_tab_cycling_past_old_tabs_keeps_only_recent_ones_rendered),
    T_(tabs_restored_but_not_looked_at_render_nothing),
    T_(tab_bar_clicks_close_and_drags),
    T_(ctrl_w_closes_tabs_and_the_last_one_quits),
    T_(ctrl_o_and_ctrl_t_open_a_file_in_a_new_tab),
    T_(enter_with_modifiers_opens_the_file_here_or_in_a_split),
    T_(the_first_blank_tab_takes_the_file_opened),
    T_(ctrl_shift_t_reopens_closed_tabs_where_they_were),
    T_(ctrl_enter_splits_and_each_pane_scrolls_on_its_own),
    T_(a_split_shows_the_pages_already_rendered_at_once),
    T_(a_split_takes_the_page_layout_without_loading_pages),
    T_(dragging_a_divider_resizes_panes),
    T_(panes_too_small_to_share_dont_split),
    T_(ctrl_shift_t_reopens_closed_panes_in_their_split),
    T_(closing_a_tab_or_pane_lets_go_of_its_file),
    T_(ctrl_shift_t_after_the_drive_is_gone_brings_back_a_missing_tab),
    T_(ctrl_shift_t_remembers_the_last_twenty_closed),
    T_(open_dialog_lists_folders_then_documents),
    T_(open_dialog_filters_and_goes_into_folders),
    T_(open_dialog_keeps_the_document_when_a_file_wont_open),
    T_(opening_another_file_after_hovering_a_link),
    T_(file_picker_offers_markdown_when_mupdf_opens_it),
    T_(only_the_formats_the_reader_supports_open),
    T_(file_picker_opens_the_file_in_a_new_tab),
    T_(file_picker_opens_several_files_in_tabs_of_their_own),
    T_(file_picker_fills_the_blank_tab_with_the_first_of_several),
    T_(file_picker_says_which_of_several_files_were_left_out),
    T_(kanji_are_japanese_unless_marked_otherwise),
    T_(flatpak_mupdf_leaves_out_what_a_reader_never_uses),
    T_(open_dialog_dims_the_document_behind_it),
    T_(open_dialog_spells_out_the_keys_that_open_a_file),
    T_(ctrl_p_quick_opens_recently_read_files),
    T_(open_dialog_works_with_the_mouse),
    T_(quick_open_matches_words_in_any_order),
    T_(quick_open_works_with_the_mouse),
    T_(a_click_outside_the_open_dialog_closes_it),
    T_(a_click_outside_the_first_open_dialog_does_not_quit),
    T_(session_restores_tabs_panes_and_places),
    T_(session_tabs_open_when_first_shown),
    T_(places_are_saved_while_reading_and_survive_a_crash),
    T_(saving_while_reading_skips_files_that_havent_changed),
    T_(hand_edited_session_history_and_settings_files_are_read),
    T_(ctrl_r_and_f5_reload_a_changed_file_where_it_was),
    T_(reloading_a_file_reloads_every_pane_showing_it),
    T_(a_file_missing_at_startup_keeps_its_tab_until_ctrl_r_opens_it),
    T_(switching_to_a_missing_tab_tries_it_again),
    T_(a_missing_pane_keeps_its_place_in_a_split_until_f5_opens_it),
    T_(a_missing_tab_closes_with_ctrl_w),
    T_(a_file_lent_until_logout_is_chosen_again_with_ctrl_r),
    T_(reopening_a_file_comes_back_where_it_was_left),
    T_(a_second_launch_hands_its_files_to_the_running_reader),
    T_(a_second_launch_doesnt_pass_on_file_names_with_line_breaks),
    T_(toolbar_buttons_have_tooltips),
    T_(hovering_a_link_says_where_it_goes),
    T_(ctrl_k_ctrl_shift_p_colon_and_alt_x_open_the_palette),
    T_(palette_runs_commands_and_shows_their_keys),
    T_(palette_lists_only_what_can_be_done_now),
    T_(palette_matches_fuzzily_and_by_other_words),
    T_(palette_goes_to_a_page),
    T_(palette_opens_recent_files),
    T_(a_portal_file_shows_its_real_path),
    T_(a_folder_opens_in_one_tab_with_its_tree),
    T_(ctrl_click_in_a_folder_tree_splits),
    T_(right_click_in_a_folder_tree_offers_ways_to_open),
    T_(ctrl_p_in_a_folder_tab_lists_its_documents_first),
    T_(quick_open_can_show_only_the_folders_documents),
    T_(ctrl_p_does_not_wait_for_a_slow_folder),
    T_(find_file_in_folder_lists_all_its_documents),
    T_(folders_are_remembered_and_their_tabs_restored),
    T_(a_folder_tree_follows_the_folder_and_scrolls),
    T_(a_portal_folder_is_listed_by_its_real_path),
    T_(search_folder_lists_matches_and_opens_them_in_the_folders_tab),
    T_(search_all_open_documents_finds_them_in_any_tab_or_pane),
    T_(matches_open_beside_the_list_or_in_a_new_tab),
    T_(a_list_of_matches_scrolls_and_collapses),
    T_(a_list_of_matches_is_a_pane_like_others_but_not_saved),
    T_(searching_many_documents_can_be_interrupted),
    T_(searching_a_folder_of_jpeg_2000_scans),
    T_(searching_a_slow_folder_shows_at_once_that_it_is_searching),
    T_(palette_offers_searching_many_documents),
    T_(palette_puts_recently_used_commands_first),
    T_(palette_works_with_the_mouse),
};
#undef T_
constexpr int TEST_COUNT = sizeof(TESTS) / sizeof(TESTS[0]);

// =============================================================================
// Running a test (in its own process)
// =============================================================================

[[noreturn]] static void finish(void) {
    quit();
    remove_runtime_dir();
    printf("%s: %d failure%s\n", T.name, T.failures, T.failures == 1 ? "" : "s");
    fflush(stdout);
    _exit(T.failures > 0 ? 1 : 0);
}

static int test_thread(void *arg) {
    ((const Test *)arg)->fn();
    finish();
}

static void env_dir(const char *var, const char *sub) {
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/%s", T.out, sub);
    mkdir(path, 0755);
    setenv(var, path, 1);
}

// Everything the reader reads from outside, pointed into this test's folder.
static void set_up_environment(void) {
    env_dir("XDG_STATE_HOME", "state");
    env_dir("XDG_CONFIG_HOME", "config");
    env_dir("XDG_DATA_HOME", "data");
    // A short folder of its own: socket paths must fit in 108 bytes, and
    // a longer one would fall back to /tmp (which the user's reader may use).
    snprintf(T.runtime, sizeof(T.runtime), "/tmp/kakapo-test-XXXXXX");
    if (!mkdtemp(T.runtime)) { perror("mkdtemp"); exit(1); }
    setenv("XDG_RUNTIME_DIR", T.runtime, 1);
    setenv("SDL_VIDEO_DRIVER", "offscreen", 1);
    setenv("SDL_RENDER_DRIVER", "software", 1);
    setenv("READER_THEME", "light", 1);
    setenv("READER_FILE_PICKER", "overlay", 1);
    unsetenv("XDG_ACTIVATION_TOKEN");
    setenv("KAKAPO_TEST_OUT", T.out, 1);

    // The fake xdg-open, first on the PATH.
    char bin[PATH_MAX], script[PATH_MAX + 32], path[PATH_MAX * 2];
    snprintf(bin, sizeof(bin), "%s/bin", T.out);
    mkdir(bin, 0755);
    snprintf(script, sizeof(script), "%s/xdg-open", bin);
    write_text_file(script, "#!/bin/sh\nprintf '%s\\n' \"$*\" >> \"$KAKAPO_TEST_OUT/xdg-open.log\"\n");
    chmod(script, 0755);
    const char *old = getenv("PATH");
    snprintf(path, sizeof(path), "%s:%s", bin, old ? old : "/usr/bin:/bin");
    setenv("PATH", path, 1);
}

static int run_one(const char *name, int phase) {
    const Test *test = nullptr;
    for (int i = 0; i < TEST_COUNT; i++) {
        if (strcmp(TESTS[i].name, name) == 0) test = &TESTS[i];
    }
    if (!test) {
        fprintf(stderr, "no test called %s\n", name);
        return 2;
    }
    T.name = test->name;
    T.phase = phase;
    T.sidebar_w = SIDEBAR_W_PX;
    snprintf(T.out, sizeof(T.out), "%s/out/%s", T.base, name);
    set_up_environment();
    alarm(TEST_TIMEOUT_S);
    setvbuf(stdout, nullptr, _IOLBF, 0);
    if (phase == 0) {
        // The window size for every test, unless a test writes its own session.
        char line[64];
        snprintf(line, sizeof(line), "window %d %d 0\n", WINDOW_W, WINDOW_H);
        write_file(session_file(), line);
    }
    printf("== %s (phase %d)\n", name, phase);

    T.launch = SDL_CreateSemaphore(0);
    T.parked = SDL_CreateSemaphore(0);
    T.resume = SDL_CreateSemaphore(0);
    SDL_Thread *thread = SDL_CreateThread(test_thread, "test", (void *)test);
    SDL_DetachThread(thread);

    // The reader runs here, on the main thread, once the test says so.
    SDL_WaitSemaphore(T.launch);
    reader_main(T.argc, T.argv);
    T.quit = true;
    SDL_SignalSemaphore(T.parked);
    for (;;) pause(); // the test thread exits the process
}

// =============================================================================
// The runner
// =============================================================================

static int remove_entry(const char *path, const struct stat *st, int flag, struct FTW *ftw) {
    return remove(path);
}

static void remove_tree(const char *path) {
    nftw(path, remove_entry, 16, FTW_DEPTH | FTW_PHYS);
}

static double now_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static bool wanted(const char *name, int argc, char **argv) {
    if (argc <= 1) return true;
    for (int i = 1; i < argc; i++) {
        if (strstr(name, argv[i])) return true;
    }
    return false;
}

static void print_log(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[4096];
    while (fgets(line, sizeof(line), f)) printf("    %s", line);
    fclose(f);
}

static int run_all(int argc, char **argv, const char *base) {
    char out[PATH_MAX];
    snprintf(out, sizeof(out), "%s/out", base);
    mkdir(out, 0755);

    int jobs = (int)sysconf(_SC_NPROCESSORS_ONLN);
    jobs = SDL_clamp(jobs, 1, 8);
    struct { pid_t pid; int test; double start; } running[8] = {};
    int n_running = 0, next = 0, passed = 0, failed = 0, total = 0;
    const char *failed_names[TEST_COUNT];
    for (int i = 0; i < TEST_COUNT; i++) total += wanted(TESTS[i].name, argc, argv);
    if (total == 0) {
        fprintf(stderr, "no tests match\n");
        return 2;
    }
    double t0 = now_s();
    while (next < TEST_COUNT || n_running > 0) {
        while (n_running < jobs && next < TEST_COUNT) {
            int i = next++;
            if (!wanted(TESTS[i].name, argc, argv)) continue;
            char dir[PATH_MAX], log[PATH_MAX + 8];
            snprintf(dir, sizeof(dir), "%s/%s", out, TESTS[i].name);
            remove_tree(dir);
            mkdir(dir, 0755);
            snprintf(log, sizeof(log), "%s/log", dir);
            posix_spawn_file_actions_t fa;
            posix_spawn_file_actions_init(&fa);
            posix_spawn_file_actions_addopen(&fa, 1, log, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            posix_spawn_file_actions_adddup2(&fa, 1, 2);
            char *child_argv[] = { T.exe, "--one", (char *)TESTS[i].name, nullptr };
            pid_t pid;
            extern char **environ;
            if (posix_spawn(&pid, T.exe, &fa, nullptr, child_argv, environ) != 0) {
                printf("FAIL %s: could not start it\n", TESTS[i].name);
                failed_names[failed++] = TESTS[i].name;
                continue;
            }
            posix_spawn_file_actions_destroy(&fa);
            running[n_running++] = (typeof(running[0])){ pid, i, now_s() };
        }
        int status;
        pid_t pid = wait(&status);
        if (pid < 0) break;
        for (int k = 0; k < n_running; k++) {
            if (running[k].pid != pid) continue;
            const char *name = TESTS[running[k].test].name;
            double secs = now_s() - running[k].start;
            char log[PATH_MAX];
            snprintf(log, sizeof(log), "%s/%s/log", out, name);
            if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
                printf("ok   %-48s %5.1fs\n", name, secs);
                passed++;
            } else {
                if (WIFSIGNALED(status)) {
                    printf("FAIL %-48s %5.1fs  (killed by signal %d%s)\n", name, secs, WTERMSIG(status),
                           WTERMSIG(status) == SIGALRM ? ": timed out" : "");
                } else {
                    printf("FAIL %-48s %5.1fs\n", name, secs);
                }
                print_log(log);
                failed_names[failed++] = name;
            }
            fflush(stdout);
            running[k] = running[--n_running];
            break;
        }
    }
    printf("\n%d passed, %d failed (%.1fs)\n", passed, failed, now_s() - t0);
    for (int i = 0; i < failed; i++) printf("  failed: %s\n", failed_names[i]);
    if (failed) printf("Logs and screenshots: %s/<test>/\n", out);
    return failed > 0 ? 1 : 0;
}

int main(int argc, char **argv) {
    if (!realpath("/proc/self/exe", T.exe)) snprintf(T.exe, sizeof(T.exe), "%s", argv[0]);
    // build/kakapo-test -> build/test/docs
    snprintf(T.base, sizeof(T.base), "%s", T.exe);
    char *slash = strrchr(T.base, '/');
    if (slash) *slash = 0;
    snprintf(T.base + strlen(T.base), sizeof(T.base) - strlen(T.base), "/test");
    mkdir(T.base, 0755);
    snprintf(T.docs, sizeof(T.docs), "%s/docs", T.base);

    if (argc >= 3 && strcmp(argv[1], "--one") == 0) {
        int phase = argc >= 5 && strcmp(argv[3], "--phase") == 0 ? atoi(argv[4]) : 0;
        return run_one(argv[2], phase);
    }
    if (argc >= 2 && strcmp(argv[1], "--reader") == 0) {
        // Just the reader (for a test to launch a second one).
        argv[1] = argv[0];
        return reader_main(argc - 1, argv + 1);
    }
    if (argc >= 2 && strcmp(argv[1], "--list") == 0) {
        for (int i = 0; i < TEST_COUNT; i++) printf("%s\n", TESTS[i].name);
        return 0;
    }
    if (argc >= 3 && strcmp(argv[1], "--docs") == 0) {
        make_docs(argv[2]);
        printf("wrote the test documents to %s\n", argv[2]);
        return 0;
    }
    if (argc >= 2 && (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0)) {
        printf("usage: %s [names...]   run the tests (whose names contain any of these words)\n"
               "       %s --list       list them\n"
               "       %s --docs DIR   write the test documents to DIR\n", argv[0], argv[0], argv[0]);
        return 0;
    }
    make_docs(T.docs);
    return run_all(argc, argv, T.base);
}
