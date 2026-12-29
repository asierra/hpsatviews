/* GOES-R ABI NetCDF reader: L1b radiance and L2 derived products.
 * Copyright (c) 2025-2026 Alejandro Aguilar Sierra (asierra@unam.mx)
 * Laboratorio Nacional de Observación de la Tierra, UNAM
 *
 * This file is part of HPSATVIEWS.
 * Licensed under the GNU General Public License v3.0 (see LICENSE file).
 */
#include "datanc.h"
#include "reader_nc.h"
#include "nav_plan.h"
#include "reader_nc_chunk.h"
#include "logger.h"
#include "timing.h"
#include <sys/stat.h>
#include <ctype.h>
#include <math.h>
#include <netcdf.h>
#include <omp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define ERRCODE 2
#define ERR(e)                                                                                     \
    {                                                                                              \
        LOG_ERROR("NetCDF error: %s", nc_strerror(e));                                             \
        return (ERRCODE);                                                                          \
    }
#define WRN(e)                                                                                     \
    {                                                                                              \
        LOG_WARN("NetCDF warning: %s", nc_strerror(e));                                            \
    }

const char *path_basename(const char *path) {
    const char *slash = path ? strrchr(path, '/') : NULL;
    return slash ? slash + 1 : path;
}

SatelliteID detect_satellite_from_filename(const char* filename) {
    if (!filename) return SAT_UNKNOWN;
    filename = path_basename(filename);
    
    const char* sat_ptr = strstr(filename, "_G");
    if (sat_ptr) {
        if (strncmp(sat_ptr, "_G16", 4) == 0) return SAT_GOES16;
        if (strncmp(sat_ptr, "_G17", 4) == 0) return SAT_GOES17;
        if (strncmp(sat_ptr, "_G18", 4) == 0) return SAT_GOES18;
        if (strncmp(sat_ptr, "_G19", 4) == 0) return SAT_GOES19;
    }
    if (strstr(filename, "G16") || strstr(filename, "GOES16") || strstr(filename, "GOES-16")) {
        return SAT_GOES16;
    }
    if (strstr(filename, "G18") || strstr(filename, "GOES18") || strstr(filename, "GOES-18")) {
        return SAT_GOES18;
    }
    if (strstr(filename, "G17") || strstr(filename, "GOES17") || strstr(filename, "GOES-17")) {
        return SAT_GOES17;
    }
    if (strstr(filename, "G19") || strstr(filename, "GOES19") || strstr(filename, "GOES-19")) {
        return SAT_GOES19;
    }
    return SAT_UNKNOWN;
}

SectorID detect_sector_from_filename(const char *filename) {
    if (!filename) return SECTOR_UNKNOWN;
    filename = path_basename(filename);
    // The sector closes the product name, right before the scan mode:
    // OR_ABI-L1b-RadM1-M6C01_..., CG_ABI-L2-LSTF-M6_G19_...
    const char *end = strstr(filename, "-L");
    end = end ? strchr(end + 1, '-') : NULL; // level
    end = end ? strchr(end + 1, '-') : NULL; // product
    if (!end || end[1] != 'M' || !isdigit((unsigned char)end[2])) return SECTOR_UNKNOWN;
    if (end[-1] == 'F') return SECTOR_FD;
    if (end[-1] == 'C') return SECTOR_CONUS;
    if (end[-2] == 'M' && end[-1] == '1') return SECTOR_M1;
    if (end[-2] == 'M' && end[-1] == '2') return SECTOR_M2;
    return SECTOR_UNKNOWN;
}

typedef struct {
    float scale_factor;
    float add_offset;
    short fillvalue;
    nc_type var_type;
    /* Constants for L1b calibration */
    float planck_fk1, planck_fk2, planck_bc1, planck_bc2;
    float kappa0;
} NCScaleConfig;

/// Phase 1 - Heuristic engine: guesses the data variable for L2 products with no known mapping.
static const char* detect_generic_l2_variable(int ncid) {
    int y_dimid, x_dimid, nvars;
    if (nc_inq_dimid(ncid, "y", &y_dimid) != NC_NOERR ||
        nc_inq_dimid(ncid, "x", &x_dimid) != NC_NOERR) {
        return NULL;
    }

    nc_inq_nvars(ncid, &nvars);
    static char vname[NC_MAX_NAME + 1];

    for (int i = 0; i < nvars; i++) {
        int ndims, dimids[NC_MAX_VAR_DIMS];
        nc_inq_var(ncid, i, vname, NULL, &ndims, dimids, NULL);

        if (ndims != 2) continue;
        if (dimids[0] != y_dimid || dimids[1] != x_dimid) continue;

        if (strstr(vname, "DQF") || strstr(vname, "_bounds") || 
            strstr(vname, "time") || strcmp(vname, "x") == 0 || 
            strcmp(vname, "y") == 0) {
            continue;
        }
        return vname;
    }
    return NULL;
}

/// Maps a filename substring ("product") to the NetCDF variable holding its data; a time-saving shortcut for detect_generic_l2_variable's heuristic, not strictly required.
typedef struct {
    const char *product;
    const char *variable;
} ProductVariable;

static const ProductVariable PRODUCT_VARIABLES[] = {
    {"L1b",  "Rad"},
    {"CMIP", "CMI"},
    {"ACHA", "HT"},
    {"ACHT", "TEMP"},
    {"ACTP", "Phase"},
    {"CTP",  "PRES"},
    {"LST",  "LST"},
    {"SST",  "SST"},
    {"AOD",  "AOD"},
    {NULL, NULL}
};

static const ProductVariable* detect_product_variable_from_filename(const char *filename) {
    if (!filename) return NULL;
    filename = path_basename(filename);
    for (int i = 0; PRODUCT_VARIABLES[i].variable != NULL; i++) {
        if (strstr(filename, PRODUCT_VARIABLES[i].product)) return &PRODUCT_VARIABLES[i];
    }
    return NULL;
}

/* netCDF writes a whole attribute or variable, however long it is, so nothing
 * from the file goes into a fixed buffer without asking its length first. */

/// Reads a text attribute into buf, truncated to fit and always terminated.
static int get_att_str(int ncid, int varid, const char *name, char *buf, size_t size) {
    size_t len = 0;
    int rc = nc_inq_attlen(ncid, varid, name, &len);
    if (rc != NC_NOERR) return rc;
    char *tmp = malloc(len + 1);
    if (!tmp) return NC_ENOMEM;
    rc = nc_get_att_text(ncid, varid, name, tmp);
    if (rc == NC_NOERR) {
        size_t n = len < size ? len : size - 1;
        memcpy(buf, tmp, n);
        buf[n] = '\0';
    }
    free(tmp);
    return rc;
}

/// Reads a numeric attribute that must hold exactly one value.
static int get_att_num(int ncid, int varid, const char *name, double *val) {
    size_t len = 0;
    int rc = nc_inq_attlen(ncid, varid, name, &len);
    if (rc != NC_NOERR) return rc;
    if (len != 1) {
        LOG_ERROR("Attribute %s has %zu values, expected one.", name, len);
        return NC_EINVAL;
    }
    return nc_get_att_double(ncid, varid, name, val);
}

