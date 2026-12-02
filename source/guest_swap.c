#include "guest_swap.h"
#include "guest.h"
#include "lz4.h"

#include <stdlib.h>
#include <string.h>
#ifdef __3DS__
#include <3ds.h>
#endif

#define SWAP_PAGE GUEST_PAGE_SIZE
/* LZ4's worst case for one page; used as the per-page compression scratch. */
#define SWAP_TMP_BYTES (SWAP_PAGE + SWAP_PAGE / 255 + 32)
/* How many candidates one safe point may inspect before returning to the
 * guest.  A whole 32 MiB of anonymous pages is 8192 pages, so one pass can
 * reclaim the full target without ever holding the CPU for long. */
#define SWAP_SCAN_PER_TICK 8192u

typedef struct {
    uint32_t key;   /* slab index << 28 | page (pages are < 2^28) */
    uint32_t len;
    uint8_t *data;
    uint8_t state;  /* low 2 bits: 0 empty, 1 used, 2 tombstone;
                     * bit 2: data came from the linear heap */
} SwapEntry;
#define SE_KIND(e)      ((e)->state & 3u)
#define SE_EMPTY        0u
#define SE_USED         1u
#define SE_TOMBSTONE    2u
#define SE_LINEAR_BIT   4u

struct GuestSwap {
    GuestMemory *m;
    int on;
    size_t budget;          /* compressed payload ceiling                */
    size_t stored;          /* current compressed payload bytes         */
    uint32_t target_pages;  /* anonymous resident ceiling, 0 = no ceil. */
    uint32_t resident_pages;
    SwapEntry *tab;
    uint32_t cap, used, tombs;
    int tab_linear;         /* tab was allocated from the linear heap */
    uint8_t **pool;         /* recycled 4 KiB blocks                    */
    uint32_t pool_n, pool_cap;
    uint32_t cursor_slab, cursor_page;
    void *lz4;              /* LZ4 stream state (heap, no 16 KiB stack)  */
    uint8_t tmp[SWAP_TMP_BYTES];
    GuestSwapStats st;
};

/* The key stays unique across slab slots: pages per slab are < 2^28. */
#define SWAP_KEY_SLAB_BITS 28u
#define SWAP_KEY_MAX_PAGE ((uint32_t)1u << SWAP_KEY_SLAB_BITS)

static uint32_t swap_key(const GuestMemory *m, const GuestSlab *s, uint32_t p) {
    unsigned si = (unsigned)(s - m->slabs);
    return (si << SWAP_KEY_SLAB_BITS) | p;
}
static unsigned key_slab(uint32_t key) { return key >> SWAP_KEY_SLAB_BITS; }
static uint32_t key_hash(uint32_t key) {
    /* Pages and slab slots are both dense, so a 32-bit integer mix is enough:
     * the table never holds more than the compressed budget / 24 entries. */
    key ^= key >> 16;
    key *= 0x7feb352du;
    key ^= key >> 15;
    key *= 0x846ca68bu;
    key ^= key >> 16;
    return key;
}

static int swap_tab_linear_from_env(void) {
#ifndef __3DS__
    return 0;
#else
    static int cached = -1;
    if (cached < 0) {
        const char *s = getenv("N3DS_SWAP_TABLE_LINEAR");
        cached = !(s && *s && s[0] == '0' && !s[1]);
    }
    return cached;
#endif
}

/* ---- blob placement ------------------------------------------------------
 * The live compressed payload reached 28,759,756 B in the cell run.  Blobs
 * above 512 B (most live pages: 28.7 MB / ~15k pages ~= 1.9 KB each) can be
 * allocated one-for-one from the linear heap instead of newlib.  The move is
 * capped (default 8 MiB, N3DS_SWAP_LINEAR_MB) and reserves 2 MiB of linear, so
 * textures/arenas keep headroom; every other blob stays on malloc. */
static uint32_t g_blob_linear_cap;
static uint32_t g_blob_linear_live;
static int g_blob_linear_cfg = -1;

