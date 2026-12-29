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
#include <stddef.h>
#include <omp.h>
#include <math.h>
#include <string.h>
#include <stdlib.h>

void reprojection_find_pixel_for_coord(const DataF* navla, const DataF* navlo,
                                       float target_lat, float target_lon,
                                       int* out_ix, int* out_iy) {
    if (!navla || !navla->data_in || !navlo || !navlo->data_in || !out_ix || !out_iy) {
        if (out_ix) *out_ix = -1;
        if (out_iy) *out_iy = -1;
        LOG_WARN("reprojection_find_pixel_for_coord: invalid parameters");
        return;
    }

    size_t width = navla->width;
    size_t height = navla->height;

    float min_dist_sq = FLT_MAX;
    int best_ix = -1;
    int best_iy = -1;
    int candidates_checked = 0;
    int valid_pixels_found = 0;

    #pragma omp parallel
    {
        float local_min_dist_sq = FLT_MAX;
        int local_best_ix = -1;
        int local_best_iy = -1;
        int local_checked = 0;
        int local_valid = 0;

        #pragma omp for nowait
        for (size_t j = 0; j < height; ++j) {
            for (size_t i = 0; i < width; ++i) {
                size_t index = j * width + i;
                float current_lat = navla->data_in[index];
                float current_lon = navlo->data_in[index];

                local_checked++;
                
                // Skip invalid pixels in the navigation grid.
                if (IS_NONDATA(current_lat) || IS_NONDATA(current_lon)) {
                    continue;
                }
                
                local_valid++;
                float lat_diff = current_lat - target_lat;
                float lon_diff = current_lon - target_lon;
                if (lon_diff > 180.0f) lon_diff -= 360.0f;
                else if (lon_diff < -180.0f) lon_diff += 360.0f;
                float dist_sq = lat_diff * lat_diff + lon_diff * lon_diff;

                if (dist_sq < local_min_dist_sq) {
                    local_min_dist_sq = dist_sq;
                    local_best_ix = (int)i;
                    local_best_iy = (int)j;
                }
            }
        }

        #pragma omp critical
        {
            candidates_checked += local_checked;
            valid_pixels_found += local_valid;
            
            if (local_min_dist_sq < min_dist_sq) {
                min_dist_sq = local_min_dist_sq;
                best_ix = local_best_ix;
                best_iy = local_best_iy;
            }
        }
    }

    if (valid_pixels_found == 0) {
        LOG_WARN("reprojection_find_pixel_for_coord: no valid pixels found (checked=%d, target=[%.3f, %.3f])", 
                 candidates_checked, target_lat, target_lon);
    } else if (best_ix == -1 || best_iy == -1) {
        LOG_WARN("reprojection_find_pixel_for_coord: search failed (valid=%d/%d, target=[%.3f, %.3f])", 
                 valid_pixels_found, candidates_checked, target_lat, target_lon);
    } else {
        LOG_DEBUG("reprojection_find_pixel_for_coord: found pixel [%d, %d] for coord [%.3f, %.3f] (dist=%.6f, valid=%d/%d)",
                  best_ix, best_iy, target_lat, target_lon, sqrtf(min_dist_sq), valid_pixels_found, candidates_checked);
    }

    *out_ix = best_ix;
    *out_iy = best_iy;
}