/// Same, for an attribute that may be missing: false only if it is there and unusable.
static bool get_att_opt(int ncid, int varid, const char *name, float *val) {
    double v;
    int rc = get_att_num(ncid, varid, name, &v);
    if (rc == NC_NOERR) *val = (float)v;
    return rc == NC_NOERR || rc == NC_ENOTATT;
}

/// Same, for an attribute that has to be there.
static bool get_att_req(int ncid, int varid, const char *name, float *val) {
    double v;
    int rc = get_att_num(ncid, varid, name, &v);
    if (rc != NC_NOERR) {
        LOG_ERROR("Could not read attribute %s: %s", name, nc_strerror(rc));
        return false;
    }
    *val = (float)v;
    return true;
}

/// Reads the first value of a variable, whatever its shape.
static int get_var_first(int ncid, int varid, double *val) {
    static const size_t zero[NC_MAX_VAR_DIMS];
    return nc_get_var1_double(ncid, varid, zero, val);
}

/// Reads a scalar variable by name; leaves *val alone if it is not there.
static void get_scalar(int ncid, const char *name, float *val) {
    int varid;
    double v;
    if (nc_inq_varid(ncid, name, &varid) == NC_NOERR &&
        get_var_first(ncid, varid, &v) == NC_NOERR) *val = (float)v;
}

/// True if the variable has exactly these dimensions, in this order.
static bool var_has_dims(int ncid, int varid, int n, const int *want) {
    int ndims = 0, dimids[NC_MAX_VAR_DIMS];
    if (nc_inq_varndims(ncid, varid, &ndims) != NC_NOERR || ndims != n ||
        nc_inq_vardimid(ncid, varid, dimids) != NC_NOERR) return false;
    for (int i = 0; i < n; i++)
        if (dimids[i] != want[i]) return false;
    return true;
}

/// True if a 16-bit signed variable actually holds unsigned counts.
/* netCDF-3 has no unsigned types, so GOES files flag them with _Unsigned="true"
 * on a `short` (NOAA L2 until about 2021, and L1b/CMI still). The flag alone is
 * not enough: CSPP writes it on NDVI, whose counts are signed. valid_range tells
 * them apart, because it only comes out in order under the right reading: NDVI
 * says [-20000, 20000], while an unsigned [0, 65530] reads as [0, -6]. */
static bool short_is_unsigned(int ncid, int varid) {
    nc_type type;
    size_t len = 0;
    char flag[8] = "";
    if (nc_inq_att(ncid, varid, "_Unsigned", &type, &len) != NC_NOERR ||
        type != NC_CHAR || len >= sizeof(flag) ||
        nc_get_att_text(ncid, varid, "_Unsigned", flag) != NC_NOERR ||
        strncmp(flag, "true", 4) != 0)
        return false;

    short range[2];
    if (nc_inq_att(ncid, varid, "valid_range", &type, &len) == NC_NOERR &&
        type == NC_SHORT && len == 2 &&
        nc_get_att_short(ncid, varid, "valid_range", range) == NC_NOERR &&
        range[0] <= range[1] && (unsigned short)range[0] > (unsigned short)range[1]) {
        LOG_DEBUG("_Unsigned ignored: valid_range [%d, %d] is signed.", range[0], range[1]);
        return false;
    }
    return true;
}

/// Phase 2 - Safe identification: resolves satellite, sector, and data variable id from the filename and NetCDF contents.
static int datanc_identify_product(int ncid, const char *filename, DataNC *datanc) {
    const ProductVariable *pv = detect_product_variable_from_filename(filename);
    const char *vname = pv ? pv->variable : NULL;
    int varid;

    datanc->sat_id = detect_satellite_from_filename(filename);
    datanc->sector_id = detect_sector_from_filename(filename);

    if (!vname) vname = detect_generic_l2_variable(ncid);

    if (!vname || nc_inq_varid(ncid, vname, &varid) != NC_NOERR) return -1;

    datanc->varname = strdup(vname);
    datanc->level = (strcmp(vname, "Rad") == 0) ? LEVEL_L1b : LEVEL_L2;
    // L1b ("Rad") has no distinct product identity beyond the channel/band.
    if (datanc->level == LEVEL_L2 && pv) datanc->product_name = pv->product;
    LOG_DEBUG("Detected variable id %d %s", varid, vname);
    return varid;
}

