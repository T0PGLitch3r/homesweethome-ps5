#include "find_estate.h"

#include "native_call.h"
#include "resolve.h"
#include "scan.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The estate natives, with the handler addresses of the known build (01.002.001) as hints. */
static const shvi_ps5_native_row kRows[HSH_NATIVES] = {
    {1, 0x6CB7930, 0xB735284B7A23BA3Cull},  {2, 0x6CB7170, 0xDD2D3F7F25C4288Aull},  {3, 0x6CB8AD0, 0x7D0EAC92549AC8DDull},
    {4, 0x6CBA840, 0xB444D69D74E254E2ull},  {5, 0x6CE0B50, 0xE3FF9B99DC3C21A1ull},  {6, 0x6CE2B30, 0x6220A49297974C21ull},
    {7, 0x6CB6E90, 0x38C1AF6813EE286Full},  {8, 0x6CB85A0, 0x1460DCEE7DFF25A3ull},  {9, 0x6CB6000, 0x53C4A60D683DA651ull},
    {10, 0x6CBA2B0, 0x89DBDF4C7826D5EEull}, {11, 0x6CB8080, 0xAEC2F0891F05374Full}, {12, 0x6CB7540, 0x8CAFBB99DFF17B5Full},
    {13, 0x6CB9380, 0x5113626BDE76A7FCull}, {14, 0x6CB9460, 0x7054A6E64AD67658ull}, {15, 0x6CB6E40, 0x0AA0D35B0AD89469ull},
    {16, 0x6CB89F0, 0xD87F2B4C6BC8E907ull}, {17, 0x6CE3B90, 0x525936EE924FE9EDull}, {18, 0x6CB7010, 0x2F4A88ADBC88B9E7ull},
    {19, 0x6CB5F80, 0xC5445812B8BAA3E4ull},
};
const uint64_t hsh_native_ids[HSH_NATIVES] = {
    0xB735284B7A23BA3Cull, 0xDD2D3F7F25C4288Aull, 0x7D0EAC92549AC8DDull, 0xB444D69D74E254E2ull, 0xE3FF9B99DC3C21A1ull,
    0x6220A49297974C21ull, 0x38C1AF6813EE286Full, 0x1460DCEE7DFF25A3ull, 0x53C4A60D683DA651ull, 0x89DBDF4C7826D5EEull,
    0xAEC2F0891F05374Full, 0x8CAFBB99DFF17B5Full, 0x5113626BDE76A7FCull, 0x7054A6E64AD67658ull, 0x0AA0D35B0AD89469ull,
    0xD87F2B4C6BC8E907ull, 0x525936EE924FE9EDull, 0x2F4A88ADBC88B9E7ull, 0xC5445812B8BAA3E4ull,
};

enum { FN_BYTES = 0x1000, MAX_FNS = 400, MAX_REFS = 2048, MAX_CALLERS = 4096, MAX_RANGES = 2048, MAX_CAND = 256, CHUNK = 1 << 20 };

typedef struct fn_list { uint64_t rva[MAX_FNS]; int depth[MAX_FNS]; int n; } fn_list;
typedef struct range { uint64_t lo, hi; } range;
typedef struct xref { uint64_t site, target; uint32_t kind; } xref; /* kind: the byte before the displacement */

typedef struct find_ctx {
    const hsh_io *io;
    hsh_result *r;
    uint64_t table;                 /* RVA */
    xref *refs;    uint32_t nrefs;
    xref *callers; uint32_t ncallers;
    uint8_t *starts;                /* bit per 16 bytes of text: a function start we look for */
    uint64_t lo_start, hi_start;
    range *ranges; int nranges;
    uint64_t cand[MAX_CAND]; uint32_t cand_refs[MAX_CAND]; int ncand;
} find_ctx;

