/* Amplía una imagen hasta pasar de 4 GiB (o de los MiB que se pidan) y la reduce
 * de vuelta: con índices de 32 bits se escribía fuera del búfer. */
#include "image.h"
#include "timing.h"
#include <stdio.h>
#include <stdlib.h>

void timing_add(TimingStage s, double t) { (void)s; (void)t; }

int main(int argc, char **argv) {
    const size_t mib = argc > 1 ? strtoul(argv[1], NULL, 10) : 4400;
    const int f = 8;
    const unsigned w = 4096, bpp = 4;
    const unsigned h = (unsigned)((mib << 20) / ((size_t)w * f * f * bpp)) + 1;
    ImageData a = image_create(w, h, bpp);
    if (!a.data) return 2;
    for (unsigned y = 0; y < h; y++)
        for (unsigned x = 0; x < w; x++)
            for (unsigned c = 0; c < bpp; c++)
                a.data[((size_t)y * w + x) * bpp + c] =
                    (unsigned char)(200.0 * y / h + 40.0 * x / w + c);

    ImageData g = image_upsample_bilinear(&a, f);
    if (!g.data) return 2;
    ImageData r = image_downsample_boxfilter(&g, f);
    if (!r.data || r.width != w || r.height != h) return 2;
    size_t malos = 0;
    for (size_t i = 0; i < (size_t)w * h * bpp; i++)
        if (abs(r.data[i] - a.data[i]) > 2) malos++;
    printf("%ux%u, %.2f GiB: %zu valores distintos\n", g.width, g.height,
           (double)g.width * g.height * bpp / (1u << 30), malos);
    return malos != 0;
}