/// Phase 3 - Metadata reading: dimensions, calibration coefficients, and GEOS projection parameters.
static int datanc_read_metadata(int ncid, int varid, DataNC *datanc, NCScaleConfig *cfg) {
    int xid, yid, time_varid, band_varid, proj_varid;
    size_t w, h;

    if (nc_inq_dimid(ncid, "x", &xid) || nc_inq_dimid(ncid, "y", &yid)) return -1;
    nc_inq_dimlen(ncid, xid, &w);
    nc_inq_dimlen(ncid, yid, &h);
    datanc->fdata.width = (unsigned int)w;
    datanc->fdata.height = (unsigned int)h;

    nc_inq_vartype(ncid, varid, &cfg->var_type);
    if (cfg->var_type != NC_SHORT && cfg->var_type != NC_USHORT &&
        cfg->var_type != NC_BYTE && cfg->var_type != NC_UBYTE) {
        LOG_ERROR("Variable %s is not packed in 8 or 16-bit integers.", datanc->varname);
        return -1;
    }
    if (!var_has_dims(ncid, varid, 2, (const int[]){yid, xid})) {
        LOG_ERROR("Variable %s is not a (y, x) grid.", datanc->varname);
        return -1;
    }

    float fill = -1.0f; // exact for any 16-bit value
    cfg->scale_factor = 1.0f;
    cfg->add_offset = 0.0f;
    if (!get_att_opt(ncid, varid, "scale_factor", &cfg->scale_factor) ||
        !get_att_opt(ncid, varid, "add_offset", &cfg->add_offset) ||
        !get_att_opt(ncid, varid, "_FillValue", &fill))
        return -1;
    cfg->fillvalue = (short)(int)fill;
    // Same bytes, different reading: from here on it is a ushort variable.
    if (cfg->var_type == NC_SHORT && short_is_unsigned(ncid, varid)) cfg->var_type = NC_USHORT;

    if (nc_inq_varid(ncid, "t", &time_varid) == NC_NOERR) {
        double tiempo = 0.0;
        if (get_var_first(ncid, time_varid, &tiempo) == NC_NOERR)
            datanc->timestamp = (time_t)(946728000 + (long)tiempo);
    }

    // Only radiances and CMI are a channel. NDVI also carries band_id, with the
    // channels it was derived from, and used to be labelled C03 because of it.
    const bool is_channel = datanc->level == LEVEL_L1b || strcmp(datanc->varname, "CMI") == 0;
    if (!is_channel) {
        if (get_att_str(ncid, varid, "standard_name", datanc->quantity,
                        sizeof(datanc->quantity)) != NC_NOERR)
            datanc->quantity[0] = '\0';
        if (get_att_str(ncid, varid, "units", datanc->units, sizeof(datanc->units)) != NC_NOERR)
            datanc->units[0] = '\0';
    } else if (nc_inq_varid(ncid, "band_id", &band_varid) == NC_NOERR) {
        double bid = 0.0;
        if (get_var_first(ncid, band_varid, &bid) == NC_NOERR)
            datanc->band_id = (uint8_t)bid;
    }

    if (datanc->level == LEVEL_L1b) {
        if (datanc->band_id >= 7) {
            get_scalar(ncid, "planck_fk1", &cfg->planck_fk1);
            get_scalar(ncid, "planck_fk2", &cfg->planck_fk2);
            get_scalar(ncid, "planck_bc1", &cfg->planck_bc1);
            get_scalar(ncid, "planck_bc2", &cfg->planck_bc2);
        } else {
            get_scalar(ncid, "kappa0", &cfg->kappa0);
        }
    }

    if (nc_inq_varid(ncid, "goes_imager_projection", &proj_varid) == NC_NOERR) {
        datanc->proj_code = PROJ_GEOS;
        get_att_num(ncid, proj_varid, "perspective_point_height", &datanc->proj_info.sat_height);
        get_att_num(ncid, proj_varid, "semi_major_axis", &datanc->proj_info.semi_major);
        get_att_num(ncid, proj_varid, "semi_minor_axis", &datanc->proj_info.semi_minor);
        get_att_num(ncid, proj_varid, "longitude_of_projection_origin", &datanc->proj_info.lon_origin);
        get_att_num(ncid, proj_varid, "inverse_flattening", &datanc->proj_info.inv_flat);
        // sweep_angle_axis decides the PROJ +sweep; ABI writes "x". It used to
        // be hardcoded in the GeoTIFF writer instead of read from the file.
        char sweep[8] = "";
        if (get_att_str(ncid, proj_varid, "sweep_angle_axis", sweep, sizeof(sweep)) == NC_NOERR &&
            (sweep[0] == 'x' || sweep[0] == 'y')) {
            datanc->proj_info.sweep[0] = sweep[0];
            datanc->proj_info.sweep[1] = '\0';
        }
        datanc->proj_info.valid = true;
        // x/y are coordinate VARIABLES (not just dimensions): need their own varid lookup.
        int xvar, yvar;
        double x_sf = 1.0, x_ao = 0.0, y_sf = 1.0, y_ao = 0.0;
        short  x0 = 0, y0 = 0;
        size_t iz = 0;
        bool gt_ok =
            nc_inq_varid(ncid, "x", &xvar)                         == NC_NOERR &&
            nc_inq_varid(ncid, "y", &yvar)                         == NC_NOERR &&
            get_att_num(ncid, xvar, "scale_factor", &x_sf)   == NC_NOERR &&
            get_att_num(ncid, xvar, "add_offset",   &x_ao)   == NC_NOERR &&
            get_att_num(ncid, yvar, "scale_factor", &y_sf)   == NC_NOERR &&
            get_att_num(ncid, yvar, "add_offset",   &y_ao)   == NC_NOERR &&
            nc_get_var1_short(ncid, xvar, &iz, &x0)                == NC_NOERR &&
            nc_get_var1_short(ncid, yvar, &iz, &y0)                == NC_NOERR;
        if (gt_ok) {
            datanc->geotransform[0] = ((double)x0 * x_sf + x_ao) - (x_sf / 2.0);
            datanc->geotransform[1] = x_sf;
            datanc->geotransform[2] = 0.0;
            datanc->geotransform[3] = ((double)y0 * y_sf + y_ao) - (y_sf / 2.0);
            datanc->geotransform[4] = 0.0;
            datanc->geotransform[5] = y_sf;
        } else {
            LOG_WARN("Geotransform not readable; marking projection as invalid.");
            datanc->proj_info.valid = false;
        }
    }

    char spatial_res_str[128] = {0};
    datanc->native_resolution_km = 0.0f;
    if (get_att_str(ncid, NC_GLOBAL, "spatial_resolution", spatial_res_str,
                    sizeof(spatial_res_str)) == NC_NOERR) {
        float res_val;
        if (sscanf(spatial_res_str, "%fkm", &res_val) == 1) datanc->native_resolution_km = res_val;
    }
    return 0;
}

/// Phase 4 - Unpacking and parallelization: converts raw packed integers to calibrated floats.
/* Calibrates packed integers straight into a grid `factor` times coarser, which
 * is what downsample_boxfilter() would make of the full-resolution floats: the
 * mean of each factor x factor block, and fill if the block touches fill. Valid
 * only where calibration is linear in the count (everything but the L1b
 * emissive bands, whose Planck inversion is not), because then the mean of the
 * calibrated block is the calibration of the mean count. It exists so a 0.5 km
 * C02 headed for a 2 km grid never becomes 1.9 GB of floats that are read once
 * and thrown away. The macro is instantiated for the two 16-bit packings. */
#define DATANC_REDUCE_LOOP(T)                                                        \
    do {                                                                             \
        const T *src = (const T *)datatmp;                                           \
        const T fillv = (T)cfg->fillvalue;                                           \
        int dn_min = INT32_MAX, dn_max = INT32_MIN;                                  \
        _Pragma("omp parallel for reduction(min:dn_min) reduction(max:dn_max)")      \
        for (unsigned int j = 0; j < oh; j++) {                                      \
            for (unsigned int i = 0; i < ow; i++) {                                  \
                int32_t sum = 0;                                                     \
                int fill = 0;                                                        \
                for (int l = 0; l < factor; l++) {                                   \
                    const T *row = src + ((size_t)j * factor + l) * w + (size_t)i * factor; \
                    for (int k = 0; k < factor; k++) {                               \
                        int v = row[k];                                              \
                        if (row[k] == fillv) { fill = 1; continue; }                 \
                        sum += v;                                                    \
                        if (v < dn_min) dn_min = v;                                  \
                        if (v > dn_max) dn_max = v;                                  \
                    }                                                                \
                }                                                                    \
                float *dst = &datanc->fdata.data_in[(size_t)j * ow + i];             \
                if (fill) { *dst = NonData; continue; }                              \
                double val = (double)sum * inv_n * cfg->scale_factor + cfg->add_offset; \
                *dst = (float)(val * gain);                                          \
            }                                                                        \
        }                                                                            \
        min_dn = dn_min; max_dn = dn_max;                                            \
    } while (0)

