/*
 * RECOMP_ASYNC_KICK (xbox_memory_layout.c): the title beside the executor.
 *
 * Checked with a device block of the test's own in guest memory:
 *  - off, a KickOff wait is not cut short and nothing is published;
 *  - on, the flush bit is cleared at once, and an event the title cleared in
 *    line is cleared on the host too, so BlockOnFence really sleeps;
 *  - the executor's NO_OPERATION 5 sets the event, on both sides;
 *  - a semaphore release writes the title's fence word;
 *  - DMA_GET moves during a walk, in steps of 256 bytes or more.
 *
 * The register thread polls the same aperture, so a check that it may race
 * is tried again with a new value.
 */
#include "kernel.h"
#include "xbox_memory_layout.h"
#include "platform/recomp_env.h"

#include <stdio.h>
#include <stdlib.h>

typedef void (*recomp_func_t)(void);
recomp_func_t recomp_lookup(uint32_t va);
recomp_func_t recomp_lookup(uint32_t va) { (void)va; return NULL; }
recomp_func_t recomp_lookup_manual(uint32_t va);
recomp_func_t recomp_lookup_manual(uint32_t va) { (void)va; return NULL; }

HANDLE xbox_KeEventHost(uint32_t guest_va);

#define DEV_PTR   0x01000000u
#define DEV       0x01001000u
#define FENCE     0x01002000u
#define PUT_OFF   0x2Cu
#define GET_PTR   0x30u
#define EVENT_OFF 0x100u
#define FLUSH     0xFD100410u
#define DMA_GET   0xFD800044u
#define TRIES     1000

static int failures;
static uintptr_t s_base;

#define G32(va) (*(volatile uint32_t *)((uintptr_t)(va) + s_base))

static void check(int ok, const char *what)
{
    printf("  %-62s %s\n", what, ok ? "PASS" : "FAIL");
    if (!ok) failures++;
}

static int kick(void)
{
    int i;

    for (i = 0; i < TRIES; i++) {
        G32(FLUSH) = 0x10000u;
        if (xbox_Nv2aKickAsync())
            return 1;
    }
    return 0;
}

static int signalled(void)
{
    return WaitForSingleObject(xbox_KeEventHost(DEV + EVENT_OFF), 0) == WAIT_OBJECT_0;
}

static int releases_reach_word(void)
{
    uint32_t i;

    for (i = 0; i < TRIES; i++) {
        xbox_Nv2aFenceReleased(0x5000u + i);
        if (G32(FENCE) == 0x5000u + i)
            return 1;
    }
    return 0;
}

static int walk_moves_get(uint32_t from, uint32_t step)
{
    uint32_t i;

    for (i = 1; i <= TRIES; i++) {
        xbox_Nv2aWalkedTo(from + i * step);
        if (G32(DMA_GET) == from + i * step)
            return 1;
    }
    return 0;
}

int main(int argc, char **argv)
{
    static unsigned char xbe[1 << 20];
    size_t n;
    FILE *f = argc > 1 ? fopen(argv[1], "rb") : NULL;

    if (!f || !(n = fread(xbe, 1, sizeof xbe, f))) {
        fprintf(stderr, "usage: async_kick_posix_test <test.xbe>\n");
        return 2;
    }
    fclose(f);
    if (!xbox_MemoryLayoutInit(xbe, n))
        return 2;
    s_base = (uintptr_t)xbox_GetMemoryOffset();
    setvbuf(stdout, NULL, _IONBF, 0);

    G32(DEV_PTR) = DEV;
    G32(DEV + GET_PTR) = FENCE;
    G32(DEV + PUT_OFF) = 1;
    G32(DEV + EVENT_OFF) = 0;            /* DISPATCHER_HEADER: notification */
    G32(DEV + EVENT_OFF + 4) = 0;
    xbox_Nv2aMirrorFence(DEV_PTR, PUT_OFF, GET_PTR);

    recomp_env_set(RENV_ASYNC_KICK, "0");
    xbox_Nv2aFenceEvent(EVENT_OFF);
    check(!kick(), "off: a KickOff wait is left to the executor");
    xbox_Nv2aFenceEventSet();
    check(G32(DEV + EVENT_OFF + 4) == 0 && !signalled(), "off: the event is not set");
    check(!releases_reach_word(), "off: a release leaves the fence word alone");
    check(!walk_moves_get(0x100000u, 256u), "off: a walk leaves DMA_GET alone");

    recomp_env_set(RENV_ASYNC_KICK, "1");
    xbox_Nv2aFenceEvent(EVENT_OFF);
    check(kick() && !(G32(FLUSH) & 0x10000u), "on: the flush is done at once");
    G32(FLUSH) = 0;
    check(!xbox_Nv2aKickAsync(), "on: a wait that is no KickOff is not cut short");

    xbox_Nv2aFenceEventSet();
    check(G32(DEV + EVENT_OFF + 4) == 1 && signalled(), "on: NO_OPERATION 5 sets the event");
    check(kick() && signalled(), "on: a kick keeps an event the title did not clear");
    G32(DEV + EVENT_OFF + 4) = 0;        /* as D3D does, in line */
    check(kick() && !signalled(), "on: a kick clears the host event the title cleared");

    check(releases_reach_word(), "on: a release writes the fence word");
    check(walk_moves_get(0x200000u, 256u), "on: a walk moves DMA_GET");
    xbox_Nv2aWalkedTo(0x300000u);
    xbox_Nv2aWalkedTo(0x300080u);
    check(G32(DMA_GET) != 0x300080u, "on: a step under 256 bytes is not published");

    printf(failures ? "FAILED (%d)\n" : "all passed\n", failures);
    fflush(NULL);
    _Exit(failures ? 1 : 0);
}
