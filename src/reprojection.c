/* Fixed-grid to geographic (lat/lon) reprojection for GOES-R ABI imagery.
 * Copyright (c) 2025-2026 Alejandro Aguilar Sierra (asierra@unam.mx)
 * Laboratorio Nacional de Observación de la Tierra, UNAM
 *
 * This file is part of HPSATVIEWS.
 * Licensed under the GNU General Public License v3.0 (see LICENSE file).
 */

#include "reprojection.h"
#include "datanc.h"
#include "reader_nc.h"
#include "logger.h"
#include "timing.h"
#ifdef HPSV_CUDA
#include "cuda_reproject.h"
#endif
#include <float.h>
#include <limits.h>
#include <stdint.h>
#include <stddef.h>
#include <omp.h>
#include <math.h>
#include <string.h>
#include <stdlib.h>

/* Nearest pixel to a coordinate, by distance in degrees. The grid is split in
 * tiles that keep the range of their coordinates, so a search only visits the
 * tiles that could hold something closer than what it already has. The result is
 * that of scanning the whole grid; on a tie, the first pixel in reading order. */
#define TILE 64

typedef struct { float la0, la1, lo0, lo1; } TileRange; // la0 > la1: no valid pixel

typedef struct {
    const DataF *la, *lo;
    size_t nx, ny;
    TileRange *tiles;
} NavIndex;

static bool nav_index_build(NavIndex *idx, const DataF *navla, const DataF *navlo) {
    idx->la = navla;
    idx->lo = navlo;
    idx->nx = (navla->width + TILE - 1) / TILE;
    idx->ny = (navla->height + TILE - 1) / TILE;
    idx->tiles = malloc(idx->nx * idx->ny * sizeof(TileRange));
    if (!idx->tiles) return false;
    const size_t w = navla->width, h = navla->height;

    #pragma omp parallel for
    for (size_t t = 0; t < idx->nx * idx->ny; t++) {
        TileRange r = {FLT_MAX, -FLT_MAX, FLT_MAX, -FLT_MAX};
        const size_t j0 = t / idx->nx * TILE, i0 = t % idx->nx * TILE;
        for (size_t j = j0; j < j0 + TILE && j < h; j++) {
            for (size_t i = i0; i < i0 + TILE && i < w; i++) {
                float la = navla->data_in[j * w + i], lo = navlo->data_in[j * w + i];
                if (IS_NONDATA(la) || IS_NONDATA(lo)) continue;
                if (la < r.la0) r.la0 = la;
                if (la > r.la1) r.la1 = la;
                if (lo < r.lo0) r.lo0 = lo;
                if (lo > r.lo1) r.lo1 = lo;
            }
        }
        idx->tiles[t] = r;
    }
    return true;
}

static float wrap_lon_diff(float d) {
    if (d > 180.0f) return d - 360.0f;
    if (d < -180.0f) return d + 360.0f;
    return d;
}

/// No pixel of the tile is closer than this (squared degrees).
static float tile_bound(const TileRange *r, float lat, float lon) {
    if (r->la0 > r->la1) return INFINITY;
    float dla = 0.0f, dlo = 0.0f;
    if (r->la0 > lat) dla = r->la0 - lat;
    else if (r->la1 < lat) dla = r->la1 - lat;

    const float a = r->lo0 - lon, b = r->lo1 - lon;
    // A tile split by the +-180 wrap of the difference gets no bound in longitude.
    if ((a > 180.0f) == (b > 180.0f) && (a < -180.0f) == (b < -180.0f)) {
        const float wa = wrap_lon_diff(a), wb = wrap_lon_diff(b);
        if (wa > 0.0f) dlo = wa;
        else if (wb < 0.0f) dlo = wb;
    }
    return dla * dla + dlo * dlo;
}

typedef struct { float dist; size_t pos; } Nearest;

