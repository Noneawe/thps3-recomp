/*
 * apu_neon.h - NEON forms of the APU's per-frame loops (BO-V11).
 *
 * Profiled on a Helio G96 (2x A76): the audio processor thread was the
 * game's heaviest, and these loops were the top of it. Each keeps the
 * scalar operation order (a multiply, then an add: no fused multiply-add,
 * as -ffp-contract=off holds for the rest of the toolkit), so the result
 * is bit for bit the scalar one. Elsewhere the scalar loop.
 */
#ifndef APU_NEON_H
#define APU_NEON_H

#include <stdint.h>
#if defined(__aarch64__) && defined(__ARM_NEON)
#include <arm_neon.h>
#define APU_NEON 1
#define APU_NEON_NAME "NEON"
#else
#define APU_NEON_NAME "scalar"
#endif

/* dst[i] += g * s[i][c] for n frames (n a multiple of 4). */
static inline void apu_mix_add(float *dst, float g, const float (*s)[2],
                               unsigned c, int n)
{
#if APU_NEON
    const float32x4_t gv = vdupq_n_f32(g);
    for (int i = 0; i < n; i += 4) {
        float32x4x2_t p = vld2q_f32(&s[i][0]);
        float32x4_t x = c ? p.val[1] : p.val[0];
        vst1q_f32(dst + i, vaddq_f32(vld1q_f32(dst + i), vmulq_f32(gv, x)));
    }
#else
    for (int i = 0; i < n; i++)
        dst[i] += g * s[i][c];
#endif
}

/* The first index from i on where the 24-bit word w[k] (sign-extended)
 * differs from sh[k], or n: four at a time through the long equal runs. */
static inline uint32_t apu_s24_next_diff(const uint32_t *w, const int32_t *sh,
                                         uint32_t i, uint32_t n)
{
#if APU_NEON
    for (; i + 4 <= n; i += 4) {
        int32x4_t v = vshrq_n_s32(vshlq_n_s32(vreinterpretq_s32_u32(vld1q_u32(w + i)), 8), 8);
        if (vminvq_u32(vceqq_s32(v, vld1q_s32(sh + i))) == 0)
            break;
    }
#endif
    for (; i < n; i++)
        if ((int32_t)(w[i] << 8) >> 8 != sh[i])
            return i;
    return n;
}

/* The first index from i on where a[k] differs from b[k], or n. */
static inline uint32_t apu_s32_next_diff(const int32_t *a, const int32_t *b,
                                         uint32_t i, uint32_t n)
{
#if APU_NEON
    for (; i + 4 <= n; i += 4)
        if (vminvq_u32(vceqq_s32(vld1q_s32(a + i), vld1q_s32(b + i))) == 0)
            break;
#endif
    for (; i < n; i++)
        if (a[i] != b[i])
            return i;
    return n;
}

#endif /* APU_NEON_H */