/* ---- report ---------------------------------------------------------------------------------------------- */
static void record(const hsh_io *io, uint32_t type, uint64_t rva, const void *p, uint32_t n) {
    uint32_t h[4];
    h[0] = type; h[1] = n; h[2] = (uint32_t)rva; h[3] = (uint32_t)(rva >> 32);
    io->out(io->ctx, h, sizeof h);
    if (n) io->out(io->ctx, p, n);
}
static void say(const hsh_io *io, const char *fmt, ...) {
    char line[240];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    record(io, HSH_R_LOG, 0, line, (uint32_t)strlen(line));
    if (io->say) io->say(io->ctx, line);
}

/* ---- reads ------------------------------------------------------------------------------------------------ */
/* As much of [rva, rva + n) as can be read, page by page once a read fails. Returns the bytes read. */
static size_t rd_some(const hsh_io *io, uint64_t rva, uint8_t *buf, size_t n) {
    size_t done = 0;
    if (io->rd(io->ctx, io->base + rva, buf, n) == 0) return n;
    while (done < n) {
        size_t step = 0x1000 - ((rva + done) & 0xFFF);
        if (step > n - done) step = n - done;
        if (io->rd(io->ctx, io->base + rva + done, buf + done, step)) break;
        done += step;
    }
    return done;
}
static int32_t i32(const uint8_t *p) { int32_t v; memcpy(&v, p, 4); return v; }
static uint32_t u32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint64_t u64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }
static uint16_t u16(const uint8_t *p) { uint16_t v; memcpy(&v, p, 2); return v; }

/* Where the function that starts at code[0] ends: the first padding after a return or a jump. */
static size_t fn_end(const uint8_t *code, size_t n) {
    size_t i;
    for (i = 1; i + 1 < n; ++i)
        if (code[i] == 0xCC && (code[i + 1] == 0xCC || ((i + 1) & 15) == 0)) return i;
    return n;
}

/* ---- the table --------------------------------------------------------------------------------------------- */
/* Is there an ownership table at this global? {row pointer, u16 count, u16 capacity}; one row is Key Lento. */
static int is_table(const hsh_io *io, const uint8_t *head, uint8_t *rows, uint32_t max_rows, uint32_t *n,
                    uint32_t *at) {
    uint64_t p = u64(head);
    uint32_t count = u16(head + 8), cap = u16(head + 10), i;
    if (p < 0x10000 || p >> 47 || (p & 7) || !count || count > max_rows || cap < count) return 0;
    if (io->rd(io->ctx, p, rows, (size_t)count * HSH_ROW)) return 0;
    for (i = 0; i < count; ++i) {
        const uint8_t *row = rows + i * HSH_ROW;
        uint32_t k;
        if (u32(row) != HSH_PROPERTY) continue;
        for (k = 4; k < HSH_ROW; k += 4) /* the estate is at +0x28 on Xbox; accept it anywhere in the row */
            if (u32(row + k) == HSH_ESTATE) { *n = count; *at = i; return 1; }
    }
    return 0;
}

static int looks_right(find_ctx *c, uint64_t rva, uint8_t *rows, uint32_t max_rows, uint32_t *n, uint32_t *at) {
    uint8_t head[16];
    if (rva < c->io->data_lo || rva + 16 > c->io->data_hi || (rva & 7)) return 0;
    if (c->io->rd(c->io->ctx, c->io->base + rva, head, sizeof head)) return 0;
    return is_table(c->io, head, rows, max_rows, n, at);
}

