/* Indexed SD-backed predecoded IR container: runtime implementation.
 *
 * See source/ir_container.h for the on-disk format and the public API.
 *
 * The executor intentionally reuses the real interpreter body from ir_exec.c
 * through a unity-style include with only its three entry points renamed. This
 * is not an edit to ir_exec.c and it guarantees the container tier has exactly
 * the same instruction semantics as the slice IR tier. The included runner is
 * never used; irc_run() below drives the same exec_block() with blocks fetched
 * from the loaded container record instead of the decode cache.
 */
#include "ir_container.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Diagnostic hook (TESV_A43F_TRACE); a no-op unless the env is set. */
void n3ds_a43f_trace_pre(CPU *c, uint32_t block_ip, uint32_t func_addr,
                         int is_irc);
void n3ds_a43f_trace_block(CPU *c, uint32_t block_ip, uint32_t func_addr,
                           uint32_t next, int is_irc);
/* Cooperative guest thread id (win32_thread.c); used only by the optional
 * per-thread block ring. */

#if defined(__3DS__)
#include <3ds.h>
#elif defined(_WIN32)
#include <windows.h>
#else
#include <time.h>
#endif

/* The only symbols the included ir_exec.c would export. Names are unique so a
 * build that also links the normal ir_exec.o remains valid. */
static int irc_fetch_block(CPU *c, uint32_t start, uint32_t func_end,
                           IrExecBlock *out);
#define n3ds_ir_fetch_block irc_fetch_block
#define n3ds_ir_run  n3ds_irc_unity_run
#define n3ds_ir_call n3ds_irc_unity_call
#include "ir_exec.c"
#undef n3ds_ir_fetch_block
#undef n3ds_ir_run
#undef n3ds_ir_call

/* local ir_exec.c statics are now in this translation unit */

#define IRC_FILE_MAGIC0 'I'
#define IRC_RECORD_MAGIC 0x46435249u /* "IRCF" */

typedef struct {
    uint32_t addr;
    uint32_t end;
    uint32_t size;      /* record_size */
    uint32_t block_count;
    uint8_t *data;
    uint64_t tick;
    uint32_t pins;
    int used;
} IrcSlot;

typedef struct {
    N3dsIrc *irc;
    IrcSlot *slot;
} IrcExecFrame;

/* Resident index entry: 16 bytes instead of the 40-byte on-disk record.
 *
 * `record_offset` is not stored. The packer writes records contiguously in
 * index order, each 8-byte aligned, so the offset of entry i is
 * data_offset + the running sum of align8(record_size) over decoded entries
 * before i. Opening verifies that invariant against the on-disk offsets
 * (a container that is not contiguous is refused with N3DS_IRC_ERR_INDEX_BOUNDS),
 * and a checkpoint every N3DS_IRC_IDX_STRIDE entries bounds a derivation to at
 * most STRIDE-1 additions. `block_count`/`insn_count` are read from the
 * CRC-verified record header when a record is loaded, so the index does not
 * duplicate them. Measured on the 90,903-entry tesv.irc: 3,636,120 B index ->
 * 1,454,448 B + 22,728 B checkpoints. */
#define N3DS_IRC_IDX_SIZE_BITS 22u
#define N3DS_IRC_IDX_SIZE_MASK ((1u << N3DS_IRC_IDX_SIZE_BITS) - 1u)
#define N3DS_IRC_IDX_FLAGS_SHIFT N3DS_IRC_IDX_SIZE_BITS
#define N3DS_IRC_IDX_FLAGS_MASK 0x3fu
#define N3DS_IRC_IDX_STATUS_SHIFT (N3DS_IRC_IDX_FLAGS_SHIFT + 6u)
#define N3DS_IRC_IDX_STATUS_MASK 0x7u
#define N3DS_IRC_IDX_STRIDE 16u
#define N3DS_IRC_IDX_ENTRY_BYTES 16u

typedef struct {
    uint32_t addr;
    uint32_t end;
    uint32_t record_crc32;
    uint32_t size_flags;
} IrcIdxEntry;

struct N3dsIrc {
    FILE *f;
    uint64_t file_size;
    uint32_t file_flags;
    uint32_t nfun;
    uint32_t ndec;
    uint32_t index_crc;
    uint32_t data_crc;
    uint32_t data_offset;
    uint32_t data_bytes;
    IrcIdxEntry *index;
    uint32_t *offsets;      /* checkpoint every N3DS_IRC_IDX_STRIDE entries */
    uint32_t offset_count;
    uint32_t preentry_bloom[32];
    uint32_t preentry_count;

    IrcSlot *slots;
    unsigned slot_cap;
    size_t max_bytes;
    size_t cache_bytes;
    uint64_t tick;

    N3dsIrcAotPredicate aot_pred;
    void *aot_user;

    /* Cooperative time slicing between IR blocks: shared host hook. */
    unsigned yield_count;

    N3dsIrcStats st;
};

/* Executor frames are global because ir_exec.c's dispatch path is global too:
 * the runtime has exactly one guest thread. A fault longjmps past n3ds_irc_exec
 * and leaves the frame behind; n3ds_irc_recover() releases those pins. */
static IrcExecFrame g_irc_frames[N3DS_IRC_MAX_EXEC_DEPTH];
static unsigned g_irc_frame_count;

uint32_t n3ds_irc_last_function;
uint32_t n3ds_irc_last_block;
CPU *n3ds_irc_current_cpu;

/* Optional targeted executor trace. Normal builds pay one cached-state branch
 * per function/block and never read the environment or write a log line.
 * N3DS_IRC_TRACE is a comma/space-separated list of exact 32-bit addresses:
 * a function entry emits "enter"; a matching block IP emits "block" before it
 * executes. N3DS_IRC_TRACE_LIMIT caps records (default 64, maximum 4096), so a
 * bad filter cannot flood the console log or SD card. */
#define IRC_TRACE_MAX_ADDRS 32u
#define IRC_TRACE_DEFAULT_LIMIT 64u
#define IRC_TRACE_MAX_LIMIT 4096u
static struct {
    int state; /* -1 unread, 0 disabled, 1 enabled */
    uint32_t addr[IRC_TRACE_MAX_ADDRS];
    unsigned count;
    unsigned limit;
    unsigned emitted;
} g_irc_trace = {-1, {0}, 0, IRC_TRACE_DEFAULT_LIMIT, 0};

static int irc_trace_sep(char ch) {
    return ch == ',' || ch == ';' || ch == ' ' || ch == '\t' ||
           ch == '\r' || ch == '\n';
}

