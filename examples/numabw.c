/* Memory bandwidth from a chosen set of CPUs to a chosen NUMA node's memory.
   No root and no libnuma needed: memory placement uses the mbind() system call directly.

   Usage: numabw CPULIST NODE [MB_PER_THREAD] [REPS]
     CPULIST  CPUs to run on, one thread per CPU, e.g. 0-9 or 0,2,4
     NODE     NUMA node whose memory to use, or -1 for the default policy (first touch / BIOS interleave)
   Prints: threads, GB/s read (sum of an array), GB/s triad (a = b + s*c, counted as 3 arrays moved),
   and the node the pages actually landed on (checked with move_pages). */
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#define MPOL_BIND 2
#define MPOL_MF_STRICT 1
#define MPOL_MF_MOVE 2

static int ncpu, cpus[1024], node = -1, reps = 5;
static size_t n;                                   /* doubles per array */
static pthread_barrier_t bar;
static double t_read[3], t_triad[3];               /* start, end of each phase, set by thread 0 */
static volatile double sink;
static int page_node_seen = -2, page_node_mixed = 0;
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;

static double now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}

static double *alloc(size_t bytes) {
    void *p = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) { perror("mmap"); exit(1); }
    if (node >= 0) {
        unsigned long mask[16] = {0};
        mask[node / 64] = 1UL << (node % 64);
        if (syscall(SYS_mbind, p, bytes, MPOL_BIND, mask, 1024UL, MPOL_MF_STRICT | MPOL_MF_MOVE)) {
            fprintf(stderr, "mbind to node %d failed: %s\n", node, strerror(errno));
            exit(2);
        }
    }
    return p;
}

static void check_pages(double *a, size_t bytes) {     /* where did the pages go? */
    enum { K = 64 };
    void *pages[K]; int status[K];
    for (int i = 0; i < K; i++) pages[i] = (char *)a + (bytes / K) * i;
    if (syscall(SYS_move_pages, 0, K, pages, NULL, status, 0)) return;
    pthread_mutex_lock(&mu);
    for (int i = 0; i < K; i++) {
        if (status[i] < 0) continue;
        if (page_node_seen == -2) page_node_seen = status[i];
        else if (status[i] != page_node_seen) page_node_mixed = 1;
    }
    pthread_mutex_unlock(&mu);
}

static void *worker(void *arg) {
    int id = (int)(long)arg;
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(cpus[id], &set);
    if (sched_setaffinity(0, sizeof set, &set)) { perror("sched_setaffinity"); exit(1); }
    size_t bytes = n * sizeof(double);
    double *a = alloc(bytes), *b = alloc(bytes), *c = alloc(bytes);
    for (size_t i = 0; i < n; i++) { a[i] = 0; b[i] = 1; c[i] = 2; }   /* first touch, from this CPU */
    check_pages(a, bytes);

    double s0 = 0, s1 = 0, s2 = 0, s3 = 0;
    pthread_barrier_wait(&bar);
    if (id == 0) t_read[0] = now();
    for (int r = 0; r < reps; r++)
        for (size_t i = 0; i < n; i += 4) { s0 += b[i]; s1 += b[i + 1]; s2 += b[i + 2]; s3 += b[i + 3]; }
    pthread_barrier_wait(&bar);
    if (id == 0) { t_read[1] = now(); t_triad[0] = now(); }
    pthread_barrier_wait(&bar);
    for (int r = 0; r < reps; r++)
        for (size_t i = 0; i < n; i++) a[i] = b[i] + 3.0 * c[i];
    pthread_barrier_wait(&bar);
    if (id == 0) t_triad[1] = now();
    sink += s0 + s1 + s2 + s3 + a[n / 2];
    munmap(a, bytes); munmap(b, bytes); munmap(c, bytes);
    return NULL;
}

static int parse_cpulist(const char *s) {
    int k = 0;
    char *copy = strdup(s), *tok, *save;
    for (tok = strtok_r(copy, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
        int a, b;
        if (sscanf(tok, "%d-%d", &a, &b) == 2) for (int c = a; c <= b && k < 1024; c++) cpus[k++] = c;
        else if (sscanf(tok, "%d", &a) == 1 && k < 1024) cpus[k++] = a;
    }
    free(copy);
    return k;
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: %s CPULIST NODE [MB_PER_THREAD (default 256)] [REPS (default 5)]\n", argv[0]);
        return 1;
    }
    ncpu = parse_cpulist(argv[1]);
    node = atoi(argv[2]);
    size_t mb = argc > 3 ? atol(argv[3]) : 256;
    reps = argc > 4 ? atoi(argv[4]) : 5;
    n = mb * 1024 * 1024 / sizeof(double) / 4 * 4;
    if (ncpu < 1) { fprintf(stderr, "no CPUs in '%s'\n", argv[1]); return 1; }

    pthread_t th[1024];
    pthread_barrier_init(&bar, NULL, ncpu);
    for (long i = 0; i < ncpu; i++) pthread_create(&th[i], NULL, worker, (void *)i);
    for (int i = 0; i < ncpu; i++) pthread_join(th[i], NULL);

    double bytes = (double)n * sizeof(double) * reps * ncpu;
    double rd = bytes / (t_read[1] - t_read[0]) / 1e9;
    double tr = 3 * bytes / (t_triad[1] - t_triad[0]) / 1e9;
    printf("%d\t%.2f\t%.2f\t%s%d\n", ncpu, rd, tr, page_node_mixed ? "mixed,first=" : "", page_node_seen);
    return 0;
}