static int blob_linear_cap(void) {
#ifndef __3DS__
    return 0;
#else
    if (g_blob_linear_cfg < 0) {
        unsigned mb = 8;
        const char *s = getenv("N3DS_SWAP_LINEAR_MB");
        if (s && *s) {
            char *end = NULL;
            unsigned long v = strtoul(s, &end, 0);
            if (end && *end == '\0') mb = v > 24ul ? 24u : (unsigned)v;
        }
        g_blob_linear_cfg = (int)mb;
        g_blob_linear_cap = mb << 20;
    }
    return g_blob_linear_cfg;
#endif
}

static uint8_t *blob_alloc(size_t len, int *linear) {
    *linear = 0;
#ifdef __3DS__
    if (len >= 512u && blob_linear_cap() &&
        g_blob_linear_live + len <= g_blob_linear_cap &&
        linearSpaceFree() >= len + (2u << 20)) {
        void *p = linearAlloc(len);
        if (p) {
            g_blob_linear_live += (uint32_t)len;
            *linear = 1;
            return (uint8_t *)p;
        }
    }
#endif
    return (uint8_t *)malloc(len);
}

static void blob_free(uint8_t *p, int linear, size_t len) {
    if (!p) return;
#ifdef __3DS__
    if (linear) {
        if (g_blob_linear_live >= (uint32_t)len) g_blob_linear_live -= (uint32_t)len;
        else g_blob_linear_live = 0;
        linearFree(p);
        return;
    }
#endif
    (void)linear; (void)len;
    free(p);
}

static int tab_grow(struct GuestSwap *w, uint32_t cap) {
    SwapEntry *old = w->tab;
    uint32_t oldcap = w->cap;
    int old_linear = w->tab_linear;
    /* The hash table is host bookkeeping, not guest data and not a blob.  It
     * grew to 4 MiB on cumulative churn in the measured run; move it to the
     * linear heap (there is ~16 MiB free after the 32 MiB guest page pool)
     * while keeping 8 MiB for textures/arenas.  Any failure falls back to
     * newlib. */
    int linear = 0;
    SwapEntry *tab = NULL;
#ifdef __3DS__
    if (swap_tab_linear_from_env()) {
        size_t bytes = (size_t)cap * sizeof *tab;
        if (linearSpaceFree() >= bytes + (8u << 20)) {
            tab = (SwapEntry *)linearAlloc(bytes);
            if (tab) { memset(tab, 0, bytes); linear = 1; }
        }
    }
#endif
    if (!tab) tab = (SwapEntry *)calloc(cap, sizeof *tab);
    if (!tab) return -1;
    w->tab = tab;
    w->tab_linear = linear;
    w->cap = cap;
    w->used = w->tombs = 0;
    for (uint32_t i = 0; i < oldcap; ++i) {
        if (SE_KIND(&old[i]) != SE_USED) continue;
        uint32_t h = key_hash(old[i].key) & (cap - 1u);
        while (SE_KIND(&w->tab[h]) == SE_USED) h = (h + 1u) & (cap - 1u);
        w->tab[h] = old[i];
        ++w->used;
    }
    if (old) {
#ifdef __3DS__
        if (old_linear) linearFree(old);
        else
#endif
        free(old);
    }
    return 0;
}

static SwapEntry *tab_find(struct GuestSwap *w, uint32_t key, uint32_t *slot) {
    if (!w->cap) { if (slot) *slot = 0; return NULL; }
    uint32_t h = key_hash(key) & (w->cap - 1u), first_tomb = UINT32_MAX;
    for (unsigned probe = 0; probe < w->cap; ++probe) {
        SwapEntry *e = &w->tab[h];
        unsigned kind = SE_KIND(e);
        if (kind == SE_EMPTY) {
            if (slot) *slot = first_tomb != UINT32_MAX ? first_tomb : h;
            return NULL;
        }
        if (kind == SE_USED && e->key == key) { if (slot) *slot = h; return e; }
        if (kind == SE_TOMBSTONE && first_tomb == UINT32_MAX) first_tomb = h;
        h = (h + 1u) & (w->cap - 1u);
    }
    if (slot) *slot = first_tomb;
    return NULL;
}

