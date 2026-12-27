/*
 * apu_neon_test.c - apu_neon.h against the scalar loops it replaced (BO-V11).
 * Bit for bit on random input. Build for the target and run there:
 *   aarch64-linux-android33-clang -O3 -ffp-contract=off apu_neon_test.c -o t && ./t
 */
#include "apu_neon.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t rng = 12345;
static uint32_t rnd(void) { rng = rng * 1664525u + 1013904223u; return rng; }
static float rndf(void) { return ((int32_t)rnd() >> 8) / 8388608.0f; }

int main(void)
{
    int bad = 0;
    for (int t = 0; t < 20000; t++) {
        float s[32][2], a[32], b[32], g = rndf() * 4.0f;
        unsigned c = rnd() & 1;
        for (int i = 0; i < 32; i++) {
            s[i][0] = rndf(); s[i][1] = rndf();
            a[i] = b[i] = rndf();
        }
        apu_mix_add(a, g, (const float (*)[2])s, c, 32);
        for (int i = 0; i < 32; i++)
            b[i] += g * s[i][c];
        if (memcmp(a, b, sizeof a)) { bad++; fprintf(stderr, "mix differs (t %d)\n", t); break; }
    }
    for (int t = 0; t < 20000; t++) {
        enum { N = 203 };
        uint32_t w[N]; int32_t sh[N], x[N];
        int k = (int)(rnd() % 5);
        for (int i = 0; i < N; i++) {
            w[i] = rnd();
            sh[i] = (int32_t)(w[i] << 8) >> 8;
            x[i] = sh[i];
        }
        for (int j = 0; j < k; j++) {
            int i = (int)(rnd() % N);
            sh[i] ^= 1 << (rnd() % 24);
            x[i] ^= 1 << (rnd() % 31);
        }
        for (uint32_t from = 0; from <= N; from += 1 + rnd() % 17) {
            uint32_t e1 = N, e2 = N;
            for (uint32_t i = from; i < N; i++) if ((int32_t)(w[i] << 8) >> 8 != sh[i]) { e1 = i; break; }
            for (uint32_t i = from; i < N; i++) if (x[i] != sh[i]) { e2 = i; break; }
            if (apu_s24_next_diff(w, sh, from, N) != e1 || apu_s32_next_diff(x, sh, from, N) != e2) {
                bad++; fprintf(stderr, "next_diff differs (t %d from %u)\n", t, from); t = 1 << 30; break;
            }
        }
    }
    printf("apu_neon: %s (%s)\n", bad ? "FAIL" : "ok", APU_NEON_NAME);
    return bad != 0;
}
