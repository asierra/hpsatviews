/* Interpone la API de CUDA (LD_PRELOAD) para que falle una llamada:
 *   FM=n  la n-ésima reserva en device     FK=n  el n-ésimo kernel
 * Con FC=archivo escribe ahí cuántas reservas y kernels hubo. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>

static int reservas, kernels, pendiente;

static int toca(const char *var, int n) {
    const char *v = getenv(var);
    return v && atoi(v) == n;
}

int cudaMalloc(void **p, size_t s) {
    static int (*f)(void **, size_t);
    if (!f) *(void **)&f = dlsym(RTLD_NEXT, "cudaMalloc");
    return toca("FM", ++reservas) ? 2 /* cudaErrorMemoryAllocation */ : f(p, s);
}

typedef struct { unsigned x, y, z; } Dim3;

/* El nombre depende de la versión del toolkit. */
#define LANZA(N)                                                                      \
    int N(const void *k, Dim3 g, Dim3 b, void **a, size_t sm, void *st) {             \
        static int (*f)(const void *, Dim3, Dim3, void **, size_t, void *);           \
        if (!f) *(void **)&f = dlsym(RTLD_NEXT, #N);                                  \
        if (toca("FK", ++kernels)) return pendiente = 719; /* cudaErrorLaunchFailure */ \
        return f(k, g, b, a, sm, st);                                                 \
    }
LANZA(cudaLaunchKernel)
LANZA(__cudaLaunchKernel)

int cudaGetLastError(void) {
    static int (*f)(void);
    if (!f) *(void **)&f = dlsym(RTLD_NEXT, "cudaGetLastError");
    int r = f();
    if (pendiente) { r = pendiente; pendiente = 0; }
    return r;
}

__attribute__((destructor)) static void cuenta(void) {
    const char *ruta = getenv("FC");
    FILE *fp = ruta ? fopen(ruta, "w") : NULL;
    if (fp) { fprintf(fp, "%d %d\n", reservas, kernels); fclose(fp); }
}