/* Inserts (or replaces) one blob.  Takes ownership of `data`. */
static int tab_insert(struct GuestSwap *w, uint32_t key, uint8_t *data,
                      uint32_t len, int linear) {
    if (w->cap == 0 && tab_grow(w, 1024)) return -1;
    if ((w->used + w->tombs + 1u) * 10u >= w->cap * 7u) {
        uint32_t cap = w->cap * 2u;
        /* Tombstones are not live entries.  When they dominate, rehash at the
         * smallest cap that still holds the live set instead of doubling: the
         * cell swaps ~156k pages but only ~10k are live at once, and growing on
         * cumulative churn kept a 4 MiB table for a tenth of that. */
        if (w->tombs > w->used && w->cap > 1024u) {
            cap = 1024u;
            while ((size_t)w->used * 10u >= (size_t)cap * 7u && cap < w->cap)
                cap <<= 1;
            if (cap > w->cap) cap = w->cap;
            /* If the live set itself needs more room, still grow. */
            if ((size_t)w->used * 10u >= (size_t)cap * 7u)
                cap = w->cap * 2u;
        }
        if (tab_grow(w, cap)) return -1;
    }
    uint32_t slot = 0;
    SwapEntry *e = tab_find(w, key, &slot);
    if (e) {
        blob_free(e->data, (e->state & SE_LINEAR_BIT) != 0, e->len);
        e->data = data;
        e->len = len;
        e->state = (uint8_t)(SE_USED | (linear ? SE_LINEAR_BIT : 0));
        return 0;
    }
    if (slot >= w->cap) return -1;
    if (SE_KIND(&w->tab[slot]) == SE_TOMBSTONE) { if (w->tombs) --w->tombs; }
    w->tab[slot].key = key;
    w->tab[slot].len = len;
    w->tab[slot].data = data;
    w->tab[slot].state = (uint8_t)(SE_USED | (linear ? SE_LINEAR_BIT : 0));
    ++w->used;
    return 0;
}

static void tab_remove(struct GuestSwap *w, uint32_t key, int free_data) {
    SwapEntry *e = tab_find(w, key, NULL);
    if (!e) return;
    if (free_data) blob_free(e->data, (e->state & SE_LINEAR_BIT) != 0, e->len);
    e->data = NULL;
    e->len = 0;
    e->state = SE_TOMBSTONE;
    --w->used;
    ++w->tombs;
}

int guest_swap_compress(const uint8_t *src, size_t n, uint8_t *dst, size_t cap) {
    if (!src || !n || n > (size_t)INT32_MAX) return -1;
    int bound = LZ4_compressBound((int)n);
    if (bound <= 0 || (size_t)bound > cap) return -1;
    return LZ4_compress_default((const char *)src, (char *)dst, (int)n, bound);
}

int guest_swap_decompress(const uint8_t *src, size_t n, uint8_t *dst, size_t cap) {
    if (!src || !dst || !n || cap > (size_t)INT32_MAX || n > (size_t)INT32_MAX)
        return -1;
    return LZ4_decompress_safe((const char *)src, (char *)dst, (int)n,
                               (int)cap);
}

int guest_swap_active(const GuestMemory *m) {
    return m && m->swap && ((const struct GuestSwap *)m->swap)->on;
}

int guest_swap_enable(GuestMemory *m, size_t budget, size_t resident_target) {
    if (!m) return -1;
    if (m->swap) guest_swap_disable(m);
    struct GuestSwap *w = (struct GuestSwap *)calloc(1, sizeof *w);
    if (!w) return -1;
    w->m = m;
    w->on = 1;
    w->budget = budget;
    w->target_pages = (uint32_t)(resident_target / SWAP_PAGE);
    w->pool_cap = 64; /* 256 KiB recycled; the rest returns to malloc */
    w->pool = (uint8_t **)calloc(w->pool_cap, sizeof(uint8_t *));
    w->lz4 = calloc(1, (size_t)LZ4_sizeofState());
    if (!w->pool || !w->lz4) {
        free(w->pool);
        free(w->lz4);
        free(w);
        return -1;
    }
    /* Count already-resident anonymous pages so the first safe point starts
     * from an honest number instead of assuming a cold heap. */
    for (unsigned i = 0; i < GUEST_MAX_SLABS; ++i) {
        GuestSlab *s = &m->slabs[i];
        if (!s->state || s->fill) continue;
        for (uint32_t p = 0; p < s->pages; ++p)
            if (s->page && s->page[p]) ++w->resident_pages;
    }
    w->st.enabled = 1;
    w->st.budget_bytes = budget;
    w->st.target_pages = w->target_pages;
    (void)blob_linear_cap(); /* initialize the diagnostic/default cap */
    m->swap = w;
    return 0;
}