static void irc_trace_read_env(void) {
    if (g_irc_trace.state >= 0) return;
    g_irc_trace.state = 0;
    const char *spec = getenv("N3DS_IRC_TRACE");
    if (!spec || !*spec || !strcmp(spec, "0")) return;

    const char *limit_text = getenv("N3DS_IRC_TRACE_LIMIT");
    if (limit_text && *limit_text) {
        char *end = NULL;
        errno = 0;
        unsigned long value = strtoul(limit_text, &end, 0);
        if (limit_text[0] == '-' || errno == ERANGE || end == limit_text ||
            (end && *end)) {
            fprintf(stderr, "[irc-trace] invalid N3DS_IRC_TRACE_LIMIT '%s'; using %u\n",
                    limit_text, IRC_TRACE_DEFAULT_LIMIT);
        } else if (value > IRC_TRACE_MAX_LIMIT) {
            g_irc_trace.limit = IRC_TRACE_MAX_LIMIT;
            fprintf(stderr, "[irc-trace] N3DS_IRC_TRACE_LIMIT clamped to %u\n",
                    IRC_TRACE_MAX_LIMIT);
        } else {
            g_irc_trace.limit = (unsigned)value;
        }
    }

    const char *p = spec;
    while (*p) {
        while (*p && irc_trace_sep(*p)) ++p;
        if (!*p) break;
        char *end = NULL;
        errno = 0;
        unsigned long value = strtoul(p, &end, 0);
        if (p[0] == '-' || errno == ERANGE || end == p || value > UINT32_MAX ||
            (end && *end && !irc_trace_sep(*end))) {
            fprintf(stderr, "[irc-trace] invalid address list '%s'; tracing disabled\n",
                    spec);
            g_irc_trace.count = 0;
            return;
        }
        if (g_irc_trace.count >= IRC_TRACE_MAX_ADDRS) {
            fprintf(stderr, "[irc-trace] address list exceeds %u entries; tracing disabled\n",
                    IRC_TRACE_MAX_ADDRS);
            g_irc_trace.count = 0;
            return;
        }
        g_irc_trace.addr[g_irc_trace.count++] = (uint32_t)value;
        p = end;
    }
    if (!g_irc_trace.count) {
        fprintf(stderr, "[irc-trace] empty address list; tracing disabled\n");
        return;
    }
    g_irc_trace.state = 1;
    fprintf(stderr, "[irc-trace] enabled: %u address(es), limit %u\n",
            g_irc_trace.count, g_irc_trace.limit);
}

static int irc_trace_match(uint32_t addr) {
    if (g_irc_trace.state < 0) irc_trace_read_env();
    if (g_irc_trace.state != 1) return 0;
    for (unsigned i = 0; i < g_irc_trace.count; ++i)
        if (g_irc_trace.addr[i] == addr) return 1;
    return 0;
}

static int irc_trace_take(void) {
    if (g_irc_trace.emitted >= g_irc_trace.limit) return 0;
    ++g_irc_trace.emitted;
    return 1;
}

static void irc_trace_enter(CPU *c, uint32_t addr, uint32_t end) {
    if (!irc_trace_match(addr) || !irc_trace_take()) return;
    fprintf(stderr,
            "[irc-trace] enter func=%08lx end=%08lx depth=%u "
            "eax=%08lx al=%02x ecx=%08lx edx=%08lx ebx=%08lx esp=%08lx "
            "ebp=%08lx esi=%08lx edi=%08lx\n",
            (unsigned long)addr, (unsigned long)end,
            (unsigned)g_irc_frame_count,
            (unsigned long)(c ? c->r[0] : 0), (unsigned)(c ? c->r[0] & 0xffu : 0),
            (unsigned long)(c ? c->r[1] : 0), (unsigned long)(c ? c->r[2] : 0),
            (unsigned long)(c ? c->r[3] : 0), (unsigned long)(c ? c->r[4] : 0),
            (unsigned long)(c ? c->r[5] : 0), (unsigned long)(c ? c->r[6] : 0),
            (unsigned long)(c ? c->r[7] : 0));
}

static void irc_trace_block(CPU *c, uint32_t func, uint32_t ip,
                            const Flags *flags) {
    if (!irc_trace_match(ip) || !irc_trace_take()) return;
    fprintf(stderr,
            "[irc-trace] block func=%08lx ip=%08lx "
            "eax=%08lx al=%02x ecx=%08lx edx=%08lx ebx=%08lx esp=%08lx "
            "ebp=%08lx esi=%08lx edi=%08lx flags=%u%u%u%u%u\n",
            (unsigned long)func, (unsigned long)ip,
            (unsigned long)(c ? c->r[0] : 0), (unsigned)(c ? c->r[0] & 0xffu : 0),
            (unsigned long)(c ? c->r[1] : 0), (unsigned long)(c ? c->r[2] : 0),
            (unsigned long)(c ? c->r[3] : 0), (unsigned long)(c ? c->r[4] : 0),
            (unsigned long)(c ? c->r[5] : 0), (unsigned long)(c ? c->r[6] : 0),
            (unsigned long)(c ? c->r[7] : 0),
            (unsigned)(flags ? flags->cf : 0), (unsigned)(flags ? flags->pf : 0),
            (unsigned)(flags ? flags->zf : 0), (unsigned)(flags ? flags->sf : 0),
            (unsigned)(flags ? flags->of : 0));
}

/* ---------------------------------------------------------------- bytes */

static uint16_t irc_rd16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t irc_rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static void irc_wr32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

uint32_t n3ds_irc_crc32(const void *data, size_t bytes) {
    static uint32_t table[256];
    static int ready;
    if (!ready) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (unsigned k = 0; k < 8; ++k)
                c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u)));
            table[i] = c;
        }
        ready = 1;
    }
    const uint8_t *p = (const uint8_t *)data;
    uint32_t c = 0xffffffffu;
    for (size_t i = 0; i < bytes; ++i) c = table[(c ^ p[i]) & 0xffu] ^ (c >> 8);
    return c ^ 0xffffffffu;
}

static uint64_t irc_now_ns(void) {
#if defined(_WIN32)
    static LARGE_INTEGER freq;
    LARGE_INTEGER now;
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    if (!freq.QuadPart) return 0;
    return (uint64_t)((double)now.QuadPart * 1.0e9 / (double)freq.QuadPart);
#elif defined(__3DS__)
    return (uint64_t)svcGetSystemTick() * 1000000000ull / SYSCLOCK_ARM11;
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts)) return 0;
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
#endif
}

static size_t irc_align4(size_t v) { return (v + 3u) & ~(size_t)3u; }
static size_t irc_align8(size_t v) { return (v + 7u) & ~(size_t)7u; }

