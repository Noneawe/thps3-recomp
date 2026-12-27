/* The fixed-function unit written as microcode, run on the interpreter. */
#include "nv2a_ff_program.h"
#include "nv2a_vsh_cpu.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static uint32_t r[NV2A_FF_REGS];
static uint32_t prog[NV2A_VSH_SLOTS][4];
static float c[NV2A_VSH_CONSTANTS][4], v[NV2A_VSH_INPUTS][4];
static int fails;

static void setf(uint32_t method, float f) { memcpy(&r[method / 4], &f, 4); }

static void check(const char *what, const float *got, float x, float y, float z, float w)
{
    float want[4] = { x, y, z, w };
    int i;
    for (i = 0; i < 4; i++)
        if (!(fabsf(got[i] - want[i]) < 1e-3f)) {
            printf("FAIL %s: %g %g %g %g, want %g %g %g %g\n", what, got[0], got[1], got[2],
                   got[3], x, y, z, w);
            fails++;
            return;
        }
}

static Nv2aVshOut run(int fog, uint32_t gen)
{
    struct nv2a_ff_key k;
    Nv2aVshOut o;
    nv2a_ff_key_of(r, fog, gen, &k);
    if (nv2a_ff_program(&k, prog) > NV2A_FF_SLOTS)
        fails++;
    if (k.lit)
        nv2a_ff_constants(&k, r, &c[NV2A_FF_ROW]);
    nv2a_vsh_run((const uint32_t (*)[4])prog, 0, c, 0, (const float (*)[4])v, &o);
    if (!o.ok) {
        printf("FAIL: no FINAL\n");
        fails++;
    }
    return o;
}

int main(void)
{
    static const float pos[4] = { 10, 20, 30, 1 }, dif[4] = { .5f, .25f, 1, .75f };
    static const float nrm[4] = { 0, 0, 2, 1 }, t0[4] = { 3, 4, 0, 1 };
    Nv2aVshOut o;
    int i;

    memcpy(v[0], pos, 16); memcpy(v[2], nrm, 16); memcpy(v[3], dif, 16); memcpy(v[9], t0, 16);
    v[4][3] = .5f;
    c[0][0] = 2; c[1][1] = 3; c[2][2] = 4; c[3][2] = .1f;           /* composite: w = 3 */
    c[0x3B][0] = c[0x3B][1] = .5f;
    for (i = 0; i < 3; i++) { c[8 + i][i] = 1; c[0xC + i][i] = 1; } /* view = world */

    o = run(0, 0);
    check("position", o.o[NV2A_VSH_O_POS], 20 / 3.f + .5f, 20.5f, 40, 3);
    check("vertex colour", o.o[NV2A_VSH_O_D0], .5f, .25f, 1, .75f);
    check("texture coordinate", o.o[NV2A_VSH_O_T0], 3, 4, 0, 1);

    r[0x0420 / 4] = 1;                                              /* matrix on stage 0 */
    c[0x44][0] = 2; c[0x44][3] = 1; c[0x45][1] = 1; c[0x47][3] = 1;
    check("texture matrix", run(0, 0).o[NV2A_VSH_O_T0], 7, 4, 0, 1);

    c[0x39][2] = -1;                                                /* fog plane */
    check("planar fog", run(1, 2).o[NV2A_VSH_O_FOG], -30, -30, -30, -30);
    check("absolute planar fog", run(1, 3).o[NV2A_VSH_O_FOG], 30, 30, 30, 30);
    check("radial fog", run(1, 1).o[NV2A_VSH_O_FOG], 37.4166f, 37.4166f, 37.4166f, 37.4166f);

    r[0x0314 / 4] = 1; r[0x03A4 / 4] = 1; r[0x03BC / 4] = 0x11;     /* lights 0 and 2 */
    setf(0x03B4, .9f);
    for (i = 0; i < 3; i++) {
        setf(0x0A10 + 4 * i, .1f);
        setf(0x100C + 4 * i, .2f * (float)(i + 1));
        setf(0x110C + 4 * i, 1);
    }
    setf(0x103C, 5);                                                /* light 0 along +z */
    setf(0x113C, -5);                                               /* light 2 from behind */
    check("lights", run(0, 0).o[NV2A_VSH_O_D0], .3f, .5f, .7f, .9f);
    r[0x0298 / 4] = 1;                                              /* emission from colour */
    check("emission", run(0, 0).o[NV2A_VSH_O_D0], .7f, .65f, 1.6f, .9f);

    if (nv2a_ff_missing(r)) fails++;
    r[0x03BC / 4] |= 2u << 6;
    if (nv2a_ff_missing(r) != 1) fails++;
    printf(fails ? "%d failed\n" : "all passed\n", fails);
    return fails != 0;
}
