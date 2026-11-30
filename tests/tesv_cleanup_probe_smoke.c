/* Measurement-only cleanup probe: byte verification and invalid skip. */
#include "tesv_cleanup_probe.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CODE_BASE 0x00a5c000u
#define CALL_ADDR 0x00a5ce4eu
#define STUB_ADDR 0x30000020u
#define STACK     0x00600000u

#define CHECK(cond) do { if (!(cond)) { \
    fprintf(stderr, "tesv_cleanup_probe: FAIL line %d: %s\n", __LINE__, #cond); \
    return 1; \
} } while (0)

static int set_env(const char *name, const char *value) {
#ifdef _WIN32
    return _putenv_s(name, value ? value : "");
#else
    return value ? setenv(name, value, 1) : unsetenv(name);
#endif
}

int main(void) {
    static const uint8_t expected[5] = {0xe8, 0x4d, 0x73, 0xec, 0xff};
    GuestMemory memory;
    CPU cpu;

    guest_init(&memory, 0x10000);
    CHECK(!guest_map(&memory, CODE_BASE, 0x2000));
    CHECK(!guest_write(&memory, CALL_ADDR, expected, sizeof expected));
    CHECK(!set_env("TESV_CLEANUP_PTR_GUARD", "1"));
    CHECK(tesv_cleanup_probe_install(&memory) == 0);

    uint8_t patched[5] = {0};
    CHECK(!guest_read(&memory, CALL_ADDR, patched, sizeof patched));
    CHECK(patched[0] == 0xe8);
    int32_t rel = (int32_t)((uint32_t)patched[1] |
                            ((uint32_t)patched[2] << 8) |
                            ((uint32_t)patched[3] << 16) |
                            ((uint32_t)patched[4] << 24));
    CHECK((uint32_t)(CALL_ADDR + 5u + (uint32_t)rel) == STUB_ADDR);

    memset(&cpu, 0, sizeof cpu);
    cpu.r[1] = 0xdeadbeefu;
    cpu.r[4] = STACK;
    tesv_cleanup_probe_stub(&cpu);
    CHECK(cpu.r[4] == STACK + 4u);

    uint8_t bad[5] = {0xe8, 0, 0, 0, 0};
    CHECK(!guest_write(&memory, CALL_ADDR, bad, sizeof bad));
    CHECK(tesv_cleanup_probe_install(&memory) != 0);

    CHECK(!set_env("TESV_CLEANUP_PTR_GUARD", NULL));
    guest_destroy(&memory);
    puts("PASS tesv_cleanup_probe");
    return 0;
}