const char *n3ds_irc_strstatus(int status) {
    switch (status) {
    case N3DS_IRC_OK: return "ok";
    case N3DS_IRC_ERR_ARG: return "invalid argument";
    case N3DS_IRC_ERR_OPEN: return "open failed";
    case N3DS_IRC_ERR_HEADER: return "bad header";
    case N3DS_IRC_ERR_VERSION: return "unsupported version";
    case N3DS_IRC_ERR_INDEX_CRC: return "index crc mismatch";
    case N3DS_IRC_ERR_INDEX_BOUNDS: return "invalid index";
    case N3DS_IRC_ERR_NOT_FOUND: return "function not found";
    case N3DS_IRC_ERR_RECORD_IO: return "record seek/read failed";
    case N3DS_IRC_ERR_RECORD_SHORT: return "record short read";
    case N3DS_IRC_ERR_RECORD_CRC: return "record crc mismatch";
    case N3DS_IRC_ERR_RECORD_BAD: return "invalid record";
    case N3DS_IRC_ERR_UNDECODED: return "function not decoded";
    case N3DS_IRC_ERR_CACHE: return "cache error";
    case N3DS_IRC_ERR_CACHE_PINNED: return "cache full of pinned records";
    case N3DS_IRC_ERR_TOO_LARGE: return "record larger than cache budget";
    case N3DS_IRC_ERR_NESTING: return "container nesting too deep";
    default: return "unknown error";
    }
}

const char *n3ds_irc_decode_status_name(unsigned status) {
    switch (status) {
    case N3DS_IRC_DEC_OK: return "ok";
    case N3DS_IRC_DEC_UNSUPPORTED: return "unsupported opcode";
    case N3DS_IRC_DEC_NO_TERMINATOR: return "block has no terminator";
    case N3DS_IRC_DEC_EMPTY: return "empty block";
    case N3DS_IRC_DEC_BAD_RANGE: return "bad range";
    case N3DS_IRC_DEC_TOO_LARGE: return "block too large";
    case N3DS_IRC_DEC_NOT_DECODED: return "not decoded";
    default: return "unknown";
    }
}

/* ------------------------------------------------------------- metadata */

unsigned n3ds_irc_function_count(const N3dsIrc *irc) { return irc ? irc->nfun : 0; }
unsigned n3ds_irc_decoded_count(const N3dsIrc *irc) { return irc ? irc->ndec : 0; }
uint32_t n3ds_irc_file_flags(const N3dsIrc *irc) { return irc ? irc->file_flags : 0; }
uint64_t n3ds_irc_file_size(const N3dsIrc *irc) { return irc ? irc->file_size : 0; }
uint64_t n3ds_irc_index_size(const N3dsIrc *irc) {
    if (!irc || !irc->index) return 0;
    return (uint64_t)irc->nfun * N3DS_IRC_IDX_ENTRY_BYTES +
           (uint64_t)irc->offset_count * sizeof(uint32_t);
}
uint32_t n3ds_irc_index_crc32(const N3dsIrc *irc) { return irc ? irc->index_crc : 0; }
uint32_t n3ds_irc_data_crc32(const N3dsIrc *irc) { return irc ? irc->data_crc : 0; }

/* Absolute file offset of index `ordinal`'s record. Records are contiguous and
 * 8-byte aligned; the checkpoint table makes this at most STRIDE-1 adds. */
static uint32_t irc_record_offset(const N3dsIrc *irc, uint32_t ordinal) {
    uint32_t base = ordinal & ~(N3DS_IRC_IDX_STRIDE - 1u);
    uint32_t off = irc->offsets[base / N3DS_IRC_IDX_STRIDE];
    for (uint32_t i = base; i < ordinal; ++i) {
        off += irc->index[i].size_flags & N3DS_IRC_IDX_SIZE_MASK;
        off = (uint32_t)irc_align8(off);
    }
    return off;
}

/* Expand one compact entry into the public 40-byte view. `record_offset` is
 * derived; block_count/insn_count live in the record header (validated on
 * load) and are reported as 0 here. */
static void irc_entry_expand(const N3dsIrc *irc, uint32_t ordinal,
                             N3dsIrcEntry *out) {
    memset(out, 0, sizeof *out);
    const IrcIdxEntry *e = &irc->index[ordinal];
    uint32_t sf = e->size_flags;
    out->addr = e->addr;
    out->end = e->end;
    out->record_crc32 = e->record_crc32;
    out->record_size = sf & N3DS_IRC_IDX_SIZE_MASK;
    out->flags = (sf >> N3DS_IRC_IDX_FLAGS_SHIFT) & N3DS_IRC_IDX_FLAGS_MASK;
    out->decode_status =
        (uint16_t)((sf >> N3DS_IRC_IDX_STATUS_SHIFT) & N3DS_IRC_IDX_STATUS_MASK);
    if (out->record_size) out->record_offset = irc_record_offset(irc, ordinal);
}

/* Binary search over the compact addr column, with the lookup statistics of the
 * public API. Returns the ordinal of the exact entry, or -1. This is the hot
 * path: it never derives a record offset. */
static int irc_lookup_index(const N3dsIrc *irc, uint32_t addr, uint32_t *out) {
    HP_START(hp_t0);
    N3dsIrc *m = (N3dsIrc *)irc;
    m->st.lookups++;
    unsigned lo = 0, hi = irc->nfun;
    while (lo < hi) {
        unsigned mid = lo + (hi - lo) / 2;
        if (irc->index[mid].addr < addr) lo = mid + 1;
        else hi = mid;
    }
    if (lo >= irc->nfun || irc->index[lo].addr != addr) {
        m->st.lookup_misses++;
        HP_ADD(HP_LOOKUP, hp_t0);
        return -1;
    }
    *out = lo;
    m->st.lookup_hits++;
    HP_ADD(HP_LOOKUP, hp_t0);
    return 0;
}

int n3ds_irc_lookup(const N3dsIrc *irc, uint32_t addr, N3dsIrcEntry *out) {
    if (!irc || !irc->index || !out) return N3DS_IRC_ERR_ARG;
    uint32_t ordinal = 0;
    if (irc_lookup_index(irc, addr, &ordinal) != 0) return N3DS_IRC_ERR_NOT_FOUND;
    irc_entry_expand(irc, ordinal, out);
    return N3DS_IRC_OK;
}

int n3ds_irc_has_preentry(const N3dsIrc *irc, uint32_t addr) {
    if (!irc || !irc->index || !irc->preentry_count) return 0;
    unsigned bit = (addr * 2654435761u) & 1023u;
    if (!(irc->preentry_bloom[bit >> 5] & (1u << (bit & 31u)))) return 0;
    uint32_t ordinal = 0;
    if (irc_lookup_index(irc, addr, &ordinal) != 0) return 0;
    return ((irc->index[ordinal].size_flags >> N3DS_IRC_IDX_FLAGS_SHIFT) &
            N3DS_IRC_FN_PREENTRY) != 0;
}

int n3ds_irc_entry_at(const N3dsIrc *irc, unsigned ordinal, N3dsIrcEntry *out) {
    if (!irc || !irc->index || !out || ordinal >= irc->nfun) return N3DS_IRC_ERR_ARG;
    irc_entry_expand(irc, ordinal, out);
    return N3DS_IRC_OK;
}

/* ----------------------------------------------------------------- open */

static int irc_read_exact(FILE *f, void *buf, size_t bytes) {
    return fread(buf, 1, bytes, f) == bytes ? 0 : -1;
}

