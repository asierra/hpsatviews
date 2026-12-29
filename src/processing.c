/* Single-channel processing pipeline (grayscale and pseudocolor).
 * Copyright (c) 2025-2026 Alejandro Aguilar Sierra (asierra@unam.mx)
 * Laboratorio Nacional de Observación de la Tierra, UNAM
 *
 * This file is part of HPSATVIEWS.
 * Licensed under the GNU General Public License v3.0 (see LICENSE file).
 */
#include "processing.h"
#include "timing.h"
#include "args.h"
#include "config.h"
#include "logger.h"
#include "metadata.h"
#include "footprint.h"
#include "projection.h"
#include "reader_nc.h"
#include "reader_cpt.h"
#include "writer_png.h"
#include "writer_geotiff.h"
#include "reprojection.h"
#include "image.h"
#include "datanc.h"
#include "clip_loader.h"
#include "gray.h"
#ifdef HPSV_CUDA
#include "cuda_kernels.h"
#endif
#include "parse_expr.h"
#include "channelset.h"
#include "palette.h"
#include <string.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <limits.h>
#include <ctype.h>
#include <libgen.h>
#include <math.h>


bool strinstr(const char *main_str, const char *sub) {
    return (main_str && sub && strstr(main_str, sub));
}

// ============================================================================
// PIPELINE v2.0: ProcessConfig + MetadataContext
// ============================================================================

