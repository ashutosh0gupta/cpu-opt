/* Multi-threaded (OpenMP) job with a fixed amount of work, like a typical simulation step loop:
   a serial part, a parallel compute part and a parallel memory-streaming part.
   Threads: OMP_NUM_THREADS.   Usage: ompmix [steps]   (default 20) */
#include <omp.h>
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv) {
    int steps = argc > 1 ? atoi(argv[1]) : 20;
    size_t n = 8 * 1000 * 1000;                     /* 3 x 64 MB arrays */
    double *a = malloc(n * sizeof *a), *b = malloc(n * sizeof *b), *c = malloc(n * sizeof *c);
    if (!a || !b || !c) return 1;
    #pragma omp parallel for
    for (size_t i = 0; i < n; i++) { a[i] = 0; b[i] = 1; c[i] = 2; }
    double serial = 1.0, work = 0.0;
    for (int s = 0; s < steps; s++) {
        for (long i = 0; i < 8000000L; i++)                    /* serial: does not speed up */
            serial = serial * 1.0000001 + 0.9999999;
        #pragma omp parallel for reduction(+:work) schedule(static)
        for (long t = 0; t < 64; t++) {                         /* compute: scales with threads */
            double x = t;
            for (long i = 0; i < 1500000L; i++) x = x * 1.0000001 + 0.9999999;
            work += x;
        }
        for (int r = 0; r < 3; r++) {                           /* memory: limited by bandwidth */
            #pragma omp parallel for schedule(static)
            for (size_t i = 0; i < n; i++) a[i] = b[i] + 3.0 * c[i];
        }
    }
    printf("%d threads: %g %g %g\n", omp_get_max_threads(), serial, work, a[n / 2]);
    return 0;
}
