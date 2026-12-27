#include "find_estate.h"
#include <elf.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#define CHECK(x) do { if (!(x)) { printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #x); exit(1); } } while (0)
enum { IMG = 0x10000000 };
static const uint64_t BASE = 0x400000, HEAP = 0x7000000000ull;
static uint8_t *img, *rep; static size_t nrep; static uint8_t heap[0x10000];
static uint64_t hole = ~0ull;  /* an unreadable page among the globals */
static long reads;
static int rd(void *c, uint64_t a, void *b, size_t n) {
    (void)c; ++reads;
    if (a >= BASE && a + n <= BASE + IMG) {
        uint64_t r = a - BASE;
        if (hole != ~0ull && r < hole + 0x1000 && r + n > hole) return -1;
        memcpy(b, img + r, n); return 0;
    }
    if (a >= HEAP && a + n <= HEAP + sizeof heap) { memcpy(b, heap + (a - HEAP), n); return 0; }
    return -1;
}
static void out(void *c, const void *p, size_t n) { (void)c; rep = realloc(rep, nrep + n); memcpy(rep + nrep, p, n); nrep += n; }
static uint64_t sym(const uint8_t *e, const char *name) {
    const Elf64_Ehdr *h = (const void *)e; const Elf64_Shdr *s = (const void *)(e + h->e_shoff);
    for (int i = 0; i < h->e_shnum; ++i) if (s[i].sh_type == SHT_SYMTAB) {
        const Elf64_Sym *y = (const void *)(e + s[i].sh_offset); const char *str = (const char *)e + s[s[i].sh_link].sh_offset;
        for (size_t k = 0; k < s[i].sh_size / sizeof *y; ++k) if (!strcmp(str + y[k].st_name, name)) return y[k].st_value;
    }
    printf("no symbol %s\n", name); exit(1);
}
static int has_code(uint64_t rva) {
    for (size_t at = 8; at < nrep;) { uint32_t t, n; uint64_t r; memcpy(&t, rep + at, 4); memcpy(&n, rep + at + 4, 4); memcpy(&r, rep + at + 8, 8);
        if (t == HSH_R_CODE && rva >= r && rva + 32 <= r + n && !memcmp(rep + at + 16 + (rva - r), img + rva, 32)) return 1;
        at += 16 + n; } return 0;
}
static int count(uint32_t type, int field, uint64_t want) {
    int c = 0;
    for (size_t at = 8; at < nrep;) { uint32_t t, n; uint64_t v; memcpy(&t, rep + at, 4); memcpy(&n, rep + at + 4, 4); CHECK(at + 16 + n <= nrep);
        if (t == type) { if (field < 0) memcpy(&v, rep + at + 8, 8); else memcpy(&v, rep + at + 16 + field, 8); c += v == want; }
        at += 16 + n; } return c;
}
static void line(void *c, const char *s) { (void)c; printf("   %s\n", s); }
int main(int argc, char **argv) {
    CHECK(argc == 3);
    for (int moved = 0; moved < 2; ++moved) for (int bad = 0; bad < 3; ++bad) {
        FILE *f = fopen(argv[1 + moved], "rb"); CHECK(f); fseek(f, 0, SEEK_END); long n = ftell(f); rewind(f);
        uint8_t *e = malloc(n); CHECK(fread(e, 1, n, f) == (size_t)n); fclose(f);
        img = mmap(0, IMG, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0); CHECK(img != MAP_FAILED);
        const Elf64_Ehdr *h = (void *)e; const Elf64_Phdr *p = (void *)(e + h->e_phoff);
        for (int i = 0; i < h->e_phnum; ++i) if (p[i].p_type == PT_LOAD) memcpy(img + p[i].p_vaddr, e + p[i].p_offset, p[i].p_filesz);
        /* the table: 40 rows on the heap, Key Lento is row 17, not owned and not active, as after the fire */
        memset(heap, 0, sizeof heap);
        for (uint32_t i = 0; i < 40; ++i) { uint32_t *r = (void *)(heap + 0x100 + i * 64); r[0] = i == 17 ? HSH_PROPERTY : 0x1000 + i; r[2] = 4; r[3] = i == 3 ? 2 : 0; uint64_t o = HEAP + 0x4000 + i * 16; memcpy(r + 4, &o, 8); r[10] = i == 17 ? HSH_ESTATE : 0x2000 + i; }
        uint32_t who[2] = {0x072b3ff4, 0xd058819f}; memcpy(heap + 0x4000 + 3 * 16, who, 8);
        uint64_t table = sym(e, "g_table"), rows = HEAP + 0x100; uint16_t cnt[2] = {40, 64};
        if (bad != 2) { memcpy(img + table, &rows, 8); memcpy(img + table + 8, cnt, 4); }
        uint64_t cb = BASE + sym(e, "set_active"); memcpy(img + sym(e, "g_activeTable") + 8, &cb, 8);
        for (int k = 0; k < 5000; ++k) { uint64_t junk = HEAP + (uint64_t)k * 8; memcpy(img + 0xA400000 + k * 24, &junk, 8); uint16_t j[2] = {(uint16_t)(k % 90 + 1), 100}; memcpy(img + 0xA400000 + k * 24 + 8, j, 4); }
        hole = bad == 1 ? 0xB000000 : ~0ull;
        if (bad == 1) { /* the natives' code tells nothing: break the call, so the globals are scanned */
            uint64_t nat = sym(e, "nat_owned"); for (int k = 0; k < 40; ++k) if (img[nat + k] == 0xE8) { img[nat + k] = 0x3D; break; }
        }
        rep = 0; nrep = 0; reads = 0; hsh_result r;
        hsh_io io = {BASE, 0x8F692DCull + 0x8F692DCull / 4, 0x9000000, IMG, rd, out, getenv("V") ? line : 0, 0};
        int rc = hsh_find(&io, &r);
        printf("moved=%d case=%d: rc %d natives %d hints %d table %#llx rows %u by_scan %d refs %u functions %u callers %u, %zu bytes, %ld reads\n",
               moved, bad, rc, r.natives, r.hints, (unsigned long long)r.table, r.rows, r.by_scan, r.refs, r.functions, r.callers, nrep, reads);
        CHECK(!memcmp(rep, "HSHF0001", 8)); CHECK(r.natives == 2 && r.hints == (moved ? 0 : 2));
        CHECK(has_code(sym(e, "nat_owned")) && has_code(sym(e, "nat_lots")));
        if (bad == 2) { CHECK(rc == 1 && !r.table); }
        else {
            CHECK(rc == 0 && r.table == table && r.rows == 40 && r.row_owners == 0 && r.row_active == 0 && r.by_scan == (bad == 1));
            const char *fns[] = {"add_owner", "remove_owner", "set_active", "owned_estates"};
            for (int i = 0; i < 4; ++i) CHECK(has_code(sym(e, fns[i])));
            CHECK(has_code(sym(e, "register_callbacks")));
            CHECK(count(HSH_R_CALLER, 8, sym(e, "add_owner")) == 1 && count(HSH_R_CALLER, 8, sym(e, "remove_owner")) == 1);
            CHECK(count(HSH_R_POINTER, 0, sym(e, "set_active")) == 1);
            CHECK(count(HSH_R_OWNERS, -1, 0x1003) == 1 && r.refs >= 4);
        }
        free(rep); free(e); munmap(img, IMG);
    }
    puts("PASS: finder");
    return 0;
}
