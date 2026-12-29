#!/bin/bash
# Lectura de _Unsigned. reempaca_cmi.c cambia los conteos y el empaque de una
# copia de C13 sin cambiar los valores físicos: la imagen debe ser la misma.
set -e

C13=../sample_data/OR_ABI-L2-CMIPC-M6C13_G16_s20242201301171_e20242201303555_c20242201304066.nc
DIR=$(mktemp -d)
trap 'rm -rf "$DIR"' EXIT
CFLAGS_NC=$(nc-config --cflags 2>/dev/null || true)
LIBS_NC=$(nc-config --libs 2>/dev/null || echo -lnetcdf)
gcc -std=c11 -O1 $CFLAGS_NC reempaca_cmi.c -o "$DIR/reempaca" $LIBS_NC

../bin/hpsv gray "$C13" -o unsigned_ref.png
for caso in sin_signo con_signo; do
    mkdir "$DIR/$caso"
    copia="$DIR/$caso/$(basename "$C13")"
    cp "$C13" "$copia"
    chmod u+w "$copia"
    "$DIR/reempaca" "$copia" $caso
    ../bin/hpsv gray "$copia" -o unsigned_$caso.png
    ./compare_image.sh unsigned_$caso.png unsigned_ref.png
done

# x16 con la escala entre 16 es exacto en float: aquí se exigen bytes idénticos.
cmp unsigned_sin_signo.png unsigned_ref.png
echo "OK: _Unsigned se respeta en L2 de NOAA y se ignora donde valid_range lo contradice"