static void search_tile(const NavIndex *idx, size_t t, float lat, float lon, Nearest *best) {
    const size_t w = idx->la->width, h = idx->la->height;
    const size_t j0 = t / idx->nx * TILE, i0 = t % idx->nx * TILE;
    for (size_t j = j0; j < j0 + TILE && j < h; j++) {
        for (size_t i = i0; i < i0 + TILE && i < w; i++) {
            const size_t k = j * w + i;
            float la = idx->la->data_in[k], lo = idx->lo->data_in[k];
            if (IS_NONDATA(la) || IS_NONDATA(lo)) continue;
            float dla = la - lat, dlo = wrap_lon_diff(lo - lon);
            float d = dla * dla + dlo * dlo;
            if (d < best->dist || (d == best->dist && k < best->pos)) {
                best->dist = d;
                best->pos = k;
            }
        }
    }
}

/// Returns false if the grid has no valid pixel.
static bool find_pixel(const NavIndex *idx, float lat, float lon, int *ix, int *iy) {
    const size_t n = idx->nx * idx->ny;
    size_t first = 0;
    float low = INFINITY;
    for (size_t t = 0; t < n; t++) {
        float b = tile_bound(&idx->tiles[t], lat, lon);
        if (b < low) { low = b; first = t; }
    }
    if (low == INFINITY) return false;

    // The most promising tile first: it leaves few others to visit.
    Nearest best = {INFINITY, SIZE_MAX};
    search_tile(idx, first, lat, lon, &best);
    for (size_t t = 0; t < n; t++)
        if (t != first && tile_bound(&idx->tiles[t], lat, lon) <= best.dist)
            search_tile(idx, t, lat, lon, &best);

    *ix = (int)(best.pos % idx->la->width);
    *iy = (int)(best.pos / idx->la->width);
    return true;
}

/// Size of the lat/lon grid at the given resolution. Above HPSV_GEO_MAX_PIXELS
/// both axes shrink by the same factor, so the pixels stay square in degrees,
/// unless full_res asks for the whole of it.
static void geo_grid_size(float lon_range, float lat_range, float lat_center, float res_km,
                          bool full_res, size_t *width, size_t *height) {
    const float km_per_deg = 111.132954f - 0.559822f * cosf(2.0f * lat_center * (float)(M_PI / 180.0));
    if (!(res_km > 0.0f)) res_km = 1.0f;
    const float res_deg = res_km / km_per_deg;
    size_t w = (size_t)(lon_range / res_deg + 0.5f);
    size_t h = (size_t)(lat_range / res_deg + 0.5f);

    const double pixels = (double)w * (double)h;
    if (!full_res && pixels > HPSV_GEO_MAX_PIXELS) {
        const double q = sqrt(HPSV_GEO_MAX_PIXELS / pixels);
        LOG_WARN("Reprojection at %.2f km needs %zux%zu pixels; reduced to %.2f km "
                 "(-f keeps them all).",
                 res_km, w, h, res_km / q);
        w = (size_t)(w * q);
        h = (size_t)(h * q);
    }
    *width = w < 10 ? 10 : w;
    *height = h < 10 ? 10 : h;
}