int run_processing(const ProcessConfig* cfg, MetadataContext* meta) {
    if (!cfg || !meta) {
        LOG_ERROR("run_processing: NULL parameters");
        return 1;
    }
    
    LOG_INFO("Processing: %s", cfg->input_file);
    
    int status = 1;
    // Set only when the image was actually produced on the GPU; the
    // --timing-csv row reports this, not the --cuda request.
    bool ran_on_gpu = false;
    // The image was made on the CPU (byte data has no GPU kernel) but the
    // reprojection ran on the GPU: recorded as path=mixed.
    bool device_partial = false;
    bool is_pseudocolor = (cfg->command && strcmp(cfg->command, "pseudocolor") == 0);
    CPTData* cptdata = NULL;
    ColorArray *color_array = NULL;
    DataNC c01 = {0}, channels[17] = {0};
    DataF result_data = {0}, navla_full = {0}, navlo_full = {0};
    ImageData final_image = {0}, temp_image = {0};
    char *palette_name = NULL;
    char *generated_filename = NULL;
    bool nav_loaded = false;
    bool expr_mode = cfg->is_custom_mode;
    int num_required_channels = 0;
    char* required_channels[17] = {NULL};
    LinearCombo combo = {0};
    float minmax[2] = {0.0f, 255.0f};
    bool minmax_provided = false;
    
    // Register basic parameters in metadata.
    metadata_set_command(meta, cfg->command);
    if (cfg->custom_minmax) metadata_add(meta, "minmax", cfg->custom_minmax);
    if (fabsf(cfg->gamma[0] - 1.0f) > 1e-6f) metadata_add(meta, "gamma", cfg->gamma[0]);
    if (cfg->apply_clahe) metadata_add_bool(meta, "clahe", true);
    if (cfg->apply_histogram) metadata_add_bool(meta, "histogram", true);
    if (cfg->invert_values) metadata_add_bool(meta, "invert", true);
    if (cfg->do_reprojection && !cfg->save_both) metadata_add_bool(meta, "geographics", true);
    if (cfg->do_reprojection && cfg->reproject_nearest) metadata_add_bool(meta, "nearest", true);
    if (cfg->scale != 1) metadata_add(meta, "scale", cfg->scale);
    
    // --- Pseudocolor mode: load palette ---
    ColormapMeta colormap_meta = {0};

    if (is_pseudocolor) {
        if (cfg->palette_file) {
            metadata_add(meta, "palette", cfg->palette_file);
            cptdata = read_cpt_file(cfg->palette_file);
            if (cptdata) {
                color_array = cpt_to_color_array(cptdata);
                colormap_meta.val_min    = cptdata->entries[0].value;
                colormap_meta.val_max    = cptdata->entries[cptdata->entry_count - 1].value;
                colormap_meta.num_colors = cptdata->is_discrete ? (int)cptdata->entry_count : 256;
                colormap_meta.units      = cptdata->units[0] ? cptdata->units : NULL;
                if (cptdata->has_nan_color) {
                    // Same reserved index that create_single_gray() uses for NonData.
                    colormap_meta.has_nodata   = true;
                    colormap_meta.nodata_index = (int)cptdata->num_colors - 1;
                }
                char *cpt_dup = strdup(cfg->palette_file);
                if (cpt_dup) {
                    char *base = basename(cpt_dup);
                    char *ext = strrchr(base, '.');
                    if (ext) *ext = '\0';
                    palette_name = strdup(base);
                    free(cpt_dup);
                }
            } else {
                LOG_ERROR("Could not load palette file: %s", cfg->palette_file);
                goto cleanup;
            }
        } else {
            // No -p flag: default internal palette (rainbow).
            metadata_add(meta, "palette", "rainbow");
            color_array = create_rainbow_color_array(256);
            if (!color_array) {
                LOG_ERROR("Could not create default internal palette.");
                goto cleanup;
            }
            colormap_meta.num_colors = 256;
            palette_name = strdup("rainbow");
        }
    }
    
    // --- Parse --minmax if provided (applies to all modes) ---
    if (cfg->custom_minmax) {
        if (sscanf(cfg->custom_minmax, "%f,%f", &minmax[0], &minmax[1]) == 2) {
            minmax_provided = true;
            LOG_INFO("Output range specified: [%.2f, %.2f]", minmax[0], minmax[1]);
        }
    }

    // --- Band algebra (expr) mode ---
    if (expr_mode) {
        LOG_INFO("Band algebra mode: %s", cfg->custom_expr);
        metadata_add(meta, "expression", cfg->custom_expr);
        
        if (parse_expr_string(cfg->custom_expr, &combo) != 0) {
            LOG_ERROR("Failed to parse expression: %s", cfg->custom_expr);
            goto cleanup;
        }
        
        num_required_channels = extract_required_channels(&combo, required_channels);
        if (num_required_channels == 0) {
            LOG_ERROR("No valid bands found in expression.");
            goto cleanup;
        }
        
        // Load multiple channels.
        ChannelSet* cset = channelset_create((const char**)required_channels, num_required_channels);
        if (!cset) {
            LOG_ERROR("Could not create ChannelSet.");
            goto cleanup;
        }
        
        char id_signature[256];
        char* input_dup = strdup(cfg->input_file);
        if (!input_dup) {
            LOG_ERROR("Memory error.");
            channelset_destroy(cset); goto cleanup;
        }
        const char* basename_input = basename(input_dup);
        
        if (find_id_from_name(basename_input, id_signature, sizeof(id_signature)) != 0) {
            LOG_ERROR("Could not extract identification signature: %s", basename_input);
            free(input_dup); channelset_destroy(cset); goto cleanup;
        }
        channelset_set_anchor(cset, basename_input);
        free(input_dup);
        
        // Locate channel files.
        char* dir_dup = strdup(cfg->input_file);
        const char* dirnm = dirname(dir_dup);
        bool is_l2_product = strinstr(cfg->input_file, "CMIP");
        
        if (find_channel_filenames(dirnm, cset, is_l2_product) != 0) {
            LOG_ERROR("Could not find files in %s", dirnm);
            free(dir_dup); channelset_destroy(cset); goto cleanup;
        }
        free(dir_dup);
        
        // Read every header first and pick the reference channel from them, so
        // each grid can be read already reduced to it (see load_nc_read()).
        NcChannel* open_ch[17] = {0};
        bool load_ok = true;
        for (int i = 0; i < cset->count && load_ok; i++) {
            int band_id = atoi(cset->channels[i].name + 1);
            if (band_id < 1 || band_id > 16) continue;

            LOG_INFO("Loading channel %s", cset->channels[i].name);
            open_ch[band_id] = load_nc_open(cset->channels[i].filename, &channels[band_id]);
            if (!open_ch[band_id]) {
                LOG_ERROR("Failed to load channel %s", cset->channels[i].name);
                load_ok = false;
            }
        }

        // Identify the reference channel (target resolution).
        int ref_channel_idx = 0;
        for (int i = 0; i < cset->count && load_ok; i++) {
            int cn = atoi(cset->channels[i].name + 1);
            if (cfg->use_full_res) {
                if (ref_channel_idx == 0 || channels[cn].native_resolution_km < channels[ref_channel_idx].native_resolution_km) {
                    ref_channel_idx = cn;
                }
            } else {
                if (ref_channel_idx == 0 || channels[cn].native_resolution_km > channels[ref_channel_idx].native_resolution_km) {
                    ref_channel_idx = cn;
                }
            }
        }

        for (int cn = 1; cn <= 16; cn++) {
            if (!open_ch[cn]) continue;
            NcChannel* ch = open_ch[cn];
            open_ch[cn] = NULL;
            if (!load_ok) { load_nc_close(ch); continue; }
            int factor = load_nc_reduction_factor(&channels[cn], &channels[ref_channel_idx]);
            if (load_nc_read(ch, &channels[cn], factor) != 0) {
                LOG_ERROR("Failed to load channel C%02d", cn);
                load_ok = false;
            } else if (factor > 1) {
                LOG_INFO("Read C%02d reduced %dx on load", cn, factor);
            }
        }
        if (!load_ok) { channelset_destroy(cset); goto cleanup; }

        LOG_INFO("Reference channel: C%02d", ref_channel_idx);
        
        // Resample channels to match the reference resolution.
        float ref_res = channels[ref_channel_idx].native_resolution_km;
        for (int i = 0; i < cset->count; i++) {
            int cn = atoi(cset->channels[i].name + 1);
            if (cn == ref_channel_idx) continue;
            if (channels[cn].fdata.width == channels[ref_channel_idx].fdata.width &&
                channels[cn].fdata.height == channels[ref_channel_idx].fdata.height)
                continue; // already reduced by load_nc_read()
            
            float res = channels[cn].native_resolution_km;
            float factor_f = res / ref_res;
            
            if (fabs(factor_f - 1.0f) > 0.01f) {
                DataF resampled = {0};
                if (factor_f < 1.0f) {
                    int factor = (int)((1.0f / factor_f) + 0.5f);
                    resampled = downsample_boxfilter(channels[cn].fdata, factor);
                } else {
                    int factor = (int)(factor_f + 0.5f);
                    resampled = upsample_bilinear(channels[cn].fdata, factor);
                }
                if (resampled.data_in) {
                    dataf_destroy(&channels[cn].fdata);
                    channels[cn].fdata = resampled;
                }
            }
        }
        
        // Evaluate the band algebra expression.
        result_data = evaluate_linear_combo(&combo, channels);
        if (!result_data.data_in) {
            LOG_ERROR("Failed to evaluate expression.");
            channelset_destroy(cset); goto cleanup;
        }
        
        if (!minmax_provided) {
            minmax[0] = result_data.fmin;
            minmax[1] = result_data.fmax;
        }
        
        c01 = channels[ref_channel_idx];
        c01.fdata = result_data;
        c01.is_float = true;
        result_data.data_in = NULL;
        channels[ref_channel_idx].fdata.data_in = NULL;
        
        channelset_destroy(cset);
        
    } else {
        // Normal mode: single channel.
        if (load_nc_sf(cfg->input_file, &c01) != 0) {
            LOG_ERROR("Could not load: %s", cfg->input_file);
            goto cleanup;
        }
        if (!minmax_provided) {
            minmax[0] = c01.fdata.data_in ? c01.fdata.fmin : 0.0f;
            minmax[1] = c01.fdata.data_in ? c01.fdata.fmax : 255.0f;
        }
    }
    
    metadata_from_nc(meta, &c01);
    if (c01.product_name) metadata_set_product(meta, c01.product_name);
    if (cfg->has_clip)
        metadata_set_clip(meta, true);
    
    // Generate output filename if not specified.
    const char* outfn = cfg->output_path_override;
    
    if (!outfn) {
        const char* ext = (cfg->force_geotiff) ? ".tif" : ".png";
        generated_filename = metadata_build_filename(meta, ext);
        outfn = generated_filename;
        if (!outfn) {
            LOG_ERROR("Could not generate output filename.");
            goto cleanup;
        }
    }
    
    LOG_INFO("Output file: %s", outfn);
    
    // Load navigation if needed for clip, GeoTIFF, or reprojection.
    bool is_geotiff = cfg->force_geotiff || (outfn && (strstr(outfn, ".tif") || strstr(outfn, ".tiff")));
    
    if (cfg->has_clip || is_geotiff || cfg->do_reprojection) {
        if (compute_navigation_nc(cfg->input_file, &navla_full, &navlo_full) == 0) {
            nav_loaded = true;
        } else {
            LOG_WARN("Could not load navigation.");
            if (is_geotiff) {
                LOG_ERROR("Navigation required for GeoTIFF.");
                goto cleanup;
            }
            if (cfg->has_clip) {
                LOG_ERROR("Navigation required for --clip.");
                goto cleanup;
            }
        }
        if (cfg->has_clip &&
            !clip_touches_scene(cfg->clip_coords, navla_full.fmin, navla_full.fmax,
                                navlo_full.fmin, navlo_full.fmax))
            goto cleanup;
    }
    
    // Apply gamma.
    if (fabsf(cfg->gamma[1] - cfg->gamma[0]) > 1e-6f || fabsf(cfg->gamma[2] - cfg->gamma[0]) > 1e-6f) {
        LOG_WARN("Single-channel mode: only gamma[0]=%.2f will be used (ignoring gamma[1]=%.2f, gamma[2]=%.2f)",
                 cfg->gamma[0], cfg->gamma[1], cfg->gamma[2]);
    }
    // Gamma is part of the float chain. With --cuda it runs device-resident in
    // the gray block below (kept off the CPU so the upload is paid once);
    // otherwise it runs here on the CPU. Either way the post-gamma range is
    // [0,1], so the minmax fed to gray and the colormap metadata match.
    bool do_gamma = fabsf(cfg->gamma[0] - 1.0f) > 1e-6f && c01.is_float && c01.fdata.data_in;
    float gmin = 0.0f, gmax = 0.0f;
    if (do_gamma) {
        gmin = minmax_provided ? minmax[0] : c01.fdata.fmin;
        gmax = minmax_provided ? minmax[1] : c01.fdata.fmax;
        // Mirror dataf_apply_gamma()'s degenerate-range short-circuit so the
        // CPU and device paths agree on whether gamma actually ran.
        if (gmax - gmin > 0.0f && !IS_NONDATA(gmin)) {
            // Logged for both paths; the CUDA one defers the work to the
            // device-resident block below but still applies the same gamma.
            LOG_INFO("Applying gamma %.2f", cfg->gamma[0]);
            if (!cfg->use_cuda) {
                dataf_apply_gamma(&c01.fdata, cfg->gamma[0], gmin, gmax);
            }
            // After gamma, data range is [0, 1] (both paths).
            minmax[0] = 0.0f;
            minmax[1] = 1.0f;
        } else {
            do_gamma = false;
        }
    }

    if (is_pseudocolor && !cptdata) {
        // Internal palette: displayed range is the data's auto-scaled range, not a calibrated one.
        colormap_meta.val_min = minmax[0];
        colormap_meta.val_max = minmax[1];
    }
    if (c01.is_float) {
#ifdef HPSV_CUDA
        if (cfg->use_cuda) {
            // Device-resident chain: upload the float grid once, run gamma (if
            // any) and gray on the GPU, then download only the uint8 image.
            LOG_INFO("Generating %s view (CUDA, device-resident)...",
                     is_pseudocolor ? "pseudocolor" : "grayscale");
            DataFDev dev = dataf_dev_upload(&c01.fdata);
            if (dev.d_data) {
                if (do_gamma) dataf_dev_apply_gamma(&dev, cfg->gamma[0], gmin, gmax);
                final_image = create_single_gray_from_dev(&dev, cfg->invert_values, cfg->use_alpha,
                                                          minmax[0], minmax[1], is_pseudocolor ? cptdata : NULL);
                ran_on_gpu = (final_image.data != NULL);
                dataf_dev_destroy(&dev);
            } else {
                // Attribute the failure to the GPU here; the NULL check below
                // only reports the generic "Failed to create image."
                LOG_ERROR("--cuda: uploading the %ux%u grid to the GPU failed; "
                          "retry without --cuda to use the CPU path.",
                          c01.fdata.width, c01.fdata.height);
            }
        } else
#endif
        final_image = create_single_gray(c01.fdata, cfg->invert_values, cfg->use_alpha, minmax[0], minmax[1], is_pseudocolor ? cptdata : NULL);
    } else {
        if (cfg->use_cuda)
            LOG_WARN("--cuda: not implemented for byte (int8) data; using CPU path.");
        final_image = create_single_grayb(c01.bdata, cfg->invert_values, cfg->use_alpha, is_pseudocolor ? cptdata : NULL);
    }
    
    if (!final_image.data) {
        LOG_ERROR("Failed to create image.");
        goto cleanup;
    }

    // Apply radiometric enhancements (grayscale only; pseudocolor must not be altered).
    if (!is_pseudocolor) {
        if (cfg->apply_histogram) image_apply_histogram(final_image);
        if (cfg->apply_clahe)
            image_apply_clahe(final_image, cfg->clahe_tiles_x, cfg->clahe_tiles_y, cfg->clahe_clip_limit);
    }

    int final_w = final_image.width;
    int final_h = final_image.height;

    // ========================================================================
    // 1. FIXED-GRID FLOW (runs if -B was requested, or if there is NO reprojection)
    // ========================================================================
    if (cfg->save_both || !cfg->do_reprojection) {
        ImageData fg_base = final_image;
        bool fg_base_allocated = false;
        unsigned crop_x = 0, crop_y = 0;

        // Local crop for the fixed-grid output.
        if (cfg->has_clip && nav_loaded) {
            int ix, iy, iw, ih;
            reprojection_find_bounding_box(&navla_full, &navlo_full, 
                cfg->clip_coords[0], cfg->clip_coords[1], 
                cfg->clip_coords[2], cfg->clip_coords[3], 
                &ix, &iy, &iw, &ih);
            
            fg_base = image_crop(&final_image, ix, iy, iw, ih);
            fg_base_allocated = true;
            crop_x = (unsigned)ix;
            crop_y = (unsigned)iy;
        }

        // Local resampling (scale option).
        ImageData fg_final = fg_base;
        bool fg_final_allocated = false;
        if (cfg->scale != 1) {
            if (cfg->scale < 0) fg_final = image_downsample_boxfilter(&fg_base, -cfg->scale);
            else fg_final = image_upsample_bilinear(&fg_base, cfg->scale);
            fg_final_allocated = true;
        }
        if (!fg_final.data) {
            LOG_ERROR("Failed to crop or scale the fixed-grid image.");
            if (fg_base_allocated) image_destroy(&fg_base);
            goto cleanup;
        }

        LOG_INFO("Saving fixed-grid: %s", outfn);
        int write_rc;
        if (is_geotiff) {
            DataNC meta_fg = c01;
            projection_output_geotransform(c01.geotransform, crop_x, crop_y,
                                           cfg->scale, meta_fg.geotransform);

            if (is_pseudocolor && color_array) {
                if (cfg->use_alpha) {
                    temp_image = image_expand_palette(&fg_final, color_array);
                    write_rc = write_geotiff_rgb(outfn, &temp_image, &meta_fg, 0, 0, meta_fg.product_name, cfg->build_cog);
                    image_destroy(&temp_image);
                } else {
                    write_rc = write_geotiff_indexed(outfn, &fg_final, color_array, &meta_fg, 0, 0, &colormap_meta, meta_fg.product_name, cfg->build_cog);
                }
            } else {
                write_rc = write_geotiff_gray(outfn, &fg_final, &meta_fg, 0, 0, meta_fg.product_name, cfg->build_cog);
            }
        } else {
            if (is_pseudocolor && color_array) write_rc = writer_save_png_palette(outfn, &fg_final, color_array);
            else write_rc = writer_save_png(outfn, &fg_final);
        }
        if (write_rc != 0) {
            LOG_ERROR("Failed to save image: %s", outfn);
            if (fg_final_allocated) image_destroy(&fg_final);
            if (fg_base_allocated) image_destroy(&fg_base);
            goto cleanup;
        }
        {
            double asset_gt[6];
            projection_stac_transform(&c01, crop_x, crop_y, cfg->scale, asset_gt);
            // El WKT2 sólo se arma si se va a escribir: cuesta ~6 ms la primera
            // vez que el proceso toca GDAL.
            char *asset_wkt = cfg->save_json ? projection_wkt2_from_nc(&c01) : NULL;
            metadata_add_asset(meta, "image", outfn,
                               metadata_media_type(is_geotiff, cfg->build_cog),
                               (int)fg_final.width, (int)fg_final.height,
                               c01.proj_info.valid ? asset_gt : NULL, 0, asset_wkt);
            projection_free_wkt(asset_wkt);
        }

        // Fixed-grid extent in metres. gt[1] is the UNSCALED pixel size, so it
        // has to be paired with the pre-resampling size: multiplied by
        // fg_final's width a -s -4 run reported a quarter of the real extent,
        // contradicting the geotransform of the GeoTIFF written beside it.
        double *gt = c01.geotransform;
        double h = (c01.proj_info.valid) ? c01.proj_info.sat_height : 35786023.0;
        double x_min = (gt[0] + crop_x * gt[1]) * h;
        double y_top = (gt[3] + crop_y * gt[5]) * h;
        double x_max = x_min + (fg_base.width * gt[1] * h);
        double y_bot = y_top + (fg_base.height * gt[5] * h);

        double y_min = (y_bot < y_top) ? y_bot : y_top;
        double y_max_val = (y_bot > y_top) ? y_bot : y_top;

        // The geographic footprint does not depend on `crs`, on the navigation
        // grid, or on having reprojected: ~128 coordinate transforms against
        // the ~2 s compute_navigation_nc() costs on a full disk. So a plain PNG,
        // which carries no geometry at all today, gets one too.
        if (!cfg->do_reprojection && cfg->save_json) {
            Footprint fp;
            if (footprint_from_geos_box(&c01, x_min, y_min, x_max, y_max_val, &fp) == 0)
                metadata_set_footprint(meta, &fp);

            // The output grid, for STAC's proj: extension. Gated with the rest
            // because the WKT2 export builds a PROJ pipeline, ~17 ms in a
            // process that has not touched GDAL yet — a tenth of a small run,
            // and pure waste when no sidecar was asked for.
            double stac_gt[6];
            projection_stac_transform(&c01, crop_x, crop_y, cfg->scale, stac_gt);
            char *wkt2 = projection_wkt2_from_nc(&c01);
            metadata_set_grid(meta, stac_gt, (int)fg_final.width, (int)fg_final.height, wkt2, 0);
            projection_free_wkt(wkt2);
        }

        // Record fixed-grid geometry in metadata (only if this is the final step).
        if (nav_loaded && !cfg->do_reprojection) {
            metadata_set_geometry(meta, x_min, y_min, x_max, y_max_val);
            const char* sat_crs = "geostationary";
            if (c01.sat_id == SAT_GOES16) sat_crs = "goes16";
            else if (c01.sat_id == SAT_GOES17) sat_crs = "goes17";
            else if (c01.sat_id == SAT_GOES18) sat_crs = "goes18";
            else if (c01.sat_id == SAT_GOES19) sat_crs = "goes19";
            metadata_set_projection(meta, sat_crs);
        }

        final_w = fg_final.width;
        final_h = fg_final.height;

        if (fg_final_allocated) image_destroy(&fg_final);
        if (fg_base_allocated) image_destroy(&fg_base);
    }

    // ========================================================================
    // 2. GEOGRAPHIC / REPROJECTION FLOW (runs if -G or -B was requested)
    // ========================================================================
    if (cfg->do_reprojection) {
        if (!nav_loaded) {
            LOG_ERROR("Navigation required for reprojection.");
            goto cleanup;
        }

        // Pattern written to areas of the geographic grid that fall outside the visible disk/source
        // bounds (rectangular grid vs. round disk): must read as NonData, not real data.
        unsigned char nodata_pattern[4] = {0};
        const unsigned char *nodata_pixel = NULL;
        if (cfg->use_alpha) {
            nodata_pixel = nodata_pattern; // value=0, alpha=0 (already the NonData convention).
        } else if (colormap_meta.has_nodata) {
            nodata_pattern[0] = (unsigned char)colormap_meta.nodata_index;
            nodata_pixel = nodata_pattern;
        } else if (is_pseudocolor) {
            LOG_WARN("Pseudocolor reprojection without --alpha and without an N color in the .cpt: "
                     "areas outside the disk will be indistinguishable from real data.");
        }

        // Reproject using the original, unaltered image.
#ifdef HPSV_CUDA
        ImageData geo_base = cfg->use_cuda
            ? reproject_image_analytical_cuda(
                  &final_image, &c01,
                  navla_full.fmin, navla_full.fmax,
                  navlo_full.fmin, navlo_full.fmax,
                  c01.native_resolution_km,
                  cfg->has_clip ? cfg->clip_coords : NULL,
                  // gray/pseudocolor no dejan la imagen residente en device.
                  nodata_pixel, NULL, cfg->reproject_nearest)
            : reproject_image_analytical(
                  &final_image, &c01,
                  navla_full.fmin, navla_full.fmax,
                  navlo_full.fmin, navlo_full.fmax,
                  c01.native_resolution_km,
                  cfg->has_clip ? cfg->clip_coords : NULL,
                  nodata_pixel, cfg->reproject_nearest);
        if (cfg->use_cuda && geo_base.data && !ran_on_gpu) device_partial = true;
#else
        ImageData geo_base = reproject_image_analytical(
            &final_image, &c01,
            navla_full.fmin, navla_full.fmax,
            navlo_full.fmin, navlo_full.fmax,
            c01.native_resolution_km,
            cfg->has_clip ? cfg->clip_coords : NULL,
            nodata_pixel, cfg->reproject_nearest
        );
#endif

        float final_lon_min, final_lon_max, final_lat_min, final_lat_max;
        if (cfg->has_clip) {
            final_lon_min = cfg->clip_coords[0]; final_lat_max = cfg->clip_coords[1];
            final_lon_max = cfg->clip_coords[2]; final_lat_min = cfg->clip_coords[3];
        } else {
            final_lon_min = navlo_full.fmin; final_lon_max = navlo_full.fmax;
            final_lat_min = navla_full.fmin; final_lat_max = navla_full.fmax;
        }

        // Local resampling (scale option).
        ImageData geo_final = geo_base;
        bool geo_final_allocated = false;
        if (cfg->scale != 1) {
            if (cfg->scale < 0) geo_final = image_downsample_boxfilter(&geo_base, -cfg->scale);
            else geo_final = image_upsample_bilinear(&geo_base, cfg->scale);
            geo_final_allocated = true;
        }
        if (!geo_final.data) {
            LOG_ERROR("Failure during reprojection or its scaling.");
            image_destroy(&geo_base);
            goto cleanup;
        }

        // If running both flows (-B), append a _geo suffix to the filename.
        char *final_outfn = (char*)outfn;
        if (cfg->save_both) {
            final_outfn = insert_geo_suffix(outfn);
            if (generated_filename) free(generated_filename);
            generated_filename = final_outfn;
            outfn = generated_filename;
        }

        LOG_INFO("Saving reprojected: %s", outfn);
        int write_rc;
        if (is_geotiff) {
            DataNC meta_out = c01;
            meta_out.proj_code = PROJ_LATLON;
            meta_out.proj_info.valid = false;
            meta_out.geotransform[0] = final_lon_min;
            meta_out.geotransform[1] = (final_lon_max - final_lon_min) / (double)geo_final.width;
            meta_out.geotransform[2] = 0.0;
            meta_out.geotransform[3] = final_lat_max;
            meta_out.geotransform[4] = 0.0;
            meta_out.geotransform[5] = (final_lat_min - final_lat_max) / (double)geo_final.height;

            if (is_pseudocolor && color_array) {
                if (cfg->use_alpha) {
                    temp_image = image_expand_palette(&geo_final, color_array);
                    write_rc = write_geotiff_rgb(outfn, &temp_image, &meta_out, 0, 0, meta_out.product_name, cfg->build_cog);
                    image_destroy(&temp_image);
                } else {
                    write_rc = write_geotiff_indexed(outfn, &geo_final, color_array, &meta_out, 0, 0, &colormap_meta, meta_out.product_name, cfg->build_cog);
                }
            } else {
                write_rc = write_geotiff_gray(outfn, &geo_final, &meta_out, 0, 0, meta_out.product_name, cfg->build_cog);
            }
        } else {
            if (is_pseudocolor && color_array) write_rc = writer_save_png_palette(outfn, &geo_final, color_array);
            else write_rc = writer_save_png(outfn, &geo_final);
        }
        if (write_rc != 0) {
            LOG_ERROR("Failed to save image: %s", outfn);
            if (geo_final_allocated) image_destroy(&geo_final);
            image_destroy(&geo_base);
            goto cleanup;
        }
        {
            const double asset_gt[6] = {
                (final_lon_max - final_lon_min) / (double)geo_final.width, 0.0, final_lon_min,
                0.0, (final_lat_min - final_lat_max) / (double)geo_final.height, final_lat_max
            };
            DataNC latlon_asset = c01;
            latlon_asset.proj_code = PROJ_LATLON;
            char *asset_wkt = cfg->save_json ? projection_wkt2_from_nc(&latlon_asset) : NULL;
            metadata_add_asset(meta, "image_geographic", outfn,
                               metadata_media_type(is_geotiff, cfg->build_cog),
                               (int)geo_final.width, (int)geo_final.height,
                               asset_gt, 4326, asset_wkt);
            projection_free_wkt(asset_wkt);
        }

        metadata_set_geometry(meta, final_lon_min, final_lat_min, final_lon_max, final_lat_max);
        metadata_set_projection(meta, "EPSG:4326");
        if (cfg->save_json) {
            // The output raster is a lat/lon rectangle, but the DATA inside it
            // is not: reprojecting a full disk leaves the corners as nodata, so
            // a rectangular footprint would claim coverage where there is none
            // and a catalogue search would match a point in the ocean corner.
            // With an explicit clip the box IS the footprint, because the clip
            // is itself a lat/lon box; without one, the limb-following ring of
            // the source grid is the honest answer.
            Footprint fp;
            int fp_rc;
            if (cfg->has_clip) {
                fp_rc = footprint_from_latlon_box(final_lon_min, final_lat_min,
                                                  final_lon_max, final_lat_max, &fp);
            } else {
                double *sgt = c01.geotransform;
                double sh = (c01.proj_info.valid) ? c01.proj_info.sat_height : 35786023.0;
                double sx0 = sgt[0] * sh, sy0 = sgt[3] * sh;
                const unsigned sw = c01.is_float ? c01.fdata.width : c01.bdata.width;
                const unsigned sh_px = c01.is_float ? c01.fdata.height : c01.bdata.height;
                double sx1 = sx0 + (double)sw * sgt[1] * sh;
                double sy1 = sy0 + (double)sh_px * sgt[5] * sh;
                fp_rc = footprint_from_geos_box(&c01, fmin(sx0, sx1), fmin(sy0, sy1),
                                                fmax(sx0, sx1), fmax(sy0, sy1), &fp);
                if (fp_rc != 0)
                    fp_rc = footprint_from_latlon_box(final_lon_min, final_lat_min,
                                                      final_lon_max, final_lat_max, &fp);
            }
            if (fp_rc == 0) metadata_set_footprint(meta, &fp);

            const double stac_gt[6] = {
                (final_lon_max - final_lon_min) / (double)geo_final.width, 0.0, final_lon_min,
                0.0, (final_lat_min - final_lat_max) / (double)geo_final.height, final_lat_max
            };
            DataNC latlon = c01;
            latlon.proj_code = PROJ_LATLON;
            char *wkt2 = projection_wkt2_from_nc(&latlon);
            metadata_set_grid(meta, stac_gt, (int)geo_final.width, (int)geo_final.height, wkt2, 4326);
            projection_free_wkt(wkt2);
        }

        final_w = geo_final.width;
        final_h = geo_final.height;

        if (geo_final_allocated) image_destroy(&geo_final);
        image_destroy(&geo_base);
    }

    metadata_add(meta, "output_file", outfn);
    metadata_add(meta, "output_width", final_w);
    metadata_add(meta, "output_height", final_h);
    
    status = 0;

cleanup:

    if (timing_enabled()) {
        TimingRow trow = {0};
        timing_row_from_nc(&trow, &c01, cfg);
        trow.nx = (int)final_image.width;
        trow.ny = (int)final_image.height;
        trow.n_channels = expr_mode ? num_required_channels : 1;
        trow.used_cuda = ran_on_gpu;
        trow.device_partial = device_partial;
        trow.exit_code = status;
        timing_emit(&trow);
    }

    if (nav_loaded) {
        dataf_destroy(&navla_full);
        dataf_destroy(&navlo_full);
    }
    free_cpt_data(cptdata);
    
    if (expr_mode) {
        for (int i = 1; i <= 16; i++) {
            if (channels[i].fdata.data_in || channels[i].bdata.data_in) {
                datanc_destroy(&channels[i]);
            }
        }
        for (int i = 0; i < num_required_channels; i++) {
            if (required_channels[i]) free(required_channels[i]);
        }
    }
    
    datanc_destroy(&c01);
    dataf_destroy(&result_data);
    image_destroy(&final_image);
    color_array_destroy(color_array);
    if (generated_filename) free(generated_filename);
    if (palette_name) free(palette_name);
    
    return status;
}
