#!/bin/bash
set -e

# Clean previous data
#rm *.png

# Gray channel to compare
../bin/hpsv gray -v ../sample_data/OR_ABI-L2-CMIPC-M6C13_G16_s20242201301171_e20242201303555_c20242201304066.nc --expr "C13-C15"

# Internal pseudocolor (sin -p: usa la paleta interna por defecto, rainbow)
../bin/hpsv pseudocolor -v -s -4 ../sample_data/OR_ABI-L2-CMIPC-M6C13_G16_s20242201301171_e20242201303555_c20242201304066.nc -o pseudo_out.png
./compare_image.sh pseudo_out.png expected_output/ref_pseudo.png

# Internal pseudocolor inverted
../bin/hpsv pseudocolor -v -i ../sample_data/OR_ABI-L2-CMIPC-M6C13_G16_s20242201301171_e20242201303555_c20242201304066.nc

# Using palette file (paleta discreta de fase de nube)
../bin/hpsv pseudocolor -v -s -4 -p ../assets/phase.cpt ../sample_data/OR_ABI-L2-CMIPC-M6C13_G16_s20242201301171_e20242201303555_c20242201304066.nc -o pseudo_phase_out.png
./compare_image.sh pseudo_phase_out.png expected_output/ref_pseudo_phase.png

# Un dato saturado no es un dato ausente: con una paleta con color N, el último
# índice es de NoData y lo que rebasa --minmax debe usar el anterior (color F).
# En saturacion.cpt solo N es negro, así que el número de píxeles negros debe ser el
# mismo con un rango que no satura nada que con uno que satura buena parte.
cuenta_color() {  # <imagen> <R,G,B>
    convert "$1" -alpha off -type TrueColor -depth 8 -format '%c' histogram:info:- |
        tr -d ' ' | awk -F: -v c="($2)" 'index($2, c) == 1 { n += $1 } END { print n + 0 }'
}
C13=../sample_data/OR_ABI-L2-CMIPC-M6C13_G16_s20242201301171_e20242201303555_c20242201304066.nc
../bin/hpsv pseudocolor -p saturacion.cpt --minmax 100,400 "$C13" -o pseudo_sin_saturar.png
nodata=$(cuenta_color pseudo_sin_saturar.png 0,0,0)
for inv in "" "-i"; do
    ../bin/hpsv pseudocolor -p saturacion.cpt --minmax 250,280 $inv "$C13" -o pseudo_saturado.png
    negros=$(cuenta_color pseudo_saturado.png 0,0,0)
    saturados=$(cuenta_color pseudo_saturado.png 127,0,0)
    if [ "$negros" -ne "$nodata" ] || [ "$saturados" -eq 0 ]; then
        echo "FAIL: saturación${inv:+ ($inv)}: $negros píxeles con color de NoData (deben ser $nodata), $saturados con el de saturación"
        exit 1
    fi
    echo "OK: saturación${inv:+ ($inv)}: $saturados píxeles saturados, $negros de NoData"
done

# La paleta interna no reserva índice para NoData: su último color es el del
# máximo, y no puede ser negro.
../bin/hpsv pseudocolor --minmax 250,280 "$C13" -o pseudo_rainbow_saturado.png
negros=$(cuenta_color pseudo_rainbow_saturado.png 0,0,0)
if [ "$negros" -ne 0 ]; then
    echo "FAIL: rainbow pinta de negro $negros píxeles saturados"
    exit 1
fi
echo "OK: rainbow no pinta de negro los valores saturados"

# NOTE: CTPC/ACTPC product tests require external data files (not in sample_data/)
# ../bin/hpsv pseudocolor -v ../sample_data/OR_ABI-L2-CTPC-M6_G16_...nc
# ../bin/hpsv pseudocolor -v -p ../assets/phase.cpt ../sample_data/OR_ABI-L2-ACTPC-M6_G16_...nc


