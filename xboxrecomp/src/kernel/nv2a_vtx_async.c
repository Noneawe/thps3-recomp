/**
 * RECOMP_VTX_THREAD: the vertex gather (nv2a_vtx_gather) on a thread of its
 * own, beside the executor that records the draws.
 *
 * The executor queues a draw's gather and goes on; the output is mapped
 * upload memory whose place it has already taken. nv2a_vtx_drain() waits for
 * the queue, and must run before anything that lets the GPU read the output
 * (a submit) or lets the title reuse the vertices: a semaphore release, a
 * NO_OPERATION interrupt, a report, GET reaching PUT.
 *
 * One producer (the executor); the thread takes the jobs in order, and a drain
 * takes what the thread has not begun, so it waits for one job at most. Inline vertices are gathered at
 * once: their payload is the executor's own buffer.
 */
#include "nv2a_backend_common.h"
#include "recomp_env.h"
#include "kernel_pacing.h"          /* xbox_CpuRelax */

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#if defined(__linux__) || defined(__APPLE__)
#include <pthread.h>

#define JOBS 256u                   /* a power of two */
#define SMALL 96u                   /* inputs x vertices not worth handing over */
#define SPIN 300u                   /* a few us: draws come one after another, and a spinning core costs power */

typedef struct {
    VertexAttr attr[NV_VERTEX_ATTRS];
    float inl[NV_VERTEX_ATTRS][4];
    int slot[NV_VERTEX_ATTRS];
    int nf4;
    uint32_t lo, count;
    const uint8_t *mem;
    float *out;
} Job;

static Job s_job[JOBS];
static atomic_uint s_put, s_take, s_got;    /* queued; begun; finished */
static atomic_int s_asleep;
static pthread_mutex_t s_mx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_cv = PTHREAD_COND_INITIALIZER;

/* Does the next job nobody has begun; 0 if there is none. */
static int job_run(void)
{
    unsigned k = atomic_load_explicit(&s_take, memory_order_relaxed);
    struct nv2a_pb_draw d;
    const Job *j;

    do {
        if (k == atomic_load_explicit(&s_put, memory_order_acquire))
            return 0;
    } while (!atomic_compare_exchange_weak(&s_take, &k, k + 1));
    j = &s_job[k % JOBS];
    memset(&d, 0, sizeof d);
    d.attr = j->attr;
    nv2a_vtx_gather(&d, j->slot, j->nf4, j->lo, j->count, j->inl, j->mem, j->out);
    atomic_fetch_add_explicit(&s_got, 1, memory_order_release);
    return 1;
}

static void *gather_main(void *arg)
{
    unsigned spin = 0;
    (void)arg;
#if defined(__linux__)
    pthread_setname_np(pthread_self(), "nv2a-vtx");
#endif
    for (;;) {
        if (job_run()) {
            spin = 0;
            continue;
        }
        if (++spin < SPIN) {
            xbox_CpuRelax();
            continue;
        }
        pthread_mutex_lock(&s_mx);
        atomic_store(&s_asleep, 1);
        while (atomic_load(&s_put) == atomic_load(&s_take))
            pthread_cond_wait(&s_cv, &s_mx);
        atomic_store(&s_asleep, 0);
        pthread_mutex_unlock(&s_mx);
        spin = 0;
    }
    return NULL;
}

static int thread_on(void)
{
    static int on = -1;
    if (on < 0) {
        const char *e = recomp_env(RENV_VTX_THREAD);
        pthread_t th;
        on = e && e[0] == '1' && pthread_create(&th, NULL, gather_main, NULL) == 0;
        if (on)
            pthread_detach(th);
    }
    return on;
}

void nv2a_vtx_drain(void)
{
    unsigned put = atomic_load_explicit(&s_put, memory_order_relaxed);
    while (atomic_load_explicit(&s_got, memory_order_acquire) != put)
        if (!job_run())
            xbox_CpuRelax();
}

void nv2a_vtx_gather_async(const struct nv2a_pb_draw *d, const int *slot, int nf4,
                           uint32_t lo, uint32_t count, const float (*inl)[4],
                           const uint8_t *mem, float *out)
{
    unsigned put = atomic_load_explicit(&s_put, memory_order_relaxed);
    Job *j;

    if (d->inline_data || nf4 <= 0 || nf4 > NV_VERTEX_ATTRS || count * (uint32_t)nf4 < SMALL
            || !thread_on()
            || put - atomic_load_explicit(&s_got, memory_order_acquire) >= JOBS) {
        nv2a_vtx_gather(d, slot, nf4, lo, count, inl, mem, out);
        return;
    }
    j = &s_job[put % JOBS];
    memcpy(j->attr, d->attr, sizeof j->attr);
    memcpy(j->inl, inl, sizeof j->inl);
    memcpy(j->slot, slot, (size_t)nf4 * sizeof *slot);
    j->nf4 = nf4;
    j->lo = lo;
    j->count = count;
    j->mem = mem;
    j->out = out;
    atomic_store(&s_put, put + 1);
    if (atomic_load(&s_asleep)) {
        pthread_mutex_lock(&s_mx);
        pthread_cond_signal(&s_cv);
        pthread_mutex_unlock(&s_mx);
    }
}
#else
void nv2a_vtx_drain(void) { }
void nv2a_vtx_gather_async(const struct nv2a_pb_draw *d, const int *slot, int nf4,
                           uint32_t lo, uint32_t count, const float (*inl)[4],
                           const uint8_t *mem, float *out)
{
    nv2a_vtx_gather(d, slot, nf4, lo, count, inl, mem, out);
}
#endif