static int datanc_unpack_reduced(const void *datatmp, DataNC *datanc, const NCScaleConfig *cfg,
                                 int factor) {
    const unsigned int w = datanc->fdata.width, h = datanc->fdata.height;
    const unsigned int ow = w / factor, oh = h / factor;
    datanc->fdata = dataf_create(ow, oh);
    if (!datanc->fdata.data_in) return -1;

    const bool l1b_reflective = datanc->level == LEVEL_L1b;
    const double gain = l1b_reflective ? cfg->kappa0 : 1.0;
    const double inv_n = 1.0 / ((double)factor * factor);
    int min_dn = INT32_MAX, max_dn = INT32_MIN;
    if (cfg->var_type == NC_USHORT) DATANC_REDUCE_LOOP(unsigned short);
    else                            DATANC_REDUCE_LOOP(short);

    /* fmin/fmax describe the full-resolution values, as downsample_boxfilter()
     * leaves them. The extremes of a linear map sit at the extreme counts, run
     * through the same float expression the full-resolution loop uses. */
    if (min_dn <= max_dn) {
        float a = min_dn * cfg->scale_factor + cfg->add_offset;
        float b = max_dn * cfg->scale_factor + cfg->add_offset;
        if (l1b_reflective) { a *= cfg->kappa0; b *= cfg->kappa0; }
        datanc->fdata.fmin = fminf(a, b);
        datanc->fdata.fmax = fmaxf(a, b);
    } else {
        datanc->fdata.fmin = 1e30f; datanc->fdata.fmax = -1e30f;
    }
    datanc->is_float = true;
    return 0;
}
#undef DATANC_REDUCE_LOOP

static int datanc_unpack_grid(int ncid, int varid, size_t total_size, DataNC *datanc,
                              const NCScaleConfig *cfg, int factor) {
    size_t tsize = (cfg->var_type == NC_BYTE || cfg->var_type == NC_UBYTE) ? 1 : 2;
    void *datatmp = malloc(tsize * total_size);
    if (!datatmp) return -1;

    // Fast path: read the HDF5 chunks and decompress them in parallel with
    // libdeflate (reader_nc_chunk.c), which is far faster than HDF5's serial
    // filter pipeline on large full-disk variables. Falls back to nc_get_var on
    // any unsupported layout, so correctness never depends on it. Only the
    // 2-byte integer case is handled by the fast reader.
    bool fast_loaded = false;
    if (tsize == 2 && datanc->varname) {
        size_t plen = 0;
        if (nc_inq_path(ncid, &plen, NULL) == NC_NOERR && plen > 0) {
            char *path = (char *)malloc(plen + 1);
            if (path && nc_inq_path(ncid, &plen, path) == NC_NOERR) {
                int rc = read_var_chunked_deflate(path, datanc->varname, datatmp,
                                                  datanc->fdata.width,
                                                  datanc->fdata.height, tsize);
                if (rc < 0) { free(path); free(datatmp); return -1; }
                fast_loaded = (rc == 0);
            }
            free(path);
        }
    }
    if (!fast_loaded && nc_get_var(ncid, varid, datatmp) != NC_NOERR) { free(datatmp); return -1; }

    double t_unpack = omp_get_wtime();
    const unsigned int w = datanc->fdata.width, h = datanc->fdata.height;
    const bool linear = !(datanc->level == LEVEL_L1b && datanc->band_id >= 7);
    if (factor > 1 && tsize == 2 && linear && w % factor == 0 && h % factor == 0) {
        int rc = datanc_unpack_reduced(datatmp, datanc, cfg, factor);
        LOG_TIMING_STAGE(TM_UNPACK, omp_get_wtime() - t_unpack,
                         "Calibration/unpack + boxfilter (factor=%d, fused)", factor);
        free(datatmp);
        return rc;
    }
    if (cfg->var_type == NC_BYTE || cfg->var_type == NC_UBYTE) {
        datanc->is_float = false;
        datanc->bdata = datab_create(datanc->fdata.width, datanc->fdata.height);
        if (!datanc->bdata.data_in) { free(datatmp); return -1; }
        int8_t *src = (int8_t *)datatmp;
        #pragma omp parallel for
        for (size_t i = 0; i < total_size; i++) {
            if (src[i] == (int8_t)cfg->fillvalue) datanc->bdata.data_in[i] = -128;
            else datanc->bdata.data_in[i] = src[i];
        }
    } else {
        datanc->is_float = true;
        datanc->fdata = dataf_create(datanc->fdata.width, datanc->fdata.height);
        if (!datanc->fdata.data_in) { free(datatmp); return -1; }
        float local_min = 1e30f, local_max = -1e30f;
        if (cfg->var_type == NC_USHORT) {
            unsigned short *src = (unsigned short *)datatmp;
            #pragma omp parallel for reduction(min:local_min) reduction(max:local_max)
            for (size_t i = 0; i < total_size; i++) {
                if (src[i] == (unsigned short)cfg->fillvalue) {
                    datanc->fdata.data_in[i] = NonData;
                } else {
                    float val = src[i] * cfg->scale_factor + cfg->add_offset;
                    if (datanc->level == LEVEL_L1b) {
                        if (datanc->band_id >= 7) val = (val > 0.0f) ? (cfg->planck_fk2 / (logf((cfg->planck_fk1 / val) + 1.0f)) - cfg->planck_bc1) / cfg->planck_bc2 : 0.0f;
                        else val *= cfg->kappa0;
                    }
                    datanc->fdata.data_in[i] = val;
                    if (val < local_min) local_min = val;
                    if (val > local_max) local_max = val;
                }
            }
        } else {
            short *src = (short *)datatmp;
            #pragma omp parallel for reduction(min:local_min) reduction(max:local_max)
            for (size_t i = 0; i < total_size; i++) {
                if (src[i] == cfg->fillvalue) {
                    datanc->fdata.data_in[i] = NonData;
                } else {
                    float val = src[i] * cfg->scale_factor + cfg->add_offset;
                    if (datanc->level == LEVEL_L1b) {
                        if (datanc->band_id >= 7) val = (val > 0.0f) ? (cfg->planck_fk2 / (logf((cfg->planck_fk1 / val) + 1.0f)) - cfg->planck_bc1) / cfg->planck_bc2 : 0.0f;
                        else val *= cfg->kappa0;
                    }
                    datanc->fdata.data_in[i] = val;
                    if (val < local_min) local_min = val;
                    if (val > local_max) local_max = val;
                }
            }
        }
        datanc->fdata.fmin = local_min; datanc->fdata.fmax = local_max;
    }
    /* Not bookkeeping: this is where radiances become brightness temperatures
     * (Planck inversion) or reflectances (kappa0), for every pixel. */
    LOG_TIMING_STAGE(TM_UNPACK, omp_get_wtime() - t_unpack, "Calibration/unpack");
    free(datatmp);

    /* A reduction the fused loop could not do (Planck, byte products, a grid
     * the factor does not divide) is still honoured, the slow way. */
    if (factor > 1 && datanc->is_float) {
        DataF reduced = downsample_boxfilter(datanc->fdata, factor);
        if (!reduced.data_in) return -1;
        dataf_destroy(&datanc->fdata);
        datanc->fdata = reduced;
    }
    return 0;
}