ReprojPlan reproject_build_plan(const ImageData* src_image, const DataNC* data_nc,
                                float lat_min, float lat_max, float lon_min, float lon_max,
                                float native_resolution_km, const float* clip_coords,
                                bool nearest, bool full_res) {
    ReprojPlan plan = {0};
    if (!src_image || !src_image->data || !data_nc || !data_nc->proj_info.valid) {
        LOG_ERROR("Invalid parameters for reprojection plan.");
        return plan;
    }

    double a   = data_nc->proj_info.semi_major;
    double b   = data_nc->proj_info.semi_minor;
    double H   = a + data_nc->proj_info.sat_height;
    double e2  = (a * a - b * b) / (a * a);
    double a2  = a * a;
    double b2  = b * b;
    double lambda0 = data_nc->proj_info.lon_origin * (M_PI / 180.0);

    const double *gt = data_nc->geotransform;
    unsigned int src_w = data_nc->fdata.width > 0 ? data_nc->fdata.width :
                         (data_nc->bdata.width > 0 ? data_nc->bdata.width : src_image->width);
    unsigned int src_h = data_nc->fdata.height > 0 ? data_nc->fdata.height :
                         (data_nc->bdata.height > 0 ? data_nc->bdata.height : src_image->height);

    float target_lon_min, target_lon_max, target_lat_min, target_lat_max;
    if (clip_coords) {
        // El recorte completo aunque rebase la escena: con esas coordenadas
        // etiquetan la salida processing.c y rgb.c. Lo no cubierto queda NoData.
        target_lon_min = clip_coords[0];
        target_lon_max = clip_coords[2];
        target_lat_min = clip_coords[3];
        target_lat_max = clip_coords[1];
    } else {
        target_lon_min = lon_min;
        target_lon_max = lon_max;
        target_lat_min = lat_min;
        target_lat_max = lat_max;
    }

    float lon_range = target_lon_max - target_lon_min;
    float lat_range = target_lat_max - target_lat_min;
    size_t width, height;
    geo_grid_size(lon_range, lat_range, (target_lat_min + target_lat_max) / 2.0f,
                  native_resolution_km, full_res, &width, &height);

    double safe_gt[6];
    for (int i = 0; i < 6; i++) safe_gt[i] = gt[i];
    if (safe_gt[1] == 0.0 || safe_gt[5] == 0.0 || fabs(safe_gt[1]) > 1.0) {
        LOG_WARN("Invalid geotransform. Generating analytic fallback for Full Disk.");
        double fov = 0.303744; // FOV Radianes estandar de GOES-R FD
        safe_gt[0] = -fov / 2.0;
        safe_gt[1] = fov / (double)src_w;
        safe_gt[2] = 0.0;
        safe_gt[3] = fov / 2.0;
        safe_gt[4] = 0.0;
        safe_gt[5] = -fov / (double)src_h;
    }

    LOG_DEBUG("Reprojection params: a=%.1f, b=%.1f, H=%.1f", a, b, H);
    LOG_DEBUG("Original reprojection GT: [%.6f, %.6f, %.6f, %.6f]", gt[0], gt[1], gt[3], gt[5]);

    plan.width  = (unsigned int)width;
    plan.height = (unsigned int)height;
    plan.bpp    = src_image->bpp;
    plan.nearest = nearest || src_image->bpp == 1;
    plan.src_w  = src_w;
    plan.src_h  = src_h;
    plan.target_lon_min = target_lon_min;
    plan.target_lat_max = target_lat_max;
    plan.deg_per_px_lon = (double)lon_range / (double)width;
    plan.deg_per_px_lat = (double)lat_range / (double)height;
    plan.b2_over_a2 = b2 / a2;
    plan.e2 = e2;
    plan.b = b;
    plan.H = H;
    plan.a2_over_b2 = a2 / b2;
    plan.lambda0 = lambda0;
    memcpy(plan.safe_gt, safe_gt, sizeof(safe_gt));
    return plan;
}

