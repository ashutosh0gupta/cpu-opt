/* L3-cache-bound: random pointer chase over a working set that fits in L3
   when running alone, but not when several copies share one L3.
   Usage: cachechase [working-set-MB] [steps]   (default 4 MB, 1e8 steps) */
#include <stdio.h>
#include <stdlib.h>

struct node { struct node *next; char pad[56]; };   /* one cache line */

int main(int argc, char **argv) {
    size_t mb = argc > 1 ? atol(argv[1]) : 4;
    long steps = argc > 2 ? atol(argv[2]) : 100000000L;
    size_t n = mb * 1024 * 1024 / sizeof(struct node);
    struct node *nodes = malloc(n * sizeof *nodes);
    size_t *perm = malloc(n * sizeof *perm);
    if (!nodes || !perm) return 1;
    for (size_t i = 0; i < n; i++) perm[i] = i;
    srand(42);
    for (size_t i = n - 1; i > 0; i--) {            /* Sattolo: one single cycle */
        size_t j = ((size_t)rand() * RAND_MAX + rand()) % i;
        size_t t = perm[i]; perm[i] = perm[j]; perm[j] = t;
    }
    for (size_t i = 0; i < n; i++) nodes[perm[i]].next = &nodes[perm[(i + 1) % n]];
    struct node *p = &nodes[0];
    for (long s = 0; s < steps; s++) p = p->next;
    printf("%p\n", (void *)p);
    return 0;
}
