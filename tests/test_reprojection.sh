#!/bin/bash
set -e

# Reproyección fixed-grid -> geográficas (-G). Cubre la regresión donde las
# esquinas fuera del disco visible se llenaban con 0 en vez de NonData
# (ver commit "Corregido bug que ponia 0 en lugar de NonData en las esquinas...").

check_corner_pixel() {
    local file="$1" expected="$2"
    local actual
    actual=$(identify -format "%[pixel:p{0,0}]" "$file")
    if [ "$actual" != "$expected" ]; then
        echo "FAIL: esquina (0,0) de $file = '$actual', esperado '$expected'" >&2
        exit 1
    fi
    echo "OK: esquina (0,0) de $file = $actual"
}

# Gray con alpha: la esquina debe ser transparente (graya(0,0)), no negro opaco.
../bin/hpsv gray -v -s -4 -G -a ../sample_data/OR_ABI-L2-CMIPC-M6C01_G16_s20242201301171_e20242201303543_c20242201304004.nc -o gray_geo_alpha_out.png
./compare_image.sh gray_geo_alpha_out.png expected_output/ref_gray_geo_alpha.png
check_corner_pixel gray_geo_alpha_out.png "graya(0,0)"

# Pseudocolor con paleta que define color 'N' (NonData): la esquina debe usar
# ese color reservado, no el índice 0 de la paleta.
../bin/hpsv pseudocolor -v -s -4 -G -p ../assets/phase.cpt ../sample_data/OR_ABI-L2-CMIPC-M6C13_G16_s20242201301171_e20242201303555_c20242201304066.nc -o pseudo_geo_phase_out.png
./compare_image.sh pseudo_geo_phase_out.png expected_output/ref_pseudo_geo_phase.png
check_corner_pixel pseudo_geo_phase_out.png "srgb(255,0,0)"

# --nearest: la reproyección toma el píxel de origen más cercano también con
# varias bandas. Se prueba como propiedad exacta, sin imagen de referencia: cada
# color de la RGB reproyectada tiene que existir en la misma RGB sin reproyectar
# (mismo recorte). Sin --nearest el bilineal crea colores nuevos; se comprueba
# también, para que la prueba distinga los dos caminos.
C13_ANCHOR=../sample_data/OR_ABI-L2-CMIPC-M6C13_G16_s20242201301171_e20242201303555_c20242201304066.nc
CLIP_MX="-100 25 -85 15"
colores() { convert "$1" -alpha off -unique-colors txt:- | tail -n +2 | awk '{print $3}' | sort -u; }
../bin/hpsv rgb -v "$C13_ANCHOR" -m ash -c "$CLIP_MX" -o ash_nat_out.png
../bin/hpsv rgb -v "$C13_ANCHOR" -m ash -c "$CLIP_MX" -G -o ash_geo_bil_out.png
../bin/hpsv rgb -v "$C13_ANCHOR" -m ash -c "$CLIP_MX" -G --nearest -o ash_geo_nn_out.png
colores ash_nat_out.png > ash_nat_colores.txt
nuevos_nn=$(colores ash_geo_nn_out.png | comm -23 - ash_nat_colores.txt | wc -l)
nuevos_bil=$(colores ash_geo_bil_out.png | comm -23 - ash_nat_colores.txt | wc -l)
if [ "$nuevos_nn" -ne 0 ]; then
    echo "FAIL: --nearest dejó $nuevos_nn colores que no están en la imagen sin reproyectar" >&2
    exit 1
fi
if [ "$nuevos_bil" -eq 0 ]; then
    echo "FAIL: sin --nearest no apareció ningún color nuevo; la prueba ya no distingue los caminos" >&2
    exit 1
fi
rm -f ash_nat_colores.txt
echo "OK: --nearest sin colores nuevos (el bilineal crea $nuevos_bil)"

# gray con -a tiene dos bandas (valor y alfa) y por omisión pasa a bilineal; con
# --nearest sus valores tienen que ser los mismos que sin -a (una banda, que ya
# era vecino más cercano).
../bin/hpsv gray -v "$C13_ANCHOR" -c "$CLIP_MX" -G -o gray_geo_nn_out.png
../bin/hpsv gray -v "$C13_ANCHOR" -c "$CLIP_MX" -G -a --nearest -o gray_geo_alpha_nn_out.png
convert gray_geo_alpha_nn_out.png -alpha off gray_geo_alpha_nn_valor.png
ae=$(compare -metric AE gray_geo_nn_out.png gray_geo_alpha_nn_valor.png null: 2>&1 || true)
if [ "$ae" != "0" ]; then
    echo "FAIL: gray -a --nearest difiere de gray sin -a en $ae píxeles" >&2
    exit 1