/* Parse the 40-byte on-disk index into the 16-byte resident form. The on-disk
 * record offsets are checked against the derived contiguous chain and then
 * dropped; a container whose records are not laid out contiguously in index
 * order is refused explicitly instead of silently reading the wrong bytes. */
static int irc_parse_index(N3dsIrc *irc, const uint8_t *raw, size_t bytes) {
    if (bytes != (size_t)irc->nfun * N3DS_IRC_INDEX_ENTRY) return N3DS_IRC_ERR_INDEX_BOUNDS;
    irc->index = (IrcIdxEntry *)calloc(irc->nfun ? irc->nfun : 1, sizeof *irc->index);
    if (!irc->index) return N3DS_IRC_ERR_CACHE;
    irc->offset_count = irc->nfun / N3DS_IRC_IDX_STRIDE + 1u;
    irc->offsets = (uint32_t *)calloc(irc->offset_count, sizeof *irc->offsets);
    if (!irc->offsets) return N3DS_IRC_ERR_CACHE;
    uint32_t run = irc->data_offset;
    unsigned decoded = 0;
    for (uint32_t i = 0; i < irc->nfun; ++i) {
        const uint8_t *p = raw + (size_t)i * N3DS_IRC_INDEX_ENTRY;
        uint32_t addr = irc_rd32(p + 0);
        uint32_t end = irc_rd32(p + 4);
        uint32_t flags = irc_rd32(p + 8);
        uint16_t decode_status = irc_rd16(p + 12);
        uint32_t record_offset = irc_rd32(p + 20);
        uint32_t record_size = irc_rd32(p + 24);
        uint32_t record_crc32 = irc_rd32(p + 28);

        if (!(i % N3DS_IRC_IDX_STRIDE)) irc->offsets[i / N3DS_IRC_IDX_STRIDE] = run;
        if (i && irc->index[i - 1].addr >= addr) return N3DS_IRC_ERR_INDEX_BOUNDS;
        if (end <= addr) return N3DS_IRC_ERR_INDEX_BOUNDS;
        if (flags & ~(uint32_t)(N3DS_IRC_FN_DECODED | N3DS_IRC_FN_AOT |
                                N3DS_IRC_FN_FORCED | N3DS_IRC_FN_COMPLETE |
                                N3DS_IRC_FN_INVALID | N3DS_IRC_FN_PREENTRY))
            return N3DS_IRC_ERR_INDEX_BOUNDS;
        if (decode_status > N3DS_IRC_DEC_UNKNOWN) return N3DS_IRC_ERR_INDEX_BOUNDS;
        int is_decoded = (flags & N3DS_IRC_FN_DECODED) != 0;
        if (is_decoded) {
            if (record_size < N3DS_IRC_RECORD_HEADER) return N3DS_IRC_ERR_INDEX_BOUNDS;
            if ((record_size & 7u) != 0) return N3DS_IRC_ERR_INDEX_BOUNDS;
            if (record_offset != run) return N3DS_IRC_ERR_INDEX_BOUNDS;
            if (record_size > irc->data_bytes) return N3DS_IRC_ERR_INDEX_BOUNDS;
            if (record_offset - irc->data_offset > irc->data_bytes - record_size)
                return N3DS_IRC_ERR_INDEX_BOUNDS;
            if (decode_status != N3DS_IRC_DEC_OK) return N3DS_IRC_ERR_INDEX_BOUNDS;
            if (record_size > N3DS_IRC_IDX_SIZE_MASK) return N3DS_IRC_ERR_INDEX_BOUNDS;
            run = (uint32_t)irc_align8((size_t)record_offset + record_size);
            decoded++;
        } else {
            if (record_size != 0 || record_offset != 0) return N3DS_IRC_ERR_INDEX_BOUNDS;
            if (decode_status == N3DS_IRC_DEC_OK) return N3DS_IRC_ERR_INDEX_BOUNDS;
        }
        IrcIdxEntry *e = &irc->index[i];
        e->addr = addr;
        e->end = end;
        e->record_crc32 = record_crc32;
        e->size_flags = record_size |
                        ((flags & N3DS_IRC_IDX_FLAGS_MASK) << N3DS_IRC_IDX_FLAGS_SHIFT) |
                        (((uint32_t)decode_status & N3DS_IRC_IDX_STATUS_MASK)
                         << N3DS_IRC_IDX_STATUS_SHIFT);
    }
    if (run != irc->data_offset + irc->data_bytes) return N3DS_IRC_ERR_INDEX_BOUNDS;
    if (decoded != irc->ndec) return N3DS_IRC_ERR_INDEX_BOUNDS;
    return N3DS_IRC_OK;
}

