/* LDMXCSR: the four rounding modes reach the SSE lanes, and STMXCSR reads them back. */
#define RECOMP_GENERATED_CODE
#include "recomp_types.h"
#include <stdio.h>
#define CHECK(x) do { if(!(x)) { fprintf(stderr,"FAIL line %d\n",__LINE__); return 1; } } while(0)
static float to_int(float x)            /* the x - 1.5 * 2^23 + 1.5 * 2^23 of a vector sine */
{
    volatile float v = x, m = 12582912.0f;
    RecompXmm a = XMM_SCALAR(v), b = XMM_SCALAR(m);
    a = XMM_SUB(a, b);
    a = XMM_ADD(a, b);
    return a.f[0];
}
int main(void) {
    static const float want[4][2] = { { -1, 1 }, { -1, 0 }, { 0, 1 }, { 0, 1 } };   /* nearest, down, up, zero of -0.625 and 0.625; both sums are negative before the last add */
    for (uint32_t rc = 0; rc < 4; rc++) {
        recomp_ldmxcsr(0x1F80u | rc << 13);
        CHECK(((recomp_stmxcsr() >> 13) & 7) == rc);
        CHECK(to_int(-0.625f) == want[rc][0]);
        CHECK(to_int(0.625f) == want[rc][1]);
    }
    recomp_ldmxcsr(0x1F80u);
    CHECK((recomp_stmxcsr() & 0xE000u) == 0);
    puts("ok");
    return 0;
}
