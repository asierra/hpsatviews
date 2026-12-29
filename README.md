# High Performance Satellite Views (HPSATVIEWS)

[![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)](https://www.gnu.org/licenses/gpl-3.0)
[![C11](https://img.shields.io/badge/C-C11-blue.svg)](https://en.wikipedia.org/wiki/C11)
[![CI](https://github.com/asierra/hpsatviews/actions/workflows/ci.yml/badge.svg)](https://github.com/asierra/hpsatviews/actions/workflows/ci.yml)
[![DOI](https://zenodo.org/badge/DOI/10.5281/zenodo.20817973.svg)](https://doi.org/10.5281/zenodo.20817973)

Languages: **English** | [Español](README.es.md)

**HPSATVIEWS - High-performance visualization of satellite data**

## 1. Introduction

### 1.1 Summary

**HPSATVIEWS** is a high-performance system for generating **views and
visual products** from environmental satellite data. It generates
grayscale, pseudocolor, and RGB composite views in a matter of seconds,
while preserving geometric rigor and reproducibility. It is optimized for
geostationary satellites of the **GOES-R** family.

### 1.2 Design philosophy

It is designed exclusively to operate in the domain of **views** and
**visual products**. It does not replace physical analysis platforms or
general-purpose GIS tools. Its goal is to offer a simple, very fast, and
conceptually clear workflow for the visual interpretation of satellite
scenes.

---

## 2. Core concepts

Concepts and terms used in the context of this project.

### Image

A numerical representation of a continuous physical scene, organized as a
collection of bands that record the spatial and spectral distribution of
physical quantities — such as radiance, temperature, or reflectance — via
discrete logical elements. [Lira, 2010]

### View

A representation derived from an image, normalized and quantized for
interpretation by the human visual system.

### Product

A view associated with a concept recognizable by the environmental
sciences community (for example: *true color*, *air mass*, *ash*).

### Instant (timestamp)

The **instant** is the temporal moment associated with a satellite scene,
defined by the sensor's effective observation time and represented by a
discrete set of temporal components (year, Julian day, hour, minute,
second).

---

## 3. Installation

### 3.1 Get the code

```bash
git clone https://github.com/asierra/hpsatviews.git
cd hpsatviews
```

### 3.2 Dependencies

* C11-compatible C compiler (gcc recommended, with OpenMP support)
* Libraries:
  - **libnetcdf-dev** - Reading GOES L1b/L2 NetCDF files
  - **libpng-dev** - PNG image generation
  - **libgdal-dev** - COG (Cloud Optimized GeoTIFF) image generation
  - **libm** - Math functions
  - **OpenMP** - Parallelism

On Debian/Ubuntu:

```bash
sudo apt install build-essential libnetcdf-dev libpng-dev libgdal-dev
```

To run the test suite you also need **ImageMagick** (tolerant pixel diff),
**python3-jsonschema** (validates the STAC Item against
`docs/stac/hpsv-item.schema.json`) and **python3-gdal** (reads the GeoTIFF's
geotransform back, to check the Item describes the file written beside it):

```bash
sudo apt install imagemagick python3-jsonschema python3-gdal
```

### 3.3 Build and install

```bash
# Production build (HPC: -O3 -march=native)
make

# Same, to run on another machine: -march=native may not run on an older CPU.
# x86-64-v3 needs AVX2 (Intel Haswell 2013, AMD Zen, or later).
make clean && make MARCH=x86-64-v3

# Debug build (binary: bin/hpsv_debug)
make DEBUG=1

# Build with Spanish help text
make HPSV_LANG=es

# System-wide install (binary + man page)
sudo make install
```

### 3.4 Verify

```bash
hpsv --version
hpsv --help
```

### 3.5 Tests

The project includes an end-to-end regression test suite that runs `hpsv`
against real sample data and compares the result to reference outputs
(PNG/GeoTIFF) using a tolerant pixel diff.

```bash
# Download sample data (GOES-16, no credentials required)
reproduction/download_sample.sh

# Run the full suite (builds the project if needed)
tests/run_all_tests.sh
```

This same suite runs automatically on every push/pull request to `main`
via GitHub Actions (see the CI badge at the top of this document).

---

## 4. Basic usage

*High Performance Satellite Views* is used from the command line with a
simple syntax:

```bash
hpsv <command> <anchor_file> [options]
```

The **anchor file** in NetCDF format identifies the scene, its instant,
and its path. The system automatically infers the files for the required
bands.

### Example

```bash
hpsv gray OR_ABI-L1b-RadF-M6C13_G16.nc
```

Generates a grayscale view of channel C13.

---

## 5. Advanced usage

### 5.1 Available commands

* `gray` – Grayscale view of a single channel or a linear combination of channels.
* `pseudocolor` – View with a color map applied to a single channel or a linear combination of channels.
* `rgb` – RGB composite from three linear combinations of multiple channels.

### 5.2 Global options

* `--help`

  Shows general help. The next section gives more detail.

* `--list-clips` – Lists predefined geographic clips from a CSV file with
  columns *key, name, ul_x, ul_y, lr_x, lr_y*. Example:
```csv
  mexico,Mexico,-121.3325136900594,32.9450945620932,-83.9198061602870,9.8346808199271
  caribe,Caribe,-93.0476928458730,28.0613844882756,-56.01289145276628,5.12538896303195
```

### 5.3 Common options

* `-a, --alpha`
  Adds an alpha channel for transparency in no-data regions or outside a specific threshold.

* `-B, --both`
  Saves both the native fixed-grid output and the reprojected (geographic)
  output in a single run — implies `-G`, no need to pass it separately.
  The reprojected file gets a `_geo` suffix inserted before the extension
  (e.g. `out.png` → `out_geo.png`). With `-c`, only the reprojected output is
  cropped; the native one keeps the whole scene.

* `-c, --clip <value>`
  Crops the image. The value can be:

  * a predefined key (e.g., `mexico`), or
  * explicit coordinates, in decimal degrees, negative west longitude, quoted or comma-separated:
    `"lon_min lat_max lon_max lat_min"`

  Examples:
  ```bash
  # Use a predefined clip key
  hpsv gray -c mexico -o clip.png file.nc

  # With commas (no quotes or spaces)
  hpsv rgb -m ash -c -107.23,22.72,-93.84,14.94 -o clip.png file.nc

  # With spaces (quotes REQUIRED)
  hpsv rgb -m ash -c "-107.23 22.72 -93.84 14.94" -o clip.png file.nc
  ```

* `--clahe`
  Applies Contrast Limited Adaptive Histogram Equalization (CLAHE) with predefined parameters (`8,8,4.0`).

* `--clahe-params <params>`
  Same CLAHE option but lets you specify parameters in the format:
  `tiles_x,tiles_y,clip_limit`

  Example:

  ```bash
  --clahe-params "16,16,5.0"
  ```

* `-f, --full-res`
  Uses the highest-resolution channel as reference instead of the lowest
  one (default) when combining channels of different native resolution —
  in any `rgb` mode, or with multi-channel `--expr` in `gray`/`pseudocolor`.
  More spatial detail, slower, larger output.
  With `-G` or `-B`, in every command, it also lifts the limit of 100 million
  pixels on the reprojected image. Without `-f`, an image that would exceed it
  loses resolution, with a warning: a full disk comes out at about 1.8 km. A
  `truecolor -f -G` of the full disk is 35951x35946 pixels, takes about 20 GB of
  memory and writes a GeoTIFF of some 780 MB.

* `-g, --gamma <value>`
  Applies gamma correction (default `1.0`, i.e. not applied).
  In RGB mode, accepts 3 values separated by `;` to apply a different
  gamma to each channel (R;G;B):
  ```
  hpsv rgb -g "1.8;1.5;1.2" file.nc
  ```
  With a single value, the same gamma is applied to all 3 channels.


* `-h, --histo`
  Applies global histogram equalization. If it produces saturated/blown-out contrast zones, use CLAHE instead.


* `-o, --out <file>`
  Output file. If not specified, the name is generated automatically.
  Supports patterns with brace-delimited tokens:

  * `{YYYY}` year
  * `{YY}` year (2 digits)
  * `{MM}` month
  * `{DD}` day
  * `{hh}` hour
  * `{mm}` minute
  * `{ss}` second
  * `{JJJ}` Julian day
  * `{TS}` Instant (timestamp) YYYYJJJhhmm
  * `{CH}` channel or band (C01, C02, etc.)
  * `{SAT}` satellite (e.g.: `G16`, `G19`)
  * `{SECTOR}` scan sector: `fd`, `conus`, `m1`, or `m2`
  * `{PROD}` mode's short name (e.g. `truecolor`, `ash`); overridden by `--name` if used

  Example:

  ```bash
  hpsv gray -o "ir_{SAT}_{SECTOR}_{CH}_{YYYY}{MM}{DD}.png" \\
        OR_ABI-L1b-RadC-M6C13_G19_s20253551801183.nc
  # → ir_G19_conus_C13_20251221.png
  ```

* `-G, --geographics`
  Reprojects the output to geographic (latitude/longitude) equirectangular coordinates.

* `--nearest`
  With `-G` or `-B`, reprojects with nearest neighbour instead of
  interpolating. Single-band images (gray, pseudocolor) are already sampled
  this way; by default RGB images and gray with `-a` are interpolated
  bilinearly, which smooths them and creates values that are not in the
  source (38% of the pixels of an `ash` RGB over Mexico). Use it when the
  output is data compared pixel by pixel, or to keep the pixels visible. It
  costs the same: the time goes into the inverse projection, not the sampling.

* `-s, --scale <factor>`
  Integer spatial scale factor. Values greater than 1 enlarge the image;
  values less than 1 shrink it (default `1`, i.e. not applied). A value of
  -2 implies a scale of 0.5. **Must use integers only**.

* `-t, --geotiff`
  Generates the output as a georeferenced **Cloud Optimized GeoTIFF
  (COG)**, with internal tiling, overviews, and full projection metadata.
  Compatible with QGIS, GDAL, ArcGIS, and cloud services such as STAC,
  Titiler, and any HTTP client supporting range requests.

  Examples:
  ```bash
	# Explicit option
	hpsv gray -t file.nc

	# Automatic detection by extension
	hpsv gray -o output.tif file.nc
  ```

* `--timing-csv <file>`
  Appends one row per run to `<file>`: per-stage times, the scene signature,
  the total bytes read across every channel and the input's arrival time, the build (`openmp`/`cuda`) and whether
  the run actually took the GPU path, the library versions, load average and
  exit code. The header is written when the file is empty, and the row is
  emitted under an exclusive lock in a single write, so several concurrent
  `hpsv` processes can share one file without interleaving. Intended for
  measuring an operational deployment over weeks; off unless a path is given.

  Stages (`t_init`, `t_open`, `t_read`, `t_decode`, `t_unpack`, `t_nav`,
  `t_geom`, `t_correct`, `t_compose`, `t_enhance`, `t_reproject`, `t_write`,
  `t_xfer`, `t_mem`, `t_other`) are identical in
  the OpenMP and CUDA builds, so the two can be compared column by column;
  `t_nav` and `t_geom` are kept apart because they are the geolocation work,
  and `t_nav` is what the GPU still does in double precision, which is what
  makes a GPU pay or not on a given device. Stage times account for ~97% of
  `t_total`; the small remainder is untimed orchestration.

* `-v, --verbose`
  Enables verbose mode, showing detailed processing information.

### 5.4 *gray* command options

Generates a grayscale view.

* `-i, --invert`
  Inverts the values (white to black).

* `--minmax "<min>,<max>"`
  Fixes the physical value range mapped to 0–255, regardless of the
  data's actual min/max. Useful for comparing images from different times
  or scenes with different dynamic ranges.

  Example: comparable nighttime IR images by fixing the temperature
  range in Kelvin:
  ```bash
  hpsv gray -i -s -4 file_G19_C13.nc -o ir_0600.png --minmax "193.15,313.15"
  hpsv gray -i -s -4 file_G19_C13_1200.nc -o ir_1200.png --minmax "193.15,313.15"
  ```
  Without this option, each image scales independently to its own min and
  max, preventing direct visual comparisons.

### 5.5 *pseudocolor* command options

Maps a color palette onto a grayscale view.

* `-p, --cpt <file>`     Applies a color palette (.cpt file) (default: predefined rainbow palette).
* `-i, --invert`         Inverts the values (min to max).

  Example:
  ```bash
  hpsv pseudocolor -p palette.cpt file_GOES.nc
  ```

### 5.6 *rgb* command options

Generates an RGB composite from linear combinations of multiple bands.

* `-m, --mode <mode>`       Operating mode. Available options:
							`daynite` (default), `truecolor`, `night`, `ash`, `airmass`, `severestorm`, `so2`, `custom`.

* `--rayleigh`              Applies Rayleigh atmospheric correction (daytime visible modes only).
							Uses pyspectral LUTs by default (more accurate).

* `--ray-analytic`          Uses analytic Rayleigh correction instead of LUTs (lighter, less accurate).

* `-f, --full-res`          Uses the highest-resolution channel as reference (more detail, slower).
							By default, uses the lowest-resolution channel (faster, smaller output views).

* `--stretch`               Applies a piecewise contrast stretch similar to the one used by
							geo2grid/Beaufort. Improves tonal differentiation in scenes with
							compressed dynamic range (especially useful with `truecolor`).

* `--sharpen`               Applies *ratio sharpening* to improve the spatial sharpness of the
							green and blue components. For each pixel, computes the ratio between
							its value and the mean of its 2×2 block in the red channel (C02), and
							multiplies that ratio into the green and blue channels. Equivalent to
							satpy/geo2grid's `SelfSharpenedRGB`. The effect is noticeable when
							working at full resolution (`--full-res`) or with geographic clips
							(`--clip`). On a full disk at reduced resolution the benefit is
							imperceptible.

* `-T, --cloud-temp <K>`    Classifies pixels colder than this brightness temperature (Kelvin) as
							night, regardless of solar geometry (`daynite` mode only). Useful for
							catching high cold clouds that the day/night terminator mask alone
							would still classify as daytime. `0` disables it (default); typical
							value: `230`.

* `--ir-overlay`            Overlays the IR palette on the day side of `daynite` (and on the day
							part of the twilight band), so cold cloud tops show over true colour
							instead of replacing it. The weight is a linear ramp set by
							`--ir-range`. Off by default.

* `--ir-range <T1,T2>`      Ramp for `--ir-overlay`, in Kelvin: pure IR palette at or below `T1`,
							true colour left untouched at or above `T2`, linear in between. Default
							`220,240`: on GOES-19 full disks a `T2` of 250 K or more already tints
							Antarctic sea ice and mid-level daytime cloud, while marine
							stratocumulus stays untouched at any of the values tried.

* `-l, --citylights`        Uses a city-lights background behind the night side of the composite,
							in `night` and `daynite` modes. Without the flag the night side has a
							plain backdrop. Before v1.1.0 `daynite` always drew the lights; an
							installation upgrading from an older release has to add `-l` to keep
							them. The backgrounds are binary PPM files,
							`land_lights_2016_{conus,fd,lalo}.ppm` under
							`/usr/local/share/lanot/images/`, one per grid; a grid without one
							skips the lights with a warning.

* `-N, --name <label>`      Descriptive product name. Written to the JSON and GeoTIFF metadata as
						the root-level `product` field (alongside `satellite`, `sector`, `timestamp`).
						Also available as the `{PROD}` token in `-o` patterns.
						If omitted, `{PROD}` uses the mode's short name (e.g. `truecolor`) and
						`product` in the JSON uses the mode's description (e.g.
						`"True Color RGB (natural)"`). Accepts the format `short:Long description`
						to set both values independently: the part before `:` goes to `{PROD}` in
						the filename, and the part after `:` to the `product` field in the
						JSON/GeoTIFF. If there's no `:`, the value is used for both.

Especially useful with `--mode custom` to identify the composition.

  Examples:

  ```bash
  # True color with Rayleigh atmospheric correction and CLAHE
  hpsv rgb -m truecolor --rayleigh --clahe file.nc

  # True color with Rayleigh, stretch, and ratio sharpening (sharper detail)
  hpsv rgb -m truecolor --rayleigh --stretch --sharpen file.nc

  # Volcanic ash detection
  hpsv rgb -m ash -o ash.png file.nc

  # Custom composition with a descriptive name in metadata and filename
  hpsv rgb -m custom --expr "C13-C14; C13; -1.0*C15+300" \
        --name "ash:Volcanic ash" -o "{PROD}_{SAT}_{YYYY}{MM}{DD}.png" file.nc
  # → ash_G16_20250101.png
  ```

The `daynite` mode intelligently blends the `truecolor` and `night` modes
(with city lights behind the night side when `-l` is given), using a precise mask based on solar geometry,
and automatically applies Rayleigh correction and contrast enhancement. The
blend runs from 75° of solar zenith (full day) to 85° (full night), linear in
between — wider and earlier than satpy's `DayNightCompositor`, which blends
85°–88°. The difference is deliberate: the narrower window trades the
nocturnal composite's cloud-top temperature coding for true colour across a
band ten degrees wide, which is a forecasting call rather than a correctness
one. High cold clouds (`--cloud-temp`) are forced to the night side regardless
of geometry, which is an addition of ours with no satpy counterpart; note it is
a global threshold, so it cannot be used to restore that coding only at dusk.
`--ir-overlay` is the gentler alternative on the day side: it keeps true colour
and paints only the cold tops over it, with a ramp instead of a threshold.

For `custom` mode see **Band algebra**.

### 5.7 STAC Item

With `-j`/`--json`, `hpsv` writes a **STAC Item** describing the output, in the
same directory. STAC (*SpatioTemporal Asset Catalog*) is a specification, not a
file format, so the result is indexable by standard tools — STAC Browser, QGIS,
`pystac-client`, TiTiler — instead of by a house-specific reader. Until v1.1.0
this flag wrote a sidecar of our own design; the Item replaces it.

**Naming and activation:**
* Opt-in: only with `-j`/`--json`.
* The file is named after the **Item id**, not after `-o`: the id is the scene
  plus the product (satellite, sector, instant, mode/band) with **no enhancement
  segment**, so two runs over the same scene converge on one Item instead of
  scattering one per rendering. A `gray` C13 CONUS scene gives
  `hpsv_G16_conus_2024220_1302_gray_C13.json`, whether or not `--clahe` was used.
* The directory comes from `-o`, because that is where the product went.
* `--stac-collection <id>` sets the collection. It is optional: without it the
  Item carries no `collection`, which is valid STAC, and the catalogue assigns
  one on ingest. The tool deliberately takes **no** flag for a root URL — it does
  not know where the file will be published, and that knowledge belongs to the
  indexer, not to a processing tool.

**Content** (abridged; `hpsv rgb -m ash file.nc -j -t -B`):

```json
{
  "type": "Feature",
  "stac_version": "1.0.0",
  "stac_extensions": ["...projection/v1.1.0...", "...eo/v1.1.0...", "...processing/v1.1.0..."],
  "id": "hpsv_G16_conus_2024220_1302_ash",
  "geometry": { "type": "Polygon", "coordinates": [[[-151.65, 14.57], ...]] },
  "bbox": [-151.654, 14.571, -52.947, 56.640],
  "properties": {
    "datetime": "2024-08-07T13:02:36Z",
    "platform": "goes-16",
    "constellation": "goes",
    "instruments": ["abi"],
    "processing:software": { "hpsatviews": "1.3.0" },
    "proj:epsg": 4326,
    "proj:wkt2": "GEOGCRS[...]",
    "proj:transform": [0.0721, 0, -151.654, 0, -0.0722, 56.640],
    "proj:shape": [583, 1369],
    "proj:bbox": [-151.654, 14.571, -52.947, 56.640],
    "hpsv:sector": "conus",
    "hpsv:product": "Volcanic Ash",
    "hpsv:command": "rgb",
    "hpsv:channels": [{ "name": "C11", "quantity": "brightness_temperature",
                        "min": 191.383, "max": 298.163, "unit": "K" }, ...],
    "hpsv:enhancements": { "mode": "ash" }
  },
  "links": [],
  "assets": {
    "image":            { "href": "out.tif",     "type": "image/tiff; application=geotiff", "roles": ["data"] },
    "image_geographic": { "href": "out_geo.tif", "type": "image/tiff; application=geotiff", "roles": ["data"] }
  }
}
```

* **`geometry` and `bbox` are always EPSG:4326**, and they follow the Earth's
  **limb**, not the raster corners. A full disk's four corners fall off the
  planet, so its footprint is the limb ellipse and its bbox comes out at
  `lon_0 ± 81.3°`, `±81.3°` of latitude. A reprojected full disk gets the same
  curved ring rather than its rectangular raster extent, because the corners of
  that rectangle are nodata and claiming them would make a catalogue search
  match open ocean. With `-G -c` it is the part of the clip the scene covers. If the footprint crosses the antimeridian — a GOES-West full
  disk spans −218°…−56° — the west value is **greater** than the east one, which
  is the STAC convention; the bbox is never widened to the whole planet to paper
  over the wrap.
* **`proj:transform` is in STAC's order**, not GDAL's: pixel width, row
  rotation, origin x, column rotation, pixel height, origin y. On the fixed grid
  it is in metres and already carries the clip and the `-s` resampling, so it
  matches the geotransform of the GeoTIFF written beside it. `proj:shape` is
  `[height, width]`. `proj:bbox` is the box in the item's **own** CRS — metres on
  the fixed grid — while the root `bbox` is always geographic.
* **`assets` keys carry the operation**: `image` for the satellite's fixed grid
  and `image_geographic` for the reprojected one, so a single `-B` run yields one
  Item with two assets. `href` is relative, because the Item sits next to the
  product and the tool does not know the publication URL. The media type follows
  the flags: `image/png`, `image/tiff; application=geotiff`, and with `--cog`
  the same plus `; profile=cloud-optimized`.
* **`eo:bands` goes on the asset, not in `properties`** — eo v1.1.0 requires it there — and only when the asset *is* that band. A `gray` or `pseudocolor` rendering of C13 declares it, with `common_name` and `center_wavelength`; an RGB composite does not declare `eo:bands` at all, and does not even list the eo extension, because three derived planes are not the four ABI channels they came from. The provenance of those cases lives in `hpsv:channels`, for the same reason the physical ranges do.
* **`links` is always empty.** Building `self`, `root` and `parent` needs to know
  where the file will be published; the indexer completes the graph.
* **Physical ranges live in `hpsv:channels`, not in `raster:bands`** of an asset.
  The assets are 8-bit renderings; hanging kelvin statistics off them would
  assert something false that no validator would catch. L2 products that are not
  an ABI channel give the `standard_name` and `units` of the file.
* `hpsv:product` only appears for L2 products (CMIP, ACHA, ACHT, ACTP, CTP, LST,
  SST) or when `-N` is given; L1b radiance files have no product identity
  distinct from the channel.
* **GeoTIFF (`-t`):** a subset of this also goes inside the file as GDAL tags —
  `tool`, `satellite`, `sector`, `band`, `scan_time`, `product`, and the
  `colormap_*` entries in pseudocolor. The CRS and the extent are not duplicated
  as text, since the GeoTIFF represents them natively.
* The structure is described by `docs/stac/hpsv-item.schema.json`, which
  `tests/test_json.sh` validates on every run. That schema covers what this tool
  emits and controls; validation against the official STAC core and extension
  schemas is a separate step, tracked in `docs/stac/STAC_PLAN.md`.

**Archive already on disk?** `tools/stac_sweep.py` rebuilds Items from GeoTIFFs
written before `-j` emitted them, grouping the fixed-grid and reprojected files
of a scene into one Item with two assets. It recovers everything the file
carries — satellite, sector, instant, product, and the full georeference, from
which the same limb-following footprint is computed — and declares
`hpsv:reconstructed: true`, because `hpsv:channels` and `hpsv:enhancements` were
never stored inside the GeoTIFF and are not invented. PNGs are out of reach.

**Use cases:**
* **Reproducibility:** exact documentation of the applied enhancement parameters (gamma, CLAHE, Rayleigh, etc.) and the source product/channel.
* **Integration:** automation of visualization pipelines, and indexing by any STAC client without a house-specific reader.
* **Traceability:** identifying the satellite, sector, channel(s), product, and projection that generated each image.

### 5.8 Output conventions

If `-o`/`--out` is not specified, a deterministic name is generated based on the "anchor" file's metadata, the bands, and the applied operations:

**Format:** `hpsv_<SAT>[_<SECTOR>]_<YYYYJJJ>_<hhmm>_<COMMAND>_<CH>[_<OPS>].<ext>`

Example:
  ```bash
  hpsv gray OR_ABI-L1b-RadC-M6C13_G16_s20242190300217.nc
  # → hpsv_G16_conus_2024219_0300_gray_C13.png
  ```

### 5.9 Band algebra and custom compositions

`hpsv` lets you define linear combinations of bands on the fly to generate RGB composites or complex single-channel images without generating intermediate files.

**Supported syntax:**
* **Terms with per-band coefficients:** (e.g. `2.0*C13`).
* **Operators:** `+`, `-` between terms.
* **Ranges:** optionally, min and max separated by commas. Computed automatically by default.
* **Separators:** use a semicolon `;` to separate the R, G, and B components (only with the `rgb` command).

#### Usage examples

**1. Single-channel algebra** in the gray or pseudocolor commands.

```bash
hpsv gray anchor_file.nc \
  --expr "C13-C15" \
  --minmax "0.0,100.0"
```

**2. Custom RGB composition.** Define independent formulas for the Red, Green, and Blue channels using `custom` mode. Note the use of quotes to protect spaces and semicolons.

```bash
hpsv rgb anchor_file.nc \
  --mode custom \
  --expr "C13-C14; C13-C11; C13" \
  --minmax "-2,2; -4,2; 240,300" \
  --out "volcanic_ash.png"
```

---

## 6. Technical details

### 6.1 Geometry and geolocation

View generation relies on rigorous geometric formulations. The system implements direct reprojection from geostationary projection to a uniform lat/lon grid (WGS84), with gap handling and automatic inference of domains outside the visible disk. Geographic clipping is optimized when possible, performed before reprojection.

### 6.2 Atmospheric correction (Rayleigh)

HPSATVIEWS incorporates Rayleigh scattering correction for visible
channels, improving the visual fidelity of daytime scenes by removing the
atmosphere's molecular scattering contribution.

**LUT implementation (default, `--rayleigh`).** Uses pre-computed
look-up tables derived from pyspectral (Scheirer et al., 2018), indexed by
three variables: secant of the solar zenith angle, secant of the
satellite zenith angle, and the azimuthal angle difference. The LUTs are
embedded into the binary at compile time to avoid external dependencies.
The azimuth convention follows pyspectral: the LUT is indexed with
`180° − Δφ`, where Δφ is the sun–satellite azimuth difference.

**Analytic implementation (`--ray-analytic`).** A lighter alternative
that computes the correction in real time using the Bucholtz (1995) model
and the Hansen & Travis (1974) Rayleigh phase function. Useful when
maximum accuracy isn't required or when reducing binary size is a
priority.

**Cloud-zone relaxation.** Both implementations incorporate relaxation of
the correction where the red channel's reflectance (C02, 0.64 µm) exceeds
0.20, following pyspectral's criterion. The correction fades out
linearly as reflectance reaches 1.0, avoiding over-correction over clouds
and highly reflective surfaces.

**Terminator handling.** Before the Rayleigh step the visible channels are
normalized by the solar zenith angle, following satpy's `sunz_corrected`
modifier (`correction_limit = 88°`, `max_sza = 95°`), which is what geo2grid
runs with. Below 88° the gain is `1/cos(SZA)`; above it the gain is frozen at
its value there and faded out logarithmically, reaching zero at 95°. Capping is
what makes the twilight band renderable at all — plain `1/cos` is 28.65 at 88°
and diverges at 90°. The Rayleigh correction itself is tapered linearly from
70° to the same 95° limit, so the fade spans exactly the range that still gets
drawn.

### 6.3 CLAHE

The system includes Contrast Limited Adaptive Histogram Equalization (CLAHE) to improve visual interpretability in scenes with pronounced spatial contrast variations.

### 6.4 True Color composition

The `truecolor` mode generates a natural-color image from three ABI
channels: C01 (0.47 µm, blue), C02 (0.64 µm, red), and C03 (0.865 µm,
near-infrared). Since ABI has no native green channel, one is synthesized
via the linear combination:

$$G = 0.465 \cdot B + 0.465 \cdot R + 0.07 \cdot NIR$$

These coefficients reproduce those used by geo2grid/satpy (Bah et al.,
2018) and provide a perceptually balanced green.

**Piecewise stretch (`--stretch`).** The corrected reflectance is mapped
to digital levels via a piecewise stretch that selectively expands dark
tones and compresses bright ones, improving tonal differentiation in
scenes with compressed dynamic range. The curve is equivalent to the one
used by geo2grid.

### 6.5 Performance

Implemented in C11 (ISO/IEC 9899:2011) with OpenMP parallelization, HPSATVIEWS prioritizes high performance, efficient memory use, and scalability on multi-core systems.

I/O is optimized on all builds, and on a full-disk scene it is what dominates the
wall time once the compute is on the GPU.

**Reading.** NetCDF variables are read by pulling the raw HDF5 chunks and
decompressing them in parallel with libdeflate, rather than going through HDF5's
single-threaded filter pipeline. Two further refinements matter at full-disk
scale: the chunk index is walked **once** with `H5Dchunk_iter` (HDF5 ≥ 1.14)
instead of one lookup per chunk — the per-call lookup makes the total cost grow
quadratically with the chunk count, which on a 0.5 km band (9216 chunks) meant
0.68 s of pure index walking — and the chunk bytes are then read with parallel
`pread`, using the file offsets that same index walk provides, which sidesteps
HDF5's global lock. Older HDF5 keeps the per-chunk path, which is slower but
correct.

**Writing.** GeoTIFF output is written multi-threaded and, by default, as a fast
tiled file **without** the Cloud-Optimized overview pyramid — that pyramid is
~90% of the GeoTIFF write cost and is wasted work when the file is an
intermediate that gets cropped or reprocessed downstream. Pass `--cog` to emit a
full Cloud Optimized GeoTIFF when the GeoTIFF is the final product. The in-memory
GDAL dataset wraps the existing interleaved pixel buffer instead of copying it
into per-band planes, which removes both a full-size allocation and a
cache-hostile de-interleave pass.

**Prefer GeoTIFF for large scenes.** PNG output uses a fast compression/filter
setting tuned for high-entropy satellite imagery, but libpng still compresses on
a single thread (~90 MB/s measured). On a full-disk render that makes PNG writing
roughly 10× more expensive than the equivalent GeoTIFF — 2.4 s versus 0.22 s in
the measurements below. Use `-t`/`.tif` for anything full-disk; PNG is fine for
smaller sectors.

### 6.6 GPU acceleration (CUDA)

An optional CUDA backend offloads the heaviest per-pixel stages to an NVIDIA
GPU. It is **opt-in and non-invasive**: the default build needs no CUDA toolkit
and the OpenMP/CPU path remains the reference implementation. Build with
`make CUDA=1 CUDA_ARCH=sm_XX` and select it at run time with `--cuda`.

`--cuda` reports the device it selected (`CUDA device 0: NVIDIA A30 (sm_80,
56 SMs, 23928/24163 MiB free)`) — worth keeping in the logs on a shared server —
and fails fast, before any I/O, if no GPU is usable or the binary was built for a
different `CUDA_ARCH` than the GPU present. See
[`docs/cuda-support/DEPLOYMENT.md`](docs/cuda-support/DEPLOYMENT.md).

The design is **device-resident**: each channel is uploaded once and the whole
composition is chained on the GPU — lat/lon navigation, viewing geometry,
Rayleigh LUT correction, synthetic green, piecewise stretch, the RGB compose and,
for `daynite`, the nocturnal pseudocolour, the day/night mask and the blend. The
composed image also stays on the device to feed the reprojection, so a full
`daynite -G` render moves the four input channels in and one image out, with no
intermediate round trips. Ratio sharpening (`--sharpen`) runs on the GPU too,
fused into a single kernel that recomputes each 2×2 block mean in place instead
of materializing the intermediate mean and ratio arrays the CPU builds. City
lights (`--citylights`) are uploaded as the background of the nocturnal
pseudocolour, so `daynite -l` stays on the device as well. Options without a GPU
kernel (`--ray-analytic`, the other RGB modes) compose on the CPU; the viewing
geometry and the reprojection still run on the GPU, which is most of their cost
— a full-disk `airmass -B` goes from 4.9 s to 3.1 s on that alone.

Worth checking when a configuration seems slower than expected: `--cuda` logs
`this RGB composite has no GPU kernel and runs on the CPU` whenever an option
takes the composite out of the accelerated gate, and `--timing-csv` records
such a run as `path=mixed` rather than `gpu`. Until this release `--sharpen`
did exactly that, which silently turned every geo2grid comparison — sharpening
is required to match its product — into a CPU measurement.

#### Results

Measured with `reproduction/bench_server.sh`, which builds and times both modes
from the same source revision on the target host: GOES-19 full-disk L1b,
`truecolor --rayleigh`, default tiled GeoTIFF, NVIDIA A30 (sm_80) with a
64-thread Xeon. Times are for the whole process, so they include start-up and
CUDA context creation.

| Build | Wall time |
|---|---:|
| CPU (OpenMP, no CUDA) | 2.53 s |
| CUDA | **1.17 s** |
| | **2.16×** |

Measuring both builds from the same revision matters more than it may look. Over
this development cycle the CPU build alone went from 3.76 s to 2.53 s, purely
from the I/O work of §6.5, which benefits both. Quoting the older CPU figure
against the current CUDA one would have shown 3.21× instead of 2.16× — a 49%
overstatement — and credited the GPU with a
second of work it did not do.

`daynite -G` is the other operational product; on the same host it renders in
0.91 s under `--cuda` (measured from log timestamps, so excluding the ~0.2 s of
process start-up included above).

**Per-stage** (the compute the GPU replaces, full disk):

| Stage | CPU (OpenMP) | CUDA |
|---|---:|---:|
| Viewing geometry (solar + satellite + azimuth) | 1.06 s | 0.037 s |
| lat/lon navigation grid | 0.146 s | 0.013 s |
| Rayleigh LUT correction (per channel) | 0.11 s | 0.005 s |
| Nocturnal pseudocolour (`daynite`) | 0.089 s | 0.012 s |
| Day/night mask (`daynite`) | 0.058 s | 0.004 s |
| Reprojection to lat/lon (`-G`/`-B`) | 0.28 s | 0.074 s |

Two caveats worth stating plainly:

- **These numbers do not transfer between machines.** On a Tesla T4, whose
  double-precision throughput is 1/32 of single, the GPU used to lose to the
  64-thread CPU of the same server, because the viewing geometry and the
  reprojection ran in double. Since 1.2.0 both run in single precision (the
  reprojection redoes in double only the pixels whose decision sits on a
  threshold), and on that server a full-disk `daynite -l --ir-overlay -B` goes
  from 2.51 s on the CPU to 2.07 s on the T4; lighter products roughly tie,
  because creating the CUDA context costs 0.2–0.3 s per process. The A30 (1/2)
  is a different story. Re-measure on the target host before enabling `--cuda`
  in production; `reproduction/bench_server.sh` does exactly that.
- **The remaining wall time is I/O, not arithmetic.** After the work above, a
  full-disk `daynite -G` spends roughly 38% reading the four channels and 31%
  encoding the GeoTIFF, and under 20% computing. Further GPU work has little left
  to win.

#### Numerical equivalence

The CPU path is the reference. GPU output is verified against it by
`tests/test_cuda.sh` (10 cases, run with `CUDA=1 tests/run_all_tests.sh`), and
differences stay at the level of floating-point rounding: identical output for
plain true colour and for the reprojection, and for the longest chain
(`daynite`) 903 differing pixels out of 12.8 M, all of them **±1 in the 8-bit
output** and none surviving a 2% tolerance. The sources are FMA contraction and
CUDA's maths library differing from glibc by 1–2 ULP. Threshold decisions that
would be visible if they disagreed — such as the day/night classification — match
exactly.

#### Escape hatches

Each optimisation above can be switched off at run time, which is how you tell
whether it pays on a given host without rebuilding:

| Variable | Forces |
|---|---|
| `HPSV_NO_PINNED_UPLOAD=1` | pageable H2D instead of pinning the host buffer |
| `HPSV_NO_DEVICE_HANDOFF=1` | re-uploading the composite for the reprojection |
| `HPSV_NO_PREAD=1` | `H5Dread_chunk` instead of parallel `pread` |
| `HPSV_NO_MEM_ZEROCOPY=1` | copying pixels into the GDAL dataset |
| `HPSV_DISABLE_FAST_READ=1` | `nc_get_var` instead of the chunked reader |

Pinning is the one most worth checking: registering a 470 MB buffer costs 0.010 s
on the A30 host but 0.048 s on a desktop RTX 5060 Ti, where it is a net loss.

---

## 7. Project status

HPSATVIEWS is under active development, functionally stable, with progressive expansion of capabilities and documentation.

**Future work:** support for more satellites, not just GOES. The optional CUDA
backend (§6.6) now covers the whole compute path for the operational products,
including reprojection, so the remaining wall time on a full-disk render is
dominated by reading NetCDF and encoding the output rather than by arithmetic.
GPU-side NetCDF decompression — so decoded data is born on the device — is the
main lever left, and is under consideration; the less common RGB modes still
compose on the CPU, though their reprojection runs on the GPU.

Want to contribute, report a problem, or get support? See
[CONTRIBUTING.md](CONTRIBUTING.md). This project follows the
[Code of Conduct](CODE_OF_CONDUCT.md) based on the Contributor Covenant.

---

## 8. References
- Bah, K., Schmit, T. J., Gerth, J., Cronce, M., otkin, J., & Li, J. (2018).
  GOES-16 Advanced Baseline Imager (ABI) True Color Imagery for Legacy and 
  Non-Traditional Applications. NOAA/CIMSS.
- Bodhaine, B. A., et al. (1999). "On Rayleigh optical depth 
  calculations." *Journal of Atmospheric and Oceanic Technology*, 16(11), 
  1854-1861.
- Bucholtz, A. (1995). Rayleigh-scattering calculations for the terrestrial 
  atmosphere. Applied Optics, 34(15), 2765-2773.
- Hansen, J. E., & Travis, L. D. (1974). Light scattering in planetary 
  atmospheres. Space Science Reviews, 16(4), 527-610.
- Lira Chávez, J. (2010). Tratamiento digital de imágenes 
  multiespectrales (2a ed.). México, D. F.: Instituto de Geofísica, 
  Universidad Nacional Autónoma de México
- Miller, S. D., et al. (2012). "A sight for sore eyes: The return of 
  true color to geostationary satellites." *Bulletin of the American 
  Meteorological Society*, 93(10), 1803-1816.
- Pizer, S. M., et al. (1987). "Adaptive histogram equalization and its 
  variations." *Computer Vision, Graphics, and Image Processing*, 39(3), 
  355-368.
- PySpectral Atmospheric correction Look Up Tables. Available online: 
  https://doi.org/10.5281/zenodo.1205534 (accessed on 2 October 2025) 
- Scheirer, Ronald & Dybbroe, Adam & Raspaud, Martin. (2018). A General 
  Approach to Enhance Short Wave Satellite Imagery by Removing Background 
  Atmospheric Effects. Remote Sensing. 10. 10.3390/rs10040560.   
- Zuiderveld, K. (1994). Contrast Limited Adaptive Histogram 
  Equalization. In P. S. Heckbert (Ed.), Graphics Gems IV (pp. 474–485). 
  Academic Press.
  
---

## 9. How to cite

If HPSATVIEWS is useful in your research or software, please cite it.
Citation metadata (authors, ORCID, version, license) is maintained in
[CITATION.cff](CITATION.cff) — GitHub renders a "Cite this repository"
button from it on the repo's main page.

```bibtex
@software{aguilar_sierra_hpsatviews,
  author    = {Aguilar Sierra, Alejandro},
  title     = {hpsatviews: High Performance Satellite Views},
  version   = {1.3.0},
  year      = {2026},
  publisher = {Zenodo},
  doi       = {10.5281/zenodo.20817973},
  url       = {https://doi.org/10.5281/zenodo.20817973}
}
```

---

## 10. Author and license

```
Copyright (c) 2025-2026 Alejandro Aguilar Sierra (asierra@unam.mx)
Laboratorio Nacional de Observación de la Tierra, UNAM

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.
```

See the [LICENSE](LICENSE) file for details.

---

*HPSATVIEWS - High-performance visualization of satellite data*