/// Phase 5 - Final orchestration, in two steps so a caller holding several
/// channels can read every header before deciding what grid to read them onto.
struct NcChannel {
    int ncid;
    int varid;
    NCScaleConfig cfg;
    char *filename;
};

NcChannel *load_nc_open(const char *filename, DataNC *datanc) {
    NcChannel *ch = calloc(1, sizeof(*ch));
    if (!ch) return NULL;
    ch->cfg = (NCScaleConfig){ .scale_factor = 1.0f, .add_offset = 0.0f, .fillvalue = -1, .var_type = NC_SHORT };

    if (datanc != NULL) {
        memset(datanc, 0, sizeof(DataNC));
        datanc->proj_info.valid = false;
    }

    double t_open = omp_get_wtime();
    if (nc_open(filename, NC_NOWRITE, &ch->ncid) != NC_NOERR) {
        LOG_ERROR("Error opening NetCDF: %s", filename);
        free(ch);
        return NULL;
    }

    ch->varid = datanc_identify_product(ch->ncid, filename, datanc);
    if (ch->varid < 0) {
        LOG_WARN("Skipped or unsupported product: %s", filename);
        goto fail;
    }
    if (datanc_read_metadata(ch->ncid, ch->varid, datanc, &ch->cfg) != 0) goto fail;
    LOG_TIMING_STAGE(TM_OPEN, omp_get_wtime() - t_open, "NetCDF open + metadata");
    {   /* Every sibling channel counts toward the run's input volume. */
        struct stat st_in;
        if (stat(filename, &st_in) == 0) timing_add_bytes((long long)st_in.st_size);
    }
    ch->filename = strdup(filename);
    if (!ch->filename) goto fail;
    return ch;

fail:
    nc_close(ch->ncid);
    free(ch);
    LOG_FATAL("NetCDF read pipeline failed for %s", filename);
    return NULL;
}

void load_nc_close(NcChannel *ch) {
    if (!ch) return;
    nc_close(ch->ncid);
    free(ch->filename);
    free(ch);
}

int load_nc_read(NcChannel *ch, DataNC *datanc, int factor) {
    if (!ch) return -1;
    if (factor < 1) factor = 1;
    size_t total_size = (size_t)datanc->fdata.width * (size_t)datanc->fdata.height;
    LOG_INFO("NetCDF dimensions: %ux%u (total: %zu)", datanc->fdata.width, datanc->fdata.height, total_size);
    int status = datanc_unpack_grid(ch->ncid, ch->varid, total_size, datanc, &ch->cfg, factor);
    if (status != 0) LOG_FATAL("NetCDF read pipeline failed for %s", ch->filename);
    load_nc_close(ch);
    return status;
}

int load_nc_reduction_factor(const DataNC *ch, const DataNC *ref) {
    if (!ch || !ref || ch == ref || ch->native_resolution_km <= 0.0f ||
        ref->native_resolution_km <= ch->native_resolution_km * 1.01f)
        return 1;
    int f = (int)(ref->native_resolution_km / ch->native_resolution_km + 0.5f);
    if (f > 1 && ch->fdata.width / f == ref->fdata.width &&
        ch->fdata.height / f == ref->fdata.height)
        return f;
    return 1;
}

int load_nc_sf(const char *filename, DataNC *datanc) {
    NcChannel *ch = load_nc_open(filename, datanc);
    if (!ch) return -1;
    return load_nc_read(ch, datanc, 1);
}


static const double rad2deg = 180.0 / M_PI;

int nav_build_plan(const char *filename, NavPlan *plan) {
    if (!plan) return -1;
    memset(plan, 0, sizeof(*plan));

    int ncid, varid, retval;
    if ((retval = nc_open(filename, NC_NOWRITE, &ncid)))
        ERR(retval);

    int xid, yid;
    if ((retval = nc_inq_dimid(ncid, "x", &xid)))
        ERR(retval);
    if ((retval = nc_inq_dimid(ncid, "y", &yid)))
        ERR(retval);

    size_t width, height;
    if ((retval = nc_inq_dimlen(ncid, xid, &width)))
        ERR(retval);
    if ((retval = nc_inq_dimlen(ncid, yid, &height)))
        ERR(retval);

    double hsat = 0.0, sm_maj = 0.0, sm_min = 0.0, lo_proj_orig = 0.0;
    if ((retval = nc_inq_varid(ncid, "goes_imager_projection", &varid)))
        ERR(retval);
    if ((retval = get_att_num(ncid, varid, "perspective_point_height", &hsat)))
        ERR(retval);
    if ((retval = get_att_num(ncid, varid, "semi_major_axis", &sm_maj)))
        ERR(retval);
    if ((retval = get_att_num(ncid, varid, "semi_minor_axis", &sm_min)))
        ERR(retval);
    if ((retval = get_att_num(ncid, varid, "longitude_of_projection_origin", &lo_proj_orig)))
        ERR(retval);

    double x_sf = 1.0, y_sf = 1.0, x_ao = 0.0, y_ao = 0.0;

    const int xdim = xid, ydim = yid;
    // Re-resolve x/y as coordinate VARIABLES (not dimensions) to read their scale_factor/add_offset;
    // reuses xid/yid, which now hold varids instead of the dimids fetched above.
    if ((retval = nc_inq_varid(ncid, "x", &xid)))
        ERR(retval);
    if ((retval = nc_inq_varid(ncid, "y", &yid)))
        ERR(retval);
    if ((retval = get_att_num(ncid, xid, "scale_factor", &x_sf))) ERR(retval);
    if ((retval = get_att_num(ncid, xid, "add_offset",   &x_ao))) ERR(retval);
    if ((retval = get_att_num(ncid, yid, "scale_factor", &y_sf))) ERR(retval);
    if ((retval = get_att_num(ncid, yid, "add_offset",   &y_ao))) ERR(retval);

    if (!var_has_dims(ncid, xid, 1, &xdim) || !var_has_dims(ncid, yid, 1, &ydim)) {
        nc_close(ncid);
        LOG_ERROR("Coordinate variables x, y do not match their dimensions.");
        return -1;
    }

    short *x_vals_raw = malloc(width * sizeof(short));
    short *y_vals_raw = malloc(height * sizeof(short));
    double *x_rad = malloc(width * sizeof(double));
    double *y_rad = malloc(height * sizeof(double));
    if (!x_vals_raw || !y_vals_raw || !x_rad || !y_rad) {
        free(x_vals_raw); free(y_vals_raw); free(x_rad); free(y_rad);
        nc_close(ncid);
        LOG_ERROR("Memory error while reading x[], y[]");
        return -1;
    }

    if ((retval = nc_get_var_short(ncid, xid, x_vals_raw)) ||
        (retval = nc_get_var_short(ncid, yid, y_vals_raw))) {
        free(x_vals_raw); free(y_vals_raw); free(x_rad); free(y_rad);
        nc_close(ncid);
        ERR(retval);
    }

    for (size_t i = 0; i < width; i++)
        x_rad[i] = (double)x_vals_raw[i] * x_sf + x_ao;
    for (size_t j = 0; j < height; j++)
        y_rad[j] = (double)y_vals_raw[j] * y_sf + y_ao;

    free(x_vals_raw);
    free(y_vals_raw);
    if ((retval = nc_close(ncid))) {
        free(x_rad); free(y_rad);
        ERR(retval);
    }

    plan->width = width;
    plan->height = height;
    plan->H = sm_maj + hsat;
    plan->lambda_0 = lo_proj_orig / rad2deg;
    plan->sm_maj = sm_maj;
    plan->sm_min = sm_min;
    plan->x_rad = x_rad;
    plan->y_rad = y_rad;
    return 0;
}

