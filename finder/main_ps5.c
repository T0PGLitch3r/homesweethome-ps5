/* hsh_finder.elf: send it to the PS5's ELF loader while GTA VI is running with a story save loaded.
 * It reads the game's memory and writes one report, /data/shvi/hsh_finder.bin. It does not write to the game, does not
 * attach to it and calls nothing in it. */
#include "find_estate.h"

#include "game_profile.h"
#include "notify.h"
#include "proc.h"
#include "target.h"

#include <ps5/kernel.h>

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define REPORT "/data/shvi/hsh_finder.bin"

typedef struct ctx { pid_t pid; FILE *f; int bad; } ctx;
static int rd(void *p, uint64_t addr, void *buf, size_t n) { return shvi_target_read(((ctx *)p)->pid, addr, buf, n); }
static void out(void *p, const void *b, size_t n) { ctx *c = p; if (fwrite(b, 1, n, c->f) != n) c->bad = 1; }
static void say(void *p, const char *line) { (void)p; klog_printf("hsh-finder: %s\n", line); }

int main(void) {
    ctx c = {0};
    hsh_io io;
    hsh_result r;
    int rc;
    const time_t t0 = time(NULL);
    shvi_notify("Home Sweet Home finder: started. It only reads. This can take a minute.");
    c.pid = find_game("eboot.bin");
    if (c.pid < 0) {
        shvi_notify("Home Sweet Home finder: GTA VI isn't running. Start it, load your save, then send this again.");
        return 1;
    }
    mkdir("/data/shvi", 0777);
    c.f = fopen(REPORT, "wb");
    if (!c.f) {
        shvi_notify("Home Sweet Home finder: can't write " REPORT);
        return 1;
    }
    memset(&io, 0, sizeof io);
    io.base = (uint64_t)kernel_dynlib_mapbase_addr(c.pid, 0);
    io.text_limit = SHVI_PS5_SWEEP_LIMIT;
    io.data_lo = 0x9000000;    /* after the code; the known globals lie between 0xA3E0000 and 0xEB923E8 */
    io.data_hi = 0x10000000;
    io.rd = rd;
    io.out = out;
    io.say = say;
    io.ctx = &c;
    if ((int64_t)io.base <= 0) {
        fclose(c.f);
        shvi_notify("Home Sweet Home finder: couldn't find the game's code. Restart GTA VI and try again.");
        return 1;
    }
    rc = hsh_find(&io, &r);
    if (fclose(c.f)) c.bad = 1;
    if (c.bad) {
        shvi_notify("Home Sweet Home finder: writing the report failed. Is the PS5's storage full?");
        return 1;
    }
    if (rc == 0)
        shvi_notify("Home Sweet Home finder: FOUND the house records (%d s). Now send Claude the file " REPORT,
                    (int)(time(NULL) - t0));
    else
        shvi_notify("Home Sweet Home finder: finished, but only found part (natives %d, table %s). Send Claude the file "
                    REPORT " anyway.", r.natives, r.table ? "yes" : "no");
    return rc;
}
