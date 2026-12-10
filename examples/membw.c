/* Memory-bandwidth-bound: STREAM-like triad over 3 x 160 MB arrays.
   Usage: membw [repetitions]   (default 30) */
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv) {
    int reps = argc > 1 ? atoi(argv[1]) : 30;
    size_t n = 20 * 1000 * 1000;
    double *a = malloc(n * sizeof *a), *b = malloc(n * sizeof *b), *c = malloc(n * sizeof *c);
    if (!a || !b || !c) return 1;
    for (size_t i = 0; i < n; i++) { a[i] = 0; b[i] = 1; c[i] = 2; }
    for (int r = 0; r < reps; r++)
        for (size_t i = 0; i < n; i++)
            a[i] = b[i] + 3.0 * c[i];
    printf("%g\n", a[n / 2]);
    return 0;
}