void guest_swap_disable(GuestMemory *m) {
    if (!m || !m->swap) return;
    struct GuestSwap *w = (struct GuestSwap *)m->swap;
    if (w->tab) {
        for (uint32_t i = 0; i < w->cap; ++i)
            if (SE_KIND(&w->tab[i]) == SE_USED)
                blob_free(w->tab[i].data,
                          (w->tab[i].state & SE_LINEAR_BIT) != 0,
                          w->tab[i].len);
#ifdef __3DS__
        if (w->tab_linear) linearFree(w->tab);
        else
#endif
        free(w->tab);
    }
    if (w->pool) {
        for (uint32_t i = 0; i < w->pool_n; ++i) guest_page_block_free(w->pool[i]);
        free(w->pool);
    }
    free(w->lz4);
    free(w);
    m->swap = NULL;
}

int guest_swap_configure_ex(GuestMemory *m, int default_on) {
    const char *on = getenv("N3DS_SWAP");
    if ((!on || !*on) && !default_on) return 1;
    if (on && on[0] == '0' && on[1] == '\0') return 1;
    size_t budget = (size_t)32u << 20;
    size_t target = (size_t)32u << 20;
    const char *b = getenv("N3DS_SWAP_BUDGET_MB");
    if (b && *b) {
        char *end = NULL;
        unsigned long v = strtoul(b, &end, 10);
        if (!end || *end || v == 0 || v > 4096) return -1;
        budget = (size_t)v << 20;
    }
    const char *t = getenv("N3DS_GUEST_TARGET_MB");
    if (t && *t) {
        char *end = NULL;
        unsigned long v = strtoul(t, &end, 10);
        if (!end || *end || v > 4096) return -1;
        target = (size_t)v << 20;
    }
    return guest_swap_enable(m, budget, target) == 0 ? 0 : -1;
}

int guest_swap_configure(GuestMemory *m) { return guest_swap_configure_ex(m, 0); }

/* ---- block supply --------------------------------------------------------- */
/* A block is popped from the pool and pushed back exactly once.  Keeping the
 * pool itself duplicate-free is the cheap, accurate ownership check: a second
 * push of the same pointer means two slabs believe they own it, which is the
 * aliasing that corrupts guest data.  (A 128-entry "live" ring was wrong here:
 * resident pages are thousands, so it wrapped and reported false positives.) */
static int pool_contains(const struct GuestSwap *w, const uint8_t *p) {
    for (uint32_t i = 0; i < w->pool_n; ++i)
        if (w->pool[i] == p) return 1;
    return 0;
}
uint8_t *guest_swap_block(GuestMemory *m) {
    struct GuestSwap *w = m && m->swap ? (struct GuestSwap *)m->swap : NULL;
    if (w && w->pool_n) return w->pool[--w->pool_n];
    /* Prefer the guest page pool (linear heap on device).  Anonymous pages are
     * the bulk of guest backing; drawing their blocks from already-reserved
     * pool memory keeps that payload out of newlib, which is the wall. */
    return guest_page_block();
}

void guest_swap_recycle(GuestMemory *m, uint8_t *block) {
    if (!block) return;
    struct GuestSwap *w = m && m->swap ? (struct GuestSwap *)m->swap : NULL;
    if (w && pool_contains(w, block)) {
        ++w->st.fail_reissued;
        fprintf(stderr, "[swap] block %p recycled twice; refusing duplicate\n",
                (void *)block);
        return;
    }
    if (w && w->pool_n < w->pool_cap) { w->pool[w->pool_n++] = block; return; }
    guest_page_block_free(block);
}

/* ---- compressed store ----------------------------------------------------- */
/* Inserts one blob.  Returns its compressed length (> 0), or a negative
 * SWAP_ERR_*: LZ4 did not shrink the page, the budget is full, or the host
 * allocation failed.  On failure the page stays resident. */
