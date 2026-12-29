/* Solar zenith-angle mask for day/night blending in composite modes.
 * Copyright (c) 2025-2026 Alejandro Aguilar Sierra (asierra@unam.mx)
 * Laboratorio Nacional de Observación de la Tierra, UNAM
 *
 * This file is part of HPSATVIEWS.
 * Licensed under the GNU General Public License v3.0 (see LICENSE file).
 */
#include "daynight_mask.h"
#include "datanc.h"
#include "image.h"
#include "logger.h"
#include "reader_nc.h"
#include "timing.h"
#include <math.h>
#include <omp.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>


// Per-pixel sin(elevation) using precomputed ephemeris.
// Returns sin(solar_elevation) = cos(SZA), sufficient for threshold comparison
// without computing the full zenith angle (avoids asin, tan, refraction).
static inline double sun_sin_elevation(float la, float lo, const SolarEphemeris *eph) {
    double Longitude = lo * (M_PI / 180.0);
    double Latitude = la * (M_PI / 180.0);

    double HourAngle = eph->ha_base + Longitude;
    HourAngle = fmod(HourAngle + M_PI, 2 * M_PI) - M_PI;
    if (HourAngle < -M_PI)
        HourAngle += 2 * M_PI;

    double sp = sin(Latitude);
    double cp = sqrt(1 - sp * sp);
    double cH = cos(HourAngle);
    return sp * eph->sd + cp * eph->cd * cH;
}

// All data structures must be of the same dimensions, or the result will be wrong.
ImageData create_daynight_mask(DataNC datanc, DataF navla, DataF navlo, float *dnratio,
                               float max_temp) {
    ImageData imout = image_create(navla.width, navla.height, 1);

    // Check if allocation was successful
    if (imout.data == NULL) {
        return imout;
    }

    unsigned long day, nite;
    day = nite = 0;

    double start = omp_get_wtime();
    float *navla_data = navla.data_in;
    float *navlo_data = navlo.data_in;
    float *temp_data = datanc.fdata.data_in;
    unsigned char *imout_data = imout.data;

    float terminador = HPSV_DN_TERMINATOR;
    float penumbra = HPSV_DN_PENUMBRA;

    // Elevation thresholds as sin(elevation) to avoid per-pixel asin/atan:
    // SZA > 85° <=> elev < 5°  => se0 < sin(5°)
    // SZA > 75° <=> elev < 15° => se0 < sin(15°)
    double se_nite = sin((90.0 - terminador) * M_PI / 180.0);         // sin(5°)
    double se_twil = sin((90.0 - terminador + penumbra) * M_PI / 180.0); // sin(15°)
    double inv_se_range = 1.0 / (se_twil - se_nite);  // para interpolar penumbra

    // Precompute time-dependent solar ephemeris ONCE (was repeated per pixel)
    const SolarEphemeris eph = solar_ephemeris(datanc.timestamp);

#pragma omp parallel for shared(navla_data, navlo_data, temp_data, imout_data)                     \
    reduction(+ : day, nite)
    for (unsigned y = 0; y < navla.height; y++) {
        for (unsigned x = 0; x < navla.width; x++) {
            size_t i = (size_t)y * navla.width + x;
            size_t po = i * imout.bpp;

            float la = navla_data[i];
            float lo = navlo_data[i];
            float temp = temp_data[i];

            // High cold clouds classified as nighttime (skip solar geometry).
            if (temp < max_temp) {
                imout_data[po] = 255;
                nite++;
                continue;
            }

            double se0 = sun_sin_elevation(la, lo, &eph);
            float w;
            if (se0 < se_nite) {       // Noche (sza > 85°)
                w = 1;
                nite++;
            } else if (se0 < se_twil) { // Penumbra (75° < sza < 85°)
                w = (float)(1.0 - (se0 - se_nite) * inv_se_range);
                if (w >= 0.5f)
                    nite++;
                else
                    day++;
            } else {                    // Daytime pixel (SZA < 75°).
                w = 0;
                day++;
            }
            imout_data[po] = (unsigned char)(255 * w);
        }
    }
    *dnratio = (nite == 0) ? 100 : 100.0 * day / navla.size;
    double end = omp_get_wtime();
    LOG_TIMING_STAGE(TM_COMPOSE, end - start, "Day/night mask");

    return imout;
}
