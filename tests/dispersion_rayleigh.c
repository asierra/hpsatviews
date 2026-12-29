/* La corrección analítica contra las tablas de pyspectral, sobre una rejilla de
 * geometrías y sin escena de por medio (en una imagen real las nubes tapan la
 * diferencia). Con el signo del ángulo de dispersión invertido el reflejo cambia
 * con el azimut al revés que en las tablas. Se repite con la banda roja de una
 * nube, donde las dos variantes deben reducir la corrección por igual. */
#include "rayleigh.h"
#include "timing.h"
#include <math.h>
#include <stdio.h>

/* En lugar de src/timing.c, que arrastra GDAL y HDF5. */
void timing_add(TimingStage stage, double seconds) { (void)stage; (void)seconds; }

int main(void) {
    enum { N = 13 };
    const float ang[] = {30.0f, 45.0f, 60.0f};
    const float rojo[] = {0.05f, 0.60f};
    int fallas = 0;
    for (int r = 0; r < 2; r++)
    for (int s = 0; s < 3; s++) {
        for (int v = 0; v < 3; v++) {
            RayleighNav nav = {dataf_create(N, 1), dataf_create(N, 1), dataf_create(N, 1)};
            DataF an = dataf_create(N, 1), lut = dataf_create(N, 1);
            DataF red = dataf_create(N, 1);
            for (int i = 0; i < N; i++) {
                nav.sza.data_in[i] = ang[s];
                nav.vza.data_in[i] = ang[v];
                nav.raa.data_in[i] = 15.0f * i;
                red.data_in[i] = rojo[r];
                an.data_in[i] = lut.data_in[i] = 2.0f;
            }
            analytic_rayleigh_correction(&an, &nav, 0.47f, &red);
            luts_rayleigh_correction(&lut, &nav, 1, &red);
            double peor = 0;
            for (int i = 0; i < N; i++) {
                double a = 2.0 - an.data_in[i], l = 2.0 - lut.data_in[i];
                if (fabs(a / l - 1.0) > peor) peor = fabs(a / l - 1.0);
            }
            int ok = peor < 0.25;
            fallas += !ok;
            printf("%s: rojo %.2f SZA %.0f VZA %.0f: diferencia máxima con las tablas %.0f%%\n",
                   ok ? "OK" : "FAIL", rojo[r], ang[s], ang[v], 100 * peor);
            rayleigh_free_navigation(&nav);
            dataf_destroy(&an);
            dataf_destroy(&lut);
            dataf_destroy(&red);
        }
    }
    return fallas != 0;
}
