/* The fixed-function unit as NV2A microcode: see nv2a_ff_program.h. */
#include "nv2a_ff_program.h"

#include <math.h>
#include <string.h>

enum { MOV = 1, MUL = 2, ADD = 3, MAD = 4, DP3 = 5, DPH = 6, DP4 = 7, MAX = 10 };
enum { RCP = 2, RCC = 3, RSQ = 4 };
enum { X = 8, Y = 4, Z = 2, W = 1, XYZ = 14, XYZW = 15 };
enum { O_POS = 0, O_D0 = 3, O_D1 = 4, O_FOG = 5, O_T0 = 9, O_NONE = 0xFF };

/* Transform-context rows (xemu's NV_IGRAPH_XF_XFCTX_*). */
enum { CMAT = 0x00, MMAT = 0x08, IMMAT = 0x0C, FOGP = 0x39, VPOFF = 0x3B, TMAT = 0x44 };

/* Our own rows. */
enum { C_BASE = NV2A_FF_ROW, C_ZERO, C_DIR, C_COL = C_DIR + 8 };

#define SWZ_XYZW 0x1Bu
#define SWZ_X    0x00u
#define SWZ_W    0xFFu

struct src { uint32_t mux, reg, swz; };
static struct src r_(uint32_t n, uint32_t swz) { struct src s = { 1, n, swz }; return s; }
static struct src v_(void) { struct src s = { 2, 0, SWZ_XYZW }; return s; }
static struct src c_(uint32_t swz) { struct src s = { 3, 0, swz }; return s; }
static const struct src none = { 0, 0, SWZ_XYZW };

struct out { uint32_t (*p)[4]; uint32_t n; };

/* One slot: a MAC or an ILU operation, with one input register `in` and one
 * constant row `row`, into temp `rd` or output `od`. */
static void op(struct out *o, uint32_t mac, uint32_t ilu, struct src a, struct src b,
               struct src c, uint32_t in, uint32_t row, uint32_t rd, uint32_t od, uint32_t mask)
{
    uint32_t *w = o->p[o->n++];
    uint32_t to_r = od == O_NONE ? mask : 0, to_o = od == O_NONE ? 0 : mask;
    w[0] = 0;
    w[1] = ilu << 25 | mac << 21 | row << 13 | in << 9 | a.swz;
    w[2] = a.reg << 28 | a.mux << 26 | b.swz << 17 | b.reg << 13 | b.mux << 11
         | c.swz << 2 | c.reg >> 2;
    w[3] = (c.reg & 3u) << 30 | c.mux << 28 | (mac ? to_r : 0) << 24 | rd << 20
         | (ilu ? to_r : 0) << 16 | to_o << 12 | 1u << 11
         | (od == O_NONE ? 0xFFu : od) << 3 | (ilu ? 1u : 0u) << 2;
}

static uint32_t reg(const uint32_t *r, uint32_t method) { return r[method / 4]; }
static float regf(const uint32_t *r, uint32_t method)
{
    float f;
    memcpy(&f, &r[method / 4], 4);
    return f;
}

void nv2a_ff_key_of(const uint32_t *r, int fog_enable, uint32_t fog_gen, struct nv2a_ff_key *k)
{
    uint32_t i;
    memset(k, 0, sizeof *k);
    k->lit = reg(r, 0x0314) != 0;                       /* SET_LIGHTING_ENABLE */
    if (k->lit) {
        k->normalize = reg(r, 0x03A4) != 0;             /* SET_NORMALIZATION_ENABLE */
        k->color_material = (uint8_t)reg(r, 0x0298);
        for (i = 0; i < 8; i++)                         /* SET_LIGHT_ENABLE_MASK */
            if ((reg(r, 0x03BC) >> (2 * i) & 3u) == 1u)
                k->lights |= (uint8_t)(1u << i);
    }
    k->fog = fog_enable ? (uint8_t)(1u + (fog_gen & 7u)) : 0;
    for (i = 0; i < 4; i++)                             /* SET_TEXTURE_MATRIX_ENABLE */
        if (reg(r, 0x0420 + 4 * i))
            k->tex_matrix |= (uint8_t)(1u << i);
}

