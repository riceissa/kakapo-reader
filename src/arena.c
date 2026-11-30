// Arenas: memory for things that all die together, freed in one go.
// #included from main.c.
//
// An arena reserves a big range of address space the first time something
// is pushed, and commits (makes usable) pages from its start as pushes need
// them. It never moves, so pointers into it stay valid until arena_release.
// Reserving costs only address space; just the committed pages use memory.
// A zeroed Arena (= {}) is ready to use.

#include <sys/mman.h>

constexpr size_t ARENA_RESERVE = (size_t)64 << 30; // address space per arena (64 GiB)
constexpr size_t ARENA_COMMIT  = (size_t)1 << 20;  // commit in steps of 1 MiB
constexpr size_t ARENA_ALIGN   = 16;               // enough for any type we push

typedef struct {
    unsigned char *base; // nullptr until the first push
    size_t used;
    size_t committed;
} Arena;

// `size` zeroed bytes at offset `start`. Out of memory is fatal, as a
// failed malloc would be sooner or later anyway.
static void *arena_push_at(Arena *a, size_t start, size_t size) {
    if (!a->base) {
        void *p = mmap(nullptr, ARENA_RESERVE, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        if (p == MAP_FAILED) {
            perror("fatal: could not reserve arena");
            abort();
        }
        a->base = p;
    }
    if (size > ARENA_RESERVE - start) {
        fprintf(stderr, "fatal: arena full\n");
        abort();
    }
    size_t end = start + size;
    if (end > a->committed) {
        size_t commit = SDL_min((end + ARENA_COMMIT - 1) / ARENA_COMMIT * ARENA_COMMIT, ARENA_RESERVE);
        if (mprotect(a->base + a->committed, commit - a->committed, PROT_READ | PROT_WRITE) != 0) {
            perror("fatal: could not commit arena memory");
            abort();
        }
        a->committed = commit;
    }
    a->used = end;
    memset(a->base + start, 0, size); // reused after arena_reset, so not zero already
    return a->base + start;
}

// `size` zeroed bytes, aligned for any type.
static void *arena_push(Arena *a, size_t size) {
    return arena_push_at(a, (a->used + ARENA_ALIGN - 1) & ~(ARENA_ALIGN - 1), size);
}

// For an arena that holds one array and nothing else: `size` more zeroed
// bytes right after the last ones, with no alignment padding, so the array
// stays in one piece at a->base and never moves as it grows.
static void *arena_append(Arena *a, size_t size) {
    return arena_push_at(a, a->used, size);
}

static char *arena_strdup(Arena *a, const char *s) {
    size_t n = strlen(s) + 1;
    return memcpy(arena_push(a, n), s, n);
}

// Empty the arena to fill it again. Its memory stays committed for reuse.
static void arena_reset(Arena *a) {
    a->used = 0;
}

// Give back everything; the arena is empty (and zeroed) again after.
static void arena_release(Arena *a) {
    if (a->base) munmap(a->base, ARENA_RESERVE);
    *a = (Arena){};
}