int guest_swap_store(GuestMemory *m, GuestSlab *s, uint32_t page,
                     const uint8_t *src) {
    struct GuestSwap *w = m && m->swap ? (struct GuestSwap *)m->swap : NULL;
    if (!w || !w->on || !src || page >= s->pages) return -4;
    int len = LZ4_compress_fast_extState(w->lz4, (const char *)src,
                                         (char *)w->tmp, (int)SWAP_PAGE,
                                         (int)sizeof w->tmp, 1);
    if (len <= 0) return -4;
    if ((uint32_t)len >= SWAP_PAGE) return -2; /* no saving */
    if (w->stored + (size_t)len > w->budget) return -3;
    int linear = 0;
    uint8_t *blob = blob_alloc((size_t)len, &linear);
    if (!blob) return -4;
    memcpy(blob, w->tmp, (size_t)len);
    if (tab_insert(w, swap_key(m, s, page), blob, (uint32_t)len, linear)) {
        blob_free(blob, linear, (size_t)len);
        return -4;
    }
    w->stored += (size_t)len;
    return len;
}

int guest_swap_fetch(GuestMemory *m, GuestSlab *s, uint32_t page, uint8_t *dst) {
    struct GuestSwap *w = m && m->swap ? (struct GuestSwap *)m->swap : NULL;
    if (!w || !w->on || !dst) return 0;
    SwapEntry *e = tab_find(w, swap_key(m, s, page), NULL);
    if (!e) return 0;
    uint32_t key = e->key, len = e->len;
    int n = LZ4_decompress_safe((const char *)e->data, (char *)dst, (int)len,
                                (int)SWAP_PAGE);
    w->stored = len <= w->stored ? w->stored - len : 0;
    tab_remove(w, key, 1);
    if (n != (int)SWAP_PAGE) return -1;
    ++w->st.pages_in;
    w->st.bytes_in += SWAP_PAGE;
    return 1;
}

void guest_swap_discard(GuestMemory *m, GuestSlab *s, uint32_t page) {
    struct GuestSwap *w = m && m->swap ? (struct GuestSwap *)m->swap : NULL;
    if (!w || !w->on || page >= s->pages) return;
    SwapEntry *e = tab_find(w, swap_key(m, s, page), NULL);
    if (!e) return;
    w->stored = e->len <= w->stored ? w->stored - e->len : 0;
    tab_remove(w, e->key, 1);
    ++w->st.pages_dropped;
}

void guest_swap_forget_slab(GuestMemory *m, GuestSlab *s) {
    struct GuestSwap *w = m && m->swap ? (struct GuestSwap *)m->swap : NULL;
    if (!w || !w->on || !w->cap) return;
    unsigned si = (unsigned)(s - m->slabs);
    for (uint32_t i = 0; i < w->cap; ++i) {
        SwapEntry *e = &w->tab[i];
        if (SE_KIND(e) != SE_USED || key_slab(e->key) != si) continue;
        w->stored = e->len <= w->stored ? w->stored - e->len : 0;
        tab_remove(w, e->key, 1);
    }
}

/* ---- clock / eviction ----------------------------------------------------- */
static int age_ready(GuestMemory *m, GuestSlab *s) {
    if (s->age) return 0;
    if (s->pages > m->limit - m->used) return -1;
    s->age = (uint8_t *)calloc(s->pages, 1);
    if (!s->age) return -1;
    m->slab_meta += s->pages;
    m->used += s->pages;
    return 0;
}

void guest_swap_touch(GuestMemory *m, GuestSlab *s, uint32_t page) {
    struct GuestSwap *w = m && m->swap ? (struct GuestSwap *)m->swap : NULL;
    if (!w || !w->on || !s || page >= s->pages) return;
    if (age_ready(m, s)) return;
    s->age[page] = 1;
}

/* Called by page_back() when an anonymous page is backed or evicted again. */
void guest_swap_note_resident(GuestMemory *m, int delta) {
    struct GuestSwap *w = m && m->swap ? (struct GuestSwap *)m->swap : NULL;
    if (!w || !w->on) return;
    if ((delta < 0 && w->resident_pages == 0)) return;
    w->resident_pages = (uint32_t)((int)w->resident_pages + delta);
}

