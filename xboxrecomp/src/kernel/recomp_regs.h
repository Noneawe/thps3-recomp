/**
 * recomp_regs.h - Android: the guest's registers in one thread-local struct.
 *
 * In a library loaded at run time each thread-local variable costs a call of the
 * linker's resolver in every function that uses it (18% of Call of Duty 3's game
 * thread). As fields of one variable they cost one call a function. The generated
 * code names them through the macros; the toolkit's own names are aliases of the
 * fields, made where the struct is defined (xbox_memory_layout.c).
 */
#ifndef RECOMP_REGS_H
#define RECOMP_REGS_H
#include <stddef.h>
#include <stdint.h>

#ifndef RECOMP_XMM_DEFINED
#define RECOMP_XMM_DEFINED
typedef union RecompXmm {
    float    f[4];
    double   d[2];
    uint32_t u[4];
    int32_t  i[4];
    uint64_t q[2];
} RecompXmm;
#endif

typedef struct recomp_regs {        /* r_: the generated code has macros named eax, esp... */
    uint32_t r_eax, r_ecx, r_edx, r_ebx, r_esp, r_ebp, r_esi, r_edi;
    uint32_t r_seh_ebp, r_fs_base, r_eflags;
    int r_df, r_fp_top, r_fp_cmp;
    uint16_t r_fp_control_word, r_fp_cc;
    double r_fp_stack[8];
    RecompXmm r_xmm[8];
} recomp_regs;
extern __thread recomp_regs g_recomp_regs;

#endif
