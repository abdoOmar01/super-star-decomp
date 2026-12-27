/* Save states: every module writes its variables one after the other. */
#include <stdlib.h>
#include <string.h>
#include "snes.h"
#include "runtime.h"
#include "wide.h"

#define MAGIC "SSSTATE1"

static size_t all_state(uint8_t *buf, int save) {
    size_t o = 8;
    if (buf && save) memcpy(buf, MAGIC, 8);
    o += sa1_state(buf ? buf + o : NULL, save);
    o += scpu_state(buf ? buf + o : NULL, save);
    o += ppu_state(buf ? buf + o : NULL, save);
    o += apu_state(buf ? buf + o : NULL, save);
    o += io_state(buf ? buf + o : NULL, save);
    o += held_state(buf ? buf + o : NULL, save);        /* the last one: older files end before it */
    return o;
}

size_t state_size(void) { return all_state(NULL, 1); }
void state_capture(uint8_t *buf) { all_state(buf, 1); }

void state_restore(const uint8_t *buf) {
    if (memcmp(buf, MAGIC, 8)) fatal("not a save state");
    all_state((uint8_t *)buf, 0);
    wide_loaded();
    longjmp(top_jmp, 1);
}

int state_save_file(const char *path) {
    size_t n = state_size();
    uint8_t *buf = malloc(n);
    state_capture(buf);
    FILE *f = fopen(path, "wb");
    int ok = f && fwrite(buf, 1, n, f) == n;
    if (f) ok = fclose(f) == 0 && ok;
    free(buf);
    return ok;
}

uint8_t *state_load_file(const char *path) {
    size_t n = state_size();
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    uint8_t *buf = calloc(1, n + 1);
    size_t got = fread(buf, 1, n + 1, f);
    fclose(f);
    if (got == n - held_state(NULL, 1)) got = n;
    if (got != n || memcmp(buf, MAGIC, 8)) { free(buf); return NULL; }
    return buf;
}