ImageData reproject_image_analytical(const ImageData* src_image, const DataNC* data_nc,
                                     float lat_min, float lat_max,
                                     float lon_min, float lon_max,
                                     float native_resolution_km,
                                     const float* clip_coords,
                                     const unsigned char* nodata_pixel,
                                     bool nearest, bool full_res) {
    if (!src_image || !src_image->data || !data_nc || !data_nc->proj_info.valid) {
        LOG_ERROR("Invalid parameters for reproject_image_analytical.");
        return image_create(0, 0, 0);
    }

    // Projection parameters.
    double a   = data_nc->proj_info.semi_major;
    double b   = data_nc->proj_info.semi_minor;
    double H   = a + data_nc->proj_info.sat_height;
    double e2  = (a * a - b * b) / (a * a);
    double a2  = a * a;
    double b2  = b * b;
    double a2_over_b2 = a2 / b2;
    double lambda0 = data_nc->proj_info.lon_origin * (M_PI / 180.0);

    const double *gt = data_nc->geotransform;
    unsigned int src_w = data_nc->fdata.width > 0 ? data_nc->fdata.width :
                         (data_nc->bdata.width > 0 ? data_nc->bdata.width : src_image->width);
    unsigned int src_h = data_nc->fdata.height > 0 ? data_nc->fdata.height :
                         (data_nc->bdata.height > 0 ? data_nc->bdata.height : src_image->height);

    // Target geographic extent.
    float target_lon_min, target_lon_max, target_lat_min, target_lat_max;
    if (clip_coords) {
        // El recorte completo aunque rebase la escena: con esas coordenadas
        // etiquetan la salida processing.c y rgb.c. Lo no cubierto queda NoData.
        target_lon_min = clip_coords[0];
        target_lon_max = clip_coords[2];
        target_lat_min = clip_coords[3];
        target_lat_max = clip_coords[1];
    } else {
        target_lon_min = lon_min;
        target_lon_max = lon_max;
        target_lat_min = lat_min;
        target_lat_max = lat_max;
    }

    float lon_range = target_lon_max - target_lon_min;
    float lat_range = target_lat_max - target_lat_min;
    size_t width, height;
    geo_grid_size(lon_range, lat_range, (target_lat_min + target_lat_max) / 2.0f,
                  native_resolution_km, full_res, &width, &height);

    LOG_INFO("Analytic reprojection: %ux%u (bpp:%u) -> %zux%zu",
             src_image->width, src_image->height, src_image->bpp, width, height);

    ImageData geo_image = image_create(width, height, src_image->bpp);
    if (!geo_image.data) {
        LOG_FATAL("Memory allocation failed for destination geographic image.");
        return geo_image;
    }
    memset(geo_image.data, 0, width * height * src_image->bpp);

	double t_start = omp_get_wtime();
    unsigned int bpp = src_image->bpp;

    // Output pixel resolution (degrees per pixel).
    double deg_per_px_lon = (double)lon_range / (double)width;
    double deg_per_px_lat = (double)lat_range / (double)height;

    // 1. Diagnóstico Seguro: Imprimir variables espaciales fuera del ciclo
    LOG_DEBUG("Reprojection params: a=%.1f, b=%.1f, H=%.1f", a, b, H);
    LOG_DEBUG("Original reprojection GT: [%.6f, %.6f, %.6f, %.6f]", gt[0], gt[1], gt[3], gt[5]);

    // 2. Fallback Analítico para variables físicas (LST) si el Geotransform L2 viene nulo
    double safe_gt[6];
    for (int i=0; i<6; i++) safe_gt[i] = gt[i];
    
    if (safe_gt[1] == 0.0 || safe_gt[5] == 0.0 || fabs(safe_gt[1]) > 1.0) {
        LOG_WARN("Invalid geotransform. Generating analytic fallback for Full Disk.");
        double fov = 0.303744; // FOV Radianes estándar de GOES-R FD
        safe_gt[0] = -fov / 2.0;
        safe_gt[1] = fov / (double)src_w;
        safe_gt[2] = 0.0;
        safe_gt[3] = fov / 2.0;
        safe_gt[4] = 0.0;
        safe_gt[5] = -fov / (double)src_h;
    }

    // 3. Contadores thread-safe para diagnosticar el rechazo
    long err_horizon = 0;
    long err_bounds = 0;
    long valid_pixels = 0;

    #pragma omp parallel for collapse(2) reduction(+:err_horizon, err_bounds, valid_pixels)
    for (size_t oy = 0; oy < height; oy++) {
        for (size_t ox = 0; ox < width; ox++) {
            size_t dst_idx = (oy * width + ox) * bpp;
            double lon_deg = (double)target_lon_min + ((double)ox + 0.5) * deg_per_px_lon;
            double lat_deg = (double)target_lat_max - ((double)oy + 0.5) * deg_per_px_lat;
            double phi    = lat_deg * (M_PI / 180.0);
            double lambda = lon_deg * (M_PI / 180.0);

            double phi_c = atan((b2 / a2) * tan(phi));
            double cos_phi_c = cos(phi_c);
            double sin_phi_c = sin(phi_c);

            double r_c = b / sqrt(1.0 - e2 * cos_phi_c * cos_phi_c);

            double d_lambda = lambda - lambda0;
            double cos_dl   = cos(d_lambda);
            double sin_dl   = sin(d_lambda);

            double s_x = H - r_c * cos_phi_c * cos_dl;
            double s_y = -r_c * cos_phi_c * sin_dl;
            double s_z = r_c * sin_phi_c;

            // Visibility check
            if (H * (H - s_x) < s_y * s_y + a2_over_b2 * s_z * s_z) {
                err_horizon++;
                if (nodata_pixel) memcpy(geo_image.data + dst_idx, nodata_pixel, bpp);
                continue;
            }

            double s_n = sqrt(s_x * s_x + s_y * s_y + s_z * s_z);
            double x_rad = asin(-s_y / s_n);
            double y_rad = atan2(s_z, s_x);

            // Convert scan angles to source pixel coordinates usando el GT protegido.
            // El GT es de esquina y el muestreo pone el centro del píxel k en k,
            // de ahí el medio píxel.
            double col = (x_rad - safe_gt[0]) / safe_gt[1] - 0.5;
            double row = (y_rad - safe_gt[3]) / safe_gt[5] - 0.5;

            // Boundary check
            if (col < 0.0 || col >= (double)(src_w - 1) ||
                row < 0.0 || row >= (double)(src_h - 1)) {
                err_bounds++;
                if (nodata_pixel) memcpy(geo_image.data + dst_idx, nodata_pixel, bpp);
                continue;
            }

            valid_pixels++;

            if (bpp == 1 || nearest) {
                // Vecino más cercano: siempre con bpp 1; con --nearest también
                // en gray+alpha, RGB y RGBA, sin inventar valores entre píxeles.
                int c_nn = (int)(col + 0.5);
                int r_nn = (int)(row + 0.5);
                size_t src_idx = ((size_t)r_nn * src_w + (size_t)c_nn) * bpp;
                for (unsigned int ch = 0; ch < bpp; ch++)
                    geo_image.data[dst_idx + ch] = src_image->data[src_idx + ch];
            } else {
                // Bilineal
                int c0 = (int)col;
                int r0 = (int)row;
                double dc = col - c0;
                double dr = row - r0;
                int c1 = c0 + 1;
                int r1 = r0 + 1;

                double w00 = (1.0 - dc) * (1.0 - dr);
                double w10 = dc * (1.0 - dr);
                double w01 = (1.0 - dc) * dr;
                double w11 = dc * dr;

                size_t i00 = ((size_t)r0 * src_w + (size_t)c0) * bpp;
                size_t i10 = ((size_t)r0 * src_w + (size_t)c1) * bpp;
                size_t i01 = ((size_t)r1 * src_w + (size_t)c0) * bpp;
                size_t i11 = ((size_t)r1 * src_w + (size_t)c1) * bpp;

                for (unsigned int ch = 0; ch < bpp; ch++) {
                    double val = w00 * src_image->data[i00 + ch]
                               + w10 * src_image->data[i10 + ch]
                               + w01 * src_image->data[i01 + ch]
                               + w11 * src_image->data[i11 + ch];
                    int ival = (int)(val + 0.5);
                    geo_image.data[dst_idx + ch] = (uint8_t)(ival < 0 ? 0 : (ival > 255 ? 255 : ival));
                }
            }
        }
    }

    // Reporte final seguro (fuera del hilo de OpenMP)
    LOG_INFO("Reprojection results: %ld valid, %ld horizon discards, %ld bounds discards", 
             valid_pixels, err_horizon, err_bounds);

    double elapsed = omp_get_wtime() - t_start;
    LOG_TIMING_STAGE(TM_REPROJECT, elapsed, "Analytic reprojection finished");

    return geo_image;
}


