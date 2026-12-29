/* Single-channel grayscale and pseudocolor image generation.
 * Copyright (c) 2025-2026 Alejandro Aguilar Sierra (asierra@unam.mx)
 * Laboratorio Nacional de Observación de la Tierra, UNAM
 *
 * This file is part of HPSATVIEWS.
 * Licensed under the GNU General Public License v3.0 (see LICENSE file).
 */
#include "datanc.h"
#include "image.h"
#include "logger.h"
#include "timing.h"
#include "reader_cpt.h"
#include <omp.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>


ImageData create_single_gray(DataF c01, bool invert_value, bool use_alpha,
                             float min_val, float max_val, const CPTData* cpt) {
  unsigned int bpp = use_alpha ? 2 : 1;

  ImageData imout = image_create(c01.width, c01.height, bpp);
  if (imout.data == NULL) {
    LOG_ERROR("Failed to allocate memory for gray image.");
    return imout;
  }

  double start = omp_get_wtime();
  LOG_INFO("Starting gray loop with range [%.2f, %.2f], iw %lu ih %lu",
           min_val, max_val, imout.width, imout.height);

  uint8_t last_color = (cpt && cpt->has_nan_color) ? cpt->num_colors - 1 : 255;
  float range = max_val - min_val;
  if (range == 0.0f) range = 1.0f;

  #pragma omp parallel for
  for (unsigned int y = 0; y < imout.height; y++) {
    for (unsigned int x = 0; x < imout.width; x++) {
      size_t i = (size_t)y * imout.width + x;
      size_t po = i * imout.bpp;
      uint8_t r = 0, a = 0;

      if (!IS_NONDATA(c01.data_in[i])) {
        float val = c01.data_in[i];
        if (val < min_val) val = min_val;
        if (val > max_val) val = max_val;

        float normalized_val;
        if (invert_value)
          normalized_val = (max_val - val) / range;
        else
          normalized_val = (val - min_val) / range;

        r = (unsigned char)(last_color * normalized_val);
        // last_color es el índice de NoData: un dato saturado no puede caer ahí.
        if (cpt && cpt->has_nan_color && r == last_color && r > 0) r--;
        a = 255;
      } else {
        if (use_alpha) {
          r = 0;
          a = 0;
        } else if (cpt && cpt->has_nan_color) {
          r = last_color;
          a = 255;
        } else {
          r = 0;
          a = 0;
        }
      }

      imout.data[po] = r;
      if (imout.bpp == 2) {
        imout.data[po + 1] = a;
      }
    }
  }

  double end = omp_get_wtime();
  LOG_TIMING_STAGE(TM_COMPOSE, end - start, "Single Gray");
  return imout;
}

ImageData create_single_grayb(DataB c01, bool invert_value, bool use_alpha, const CPTData* cpt) {
  unsigned int bpp = use_alpha ? 2 : 1;

  ImageData imout = image_create(c01.width, c01.height, bpp);
  if (imout.data == NULL) {
    LOG_ERROR("Failed to allocate memory for grayb image.");
    return imout;
  }

  double start = omp_get_wtime();
  LOG_INFO("Starting grayb loop, iw %lu ih %lu min %d max %d", imout.width, imout.height, c01.min, c01.max);

  uint8_t last_color = (cpt && cpt->has_nan_color) ? cpt->num_colors-1: 0;
  #pragma omp parallel for
  for (unsigned int y = 0; y < imout.height; y++) {
    for (unsigned int x = 0; x < imout.width; x++) {
      size_t i = (size_t)y * imout.width + x;
      size_t po = i * imout.bpp;
      uint8_t r = 0, a = 0;

      // Para DataB, el valor NonData es -128
      if (c01.data_in[i] != -128) {
        uint8_t val = (uint8_t)c01.data_in[i];
        if (invert_value) {
            r = 255 - val; // Asumiendo que el rango de valores es 0-255
        } else {
            r = val;
        }
        a = 255;
      } else {
        // NonData pixel
        if (use_alpha) {
          // Con -a, NonData es transparente
          r = 0;
          a = 0;
        } else if (cpt && cpt->has_nan_color) {
          // Sin -a pero con nan_color, mostrar color NaN
          r = last_color;
          a = 255;
        } else {
          // Sin -a y sin nan_color
          r = 0;
          a = 0;
        }
      }

      imout.data[po] = r;
      if (imout.bpp == 2) {
        imout.data[po + 1] = a;
      }
    }
  }
  double end = omp_get_wtime();
  LOG_TIMING_STAGE(TM_COMPOSE, end - start, "Single Gray (byte)");
  return imout;
}