N3dsIrc *n3ds_irc_open_ex(const char *path, int *status) {
    int st = N3DS_IRC_ERR_OPEN;
    FILE *f = NULL;
    uint8_t *index_raw = NULL;
    N3dsIrc *irc = NULL;
    if (!path) { if (status) *status = N3DS_IRC_ERR_ARG; return NULL; }

    f = fopen(path, "rb");
    if (!f) { if (status) *status = st; return NULL; }
    if (fseek(f, 0, SEEK_END)) { st = N3DS_IRC_ERR_OPEN; goto fail; }
    long end = ftell(f);
    if (end < 0 || (uint64_t)end < N3DS_IRC_HEADER_BYTES) { st = N3DS_IRC_ERR_HEADER; goto fail; }
    if (fseek(f, 0, SEEK_SET)) { st = N3DS_IRC_ERR_OPEN; goto fail; }

    uint8_t h[N3DS_IRC_HEADER_BYTES];
    if (irc_read_exact(f, h, sizeof h)) { st = N3DS_IRC_ERR_HEADER; goto fail; }
    if (h[0] != IRC_FILE_MAGIC0 || h[1] != 'R' || h[2] != 'C' || h[3] != 'N' ||
        h[4] != 'T' || h[5] != '0' || h[6] != '0' || h[7] != '1') {
        st = N3DS_IRC_ERR_HEADER;
        goto fail;
    }

    uint32_t version = irc_rd32(h + 8);
    uint32_t header_bytes = irc_rd32(h + 12);
    uint32_t file_flags = irc_rd32(h + 16);
    uint32_t nfun = irc_rd32(h + 20);
    uint32_t ndec = irc_rd32(h + 24);
    uint32_t index_offset = irc_rd32(h + 28);
    uint32_t index_bytes = irc_rd32(h + 32);
    uint32_t entry_bytes = irc_rd32(h + 36);
    uint32_t data_offset = irc_rd32(h + 40);
    uint32_t data_bytes = irc_rd32(h + 44);
    uint32_t stored_index_crc = irc_rd32(h + 48);
    uint32_t stored_data_crc = irc_rd32(h + 52);
    uint32_t stored_header_crc = irc_rd32(h + 56);
    uint32_t total_bytes = irc_rd32(h + 60);

    if (version != N3DS_IRC_VERSION) { st = N3DS_IRC_ERR_VERSION; goto fail; }
    if (header_bytes != N3DS_IRC_HEADER_BYTES) { st = N3DS_IRC_ERR_HEADER; goto fail; }
    if (entry_bytes != N3DS_IRC_INDEX_ENTRY) { st = N3DS_IRC_ERR_HEADER; goto fail; }
    if (!(file_flags & N3DS_IRC_FILE_LE)) { st = N3DS_IRC_ERR_HEADER; goto fail; }
    if (nfun > 4000000u || ndec > nfun) { st = N3DS_IRC_ERR_HEADER; goto fail; }
    if (index_offset < N3DS_IRC_HEADER_BYTES) { st = N3DS_IRC_ERR_HEADER; goto fail; }
    if (index_bytes != nfun * N3DS_IRC_INDEX_ENTRY) { st = N3DS_IRC_ERR_HEADER; goto fail; }
    if ((uint64_t)index_offset + index_bytes > data_offset) { st = N3DS_IRC_ERR_HEADER; goto fail; }
    if ((data_offset & 7u) != 0) { st = N3DS_IRC_ERR_HEADER; goto fail; }
    if ((uint64_t)data_offset + data_bytes != total_bytes) { st = N3DS_IRC_ERR_HEADER; goto fail; }
    if ((uint64_t)end != total_bytes) { st = N3DS_IRC_ERR_HEADER; goto fail; }

    uint8_t hcrc[N3DS_IRC_HEADER_BYTES];
    memcpy(hcrc, h, sizeof hcrc);
    irc_wr32(hcrc + 56, 0);
    if (n3ds_irc_crc32(hcrc, sizeof hcrc) != stored_header_crc) {
        st = N3DS_IRC_ERR_HEADER;
        goto fail;
    }

    index_raw = (uint8_t *)malloc(index_bytes ? index_bytes : 1);
    if (!index_raw) { st = N3DS_IRC_ERR_CACHE; goto fail; }
    if (fseek(f, (long)index_offset, SEEK_SET) || irc_read_exact(f, index_raw, index_bytes)) {
        st = N3DS_IRC_ERR_INDEX_BOUNDS;
        goto fail;
    }
    if (n3ds_irc_crc32(index_raw, index_bytes) != stored_index_crc) {
        st = N3DS_IRC_ERR_INDEX_CRC;
        goto fail;
    }

    irc = (N3dsIrc *)calloc(1, sizeof *irc);
    if (!irc) { st = N3DS_IRC_ERR_CACHE; goto fail; }
    irc->f = f;
    irc->file_size = (uint64_t)end;
    irc->file_flags = file_flags;
    irc->nfun = nfun;
    irc->ndec = ndec;
    irc->data_offset = data_offset;
    irc->data_bytes = data_bytes;
    irc->index_crc = stored_index_crc;
    irc->data_crc = stored_data_crc;
    f = NULL;

    st = irc_parse_index(irc, index_raw, index_bytes);
    free(index_raw);
    index_raw = NULL;
    if (st != N3DS_IRC_OK) { n3ds_irc_close(irc); irc = NULL; goto done; }
    memset(irc->preentry_bloom, 0, sizeof irc->preentry_bloom);
    irc->preentry_count = 0;
    for (uint32_t i = 0; i < irc->nfun; ++i) {
        uint32_t flags = (irc->index[i].size_flags >> N3DS_IRC_IDX_FLAGS_SHIFT) &
                         N3DS_IRC_IDX_FLAGS_MASK;
        if (!(flags & N3DS_IRC_FN_PREENTRY)) continue;
        unsigned bit = (irc->index[i].addr * 2654435761u) & 1023u;
        irc->preentry_bloom[bit >> 5] |= 1u << (bit & 31u);
        irc->preentry_count++;
    }
    if (n3ds_irc_cache_init(irc, 0, 0) != N3DS_IRC_OK) {
        n3ds_irc_close(irc);
        irc = NULL;
        st = N3DS_IRC_ERR_CACHE;
        goto done;
    }
    irc->st.opens++;
    if (status) *status = N3DS_IRC_OK;
    return irc;

fail:
    if (f) fclose(f);
    free(index_raw);
    if (irc) {
        if (irc->f) fclose(irc->f);
        free(irc->index);
        free(irc->offsets);
        free(irc->slots);
        free(irc);
    }
    if (status) *status = st;
    return NULL;

done:
    if (status) *status = st;
    return NULL;
}

N3dsIrc *n3ds_irc_open(const char *path) { return n3ds_irc_open_ex(path, NULL); }

/* ---------------------------------------------------------------- cache */

static void irc_slot_release(IrcSlot *s, int evict) {
    if (!s || !s->used) return;
    free(s->data);
    memset(s, 0, sizeof *s);
    (void)evict;
}

int n3ds_irc_cache_init(N3dsIrc *irc, size_t max_bytes, unsigned max_records) {
    if (!irc) return N3DS_IRC_ERR_ARG;
    if (!max_bytes) max_bytes = N3DS_IRC_DEFAULT_CACHE_BYTES;
    if (!max_records) max_records = N3DS_IRC_DEFAULT_CACHE_RECORDS;
    if (max_records > (1u << 20)) max_records = 1u << 20;
    IrcSlot *slots = (IrcSlot *)calloc(max_records, sizeof *slots);
    if (!slots) return N3DS_IRC_ERR_CACHE;
    if (irc->slots) {
        for (unsigned i = 0; i < irc->slot_cap; ++i) irc_slot_release(&irc->slots[i], 0);
        free(irc->slots);
    }
    irc->slots = slots;
    irc->slot_cap = max_records;
    irc->max_bytes = max_bytes;
    irc->cache_bytes = 0;
    irc->tick = 0;
    irc->st.cache_hits = irc->st.cache_misses = 0;
    irc->st.load_attempts = irc->st.loads = irc->st.load_bytes = irc->st.load_ns = 0;
    irc->st.evictions = irc->st.evicted_bytes = 0;
    irc->st.pins = irc->st.unpins = 0;
    irc->st.cache_bytes = 0;
    irc->st.cache_records = 0;
    return N3DS_IRC_OK;
}

void n3ds_irc_cache_clear(N3dsIrc *irc) {
    if (!irc) return;
    if (irc->slots) {
        for (unsigned i = 0; i < irc->slot_cap; ++i) irc_slot_release(&irc->slots[i], 0);
    }
    irc->cache_bytes = 0;
    irc->tick = 0;
    irc->st.cache_bytes = 0;
    irc->st.cache_records = 0;
}

void n3ds_irc_close(N3dsIrc *irc) {
    if (!irc) return;
    n3ds_irc_cache_clear(irc);
    free(irc->slots);
    free(irc->index);
    free(irc->offsets);
    if (irc->f) fclose(irc->f);
    free(irc);
}

static IrcSlot *irc_find_slot(N3dsIrc *irc, uint32_t addr) {
    for (unsigned i = 0; i < irc->slot_cap; ++i)
        if (irc->slots[i].used && irc->slots[i].addr == addr) return &irc->slots[i];
    return NULL;
}

