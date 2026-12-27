/* Finds the game's property ownership table and the code around it, by reading only.
 *
 * Home Sweet Home (PC) makes Jason and Lucia owners of Key Lento by calling three game functions: add owner, remove
 * owner, set active. Their PS5 addresses are not known. The game's estate natives read the same ownership table, and
 * natives are found by id in any build. So: natives -> the functions they call -> the table (recognised by the Key
 * Lento row in it) -> every function that uses the table. The pieces of code and the table are written to a report,
 * from which the three functions are identified by hand.
 *
 * Pure C over a reader callback; tests/finder_test.c runs it against a made-up game. */
#ifndef HSH_FIND_ESTATE_H
#define HSH_FIND_ESTATE_H
#include <stddef.h>
#include <stdint.h>

#define HSH_PROPERTY 0x85e736e9u /* Key Lento, the property */
#define HSH_ESTATE   0x4fdf20e8u /* its estate */
#define HSH_ROW      64u         /* bytes per row of the ownership table */

typedef struct hsh_io {
    uint64_t base;                                                   /* address of RVA 0 */
    uint64_t text_limit;                                             /* how far code may reach (upper bound) */
    uint64_t data_lo, data_hi;                                       /* RVA range that holds the game's globals */
    int (*rd)(void *ctx, uint64_t addr, void *buf, size_t n);        /* absolute read, 0 = ok */
    void (*out)(void *ctx, const void *p, size_t n);                 /* the report */
    void (*say)(void *ctx, const char *line);                        /* progress, optional */
    void *ctx;
} hsh_io;

typedef struct hsh_result {
    int natives;         /* estate natives found, of HSH_NATIVES */
    int hints;           /* ... of which at the address of the known build */
    uint64_t table;      /* RVA of the table's {pointer, count}; 0 = not found */
    uint32_t rows;       /* rows in it */
    int by_scan;         /* found by scanning data instead of through the natives */
    int row_owners, row_active; /* the Key Lento row now */
    uint32_t refs, functions, callers;
} hsh_result;

/* Report records: u32 type, u32 length, u64 rva (or address), then the bytes. The file starts with "HSHF0001". */
enum { HSH_R_LOG = 1, HSH_R_NATIVE, HSH_R_CODE, HSH_R_TABLE, HSH_R_OWNERS, HSH_R_REF, HSH_R_CALLER, HSH_R_POINTER };

#define HSH_NATIVES 19
extern const uint64_t hsh_native_ids[HSH_NATIVES];

/* 0 = table and code found, 1 = partial (the report still holds the natives' code), -1 = out of memory. */
int hsh_find(const hsh_io *io, hsh_result *r);
#endif