ReprojPlan reproject_build_plan(const ImageData* src_image, const DataNC* data_nc,
                                float lat_min, float lat_max, float lon_min, float lon_max,
                                float native_resolution_km, const float* clip_coords,
                                bool nearest) {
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
    float lat_center = (target_lat_min + target_lat_max) / 2.0f;
    float lat_rad_c = lat_center * (float)(M_PI / 180.0);
    float km_per_deg_lat = 111.132954f - 0.559822f * cosf(2.0f * lat_rad_c);
    float target_res_km = (native_resolution_km > 0.0f) ? native_resolution_km : 1.0f;
    float target_res_deg = target_res_km / km_per_deg_lat;

    size_t width  = (size_t)(lon_range / target_res_deg + 0.5f);
    size_t height = (size_t)(lat_range / target_res_deg + 0.5f);
    if (width  < 10) width  = 10;
    if (height < 10) height = 10;
    const size_t MAX_DIM = 10000;
    if (width  > MAX_DIM) width  = MAX_DIM;
    if (height > MAX_DIM) height = MAX_DIM;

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
                                     bool nearest) {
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
    float lat_center = (target_lat_min + target_lat_max) / 2.0f;
    float lat_rad_c = lat_center * (float)(M_PI / 180.0);
    float km_per_deg_lat = 111.132954f - 0.559822f * cosf(2.0f * lat_rad_c);
    float target_res_km = (native_resolution_km > 0.0f) ? native_resolution_km : 1.0f;
    float target_res_deg = target_res_km / km_per_deg_lat;

    size_t width  = (size_t)(lon_range / target_res_deg + 0.5f);
    size_t height = (size_t)(lat_range / target_res_deg + 0.5f);

    if (width  < 10) width  = 10;
    if (height < 10) height = 10;

    const size_t MAX_DIM = 10000;
    if (width  > MAX_DIM) width  = MAX_DIM;
    if (height > MAX_DIM) height = MAX_DIM;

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
                          bool nearest, bool use_cuda, const unsigned char* d_src,
                          bool* ran_on_gpu) {
    ImageData out = {0};
    *ran_on_gpu = false;
#ifdef HPSV_CUDA
    if (use_cuda) {
        out = reproject_image_analytical_cuda(src_image, data_nc, lat_min, lat_max, lon_min, lon_max,
                                              data_nc->native_resolution_km, clip_coords,
                                              nodata_pixel, d_src, nearest);
        if (out.data) *ran_on_gpu = true;
        else LOG_WARN("--cuda: the reprojection failed on the GPU; redoing it on the CPU.");
    }
#else
    (void)use_cuda; (void)d_src;
#endif
    if (!out.data)
        out = reproject_image_analytical(src_image, data_nc, lat_min, lat_max, lon_min, lon_max,
                                         data_nc->native_resolution_km, clip_coords,
                                         nodata_pixel, nearest);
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
    
    // Sample all four edges of the geographic domain.
    for (int s = 0; s <= SAMPLES_PER_EDGE; s++) {
        float t = (float)s / (float)SAMPLES_PER_EDGE;
        int ix, iy;
        
        // TOP edge (lat_max, lon varies).
        float lon = clip_lon_min + t * (clip_lon_max - clip_lon_min);
        reprojection_find_pixel_for_coord(navla, navlo, clip_lat_max, lon, &ix, &iy);
        if (ix >= 0 && iy >= 0) {
            if (ix < min_ix) min_ix = ix;
            if (ix > max_ix) max_ix = ix;
            if (iy < min_iy) min_iy = iy;
            if (iy > max_iy) max_iy = iy;
            valid_samples++;
        }
        
        // BOTTOM edge (lat_min, lon varies).
        reprojection_find_pixel_for_coord(navla, navlo, clip_lat_min, lon, &ix, &iy);
        if (ix >= 0 && iy >= 0) {
            if (ix < min_ix) min_ix = ix;
            if (ix > max_ix) max_ix = ix;
            if (iy < min_iy) min_iy = iy;
            if (iy > max_iy) max_iy = iy;
            valid_samples++;
        }
        
        // LEFT edge (lon_min, lat varies).
        float lat = clip_lat_min + t * (clip_lat_max - clip_lat_min);
        reprojection_find_pixel_for_coord(navla, navlo, lat, clip_lon_min, &ix, &iy);
        if (ix >= 0 && iy >= 0) {
            if (ix < min_ix) min_ix = ix;
            if (ix > max_ix) max_ix = ix;
            if (iy < min_iy) min_iy = iy;
            if (iy > max_iy) max_iy = iy;
            valid_samples++;
        }
        
        // RIGHT edge (lon_max, lat varies).
        reprojection_find_pixel_for_coord(navla, navlo, lat, clip_lon_max, &ix, &iy);
        if (ix >= 0 && iy >= 0) {
            if (ix < min_ix) min_ix = ix;
            if (ix > max_ix) max_ix = ix;
            if (iy < min_iy) min_iy = iy;
            if (iy > max_iy) max_iy = iy;
            valid_samples++;
        }
    }
    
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