ImageData reproject_image(const ImageData* src_image, const DataNC* data_nc,
                          float lat_min, float lat_max, float lon_min, float lon_max,
                          const float* clip_coords, const unsigned char* nodata_pixel,
                          bool nearest, bool full_res, bool use_cuda, const unsigned char* d_src,
                          bool* ran_on_gpu) {
    ImageData out = {0};
    *ran_on_gpu = false;
#ifdef HPSV_CUDA
    if (use_cuda) {
        out = reproject_image_analytical_cuda(src_image, data_nc, lat_min, lat_max, lon_min, lon_max,
                                              data_nc->native_resolution_km, clip_coords,
                                              nodata_pixel, d_src, nearest, full_res);
        if (out.data) *ran_on_gpu = true;
        else LOG_WARN("--cuda: the reprojection failed on the GPU; redoing it on the CPU.");
    }
#else
    (void)use_cuda; (void)d_src;
#endif
    if (!out.data)
        out = reproject_image_analytical(src_image, data_nc, lat_min, lat_max, lon_min, lon_max,
                                         data_nc->native_resolution_km, clip_coords,
                                         nodata_pixel, nearest, full_res);
    return out;
}

bool clip_touches_scene(const float* clip, float lat_min, float lat_max,
                        float lon_min, float lon_max) {
    if (clip[0] < lon_max && clip[2] > lon_min && clip[3] < lat_max && clip[1] > lat_min)
        return true;
    LOG_ERROR("The clip lon[%.3f, %.3f] lat[%.3f, %.3f] does not touch the scene, "
              "lon[%.3f, %.3f] lat[%.3f, %.3f].", clip[0], clip[2], clip[3], clip[1],
              lon_min, lon_max, lat_min, lat_max);
    return false;
}

