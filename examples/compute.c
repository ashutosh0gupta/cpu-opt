/* Compute-bound: a dependent floating-point chain that stays in registers.
   Usage: compute [iterations]   (default 1e9, about 2-3 s) */
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv) {
    long n = argc > 1 ? atol(argv[1]) : 1000000000L;
    double x = 1.0, a = 1.0;
    for (long i = 0; i < n; i++) {
        x = x * 1.0000001 + 0.9999999;
        a = a * 0.9999999 + 1.0000001;
    }
    printf("%g %g\n", x, a);
    return 0;
}