void nav_plan_destroy(NavPlan *plan) {
    if (!plan) return;
    free(plan->x_rad);
    free(plan->y_rad);
    memset(plan, 0, sizeof(*plan));
}

int compute_navigation_nc(const char *filename, DataF *navla, DataF *navlo) {
    NavPlan plan;
    if (nav_build_plan(filename, &plan) != 0) return -1;

    const size_t width = plan.width, height = plan.height;
    const double H = plan.H, lambda_0 = plan.lambda_0;
    const double sm_maj = plan.sm_maj, sm_min = plan.sm_min;

    *navla = dataf_create(width, height);
    *navlo = dataf_create(width, height);
    if (!navla->data_in || !navlo->data_in) {
        nav_plan_destroy(&plan);
        LOG_ERROR("Memory error allocating navigation grids");
        return -1;
    }

    // Precompute sin/cos per column (x) and row (y) to avoid recomputing them
    // 'height' and 'width' times, respectively.
    double *snx_arr = malloc(width  * sizeof(double));
    double *csx_arr = malloc(width  * sizeof(double));
    double *sny_arr = malloc(height * sizeof(double));
    double *csy_arr = malloc(height * sizeof(double));
    if (!snx_arr || !csx_arr || !sny_arr || !csy_arr) {
        free(snx_arr); free(csx_arr); free(sny_arr); free(csy_arr);
        nav_plan_destroy(&plan);
        LOG_ERROR("Memory error while precomputing navigation sin/cos");
        return -1;
    }
    for (size_t i = 0; i < width; i++) {
        snx_arr[i] = sin(plan.x_rad[i]);
        csx_arr[i] = cos(plan.x_rad[i]);
    }
    for (size_t j = 0; j < height; j++) {
        sny_arr[j] = sin(plan.y_rad[j]);
        csy_arr[j] = cos(plan.y_rad[j]);
    }
    nav_plan_destroy(&plan);

    const double sm_maj2 = sm_maj * sm_maj;
    const double sm_min2 = sm_min * sm_min;
    const double ratio   = sm_maj2 / sm_min2;
    const double H2_maj2 = H * H - sm_maj2;

    double lomin = 1e10, lamin = 1e10, lomax = -lomin, lamax = -lamin;
    size_t valid_count = 0;

    double t0 = omp_get_wtime();
#pragma omp parallel for schedule(static) \
    reduction(min : lamin, lomin) reduction(max : lamax, lomax) reduction(+ : valid_count)
    for (size_t j = 0; j < navla->height; j++) {
        double sny = sny_arr[j], csy = csy_arr[j];
        double csy2 = csy * csy, rat_sny2 = ratio * sny * sny;
        for (size_t i = 0; i < navla->width; i++) {
            double snx = snx_arr[i], csx = csx_arr[i];
            double a   = snx * snx + csx * csx * (csy2 + rat_sny2);
            double b   = -2.0 * H * csx * csy;
            double disc = b * b - 4.0 * a * H2_maj2;
            size_t k = j * navla->width + i;
            if (disc < 0.0) {
                navla->data_in[k] = NonData;
                navlo->data_in[k] = NonData;
            } else {
                double rs  = (-b - sqrt(disc)) / (2.0 * a);
                double px  = rs * csx * csy;
                double py  = -rs * snx;
                double pz  = rs * csx * sny;
                double la  = atan2(sm_maj2 * pz,
                                   sm_min2 * sqrt((H - px) * (H - px) + py * py)) * rad2deg;
                double lo = (lambda_0 - atan2(py, H - px)) * rad2deg;
                navla->data_in[k] = (float)la;
                navlo->data_in[k] = (float)lo;
                if (la < lamin) lamin = la;
                if (la > lamax) lamax = la;
                if (lo < lomin) lomin = lo;
                if (lo > lomax) lomax = lo;
                valid_count++;
            }
        }
    }
    free(snx_arr); free(csx_arr); free(sny_arr); free(csy_arr);
    LOG_TIMING_STAGE(TM_NAV, omp_get_wtime() - t0, "Navigation (%zux%zu)", navla->width, navla->height);

    // Update lat/lon range only if valid pixels were found.
    if (valid_count > 0) {
        navla->fmin = (float)lamin;
        navla->fmax = (float)lamax;
        navlo->fmin = (float)lomin;
        navlo->fmax = (float)lomax;
    } else {
        // No valid pixels: fall back to global extent defaults.
        navla->fmin = -90.0f;
        navla->fmax = 90.0f;
        navlo->fmin = -180.0f;
        navlo->fmax = 180.0f;
        LOG_WARN("No valid navigation pixels in compute_navigation_nc; using default extents.");
    }

    return 0;
}

/// Time-only part of the solar geometry (independent of pixel lat/lon). Hoisting
/// this out of the per-pixel loop removes ~20 redundant trig ops per pixel and
/// gives the device kernel (src/cuda/nav_cuda.cu) the scalars it needs.
SolarEphemeris solar_ephemeris(time_t scene_time) {
    const double PI = M_PI;
    const double PI2 = 2 * M_PI;
    struct tm ts;
    gmtime_r(&scene_time, &ts);
    const int year = ts.tm_year + 1900, month = ts.tm_mon + 1, day = ts.tm_mday;

    double UT = ts.tm_hour + ts.tm_min / 60.0 + ts.tm_sec / 3600.0;
    int yt, mt;
    if (month <= 2) {
        mt = month + 12;
        yt = year - 1;
    } else {
        mt = month;
        yt = year;
    }

    double t = (double)((int)(365.25 * (double)(yt - 2000)) + (int)(30.6001 * (double)(mt + 1)) -
                        (int)(0.01 * (double)(yt)) + day) +
               0.0416667 * UT - 21958.0;
    double Dt = 96.4 + 0.00158 * t;
    double te = t + 1.1574e-5 * Dt;

    double wte = 0.0172019715 * te;
    double s1 = sin(wte);
    double c1 = cos(wte);
    double s2 = 2.0 * s1 * c1;
    double c2 = (c1 + s1) * (c1 - s1);
    double s3 = s2 * c1 + c2 * s1;
    double c3 = c2 * c1 - s2 * s1;

    double L = 1.7527901 + 1.7202792159e-2 * te + 3.33024e-2 * s1 - 2.0582e-3 * c1 + 3.512e-4 * s2 -
               4.07e-5 * c2 + 5.2e-6 * s3 - 9e-7 * c3 - 8.23e-5 * s1 * sin(2.92e-5 * te) +
               1.27e-5 * sin(1.49e-3 * te - 2.337) + 1.21e-5 * sin(4.31e-3 * te + 3.065) +
               2.33e-5 * sin(1.076e-2 * te - 1.533) + 3.49e-5 * sin(1.575e-2 * te - 2.358) +
               2.67e-5 * sin(2.152e-2 * te + 0.074) + 1.28e-5 * sin(3.152e-2 * te + 1.547) +
               3.14e-5 * sin(2.1277e-1 * te - 0.488);

    double nu = 9.282e-4 * te - 0.8;
    double Dlam = 8.34e-5 * sin(nu);
    double lambda = L + PI + Dlam;
    double epsi = 4.089567e-1 - 6.19e-9 * te + 4.46e-5 * cos(nu);

    double sl = sin(lambda);
    double cl = cos(lambda);
    double se = sin(epsi);
    double ce = sqrt(1 - se * se);

    double RightAscension = atan2(sl * ce, cl);
    if (RightAscension < 0.0)
        RightAscension += PI2;
    double Declination = asin(sl * se);

    SolarEphemeris e;
    e.sd = sin(Declination);
    e.cd = sqrt(1 - e.sd * e.sd);
    e.ha_base = 1.7528311 + 6.300388099 * t - RightAscension + 0.92 * Dlam;
    return e;
}

