#ifndef HPSATVIEWS_HELP_EN_H
#define HPSATVIEWS_HELP_EN_H

/* =========================
 * General help
 * ========================= */
static const char *HPSATVIEWS_HELP =
"Usage: hpsv <command> <anchor> [options]\n"
"\n"
"The <anchor> netcdf file allows the path and timestamp of the required\n"
"bands to be inferred automatically.\n\n"
"Commands:\n"
"  rgb                Multichannel composites (True Color, AirMass, etc.).\n"
"  pseudocolor        Single channel image with color palette (CPT).\n"
"  gray               Grayscale image.\n"
"\n"
"Common Output and Geometry Options:\n"
"  -o, --out <f>       Output file. Accepts patterns (see below).\n"
"  -t, --geotiff       GeoTIFF output (default: PNG).\n"
"  -c, --clip <val>    Crop by key name or coordinates.\n"
"      --list-clips    List the predefined clip keys and exit.\n"
"  -G, --geographics   Reprojection to Lat/Lon.\n"
"  -B, --both          Save both the native and the reprojected image.\n"
"                      Appends '_geo' to the reprojected file name.\n"
"                      With -c, only the reprojected image is cropped.\n"
"      --nearest       Reproject with nearest neighbour, without interpolating\n"
"                      (default: bilinear for RGB and gray with -a).\n"
"  -f, --full-res      Use the native resolution of the finest channel as the\n"
"                      reference grid (multi-channel --expr; all rgb modes).\n"
"                      With -G/-B, no limit on the size of the output.\n"
"  -s, --scale <n>     Integer scale factor (negative reduces).\n"
"  -a, --alpha         Add alpha channel for no-data regions or threshold.\n"
"  -g, --gamma <val>   Gamma correction. In RGB mode accepts 3 semicolon-\n"
"                      separated values: v1;v2;v3 (R;G;B channels).\n"
"  -h, --histo         Global histogram equalization. If contrast is\n"
"                      oversaturated, use CLAHE instead.\n"
"  --clahe             Adaptive histogram equalization (CLAHE) with\n"
"                      default parameters (8,8,4.0).\n"
"  --clahe-params <p>  Implies CLAHE with params: tiles_x,tiles_y,clip_limit.\n"
"  -j, --json          Write a STAC Item describing the output, beside it.\n"
"  --stac-collection <id>  Collection the Item belongs to. Optional: without\n"
"                      it the Item carries no collection and the catalogue\n"
"                      assigns one on ingest.\n"
"  --cog               For GeoTIFF output, build a full Cloud Optimized GeoTIFF\n"
"                      (with overviews). Default is a fast tiled GeoTIFF without\n"
"                      them — better when the file is cropped/processed further.\n"
#ifdef HPSV_CUDA
"  --cuda              Use GPU (CUDA) kernels: true color (incl. Rayleigh), gray\n"
"                      and pseudocolor. Falls back to CPU for unsupported modes.\n"
#endif
"  --timing-csv FILE   Append one row per run with per-stage times to FILE\n"
"                      (created with a header; safe for concurrent runs).\n"
"  -v, --verbose       Enable detailed diagnostic messages (DEBUG level).\n"
"\n"
"Patterns for --out and Automatic Naming:\n"
"  If -o is omitted, the name follows: hpsv_{SAT}[_{SECTOR}]_{TS}_{CH}[_{OPS}].{EXT}\n"
"  Available patterns:\n"
"    {SAT}    Satellite (G16, G19)       {CH}     Channel or band (C01, C02, etc.)\n"
"    {SECTOR} Sector (fd, conus, m1, m2) {TS}     Instant (YYYYJJJhhmm)\n"
"    {YYYY} year  {MM} month  {DD} day  {hh} hour  {mm} min  {ss} sec  {JJJ} doy\n"
"    {OPS}  Operations performed (-h, --clahe, -s, -G)\n"
"    {PROD} Short mode name (e.g. truecolor, ash); overridden by --name\n"
"\n"
"Example:\n"
"  hpsv pseudo file.nc -o \"{SAT}_{CLIP}.png\" -c mexico\n"
"  -> G16_mexico.png\n"
"\n"
"Band Algebra (linear combination of bands):\n"
"  --expr <f>      Sum and difference of terms \"a*CH1+b*CH2...\".\n"
"                  Supports: +, -, numeric constants, and bands (C01-C16).\n"
"                  Ex: \"2.0*C13-C15-200\".\n"
"  --minmax <m>    Optional range [min,max] to adjust contrast.\n\n"
"Use 'hpsv help <command>' for command-specific help.\n";


/* =========================
 * Command help: rgb
 * ========================= */
static const char *HPSATVIEWS_HELP_RGB =
"Usage: hpsv rgb <anchor> [options]\n"
"\n"
"Modes (--mode):\n"
"  daynite (def), truecolor, night, airmass, ash, severestorm, so2, custom.\n"
"\n"
"General RGB Options:\n"
"  --rayleigh      Atmospheric correction (for truecolor/daynite).\n"
"  --ray-analytic  Use analytic Rayleigh correction (instead of LUTs).\n"
"  --stretch       Piecewise linear contrast stretch (shadow boost).\n"
"  --sharpen       Ratio sharpening (truecolor/daynite).\n"
"  -f, --full-res  Use native resolution of the finest channel.\n"
"  -T, --cloud-temp <K> Classify pixels colder than this temperature (Kelvin) as\n"
"                  night, regardless of solar geometry (daynite mode only).\n"
"                  0 = disabled (default). Typical value: 230.\n"
"  --ir-overlay    Overlay the IR palette on the day side of daynite, so cold\n"
"                  cloud tops show over true color instead of replacing it.\n"
"  --ir-range <T1,T2> Overlay ramp in Kelvin: pure IR below T1, untouched true\n"
"                  color above T2 (default: 220,240). Requires --ir-overlay.\n"
"  -l, --citylights City lights background image (night/daynite mode).\n"
"  -N, --name <label> Descriptive product name written to the JSON and GeoTIFF\n"
"                  metadata as 'product'. Also available as {PROD} in -o patterns.\n"
"                  Accepts 'short:Long description' to set them independently\n"
"                  (e.g. 'ndvi:Vegetation Index (C05-C04/C05+C04)').\n"
"                  Useful with --mode custom to give the composite a meaningful name.\n"
"\n"
"Custom mode uses band algebra for each channel. The options --expr and\n"
"minmax are required but components must be separated by semicolons (;).\n"
"Ex: \"C13-C14; C13; -1.0*C15 + 300\".\n";


/* =========================
 * Command help: pseudocolor
 * ========================= */
static const char *HPSATVIEWS_HELP_PSEUDOCOLOR =
"Usage: hpsv pseudocolor <anchor> [options]\n"
"\n"
"Generates an image applying a color palette (CPT).\n"
"\n"
"Options:\n"
"  -p, --cpt <f>   Palette file .cpt (or internal name).\n"
"  -i, --invert    Invert palette order.\n";


/* =========================
 * Command help: gray
 * ========================= */
static const char *HPSATVIEWS_HELP_GRAY =
"Usage: hpsv gray <anchor> [options]\n"
"\n"
"Generates a grayscale image.\n"
"\n"
"Options:\n"
"  -i, --invert    Invert scale (White <-> Black).\n";

#endif /* HPSATVIEWS_HELP_EN_H */