uint32_t nv2a_ff_missing(const uint32_t *r)
{
    uint32_t i, j, m = 0;
    if (reg(r, 0x0314))
        for (i = 0; i < 8; i++) {
            uint32_t t = reg(r, 0x03BC) >> (2 * i) & 3u;
            if (t > 1)
                m |= 1;
            if (t && reg(r, 0x03B8))
                for (j = 0; j < 3; j++)
                    if (regf(r, 0x1018 + 0x80 * i + 4 * j) != 0.0f)
                        m |= 2;
        }
    for (i = 0; i < 16; i++)
        if (reg(r, 0x03C0 + 4 * i))                     /* SET_TEXGEN_* */
            m |= 4;
    if (reg(r, 0x0328))                                 /* SET_SKIN_MODE */
        m |= 8;
    return m;
}

uint32_t nv2a_ff_program(const struct nv2a_ff_key *k, uint32_t (*prog)[4])
{
    static const uint32_t bit[4] = { X, Y, Z, W };
    struct out o = { prog, 0 };
    uint32_t i, j;

    /* The composite holds the viewport too; its offset is a guard of half a
     * pixel or so, added after the divide. */
    for (j = 0; j < 4; j++)
        op(&o, DP4, 0, v_(), c_(SWZ_XYZW), none, 0, CMAT + j, 0, O_NONE, bit[j]);
    op(&o, 0, RCC, none, none, r_(0, SWZ_W), 0, 0, 1, O_NONE, X);
    op(&o, MAD, 0, r_(0, SWZ_XYZW), r_(1, SWZ_X), c_(SWZ_XYZW), 0, VPOFF, 0, O_POS, XYZ);
    op(&o, MOV, 0, r_(0, SWZ_XYZW), none, none, 0, 0, 0, O_POS, W);

    if (!k->lit) {
        op(&o, MOV, 0, v_(), none, none, 3, 0, 0, O_D0, XYZW);
        op(&o, MOV, 0, v_(), none, none, 4, 0, 0, O_D1, XYZW);
    } else {
        uint32_t emission = k->color_material & 3u, diffuse = k->color_material >> 4 & 3u;
        uint32_t n = 0;
        for (j = 0; j < 3; j++)
            op(&o, DP3, 0, v_(), c_(SWZ_XYZW), none, 2, IMMAT + j, 2, O_NONE, bit[j]);
        if (k->normalize) {
            op(&o, DP3, 0, r_(2, SWZ_XYZW), r_(2, SWZ_XYZW), none, 0, 0, 2, O_NONE, W);
            op(&o, 0, RSQ, none, none, r_(2, SWZ_W), 0, 0, 1, O_NONE, X);
            op(&o, MUL, 0, r_(2, SWZ_XYZW), r_(1, SWZ_X), none, 0, 0, 2, O_NONE, XYZ);
        }
        op(&o, MOV, 0, c_(SWZ_XYZW), none, none, 0, C_ZERO, 4, O_NONE, XYZW);
        for (i = 0; i < 8; i++) {
            if (!(k->lights >> i & 1u))
                continue;
            op(&o, DP3, 0, r_(2, SWZ_XYZW), c_(SWZ_XYZW), none, 0, C_DIR + n, 3, O_NONE, X);
            op(&o, MAX, 0, r_(3, SWZ_X), c_(SWZ_X), none, 0, C_ZERO, 3, O_NONE, X);
            op(&o, MAD, 0, r_(3, SWZ_X), c_(SWZ_XYZW), r_(4, SWZ_XYZW), 0, C_COL + n, 4,
               O_NONE, XYZ);
            n++;
        }
        if (diffuse)
            op(&o, MUL, 0, r_(4, SWZ_XYZW), v_(), none, diffuse == 1 ? 3 : 4, 0, 4, O_NONE, XYZ);
        if (emission)
            op(&o, ADD, 0, r_(4, SWZ_XYZW), none, v_(), emission == 1 ? 3 : 4, 0, 4, O_NONE, XYZ);
        op(&o, ADD, 0, r_(4, SWZ_XYZW), none, c_(SWZ_XYZW), 0, C_BASE, 0, O_D0, XYZ);
        if (diffuse)
            op(&o, MOV, 0, v_(), none, none, diffuse == 1 ? 3 : 4, 0, 0, O_D0, W);
        else
            op(&o, MOV, 0, c_(SWZ_XYZW), none, none, 0, C_BASE, 0, O_D0, W);
        op(&o, MOV, 0, c_(SWZ_XYZW), none, none, 0, C_ZERO, 0, O_D1, XYZ);
        op(&o, MOV, 0, v_(), none, none, 4, 0, 0, O_D1, W);
    }

    for (i = 0; i < 4; i++) {
        if (k->tex_matrix >> i & 1u)
            for (j = 0; j < 4; j++)
                op(&o, DP4, 0, v_(), c_(SWZ_XYZW), none, 9 + i, TMAT + 8 * i + j, 0, O_T0 + i,
                   bit[j]);
        else
            op(&o, MOV, 0, v_(), none, none, 9 + i, 0, 0, O_T0 + i, XYZW);
    }

    switch (k->fog ? k->fog - 1u : 0xFFu) {             /* SET_FOG_GEN_MODE */
    case 0xFF:
        break;
    case 0:                                             /* SPEC_ALPHA */
        op(&o, 0, MOV, none, none, (struct src){ 2, 0, SWZ_W }, 4, 0, 0, O_FOG, XYZW);
        break;
    case 6:                                             /* FOG_X: the fog coordinate */
        op(&o, 0, MOV, none, none, (struct src){ 2, 0, SWZ_X }, 5, 0, 0, O_FOG, XYZW);
        break;
    default:                                            /* the eye-space position first */
        for (j = 0; j < 3; j++)
            op(&o, DP4, 0, v_(), c_(SWZ_XYZW), none, 0, MMAT + j, 5, O_NONE, bit[j]);
        if (k->fog == 2) {                              /* RADIAL */
            op(&o, DP3, 0, r_(5, SWZ_XYZW), r_(5, SWZ_XYZW), none, 0, 0, 5, O_NONE, W);
            op(&o, 0, RSQ, none, none, r_(5, SWZ_W), 0, 0, 1, O_NONE, X);
            op(&o, 0, RCP, none, none, r_(1, SWZ_X), 0, 0, 1, O_NONE, X);
            op(&o, MOV, 0, r_(1, SWZ_X), none, none, 0, 0, 0, O_FOG, XYZW);
        } else {                                        /* PLANAR, ABS_PLANAR */
            op(&o, DPH, 0, r_(5, SWZ_XYZW), c_(SWZ_XYZW), none, 0, FOGP, 6, O_NONE, X);
            if (k->fog == 4) {
                struct src neg = r_(6, SWZ_X);
                op(&o, MAX, 0, r_(6, SWZ_X), neg, none, 0, 0, 0, O_FOG, XYZW);
                o.p[o.n - 1][2] |= 1u << 25;            /* B negated */
            } else {
                op(&o, MOV, 0, r_(6, SWZ_X), none, none, 0, 0, 0, O_FOG, XYZW);
            }
        }
    }
    o.p[o.n - 1][3] |= 1u;                              /* FINAL */
    return o.n;
}

