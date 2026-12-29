/* El recorte en rejilla fija busca el píxel más cercano a cada punto de las
 * orillas descartando bloques de la malla. Tiene que dar lo mismo que recorrerla
 * entera, también con recortes que salen de la escena, del disco o que quedan
 * del otro lado del antimeridiano. */
#include "datanc.h"
#include "reprojection.h"
#include "timing.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

void timing_add(TimingStage s, double t) { (void)s; (void)t; }

/* Malla geoestacionaria centrada en lon0, con el limbo dentro. */
static void malla(DataF *la, DataF *lo, unsigned w, unsigned h, double lon0, double y0) {
    const double a = 6378137.0, b = 6356752.31414, H = 42164160.0, r = a * a / (b * b);
    *la = dataf_create(w, h);
    *lo = dataf_create(w, h);
    for (unsigned j = 0; j < h; j++) {
        for (unsigned i = 0; i < w; i++) {
            double x = -0.155 + 0.31 * i / w, y = y0 - 0.31 * j / w;
            double A = pow(sin(x), 2) + pow(cos(x), 2) * (pow(cos(y), 2) + r * pow(sin(y), 2));
            double B = -2 * H * cos(x) * cos(y), C = H * H - a * a, D = B * B - 4 * A * C;
            size_t k = (size_t)j * w + i;
            la->data_in[k] = lo->data_in[k] = NonData;
            if (D < 0) continue;
            double rs = (-B - sqrt(D)) / (2 * A);
            double sx = rs * cos(x) * cos(y), sy = -rs * sin(x), sz = rs * cos(x) * sin(y);
            double l = lon0 - atan2(sy, H - sx) * 180 / M_PI;
            la->data_in[k] = (float)(atan(r * sz / hypot(H - sx, sy)) * 180 / M_PI);
            lo->data_in[k] = (float)(l < -180 ? l + 360 : l > 180 ? l - 360 : l);
        }
    }
}

static void exhaustiva(const DataF *la, const DataF *lo, const float *c, int *caja) {
    int x0 = 1 << 30, x1 = -1, y0 = 1 << 30, y1 = -1;
    for (int s = 0; s <= 20; s++) {
        float t = s / 20.0f, lon = c[0] + t * (c[2] - c[0]), lat = c[3] + t * (c[1] - c[3]);
        float p[4][2] = {{c[1], lon}, {c[3], lon}, {lat, c[0]}, {lat, c[2]}};
        for (int e = 0; e < 4; e++) {
            float mejor = INFINITY;
            int ix = 0, iy = 0;
            for (size_t k = 0; k < la->size; k++) {
                if (IS_NONDATA(la->data_in[k]) || IS_NONDATA(lo->data_in[k])) continue;
                float dy = la->data_in[k] - p[e][0], dx = lo->data_in[k] - p[e][1];
                if (dx > 180.0f) dx -= 360.0f;
                else if (dx < -180.0f) dx += 360.0f;
                float d = dy * dy + dx * dx;
                if (d < mejor) { mejor = d; ix = (int)(k % la->width); iy = (int)(k / la->width); }
            }
            if (ix < x0) x0 = ix;
            if (ix > x1) x1 = ix;
            if (iy < y0) y0 = iy;
            if (iy > y1) y1 = iy;
        }
    }
    caja[0] = x0; caja[1] = y0; caja[2] = x1 - x0 + 1; caja[3] = y1 - y0 + 1;
}

int main(void) {
    /* Disco completo de GOES-Este y GOES-Oeste, y un sector como CONUS. */
    const struct { unsigned w, h; double lon0, y0; } M[] = {
        {500, 500, -75.0, 0.155}, {500, 500, -137.0, 0.155}, {700, 170, -75.0, 0.128}};
    int malos = 0, total = 0;
    srand(1);
    for (int m = 0; m < 3; m++) {
        DataF la, lo;
        malla(&la, &lo, M[m].w, M[m].h, M[m].lon0, M[m].y0);
        for (int n = 0; n < 25; n++, total++) {
            float c[4], ancho = 0.2f + 60.0f * rand() / RAND_MAX, alto = 0.2f + 50.0f * rand() / RAND_MAX;
            c[0] = -180.0f + (360.0f - ancho) * rand() / RAND_MAX;
            c[3] = -90.0f + (180.0f - alto) * rand() / RAND_MAX;
            c[2] = c[0] + ancho;
            c[1] = c[3] + alto;
            int e[4], r[4];
            exhaustiva(&la, &lo, c, e);
            reprojection_find_bounding_box(&la, &lo, c[0], c[1], c[2], c[3], &r[0], &r[1], &r[2], &r[3]);
            if (r[0] != e[0] || r[1] != e[1] || r[2] != e[2] || r[3] != e[3]) {
                printf("malla %d, recorte %.3f %.3f %.3f %.3f: %d,%d %dx%d y no %d,%d %dx%d\n", m,
                       c[0], c[1], c[2], c[3], r[0], r[1], r[2], r[3], e[0], e[1], e[2], e[3]);
                malos++;
            }
        }
        dataf_destroy(&la);
        dataf_destroy(&lo);
    }
    printf("%d recortes, %d distintos\n", total, malos);
    return malos != 0;
}
