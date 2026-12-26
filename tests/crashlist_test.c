// The list of shaders that crashed the driver (runtime/vk_crashlist.c): what a journal that was left behind turns into, for
// which GPU, and what stays when the list cannot be written. Each step is a process of its own, as each start is one.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"
#include "vk_crashlist.h"

static int step;
#define CHECK(x) ((x) ? (void)0 : (printf("step %d, line %d: %s\n", step, __LINE__, #x), fflush(stdout), exit(1)))
void rt_log(const char *f, ...) { (void)f; }
static char dir[600], journal[700], list[700];
static uint8_t id[80][32];
static int listed(int i) { return vkcl_listed(id[i]); }
static int journal_of(const uint8_t *d, uint64_t n, int slot) { return (uint64_t)slot * 64 + 64 <= n && !memcmp(d + slot * 64, id[slot + 1], 32) ? d[slot * 64 + 32] : -1; }

int main(int argc, char **argv) {
    const char *self = argv[0];
    if (argc < 2) {                     // runs the steps
        snprintf(dir, sizeof dir, "%s/crashlist-test-%u", getenv("TEMP") ? getenv("TEMP") : "/tmp", plat_thread_id());
        plat_file_mkdir_p(dir);
        int bad = 0;
        for (int i = 1; i <= 8 && !bad; i++) {
            char run[1400];
            snprintf(run, sizeof run, "\"\"%s\" %d \"%s\"\"", self, i, dir);
            fflush(stdout), bad = system(run);
        }
        snprintf(journal, sizeof journal, "%s/shader-prepare-journal.bin", dir), plat_file_delete(journal);
        snprintf(list, sizeof list, "%s/shader-prepare-skip.txt", dir), plat_file_delete(list), plat_fs_rmdir(dir);
        return bad ? 1 : (printf("ok\n"), 0);
    }
    step = atoi(argv[1]), snprintf(dir, sizeof dir, "%s", argv[2]);
    snprintf(journal, sizeof journal, "%s/shader-prepare-journal.bin", dir), snprintf(list, sizeof list, "%s/shader-prepare-skip.txt", dir);
    for (int i = 0; i < 80; i++) for (int j = 0; j < 32; j++) id[i][j] = (uint8_t)(i * 37 + j * 11 + (j == 31));
    VkPhysicalDeviceProperties gpu = {.vendorID = 0x10de, .deviceID = 0x2c02, .driverVersion = 0x99000000};
    uint64_t n;
    uint8_t *d;
    if (step == 1) {                    // a preparation that comes to its end leaves nothing
        vkcl_open(dir, &gpu), CHECK(!listed(1)), vkcl_at(0, id[1], GFX_STAGE_VS), CHECK(!plat_file_exists(journal));
        vkcl_begin(dir), vkcl_at(0, id[1], GFX_STAGE_VS), vkcl_at(0, NULL, 0), CHECK(plat_file_exists(journal));
        vkcl_end(dir), CHECK(!plat_file_exists(journal) && !plat_file_exists(list)), vkcl_end(dir), vkcl_at(0, id[1], 1);
        // and one that crashes: threads 0, 2 and 63 were at it
        vkcl_begin(dir);
        for (int i = 0; i < 64; i++) vkcl_at(i, id[i + 1], i % 3 == 0 ? GFX_STAGE_VS : i % 3 == 1 ? GFX_STAGE_FS : GFX_STAGE_CS);
        vkcl_at(64, id[70], 0), vkcl_at(-1, id[71], 0);
        for (int i = 0; i < 64; i++) if (i != 0 && i != 2 && i != 63) vkcl_at(i, NULL, 0);
        quick_exit(0);
    }
    if (step == 2) {
        d = plat_file_read(journal, &n);
        CHECK(d && n == 64 * 64 && journal_of(d, n, 0) == GFX_STAGE_VS && journal_of(d, n, 2) == GFX_STAGE_CS && journal_of(d, n, 63) == GFX_STAGE_VS && journal_of(d, n, 1) == -1);
        vkcl_open(dir, &gpu);
        for (int i = 0; i < 80; i++) CHECK(listed(i) == (i == 1 || i == 3 || i == 64));
        CHECK(!plat_file_exists(journal));
        d = plat_file_read(list, &n);
        char line[200];
        int at = 0;
        for (int j = 0; j < 32; j++) at += snprintf(line + at, 3, "%02x", id[3][j]);
        snprintf(line + at, sizeof line - (size_t)at, " compute 10de:2c02:99000000\n");
        CHECK(d && *d == '#' && strstr((char *)d, line));
        CHECK(!vkcl_listed((uint8_t[32]){0}));
    }
    if (step == 3) gpu.driverVersion++, vkcl_open(dir, &gpu), CHECK(!listed(1) && !listed(3));
    if (step == 4) {                    // a list by hand, without an end to its last line and with lines that are none; another crash
        FILE *f = fopen(list, "ab");
        CHECK(f);
        fprintf(f, "\r\n\nnonsense\n12 vertex 10de:2c02:99000000\n%064d other 10de:2c02:99000000", 7), fclose(f);
        vkcl_open(dir, &gpu), CHECK(listed(1) && listed(3) && listed(64));
        uint8_t by_hand[32] = {[31] = 7};
        CHECK(vkcl_listed(by_hand));
        vkcl_begin(dir), vkcl_at(5, id[9], GFX_STAGE_FS);
        quick_exit(0);
    }
    if (step == 5) {
        vkcl_open(dir, &gpu), CHECK(listed(1) && listed(9) && !listed(10) && !plat_file_exists(journal));
        uint8_t by_hand[32] = {[31] = 7};
        CHECK(vkcl_listed(by_hand));
        vkcl_begin(dir), vkcl_at(1, id[10], GFX_STAGE_FS);
        quick_exit(0);
    }
    if (step == 6) {                    // the list cannot be written: the journal stays, and what is listed counts
        plat_file_set_readonly(list, 1), vkcl_open(dir, &gpu), plat_file_set_readonly(list, 0);
        CHECK(plat_file_exists(journal) && listed(1) && !listed(10));
        vkcl_begin(dir), vkcl_at(0, id[11], 1), vkcl_end(dir), CHECK(plat_file_exists(journal));      // it is not written over
    }
    if (step == 7) vkcl_open(dir, &gpu), CHECK(listed(10) && !plat_file_exists(journal));
    if (step == 8) {                    // a journal of a crash between two shaders, or cut short
        int64_t before = plat_file_size(list);
        uint8_t zeros[130] = {0};
        plat_file_write(journal, zeros, sizeof zeros), vkcl_open(dir, &gpu), CHECK(!plat_file_exists(journal) && plat_file_size(list) == before);
    }
    return 0;
}