void guest_swap_note_nomem(GuestMemory *m) {
    struct GuestSwap *w = m && m->swap ? (struct GuestSwap *)m->swap : NULL;
    if (w && w->on) ++w->st.fail_no_memory;
}

void guest_swap_safe_point(GuestMemory *m) {
    struct GuestSwap *w = m && m->swap ? (struct GuestSwap *)m->swap : NULL;
    if (!w || !w->on) return;
    if (!w->target_pages || w->resident_pages <= w->target_pages) return;
    uint32_t scanned = 0, incompressible = 0;
    while (w->resident_pages > w->target_pages && scanned < SWAP_SCAN_PER_TICK) {
        unsigned di;
        GuestSlab *s = NULL;
        uint32_t p = 0;
        /* Round-robin over anonymous slabs.  File-backed slabs are excluded:
         * their PE provider already owns eviction and a copy would double the
         * work without saving anything. */
        for (di = 0; di < GUEST_MAX_SLABS; ++di) {
            unsigned i = (w->cursor_slab + di) % GUEST_MAX_SLABS;
            GuestSlab *c = &m->slabs[i];
            if (!c->state || c->fill || !c->pages) continue;
            s = c;
            p = w->cursor_page % c->pages;
            break;
        }
        if (!s) break;
        w->cursor_page = (p + 1u) % s->pages;
        if (w->cursor_page == 0) w->cursor_slab = (w->cursor_slab + 1u) % GUEST_MAX_SLABS;
        ++scanned;
        if (!s->state[p] || !s->page || !s->page[p]) continue;
        if (s->pinned && s->pinned[p]) { ++w->st.fail_unsafe; continue; }
        if (age_ready(m, s) == 0 && s->age) {
            if (s->age[p]) { s->age[p] = 0; continue; } /* second chance */
        }
        int rc = guest_swap_store(m, s, p, s->page[p]);
        if (rc == -2) {
            if (++incompressible > 64u) break;
            ++w->st.fail_incompressible;
            if (s->age) s->age[p] = 0;
            continue;
        }
        if (rc == -3) { ++w->st.fail_budget; break; }
        if (rc < 0) { ++w->st.fail_no_memory; break; }
        if (guest_slab_evict_page(m, s, p)) {
            guest_swap_discard(m, s, p);
            ++w->st.fail_unsafe;
            continue;
        }
        ++w->st.pages_out;
        w->st.bytes_out += SWAP_PAGE;
        w->st.compressed_total += (uint32_t)rc;
    }
}

void guest_swap_stats(const GuestMemory *m, GuestSwapStats *out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    if (!m || !m->swap) return;
    const struct GuestSwap *w = (const struct GuestSwap *)m->swap;
    *out = w->st;
    out->compressed_live = w->stored;
    out->resident_pages = w->resident_pages;
    out->tab_bytes = (uint64_t)w->cap * sizeof(SwapEntry);
    out->tab_linear = w->tab_linear;
    out->blob_linear_bytes = g_blob_linear_live;
    out->blob_linear_cap = g_blob_linear_cap;
}

void guest_swap_report(FILE *f, const GuestMemory *m) {
    if (!f) return;
    GuestSwapStats st;
    guest_swap_stats(m, &st);
    unsigned long long ratio = st.compressed_total
        ? (unsigned long long)((st.bytes_out * 100ull) / st.compressed_total) : 0;
    fprintf(f, "[swap] enabled=%d out=%llu in=%llu live=%llu/%llu ratio=%llu.%02llu "
               "resident=%llu target=%llu dropped=%llu fail(nomem=%llu budget=%llu "
               "incompressible=%llu unsafe=%llu reissued=%llu)\n",
            st.enabled, (unsigned long long)st.pages_out,
            (unsigned long long)st.pages_in,
            (unsigned long long)st.compressed_live,
            (unsigned long long)st.budget_bytes, ratio / 100ull, ratio % 100ull,
            (unsigned long long)st.resident_pages,
            (unsigned long long)st.target_pages,
            (unsigned long long)st.pages_dropped,
            (unsigned long long)st.fail_no_memory,
            (unsigned long long)st.fail_budget,
            (unsigned long long)st.fail_incompressible,
            (unsigned long long)st.fail_unsafe,
            (unsigned long long)st.fail_reissued);
}
