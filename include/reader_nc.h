/* GOES-R ABI NetCDF reader: L1b radiance and L2 derived products.
 * Copyright (c) 2025-2026 Alejandro Aguilar Sierra (asierra@unam.mx)
 * Laboratorio Nacional de Observación de la Tierra, UNAM
 *
 * This file is part of HPSATVIEWS.
 * Licensed under the GNU General Public License v3.0 (see LICENSE file).
 */
#ifndef HPSATVIEWS_READER_NC_H_
#define HPSATVIEWS_READER_NC_H_

#include "datanc.h"

/// File name without its directory. Scene, satellite and product are read from
/// here: a directory such as "l1b" or "G16" says nothing about the file.
const char *path_basename(const char *path);

/// Loads GOES ABI L1b or L2 data and metadata from a NetCDF file.
int load_nc_sf(const char *filename, DataNC *datanc);

/// The same load in two steps. load_nc_open() reads only the header into
/// `datanc` (dimensions, calibration, native_resolution_km, ...) and keeps the
/// file open; load_nc_read() then reads the grid and closes it, whatever the
/// outcome. With factor > 1 the grid comes back factor times coarser, each
/// pixel the mean of a factor x factor block (fill if the block touches fill),
/// as downsample_boxfilter() would leave it. Where calibration is linear this
/// is done on the packed counts, without the full-resolution float grid. A
/// channel opened and never read must be released with load_nc_close().
typedef struct NcChannel NcChannel;
NcChannel *load_nc_open(const char *filename, DataNC *datanc);
int load_nc_read(NcChannel *ch, DataNC *datanc, int factor);
void load_nc_close(NcChannel *ch);

/// Factor by which `ch` (header only, from load_nc_open()) has to be reduced to
/// land on `ref`'s grid: the same factor the downsample_boxfilter() pass after a
/// full load would use, or 1 if it is not finer or the grids do not line up.
int load_nc_reduction_factor(const DataNC *ch, const DataNC *ref);

/// Computes the lat/lon navigation grids from a GOES-R fixed-grid file's
/// projection metadata. The projection setup is shared with the CUDA path via
/// nav_build_plan() (include/nav_plan.h).
int compute_navigation_nc(const char *GOES_L1b_filename, DataF *navla, DataF *navlo);

/// Computes per-pixel Solar Zenith Angle (SZA) and Solar Azimuth Angle (SAA).
/// Reopens the file just to read the scene time; prefer compute_solar_angles_at()
/// when the caller already holds a loaded DataNC.
int compute_solar_angles_nc(const char *filename, const DataF *navla, const DataF *navlo, DataF *sza, DataF *saa);

/// Same, with the scene time already known (DataNC::timestamp): no file is opened.
/// load_nc_sf() already read that timestamp with the file open, so the reopen is
/// redundant I/O. Its cost is host-dependent and not settled: on one full-disk run
/// the interval containing it measured 0.203 s, yet removing it on a CONUS scene
/// stayed inside the run-to-run noise. Treat this as dropping redundant work, not
/// as a measured speed-up.
int compute_solar_angles_at(time_t scene_time, const DataF *navla, const DataF *navlo, DataF *sza, DataF *saa);

/// Computes per-pixel View Zenith Angle (VZA) and View Azimuth Angle (VAA).
/// Reopens the file for the projection parameters; prefer the _at() variant.
int compute_satellite_angles_nc(const char *filename, const DataF *navla, const DataF *navlo, DataF *vza, DataF *vaa);

/// Same, with the projection parameters already known (DataNC::proj_info):
/// sub-satellite longitude in degrees east and perspective point height in metres.
int compute_satellite_angles_at(float sat_lon, float sat_height_m, const DataF *navla, const DataF *navlo, DataF *vza, DataF *vaa);

/// Computes the Relative Azimuth Angle (RAA) between sun and satellite.
void compute_relative_azimuth(const DataF *saa, const DataF *vaa, DataF *raa);

/// Scan sector from the name of any L1b or L2 product.
SectorID detect_sector_from_filename(const char *filename);

/// Time-only part of the solar geometry (independent of pixel lat/lon): solar
/// declination (as sin/cos) and the base hour angle before adding longitude.
/// Precomputing this once hoists ~20 trig ops out of the per-pixel loop — the
/// basis for the device-resident solar-angle kernel (see src/cuda/nav_cuda.cu).
typedef struct {
    double sd;       ///< sin(solar declination)
    double cd;       ///< cos(solar declination)
    double ha_base;  ///< hour angle minus the pixel longitude term
} SolarEphemeris;

SolarEphemeris solar_ephemeris(time_t scene_time);

/// Reads the scan time from a GOES L1b/L2 file and returns the time-only solar
/// ephemeris. Returns 0 on success.
int reader_solar_ephemeris_from_file(const char *filename, SolarEphemeris *out);

/// Reads the sub-satellite longitude (deg) and orbital altitude (metros, tal
/// como viene en perspective_point_height) from a GOES file's
/// goes_imager_projection variable. Returns 0 on success.
int reader_read_satellite_params(const char *filename, float *sat_lon, float *sat_height_m);

#endif /* HPSATVIEWS_READER_NC_H_ */