static int try_global(find_ctx *c, uint64_t rva, uint8_t *rows, uint32_t max_rows) {
    uint32_t n = 0, at = 0, i;
    if (!looks_right(c, rva, rows, max_rows, &n, &at)) return 0;
    c->table = c->r->table = rva;
    c->r->rows = n;
    c->r->row_owners = (int)u32(rows + at * HSH_ROW + 12);
    c->r->row_active = rows[at * HSH_ROW + 0x3c];
    say(c->io, "table at %#llx: %u rows, Key Lento is row %u, owners %d of %u, active %d, state %#x",
        (unsigned long long)rva, n, at, c->r->row_owners, u32(rows + at * HSH_ROW + 8), c->r->row_active,
        u32(rows + at * HSH_ROW + 4));
    record(c->io, HSH_R_TABLE, rva, rows, n * HSH_ROW);
    for (i = 0; i < n; ++i) {
        const uint8_t *row = rows + i * HSH_ROW;
        uint8_t who[64];
        uint32_t k = u32(row + 12);
        if (k && k <= 16 && u64(row + 16) >= 0x10000 && c->io->rd(c->io->ctx, u64(row + 16), who, k * 4) == 0)
            record(c->io, HSH_R_OWNERS, u32(row), who, k * 4);
    }
    return 1;
}

/* ---- natives and what they call --------------------------------------------------------------------------- */
static void add_fn(fn_list *l, uint64_t rva, int depth) {
    int i;
    for (i = 0; i < l->n; ++i) if (l->rva[i] == rva) return;
    if (l->n < MAX_FNS) { l->rva[l->n] = rva; l->depth[l->n++] = depth; }
}

/* RIP-relative operand at code[i..i+4) seen from `rva`; the target can be `adj` further when an immediate follows. */
static int is_rip_modrm(uint8_t b) { return (b & 0xC7) == 0x05; }
static const int kAdj[4] = {0, 1, 2, 4};

static int through_natives(find_ctx *c, const uint32_t *off, const uint8_t *state, uint8_t *rows, uint32_t max_rows) {
    const hsh_io *io = c->io;
    fn_list *l = calloc(1, sizeof *l);
    uint8_t *code = malloc(FN_BYTES);
    int i, k;
    if (!l || !code) { free(l); free(code); return -1; }
    for (i = 0; i < HSH_NATIVES; ++i) if (state[i] == SHVI_NATIVE_BOUND) add_fn(l, off[i], 0);
    for (i = 0; i < l->n; ++i) {
        size_t n = rd_some(io, l->rva[i], code, FN_BYTES), end, j;
        if (n < 16) continue;
        end = fn_end(code, n);
        record(io, HSH_R_CODE, l->rva[i], code, (uint32_t)end);
        for (j = 1; j + 4 <= end; ++j) {
            uint64_t t = l->rva[i] + j + 4 + (uint64_t)(int64_t)i32(code + j);
            if ((code[j - 1] == 0xE8 || code[j - 1] == 0xE9) && t && t < io->text_limit && (t & 15) == 0 && l->depth[i] < 3)
                add_fn(l, t, l->depth[i] + 1);
            if (!c->table && is_rip_modrm(code[j - 1]))
                for (k = 0; k < 4 && !c->table; ++k) {
                    if (try_global(c, t + (uint64_t)kAdj[k], rows, max_rows)) break;
                    if (try_global(c, t + (uint64_t)kAdj[k] - 8, rows, max_rows)) break; /* the count was read */
                }
        }
    }
    say(io, "followed %d functions from the natives", l->n);
    free(l);
    free(code);
    return 0;
}

/* ---- passes over the code --------------------------------------------------------------------------------- */
static int text_rd(void *p, uint64_t off, void *buf, uint64_t n) {
    const hsh_io *io = (const hsh_io *)p;
    return io->rd(io->ctx, io->base + off, buf, (size_t)n);
}
static void visit_refs(void *p, const uint8_t *b, uint64_t have, uint64_t buf0, uint64_t from, uint64_t to) {
    find_ctx *c = (find_ctx *)p;
    uint64_t i;
    for (i = from ? from : 1; i < to && i + 4 <= have; ++i) {
        /* t in [table - 4, table + 16): with 0..4 bytes of immediate after it */
        uint64_t t = buf0 + i + 4 + (uint64_t)(int64_t)i32(b + i);
        if (t - (c->table - 4) >= 20 || !is_rip_modrm(b[i - 1])) continue;
        if (c->nrefs < MAX_REFS) {
            xref *x = &c->refs[c->nrefs++];
            x->site = buf0 + i; x->target = t; x->kind = (i >= 3 ? (uint32_t)b[i - 3] << 16 : 0) | (i >= 2 ? (uint32_t)b[i - 2] << 8 : 0) | b[i - 1];
        }
    }
}
static void visit_candidates(void *p, const uint8_t *b, uint64_t have, uint64_t buf0, uint64_t from, uint64_t to) {
    find_ctx *c = (find_ctx *)p;
    uint64_t i;
    int k;
    for (i = from ? from : 1; i < to && i + 4 <= have; ++i) {
        uint64_t t;
        if (!is_rip_modrm(b[i - 1])) continue;
        t = buf0 + i + 4 + (uint64_t)(int64_t)i32(b + i);
        for (k = 0; k < c->ncand; ++k) if (t - (c->cand[k] - 4) < 20) ++c->cand_refs[k];
    }
}