static int irc_make_room(N3dsIrc *irc, size_t need) {
    if (need > irc->max_bytes) return N3DS_IRC_ERR_TOO_LARGE;
    unsigned used = 0;
    for (unsigned i = 0; i < irc->slot_cap; ++i) used += irc->slots[i].used != 0;
    for (;;) {
        if (irc->cache_bytes + need <= irc->max_bytes && used < irc->slot_cap) return 0;
        IrcSlot *victim = NULL;
        for (unsigned i = 0; i < irc->slot_cap; ++i) {
            IrcSlot *s = &irc->slots[i];
            if (!s->used || s->pins) continue;
            if (!victim || s->tick < victim->tick) victim = s;
        }
        if (!victim) return N3DS_IRC_ERR_CACHE_PINNED;
        irc->st.evictions++;
        irc->st.evicted_bytes += victim->size;
        irc->cache_bytes -= victim->size;
        irc_slot_release(victim, 1);
        used--;
        irc->st.cache_bytes = irc->cache_bytes;
        irc->st.cache_records = used;
    }
}

static int irc_validate_record(N3dsIrc *irc, const IrcIdxEntry *idx, uint32_t flags,
                               const uint8_t *data, uint32_t *block_count) {
    (void)irc;
    uint32_t record_size = idx->size_flags & N3DS_IRC_IDX_SIZE_MASK;
    if (record_size < N3DS_IRC_RECORD_HEADER) return N3DS_IRC_ERR_RECORD_BAD;
    uint32_t magic = irc_rd32(data + 0);
    uint16_t version = irc_rd16(data + 4);
    uint32_t entry = irc_rd32(data + 8);
    uint32_t end = irc_rd32(data + 12);
    uint32_t blocks = irc_rd32(data + 16);
    uint32_t insns = irc_rd32(data + 20);
    uint32_t blocks_off = irc_rd32(data + 24);
    uint32_t block_bytes = irc_rd32(data + 28);
    uint32_t stream_bytes = irc_rd32(data + 32);

    if (magic != IRC_RECORD_MAGIC || version != N3DS_IRC_VERSION) return N3DS_IRC_ERR_RECORD_BAD;
    if (entry != idx->addr || end != idx->end) return N3DS_IRC_ERR_RECORD_BAD;
    /* The index no longer duplicates the block/instruction counts; they come
     * from this (CRC-verified) header, so only their structural sanity is
     * checked here. */
    if (!blocks || !insns) return N3DS_IRC_ERR_RECORD_BAD;
    if (blocks > (record_size - N3DS_IRC_RECORD_HEADER) / N3DS_IRC_BLOCK_ENTRY)
        return N3DS_IRC_ERR_RECORD_BAD;
    if (blocks_off != N3DS_IRC_RECORD_HEADER) return N3DS_IRC_ERR_RECORD_BAD;
    if (block_bytes != blocks * N3DS_IRC_BLOCK_ENTRY) return N3DS_IRC_ERR_RECORD_BAD;
    if ((uint64_t)blocks_off + block_bytes > record_size) return N3DS_IRC_ERR_RECORD_BAD;
    size_t stream_begin = irc_align4((size_t)blocks_off + block_bytes);
    if (stream_begin > record_size || stream_bytes > record_size - stream_begin)
        return N3DS_IRC_ERR_RECORD_BAD;

    int saw_entry = 0;
    int saw_preentry = 0;
    for (uint32_t i = 0; i < blocks; ++i) {
        const uint8_t *p = data + blocks_off + (size_t)i * N3DS_IRC_BLOCK_ENTRY;
        uint32_t start = irc_rd32(p + 0);
        uint32_t off = irc_rd32(p + 4);
        uint32_t words = irc_rd32(p + 8);
        uint16_t x86_len = irc_rd16(p + 12);
        uint8_t count = p[14];
        if (i && irc_rd32(data + blocks_off + (size_t)(i - 1) * N3DS_IRC_BLOCK_ENTRY) >= start)
            return N3DS_IRC_ERR_RECORD_BAD;
        /* Cold blocks may precede the callable entry. The first sorted block
         * defines the frame's lower bound; the exact entry must still exist. */
        if (start == idx->addr) saw_entry = 1;
        if (start < idx->addr) saw_preentry = 1;
        if (start >= idx->end || !x86_len || !count || !words)
            return N3DS_IRC_ERR_RECORD_BAD;
        if ((uint64_t)start + x86_len > idx->end) return N3DS_IRC_ERR_RECORD_BAD;
        if (off & 3u) return N3DS_IRC_ERR_RECORD_BAD;
        if (off < stream_begin || (uint64_t)off + (uint64_t)words * 4u > record_size)
            return N3DS_IRC_ERR_RECORD_BAD;
        /* The final word of a block is usually an address or immediate word,
         * not a core opcode, so there is no cheap last-word opcode check. The
         * record CRC plus the exact record/block bounds protect the stream;
         * exec_block() faults explicitly on a malformed instruction. */
    }
    if (!saw_entry) return N3DS_IRC_ERR_RECORD_BAD;
    /* A container packed before the PREENTRY index flag existed can still
     * carry a cold pre-entry block. It is safe to execute through the
     * container tier, so accept it instead of invalidating old packs; it just
     * does not get the pre-entry dispatch preference. The reverse mismatch is
     * a real inconsistency: a flagged entry must contain its cold block. */
    if ((flags & N3DS_IRC_FN_PREENTRY) != 0 && !saw_preentry)
        return N3DS_IRC_ERR_RECORD_BAD;
    *block_count = blocks;
    return N3DS_IRC_OK;
}

