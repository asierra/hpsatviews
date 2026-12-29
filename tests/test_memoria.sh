#!/bin/bash
# Entradas que desbordaban un búfer: atributos largos, tipos inesperados y chunks
# cortos. Con un binario de -fsanitize=address prueba bastante más.
cd "$(dirname "$0")" || exit 1

C13=../sample_data/OR_ABI-L2-CMIPC-M6C13_G16_s20242201301171_e20242201303555_c20242201304066.nc
D=$(mktemp -d)
trap 'rm -rf "$D"' EXIT
MAL=0
mal() { echo "FAIL: $1"; tail -3 "$D/log"; MAL=1; }

# El mismo HDF5 que usa hpsv: el nombre cambia entre Debian y RHEL.
H5=$(ldd ../bin/hpsv | grep -oE 'libhdf5(_serial)?\.so' | head -1 | sed 's/^lib//; s/\.so//')
gcc -std=gnu11 -O1 $(nc-config --cflags) corrompe_nc.c -o "$D/corrompe" -lnetcdf -l"${H5:-hdf5}" || exit 1

../bin/hpsv gray "$C13" -G -o "$D/ref.png" > "$D/log" 2>&1 || { mal "referencia"; exit 1; }

# caso <nombre> <igual|error>
caso() {
    local f; f="$D/$1/$(basename "$C13")"
    mkdir "$D/$1"; cp "$C13" "$f"; chmod u+w "$f"
    "$D/corrompe" "$f" "$1" > "$D/log" 2>&1 || { mal "$1: no se pudo preparar el archivo"; return; }
    ../bin/hpsv gray "$f" -G -o "$D/$1.png" > "$D/log" 2>&1
    local rc=$?
    if [ "$2" = igual ]; then
        if [ $rc -ne 0 ] || ! cmp -s "$D/$1.png" "$D/ref.png"; then mal "$1: la imagen debía ser la misma (código $rc)"; return; fi
    elif [ $rc -ne 1 ] || ! grep -q ERROR "$D/log"; then
        mal "$1: debía terminar con un error (código $rc)"; return
    fi
    echo "OK: $1"
}
caso sweep igual
caso res igual
caso chunk_crudo igual
caso flotante error
caso dims error
caso escala error
caso chunk_corto error
exit $MAL