/* The natives led nowhere: look at every {pointer, count, capacity} among the game's globals. An array that merely
 * points into the table's rows looks right too, so the one the code uses is taken. */
static void scan_globals(find_ctx *c, uint8_t *rows, uint32_t max_rows, uint8_t *scratch) {
    uint8_t *buf = malloc(CHUNK);
    uint64_t at;
    uint32_t tried = 0, n, row;
    int k, best = -1;
    shvi_scan_visitor v;
    if (!buf) return;
    for (at = c->io->data_lo & ~7ull; at < c->io->data_hi && c->ncand < MAX_CAND; at += CHUNK - 16) {
        size_t want = c->io->data_hi - at < CHUNK ? (size_t)(c->io->data_hi - at) : CHUNK, got, i;
        got = rd_some(c->io, at, buf, want);
        for (i = 0; i + 16 <= got && c->ncand < MAX_CAND; i += 8) {
            uint64_t p = u64(buf + i);
            uint32_t count = u16(buf + i + 8), cap = u16(buf + i + 10);
            if (p < 0x10000 || p >> 47 || (p & 7) || !count || count > max_rows || cap < count || cap > 4096) continue;
            ++tried;
            if ((!c->ncand || c->cand[c->ncand - 1] != at + i) && looks_right(c, at + i, rows, max_rows, &n, &row))
                c->cand[c->ncand++] = at + i;
        }
    }
    free(buf);
    say(c->io, "looked at %u arrays among the globals, %d could be the table", tried, c->ncand);
    if (!c->ncand) return;
    v.fn = visit_candidates;
    v.ctx = c;
    shvi_scan_walk(text_rd, (void *)c->io, c->io->text_limit, scratch, CHUNK, &v, 1);
    for (k = 0; k < c->ncand; ++k) if (c->cand_refs[k] && (best < 0 || c->cand_refs[k] > c->cand_refs[best])) best = k;
    if (best >= 0 && try_global(c, c->cand[best], rows, max_rows)) c->r->by_scan = 1;
}

static int is_start(const find_ctx *c, uint64_t t) {
    return t >= c->lo_start && t <= c->hi_start && (t & 15) == 0 && (c->starts[t >> 7] >> ((t >> 4) & 7) & 1);
}
static void visit_callers(void *p, const uint8_t *b, uint64_t have, uint64_t buf0, uint64_t from, uint64_t to) {
    find_ctx *c = (find_ctx *)p;
    uint64_t i;
    for (i = from ? from : 1; i < to && i + 4 <= have; ++i) {
        uint64_t t = buf0 + i + 4 + (uint64_t)(int64_t)i32(b + i);
        if (t < c->lo_start || t > c->hi_start || !is_start(c, t)) continue;
        if (b[i - 1] != 0xE8 && b[i - 1] != 0xE9 && !(is_rip_modrm(b[i - 1]) && i >= 2 && b[i - 2] == 0x8D)) continue;
        if (c->ncallers < MAX_CALLERS) {
            xref *x = &c->callers[c->ncallers++];
            x->site = buf0 + i; x->target = t; x->kind = b[i - 1];
        }
    }
}