static int irc_load_slot(N3dsIrc *irc, uint32_t ordinal, const IrcIdxEntry *idx,
                         IrcSlot **out) {
    if (!irc || !idx || !out) return N3DS_IRC_ERR_ARG;
    uint32_t flags = (idx->size_flags >> N3DS_IRC_IDX_FLAGS_SHIFT) & N3DS_IRC_IDX_FLAGS_MASK;
    uint32_t status = (idx->size_flags >> N3DS_IRC_IDX_STATUS_SHIFT) &
                      N3DS_IRC_IDX_STATUS_MASK;
    uint32_t record_size = idx->size_flags & N3DS_IRC_IDX_SIZE_MASK;
    IrcSlot *s = irc_find_slot(irc, idx->addr);
    if (s) {
        s->tick = ++irc->tick;
        irc->st.cache_hits++;
        *out = s;
        return N3DS_IRC_OK;
    }
    irc->st.cache_misses++;
    if (!(flags & N3DS_IRC_FN_DECODED) || status != N3DS_IRC_DEC_OK || !record_size) {
        irc->st.invalid_entries++;
        return N3DS_IRC_ERR_UNDECODED;
    }
    irc->st.load_attempts++;
    int rc = irc_make_room(irc, record_size);
    if (rc != N3DS_IRC_OK) return rc;
    uint8_t *data = (uint8_t *)malloc(record_size);
    if (!data) return N3DS_IRC_ERR_CACHE;
    uint32_t record_offset = irc_record_offset(irc, ordinal);

    uint64_t t0 = irc_now_ns();
    if (fseek(irc->f, (long)record_offset, SEEK_SET)) {
        free(data);
        irc->st.io_errors++;
        irc->st.load_ns += irc_now_ns() - t0;
        return N3DS_IRC_ERR_RECORD_IO;
    }
    size_t got = fread(data, 1, record_size, irc->f);
    if (got != record_size) {
        free(data);
        irc->st.short_reads++;
        irc->st.load_ns += irc_now_ns() - t0;
        return N3DS_IRC_ERR_RECORD_SHORT;
    }
    if (n3ds_irc_crc32(data, record_size) != idx->record_crc32) {
        free(data);
        irc->st.crc_errors++;
        irc->st.load_ns += irc_now_ns() - t0;
        return N3DS_IRC_ERR_RECORD_CRC;
    }
    uint32_t blocks = 0;
    rc = irc_validate_record(irc, idx, flags, data, &blocks);
    if (rc != N3DS_IRC_OK) {
        free(data);
        irc->st.record_errors++;
        irc->st.load_ns += irc_now_ns() - t0;
        return rc;
    }
    irc->st.load_ns += irc_now_ns() - t0;

    for (unsigned i = 0; i < irc->slot_cap; ++i) {
        if (irc->slots[i].used) continue;
        s = &irc->slots[i];
        s->addr = idx->addr;
        s->end = idx->end;
        s->size = record_size;
        s->block_count = blocks;
        s->data = data;
        s->tick = ++irc->tick;
        s->pins = 0;
        s->used = 1;
        irc->cache_bytes += record_size;
        irc->st.loads++;
        irc->st.load_bytes += record_size;
        {
            unsigned nrec = 0;
            for (unsigned k = 0; k < irc->slot_cap; ++k) nrec += irc->slots[k].used != 0;
            irc->st.cache_records = nrec;
            irc->st.cache_bytes = irc->cache_bytes;
        }
        *out = s;
        return N3DS_IRC_OK;
    }
    free(data);
    return N3DS_IRC_ERR_CACHE;
}

static int irc_load_addr(N3dsIrc *irc, uint32_t addr) {
    uint32_t ordinal = 0;
    if (!irc || !irc->index) return N3DS_IRC_ERR_ARG;
    if (irc_lookup_index(irc, addr, &ordinal) != 0) return N3DS_IRC_ERR_NOT_FOUND;
    IrcSlot *s = NULL;
    return irc_load_slot(irc, ordinal, &irc->index[ordinal], &s);
}

int n3ds_irc_load(N3dsIrc *irc, uint32_t addr) { return irc_load_addr(irc, addr); }

int n3ds_irc_pin(N3dsIrc *irc, uint32_t addr) {
    if (!irc || !irc->index) return N3DS_IRC_ERR_ARG;
    uint32_t ordinal = 0;
    if (irc_lookup_index(irc, addr, &ordinal) != 0) return N3DS_IRC_ERR_NOT_FOUND;
    IrcSlot *s = NULL;
    int rc = irc_load_slot(irc, ordinal, &irc->index[ordinal], &s);
    if (rc != N3DS_IRC_OK) return rc;
    s->pins++;
    irc->st.pins++;
    return N3DS_IRC_OK;
}

int n3ds_irc_unpin(N3dsIrc *irc, uint32_t addr) {
    if (!irc) return N3DS_IRC_ERR_ARG;
    IrcSlot *s = irc_find_slot(irc, addr);
    if (!s) return N3DS_IRC_ERR_NOT_FOUND;
    if (!s->pins) return N3DS_IRC_ERR_CACHE;
    s->pins--;
    s->tick = ++irc->tick;
    irc->st.unpins++;
    return N3DS_IRC_OK;
}

int n3ds_irc_is_loaded(const N3dsIrc *irc, uint32_t addr) {
    if (!irc) return 0;
    return irc_find_slot((N3dsIrc *)irc, addr) != NULL;
}

void n3ds_irc_stats(const N3dsIrc *irc, N3dsIrcStats *out) {
    if (out) *out = irc ? irc->st : (N3dsIrcStats){0};
}

void n3ds_irc_stats_reset(N3dsIrc *irc) {
    if (!irc) return;
    memset(&irc->st, 0, sizeof irc->st);
    if (irc->slots) {
        unsigned nrec = 0;
        for (unsigned i = 0; i < irc->slot_cap; ++i) {
            if (!irc->slots[i].used) continue;
            nrec++;
            irc->st.cache_bytes += irc->slots[i].size;
        }
        irc->st.cache_records = nrec;
    }
}

void n3ds_irc_set_aot_predicate(N3dsIrc *irc, N3dsIrcAotPredicate pred, void *user) {
    if (!irc) return;
    irc->aot_pred = pred;
    irc->aot_user = user;
}

/* --------------------------------------------------------------- execute */

static int irc_fetch_block(CPU *c, uint32_t start, uint32_t func_end, IrExecBlock *out) {
    (void)c;
    (void)func_end;
    if (!g_irc_frame_count || !out) return -1;
    IrcSlot *s = g_irc_frames[g_irc_frame_count - 1].slot;
    if (!s || !s->used || start >= s->end) return -1;
    const uint8_t *base = s->data;
    uint32_t blocks_off = irc_rd32(base + 24);
    unsigned lo = 0, hi = s->block_count;
    while (lo < hi) {
        unsigned mid = lo + (hi - lo) / 2;
        const uint8_t *p = base + blocks_off + (size_t)mid * N3DS_IRC_BLOCK_ENTRY;
        if (irc_rd32(p) < start) lo = mid + 1;
        else hi = mid;
    }
    if (lo >= s->block_count) {
        g_irc_frames[g_irc_frame_count - 1].irc->st.block_misses++;
        return -1;
    }
    const uint8_t *p = base + blocks_off + (size_t)lo * N3DS_IRC_BLOCK_ENTRY;
    if (irc_rd32(p) != start) {
        g_irc_frames[g_irc_frame_count - 1].irc->st.block_misses++;
        return -1;
    }
    g_irc_frames[g_irc_frame_count - 1].irc->st.block_hits++;
    out->start = start;
    out->x86_len = irc_rd16(p + 12);
    out->insn_count = p[14];
    out->stream_words = irc_rd32(p + 8);
    out->stream = (const uint32_t *)(base + irc_rd32(p + 4));
    /* Streams were validated 4-byte aligned; ARM allows the aligned load. */
    return 0;
}

