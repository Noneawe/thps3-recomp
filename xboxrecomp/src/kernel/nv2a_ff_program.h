/* The fixed-function transform and lighting unit as a vertex program.
 *
 * A title that draws vertex arrays with SET_TRANSFORM_EXECUTION_MODE FIXED
 * (Tony Hawk 3's levels) needs what the program path already gives: the
 * position through a matrix, clipping by w, colours and coordinates out. So
 * the state is written out as NV2A microcode and every backend runs it as it
 * runs the title's own programs. After xemu's vsh-ff.c. */
#ifndef XBOXRECOMP_NV2A_FF_PROGRAM_H
#define XBOXRECOMP_NV2A_FF_PROGRAM_H

#include <stdint.h>

#define NV2A_FF_REGS   (0x1400 / 4)   /* methods below 0x1400, by word */
#define NV2A_FF_SLOTS  72             /* the longest program */
#define NV2A_FF_ROW    160            /* first constant row it uses of its own */
#define NV2A_FF_ROWS   20

/* What selects the program: draws with equal keys run the same microcode. */
struct nv2a_ff_key {
    uint8_t lit, normalize, color_material, fog, tex_matrix, lights;
};

/* Reads raw method values; bit n of `lights` is an infinite light n. */
void nv2a_ff_key_of(const uint32_t r[NV2A_FF_REGS], int fog_enable, uint32_t fog_gen,
                    struct nv2a_ff_key *k);
/* Microcode for k; returns the slots written. */
uint32_t nv2a_ff_program(const struct nv2a_ff_key *k, uint32_t prog[NV2A_FF_SLOTS][4]);
/* The rows NV2A_FF_ROW.. that a lit program reads. */
void nv2a_ff_constants(const struct nv2a_ff_key *k, const uint32_t r[NV2A_FF_REGS],
                       float c[NV2A_FF_ROWS][4]);
/* State the program leaves out (local and spot lights, specular, texture
 * coordinate generation, skinning), as bits, 0 for none. */
uint32_t nv2a_ff_missing(const uint32_t r[NV2A_FF_REGS]);

#endif