fi
echo "OK: gray -a --nearest conserva los valores de gray sin -a"

# Georreferencia contra PROJ: cada píxel de salida lleva el valor del píxel de
# origen que hay en sus coordenadas. Una imagen de referencia no basta: medio
# píxel de corrimiento apenas rebasa la tolerancia de compare_image.sh.
../bin/hpsv gray "$C13_ANCHOR" -o reproj_fija.tif
../bin/hpsv gray "$C13_ANCHOR" -G -o reproj_geo.tif
python3 -I verifica_reproyeccion.py reproj_fija.tif reproj_geo.tif

# Recorte que rebasa la escena por el sur: la salida cubre el recorte completo
# y lo que la escena no alcanza queda NoData. Antes se acotaba a la escena y se
# etiquetaba con el recorte, 4.8° de error a media imagen.
CLIP_FUERA="-100 30 -85 5"
../bin/hpsv gray "$C13_ANCHOR" -G -c "$CLIP_FUERA" -o reproj_geo_fuera.tif
python3 -I verifica_reproyeccion.py reproj_fija.tif reproj_geo_fuera.tif
../bin/hpsv rgb "$C13_ANCHOR" -m ash -o reproj_ash_fija.tif
../bin/hpsv rgb "$C13_ANCHOR" -m ash -G --nearest -c "$CLIP_FUERA" -o reproj_ash_geo_fuera.tif
python3 -I verifica_reproyeccion.py reproj_ash_fija.tif reproj_ash_geo_fuera.tif

# El recorte en rejilla fija, contra una búsqueda exhaustiva del píxel más cercano.
gcc -std=gnu11 -O2 -fopenmp -I../include recorte_exacto.c ../src/reprojection.c ../src/datanc.c \
    ../src/image.c ../src/logger.c -o recorte_exacto.out -lm
./recorte_exacto.out
rm -f recorte_exacto.out

# Una salida demasiado grande pierde la misma resolución en los dos ejes, y avisa.
C02=$(ls ../sample_data/*M6C02_G16_s20242201301171*)
../bin/hpsv gray "$C02" -G -o tope_out.tif > tope_out.log 2>&1
grep -q "WARN.*reduced to" tope_out.log || { echo "FAIL: redujo la resolución sin avisar"; exit 1; }
python3 - <<'TOPE'
from osgeo import gdal
gdal.UseExceptions()
d = gdal.Open("tope_out.tif"); g = d.GetGeoTransform(); n = d.RasterXSize * d.RasterYSize
if abs(g[1] / -g[5] - 1) > 1e-3 or not 0.99e8 < n <= 1e8:
    raise SystemExit("FAIL: %dx%d, pixel de %g x %g grados" % (d.RasterXSize, d.RasterYSize, g[1], -g[5]))
print("OK: %dx%d con pixeles cuadrados" % (d.RasterXSize, d.RasterYSize))
TOPE
# Con -f conserva la resolución nativa (0.5 km), sin aviso.
../bin/hpsv gray "$C02" -G -f -s -4 -o tope_out.png > tope_out.log 2>&1
if grep -q "WARN" tope_out.log || ! grep -q -- "-> 21953x9358" tope_out.log; then
    echo "FAIL: -f no conservó la resolución nativa"; tail -3 tope_out.log; exit 1
fi
echo "OK: -f quita el tope"
rm -f tope_out.tif tope_out.png tope_out.log

# -B -c: el recorte es de la vista geográfica; la rejilla fija sale completa.
# Igual en los tres comandos: hasta la 1.2.0 gray y pseudocolor recortaban las dos.
for cmd in "gray" "pseudocolor" "rgb -m ash"; do
    n=${cmd%% *}
    ../bin/hpsv $cmd "$C13_ANCHOR" -o both_fija_$n.png
    ../bin/hpsv $cmd "$C13_ANCHOR" -G -c "$CLIP_MX" -o both_ref_$n.png
    ../bin/hpsv $cmd "$C13_ANCHOR" -B -c "$CLIP_MX" -o both_$n.png
    if ! cmp both_$n.png both_fija_$n.png || ! cmp both_${n}_geo.png both_ref_$n.png; then
        echo "FAIL: $n -B -c: la fija debe salir completa y la geográfica recortada" >&2
        exit 1
    fi
    echo "OK: $n -B -c recorta solo la geográfica"
done