static void add_range(find_ctx *c, uint64_t lo, uint64_t hi) {
    if (c->nranges < MAX_RANGES) { c->ranges[c->nranges].lo = lo; c->ranges[c->nranges++].hi = hi; }
}
static void sort_ranges(range *v, int n) { /* insertion sort: a few thousand at most, mostly in order already */
    int i, k;
    for (i = 1; i < n; ++i) {
        const range x = v[i];
        for (k = i; k > 0 && v[k - 1].lo > x.lo; --k) v[k] = v[k - 1];
        v[k] = x;
    }
}
/* Sorts and joins the ranges, then writes their code. With `mark`, notes every function start inside them. */
static void dump_ranges(find_ctx *c, int mark, uint64_t budget) {
    uint8_t *buf = malloc(0x10000);
    int i, out = 0;
    if (!buf || !c->nranges) { free(buf); return; }
    sort_ranges(c->ranges, c->nranges);
    for (i = 1; i < c->nranges; ++i) {
        if (c->ranges[i].lo <= c->ranges[out].hi) { if (c->ranges[i].hi > c->ranges[out].hi) c->ranges[out].hi = c->ranges[i].hi; }
        else c->ranges[++out] = c->ranges[i];
    }
    c->nranges = out + 1;
    for (i = 0; i < c->nranges; ++i) {
        uint64_t at = c->ranges[i].lo;
        while (at < c->ranges[i].hi && budget) {
            size_t want = c->ranges[i].hi - at < 0x10000 ? (size_t)(c->ranges[i].hi - at) : 0x10000, n, j;
            if (want > budget) want = (size_t)budget;
            n = rd_some(c->io, at, buf, want);
            if (!n) break;
            record(c->io, HSH_R_CODE, at, buf, (uint32_t)n);
            budget -= n;
            for (j = (16 - (at & 15)) & 15; mark && j + 4 <= n; j += 16) {
                const uint64_t t = at + j;
                /* a new function: a frame set-up, or anything right after padding */
                if (!(buf[j] == 0x55 && buf[j + 1] == 0x48 && buf[j + 2] == 0x89 && buf[j + 3] == 0xE5) &&
                    !(j && buf[j - 1] == 0xCC && buf[j] != 0xCC)) continue;
                c->starts[t >> 7] |= (uint8_t)(1u << ((t >> 4) & 7));
                if (t < c->lo_start) c->lo_start = t;
                if (t > c->hi_start) c->hi_start = t;
                ++c->r->functions;
            }
            at += n;
            if (n < want) break;
        }
    }
    free(buf);
}

/* Function pointers to the marked functions in the game's globals (callback tables). */
static void scan_pointers(find_ctx *c) {
    uint8_t *buf = malloc(CHUNK);
    uint64_t at;
    uint32_t found = 0;
    if (!buf) return;
    for (at = c->io->data_lo & ~7ull; at < c->io->data_hi; at += CHUNK) {
        size_t want = c->io->data_hi - at < CHUNK ? (size_t)(c->io->data_hi - at) : CHUNK, n = rd_some(c->io, at, buf, want), i;
        for (i = 0; i + 8 <= n; i += 8) {
            uint64_t t = u64(buf + i) - c->io->base;
            if (t >= c->lo_start && t <= c->hi_start && is_start(c, t) && found < 4096) {
                record(c->io, HSH_R_POINTER, at + i, &t, 8);
                ++found;
            }
        }
    }
    say(c->io, "%u pointers to those functions among the globals", found);
    free(buf);
}

static void resolve_line(void *p, const char *line) {
    if (strncmp(line, "scanner:", 8) != 0) say((const hsh_io *)p, "%s", line); /* no pattern targets here: nothing to say */
}