/// Per-pixel solar zenith/azimuth from the precomputed ephemeris + pixel lat/lon.
/// Identical math to the original monolithic version; the CUDA kernel mirrors
/// this body exactly (src/cuda/nav_cuda.cu).
static void sun_angles_from_ephemeris(float la, float lo, SolarEphemeris e,
                                      double *zenith_out, double *azimuth_out) {
    const double PI = M_PI;
    const double PI2 = 2 * M_PI;
    const double PIM = M_PI_2;

    double Longitude = lo * PI / 180.0;
    double Latitude = la * PI / 180.0;

    double HourAngle = e.ha_base + Longitude;
    HourAngle = fmod(HourAngle + PI, PI2) - PI;
    if (HourAngle < -PI)
        HourAngle += PI2;

    double sp = sin(Latitude);
    double cp = sqrt(1 - sp * sp);
    double sH = sin(HourAngle);
    double cH = cos(HourAngle);
    double se0 = sp * e.sd + cp * e.cd * cH;
    double ep = asin(se0) - 4.26e-5 * sqrt(1.0 - se0 * se0);
    double Azimuth = atan2(sH, cH * sp - e.sd * cp / e.cd);

    // Geometric zenith, with no atmospheric refraction term. The one this used
    // to carry applied only above the horizon (ep > 0), so the zenith jumped by
    // 0.5 deg exactly there: a seam along the terminator once the true colour
    // started rendering up to HPSV_SUNZ_MAX_SZA, worth 11% of the faded gain.
    // pyorbital's sun_zenith_angle(), which satpy and geo2grid use, has no
    // refraction either, and removing it moved the agreement with geo2grid by
    // under 0.1 DN over the whole disk.
    double Zenith = PIM - ep;

    if (zenith_out)
        *zenith_out = Zenith * 180.0 / M_PI;
    if (azimuth_out)
        *azimuth_out = Azimuth * 180.0 / M_PI;
}

/// Computes satellite viewing zenith/azimuth angle for a pixel, from the geometry between the pixel and the geostationary sub-satellite position.
static void compute_satellite_view_angles(float pixel_lat, float pixel_lon, float sat_lon,
                                          float sat_height, double *vza_out, double *vaa_out) {
    const double a = 6378137.0;           // WGS84 semi-major axis (m)
    const double f = 1.0 / 298.257223563; // WGS84 flattening

    double lat_rad = pixel_lat * M_PI / 180.0;
    double lon_rad = pixel_lon * M_PI / 180.0;
    double sat_lon_rad = sat_lon * M_PI / 180.0;

    // Pixel position in geocentric Cartesian coordinates.
    double N = a / sqrt(1.0 - (2.0 * f - f * f) * sin(lat_rad) * sin(lat_rad));
    double x_pixel = N * cos(lat_rad) * cos(lon_rad);
    double y_pixel = N * cos(lat_rad) * sin(lon_rad);
    double z_pixel = N * (1.0 - (2.0 * f - f * f)) * sin(lat_rad);

    // Geostationary satellite position (equatorial plane, at sat_lon).
    double sat_radius = a + sat_height;
    double x_sat = sat_radius * cos(sat_lon_rad);
    double y_sat = sat_radius * sin(sat_lon_rad);
    double z_sat = 0.0;

    // Unit view vector from satellite to pixel.
    double dx = x_pixel - x_sat;
    double dy = y_pixel - y_sat;
    double dz = z_pixel - z_sat;
    double dist = sqrt(dx * dx + dy * dy + dz * dz);
    dx /= dist; dy /= dist; dz /= dist;

    // Local surface normal at the pixel.
    double n_len = sqrt(x_pixel * x_pixel + y_pixel * y_pixel + z_pixel * z_pixel);
    double nx = x_pixel / n_len;
    double ny = y_pixel / n_len;
    double nz = z_pixel / n_len;

    // VZA: angle between view direction and surface normal.
    // Negative sign because view_direction points toward pixel (downward).
    double cos_vza = -(dx * nx + dy * ny + dz * nz);
    double vza = acos(fmax(-1.0, fmin(1.0, cos_vza))) * 180.0 / M_PI;

    // VAA: projection onto local ENU (East-North-Up) frame.
    double east_x = -sin(lon_rad);
    double east_y = cos(lon_rad);
    double east_z = 0.0;

    double north_x = -sin(lat_rad) * cos(lon_rad);
    double north_y = -sin(lat_rad) * sin(lon_rad);
    double north_z = cos(lat_rad);

    double view_east = dx * east_x + dy * east_y + dz * east_z;
    double view_north = dx * north_x + dy * north_y + dz * north_z;
    double vaa = atan2(view_east, view_north) * 180.0 / M_PI;

    if (vza_out)
        *vza_out = vza;
    if (vaa_out)
        *vaa_out = vaa;
}

int reader_solar_ephemeris_from_file(const char *filename, SolarEphemeris *out) {
    if (!out) return ERRCODE;
    int ncid, retval;
    if ((retval = nc_open(filename, NC_NOWRITE, &ncid)))
        ERR(retval);

    int time_varid;
    if ((retval = nc_inq_varid(ncid, "t", &time_varid)))
        ERR(retval);
    double tiempo;
    if ((retval = get_var_first(ncid, time_varid, &tiempo)))
        ERR(retval);
    if ((retval = nc_close(ncid)))
        ERR(retval);

    *out = solar_ephemeris(946728000 + (long)tiempo); // J2000 epoch offset
    return 0;
}