void nv2a_ff_constants(const struct nv2a_ff_key *k, const uint32_t *r, float (*c)[4])
{
    float *base = c[C_BASE - NV2A_FF_ROW];
    uint32_t i, j, n = 0;

    memset(c, 0, NV2A_FF_ROWS * sizeof *c);
    for (j = 0; j < 3; j++) {
        /* shortcut: ambient from a vertex colour (color_material bits 3:2)
         * is read as the material's, when a title sets it add a row */
        float ambient = regf(r, 0x0A10 + 4 * j);        /* SET_SCENE_AMBIENT_COLOR */
        base[j] = ambient * regf(r, 0x03A8 + 4 * j);    /* SET_MATERIAL_EMISSION */
        if (!(k->color_material & 3u))
            base[j] += ambient;
    }
    base[3] = regf(r, 0x03B4);                          /* SET_MATERIAL_ALPHA */
    for (i = 0; i < 8; i++) {
        uint32_t at = 0x1000 + 0x80 * i;
        float d[3], len = 0.0f;
        if (!(k->lights >> i & 1u))
            continue;
        for (j = 0; j < 3; j++) {
            base[j] += regf(r, at + 4 * j);             /* SET_LIGHT_AMBIENT_COLOR */
            c[C_COL - NV2A_FF_ROW + n][j] = regf(r, at + 0x0C + 4 * j);
            d[j] = regf(r, at + 0x34 + 4 * j);          /* SET_LIGHT_INFINITE_DIRECTION */
            len += d[j] * d[j];
        }
        len = len > 0.0f ? 1.0f / sqrtf(len) : 0.0f;
        for (j = 0; j < 3; j++)
            c[C_DIR - NV2A_FF_ROW + n][j] = d[j] * len;
        n++;
    }
}