int reprojection_find_bounding_box(const DataF* navla, const DataF* navlo,
                                   float clip_lon_min, float clip_lat_max,
                                   float clip_lon_max, float clip_lat_min,
                                   int* out_x_start, int* out_y_start,
                                   int* out_width, int* out_height) {
    const int SAMPLES_PER_EDGE = 20;
    int min_ix = INT_MAX, max_ix = INT_MIN;
    int min_iy = INT_MAX, max_iy = INT_MIN;
    int valid_samples = 0;
    NavIndex idx = {0};
    const bool ok = navla && navla->data_in && navlo && navlo->data_in &&
                    nav_index_build(&idx, navla, navlo);
    if (!ok) LOG_ERROR("Could not search the navigation grid for the clip.");

    // Sample all four edges of the geographic domain.
    #pragma omp parallel for if(ok) reduction(min : min_ix, min_iy) \
        reduction(max : max_ix, max_iy) reduction(+ : valid_samples)
    for (int k = 0; k < 4 * (SAMPLES_PER_EDGE + 1); k++) {
        if (!ok) continue;
        const float t = (float)(k / 4) / (float)SAMPLES_PER_EDGE;
        const float lon = clip_lon_min + t * (clip_lon_max - clip_lon_min);
        const float lat = clip_lat_min + t * (clip_lat_max - clip_lat_min);
        const float edge[4][2] = {{clip_lat_max, lon}, {clip_lat_min, lon},
                                  {lat, clip_lon_min}, {lat, clip_lon_max}};
        int ix, iy;
        if (!find_pixel(&idx, edge[k % 4][0], edge[k % 4][1], &ix, &iy)) continue;
        if (ix < min_ix) min_ix = ix;
        if (ix > max_ix) max_ix = ix;
        if (iy < min_iy) min_iy = iy;
        if (iy > max_iy) max_iy = iy;
        valid_samples++;
    }
    free(idx.tiles);

    if (valid_samples >= 4 && min_ix < INT_MAX && min_iy < INT_MAX) {
        *out_x_start = min_ix;
        *out_y_start = min_iy;
        *out_width = max_ix - min_ix + 1;
        *out_height = max_iy - min_iy + 1;
    } else {
        *out_x_start = 0;
        *out_y_start = 0;
        *out_width = 0;
        *out_height = 0;
    }
    
    return valid_samples;
}