int hsh_find(const hsh_io *io, hsh_result *r) {
    enum { MAX_ROWS = 1024 };
    uint32_t off[HSH_NATIVES] = {0}, i;
    uint8_t state[HSH_NATIVES] = {0};
    uint8_t *rows = malloc(MAX_ROWS * HSH_ROW), *scratch = malloc(CHUNK + 2 * SHVI_SCAN_PAD);
    find_ctx c;
    shvi_resolve_io rio;
    shvi_resolve_stats st;
    shvi_scan_visitor v;
    int rc = -1;
    memset(r, 0, sizeof *r);
    memset(&c, 0, sizeof c);
    c.io = io;
    c.r = r;
    c.refs = calloc(MAX_REFS, sizeof(xref));
    c.callers = calloc(MAX_CALLERS, sizeof(xref));
    c.ranges = calloc(MAX_RANGES, sizeof(range));
    c.starts = calloc((size_t)(io->text_limit >> 7) + 1, 1);
    c.lo_start = ~0ull;
    if (!rows || !scratch || !c.refs || !c.callers || !c.ranges || !c.starts) goto done;
    io->out(io->ctx, "HSHF0001", 8);

    memset(&rio, 0, sizeof rio);
    rio.base = io->base;
    rio.text_limit = io->text_limit;
    rio.rd = io->rd;
    rio.rctx = io->ctx;
    rio.log = resolve_line;
    rio.lctx = (void *)io;
    rio.chunk = CHUNK;
    shvi_scanner_free(shvi_resolve_game(kRows, HSH_NATIVES, state, off, NULL, 0, &rio, &st));
    for (i = 0; i < HSH_NATIVES; ++i) {
        if (state[i] != SHVI_NATIVE_BOUND) continue;
        record(io, HSH_R_NATIVE, off[i], &kRows[i].id, 8);
        ++r->natives;
        r->hints += off[i] == kRows[i].rva;
    }
    say(io, "%d of %d estate natives found, %d where the known build has them", r->natives, HSH_NATIVES, r->hints);

    if (through_natives(&c, off, state, rows, MAX_ROWS)) goto done;
    if (!c.table) scan_globals(&c, rows, MAX_ROWS, scratch);
    if (!c.table) { say(io, "the ownership table was not found"); rc = 1; goto done; }

    v.fn = visit_refs;
    v.ctx = &c;
    say(io, "code read: %#llx bytes", (unsigned long long)shvi_scan_walk(text_rd, (void *)io, io->text_limit, scratch, CHUNK, &v, 1));
    r->refs = c.nrefs;
    for (i = 0; i < c.nrefs; ++i) {
        record(io, HSH_R_REF, c.refs[i].site, &c.refs[i], sizeof(xref));
        add_range(&c, c.refs[i].site < 0x1000 ? 0 : (c.refs[i].site - 0x1000) & ~15ull, (c.refs[i].site + 0x1000) & ~15ull);
    }
    dump_ranges(&c, 1, 2u << 20);
    if (r->functions) {
        v.fn = visit_callers;
        shvi_scan_walk(text_rd, (void *)io, io->text_limit, scratch, CHUNK, &v, 1);
        r->callers = c.ncallers;
        c.nranges = 0;
        for (i = 0; i < c.ncallers; ++i) {
            record(io, HSH_R_CALLER, c.callers[i].site, &c.callers[i], sizeof(xref));
            if (c.callers[i].kind != 0xE8 && c.callers[i].kind != 0xE9)  /* its address is taken: a callback */
                add_range(&c, c.callers[i].site < 0x200 ? 0 : (c.callers[i].site - 0x200) & ~15ull, (c.callers[i].site + 0x200) & ~15ull);
        }
        dump_ranges(&c, 0, 1u << 20);
        scan_pointers(&c);
    }
    say(io, "%u references to the table, %u functions near them, %u callers", r->refs, r->functions, r->callers);
    rc = r->refs ? 0 : 1;
done:
    free(rows); free(scratch); free(c.refs); free(c.callers); free(c.ranges); free(c.starts);
    return rc;
}