static void irc_run(CPU *c, uint32_t addr, uint32_t func_end) {
    Flags f = {0};
    uint32_t ip = addr;
    IrcSlot *s = g_irc_frames[g_irc_frame_count - 1].slot;
    N3dsIrc *irc = g_irc_frames[g_irc_frame_count - 1].irc;
    /* Records are sorted by block start. A cold block before the callable
     * entry is part of this frame, so direct branches may target it. */
    uint32_t frame_start = irc_rd32(s->data + N3DS_IRC_RECORD_HEADER);
    if (g_a43f_trace_on < 0) n3ds_a43f_trace_prime();
    int trace = g_a43f_trace_on;
    n3ds_ir_note_pc(addr, c->r[4], c->r[1], c->r[0]);
    for (;;) {
        IrExecBlock b;
        n3ds_irc_last_function = addr;
        n3ds_irc_last_block = ip;
        n3ds_irc_current_cpu = c;
        n3ds_ir_note_pc(ip, c->r[4], c->r[1], c->r[0]);
        HP_START(hp_fetch);
        if (irc_fetch_block(c, ip, func_end, &b)) {
            HP_ADD(HP_FETCH, hp_fetch);
            char what[128];
            snprintf(what, sizeof what,
                     "IR container: block %08lx is not in the predecoded record",
                     (unsigned long)ip);
            rt_unimpl(c, ip, what);
        }
        HP_ADD(HP_FETCH, hp_fetch);
        irc_trace_block(c, addr, ip, &f);
        uint32_t next = 0;
        if (trace) n3ds_a43f_trace_pre(c, b.start, addr, 1);
        ++n3ds_ir_blocks_run;
        n3ds_ir_block_begin(ip);
        HP_START(hp_exec);
        n3ds_ir_block_enter(b.stream);
        int done = exec_block(c, &b, &f, frame_start, func_end, &next);
        n3ds_ir_block_leave(b.stream);
        n3ds_ir_block_end();
        HP_ADD(HP_EXEC, hp_exec);
        if (done) return;
        if (trace) n3ds_a43f_trace_block(c, b.start, addr, next, 1);
        ip = next;
        if (n3ds_ir_yield_hook && ++irc->yield_count >= N3DS_IR_YIELD_INTERVAL) {
            irc->yield_count = 0;
            ++n3ds_ir_yield_calls;
            n3ds_ir_yield_hook();
        }
    }
}

static int irc_exec_common(N3dsIrc *irc, CPU *c, uint32_t addr, int allow_aot,
                           int fault) {
    if (!irc || !c) return N3DS_IRC_ERR_ARG;
    if (allow_aot && irc->aot_pred && irc->aot_pred(irc->aot_user, addr)) {
        irc->st.aot_preempted++;
        return N3DS_IRC_TIER_AOT;
    }
    uint32_t ordinal = 0;
    int rc = irc_lookup_index(irc, addr, &ordinal);
    if (rc != 0) {
        rc = N3DS_IRC_ERR_NOT_FOUND;
        if (fault) {
            char what[128];
            snprintf(what, sizeof what, "IR container: function %08lx is not indexed",
                     (unsigned long)addr);
            rt_unimpl(c, addr, what);
        }
        return rc;
    }
    const IrcIdxEntry *idx = &irc->index[ordinal];
    uint32_t flags = (idx->size_flags >> N3DS_IRC_IDX_FLAGS_SHIFT) & N3DS_IRC_IDX_FLAGS_MASK;
    uint32_t status = (idx->size_flags >> N3DS_IRC_IDX_STATUS_SHIFT) &
                      N3DS_IRC_IDX_STATUS_MASK;
    if (!(flags & N3DS_IRC_FN_DECODED) || status != N3DS_IRC_DEC_OK ||
        !(idx->size_flags & N3DS_IRC_IDX_SIZE_MASK)) {
        irc->st.invalid_entries++;
        if (fault) {
            char what[160];
            snprintf(what, sizeof what,
                     "IR container: function %08lx is not decoded (%s)",
                     (unsigned long)addr, n3ds_irc_decode_status_name(status));
            rt_unimpl(c, addr, what);
        }
        return N3DS_IRC_ERR_UNDECODED;
    }
    if (g_irc_frame_count >= N3DS_IRC_MAX_EXEC_DEPTH) {
        if (fault) rt_unimpl(c, addr, "IR container: nesting too deep");
        return N3DS_IRC_ERR_NESTING;
    }
    IrcSlot *slot = NULL;
    rc = irc_load_slot(irc, ordinal, idx, &slot);
    if (rc != N3DS_IRC_OK) {
        if (fault) {
            char what[160];
            snprintf(what, sizeof what, "IR container: %s at %08lx",
                     n3ds_irc_strstatus(rc), (unsigned long)addr);
            rt_unimpl(c, addr, what);
        }
        return rc;
    }
    slot->pins++;
    irc->st.pins++;
    g_irc_frames[g_irc_frame_count].irc = irc;
    g_irc_frames[g_irc_frame_count].slot = slot;
    g_irc_frame_count++;

    irc_trace_enter(c, addr, idx->end);
    irc_run(c, addr, idx->end);

    g_irc_frame_count--;
    slot->pins--;
    slot->tick = ++irc->tick;
    irc->st.unpins++;
    irc->st.execs++;
    return N3DS_IRC_TIER_CONTAINER;
}

int n3ds_irc_exec_status(N3dsIrc *irc, CPU *c, uint32_t addr, int allow_aot) {
    return irc_exec_common(irc, c, addr, allow_aot, 0);
}

int n3ds_irc_exec(N3dsIrc *irc, CPU *c, uint32_t addr) {
    return irc_exec_common(irc, c, addr, 1, 1);
}

int n3ds_irc_exec_forced(N3dsIrc *irc, CPU *c, uint32_t addr) {
    return irc_exec_common(irc, c, addr, 0, 1);
}

void n3ds_irc_recover(N3dsIrc *irc) {
    (void)irc;
    n3ds_irc_recover_to(irc, 0);
}

uint32_t n3ds_irc_depth(const N3dsIrc *irc) {
    (void)irc;
    return g_irc_frame_count;
}

uint32_t n3ds_irc_frames_save(void *dst) {
    if (!dst) return 0;
    memcpy(dst, g_irc_frames, (size_t)g_irc_frame_count * sizeof g_irc_frames[0]);
    return g_irc_frame_count;
}

void n3ds_irc_frames_load(const void *src, uint32_t count) {
    if (count > N3DS_IRC_MAX_EXEC_DEPTH) count = N3DS_IRC_MAX_EXEC_DEPTH;
    if (!src || !count) {
        g_irc_frame_count = 0;
        return;
    }
    memcpy(g_irc_frames, src, (size_t)count * sizeof g_irc_frames[0]);
    g_irc_frame_count = count;
}

void n3ds_irc_recover_to(N3dsIrc *irc, uint32_t depth) {
    (void)irc;
    if (depth > g_irc_frame_count) depth = g_irc_frame_count;
    while (g_irc_frame_count > depth) {
        IrcExecFrame *fr = &g_irc_frames[--g_irc_frame_count];
        if (fr->slot && fr->slot->pins) {
            fr->slot->pins--;
            if (fr->irc) fr->irc->st.unpins++;
        }
        memset(fr, 0, sizeof *fr);
    }
}