int reader_read_satellite_params(const char *filename, float *sat_lon, float *sat_height_m) {
    int ncid, varid, retval;
    if ((retval = nc_open(filename, NC_NOWRITE, &ncid)))
        ERR(retval);
    if ((retval = nc_inq_varid(ncid, "goes_imager_projection", &varid)))
        ERR(retval);
    if (!get_att_req(ncid, varid, "longitude_of_projection_origin", sat_lon)) {
        nc_close(ncid);
        return -1;
    }
    if (!get_att_req(ncid, varid, "perspective_point_height", sat_height_m)) {
        nc_close(ncid);
        return -1;
    }
    if ((retval = nc_close(ncid)))
        ERR(retval);
    return 0;
}

int compute_solar_angles_nc(const char *filename, const DataF *navla, const DataF *navlo,
                            DataF *sza, DataF *saa) {
    int ncid, retval;

    if ((retval = nc_open(filename, NC_NOWRITE, &ncid)))
        ERR(retval);

    int time_varid;
    if ((retval = nc_inq_varid(ncid, "t", &time_varid)))
        ERR(retval);
    double tiempo;
    if ((retval = get_var_first(ncid, time_varid, &tiempo)))
        ERR(retval);

    LOG_DEBUG("J2000 time read from NetCDF: %.1f seconds", tiempo);

    if ((retval = nc_close(ncid)))
        ERR(retval);

    /* Same conversion load_nc_sf() applies when it fills DataNC::timestamp. */
    return compute_solar_angles_at((time_t)(946728000 + (long)tiempo), navla, navlo, sza, saa);
}

int compute_solar_angles_at(time_t scene_time, const DataF *navla, const DataF *navlo,
                            DataF *sza, DataF *saa) {
    time_t dt = scene_time;
    struct tm ts = *gmtime(&dt);
    int year = ts.tm_year + 1900;
    int month = ts.tm_mon + 1;
    int day = ts.tm_mday;
    int hour = ts.tm_hour;
    int min = ts.tm_min;
    int sec = ts.tm_sec;

    LOG_DEBUG("Date/time for solar calculation: %04d-%02d-%02d %02d:%02d:%02d UTC", year, month, day,
              hour, min, sec);

    *sza = dataf_create(navla->width, navla->height);
    *saa = dataf_create(navla->width, navla->height);

    if (sza->data_in == NULL || saa->data_in == NULL) {
        LOG_FATAL("Memory allocation failed for solar angle maps.");
        return ERRCODE;
    }

    LOG_INFO("Computing solar geometry for %04d-%02d-%02d %02d:%02d:%02d UTC", year, month, day,
             hour, min, sec);

    double start_time = omp_get_wtime();

    // The Sun is in one place for the whole scene; only the angles vary.
    const SolarEphemeris eph = solar_ephemeris(scene_time);

// Per-pixel solar geometry calculation.
#pragma omp parallel for
    for (size_t i = 0; i < navla->size; i++) {
        float la = navla->data_in[i];
        float lo = navlo->data_in[i];
        if (IS_NONDATA(la) || IS_NONDATA(lo)) {
            sza->data_in[i] = NonData;
            saa->data_in[i] = NonData;
        } else {
            double zen, azi;
            sun_angles_from_ephemeris(la, lo, eph, &zen, &azi);
            sza->data_in[i] = (float)zen;
            saa->data_in[i] = (float)azi;
        }
    }

    double elapsed = omp_get_wtime() - start_time;
    LOG_TIMING_STAGE(TM_GEOM, elapsed, "Solar geometry");

    return 0;
}

int compute_satellite_angles_nc(const char *filename, const DataF *navla, const DataF *navlo,
                                DataF *vza, DataF *vaa) {
    int ncid, varid, retval;

    if ((retval = nc_open(filename, NC_NOWRITE, &ncid)))
        ERR(retval);

    // Read satellite projection parameters (longitude of sub-satellite point, orbital altitude).
    if ((retval = nc_inq_varid(ncid, "goes_imager_projection", &varid)))
        ERR(retval);

    // perspective_point_height viene en METROS en los productos GOES ABI
    // (~35 786 024 m); el nombre "_km" anterior era el origen de la unidad
    // incorrecta en el log de abajo.
    float sat_lon, sat_height_m;
    if (!get_att_req(ncid, varid, "longitude_of_projection_origin", &sat_lon)) {
        nc_close(ncid);
        return -1;
    }
    if (!get_att_req(ncid, varid, "perspective_point_height", &sat_height_m)) {
        nc_close(ncid);
        return -1;
    }

    if ((retval = nc_close(ncid)))
        ERR(retval);

    return compute_satellite_angles_at(sat_lon, sat_height_m, navla, navlo, vza, vaa);
}

int compute_satellite_angles_at(float sat_lon, float sat_height_m, const DataF *navla,
                                const DataF *navlo, DataF *vza, DataF *vaa) {
    LOG_INFO("Computing satellite geometry (sub-point: %.1f°E, altitude: %.0f m)", sat_lon,
             sat_height_m);

    *vza = dataf_create(navla->width, navla->height);
    *vaa = dataf_create(navla->width, navla->height);

    if (vza->data_in == NULL || vaa->data_in == NULL) {
        LOG_FATAL("Memory allocation failed for satellite angle maps.");
        return ERRCODE;
    }

    double start_time = omp_get_wtime();

// Per-pixel satellite viewing geometry calculation.
#pragma omp parallel for
    for (size_t i = 0; i < navla->size; i++) {
        float la = navla->data_in[i];
        float lo = navlo->data_in[i];
        if (IS_NONDATA(la) || IS_NONDATA(lo)) {
            vza->data_in[i] = NonData;
            vaa->data_in[i] = NonData;
        } else {
            double vzen, vazi;
            compute_satellite_view_angles(la, lo, sat_lon, sat_height_m, &vzen, &vazi);
            vza->data_in[i] = (float)vzen;
            vaa->data_in[i] = (float)vazi;
        }
    }

    double elapsed = omp_get_wtime() - start_time;
    LOG_TIMING_STAGE(TM_GEOM, elapsed, "Satellite geometry");

    return 0;
}

void compute_relative_azimuth(const DataF *saa, const DataF *vaa, DataF *raa) {
    *raa = dataf_create(saa->width, saa->height);

    if (raa->data_in == NULL) {
        LOG_FATAL("Memory allocation failed for relative azimuth map.");
        return;
    }

#pragma omp parallel for
    for (size_t i = 0; i < saa->size; i++) {
        float sa = saa->data_in[i];
        float va = vaa->data_in[i];

        if (IS_NONDATA(sa) || IS_NONDATA(va)) {
            raa->data_in[i] = NonData;
        } else {
            float diff = fabsf(sa - va);

            if (diff > 180.0f) {
                diff = 360.0f - diff;
            }

            raa->data_in[i] = diff;
        }
    }

    LOG_INFO("Relative azimuth computed for %zu pixels.", raa->size);
}
