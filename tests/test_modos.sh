#!/bin/bash
# Lo que sample_data/ no trae: los modos RGB con otros canales, L1b y un disco
# completo. Se fabrica con copias de los CMI de muestra y se compara con un
# cálculo independiente, no con una referencia guardada.
cd "$(dirname "$0")" || exit 1

D=$(mktemp -d)
trap 'rm -rf "$D"' EXIT
MAL=0
H5=$(ldd ../bin/hpsv | grep -oE 'libhdf5(_serial)?\.so' | head -1 | sed 's/^lib//; s/\.so//')
gcc -std=gnu11 -O1 $(nc-config --cflags) corrompe_nc.c -o "$D/corrompe" -lnetcdf -l"${H5:-hdf5}" || exit 1

# fabrica <canal de origen> <canal nuevo> <carpeta> <l2|l1b>
fabrica() {
    local de a
    de=$(ls ../sample_data/*M6C"$1"_G16_s20242201301171*) || exit 1
    a="$3/$(basename "$de" | sed "s/M6C$1/M6C$2/")"
    [ "$4" = l1b ] && a=${a/L2-CMIPC/L1b-RadC}
    mkdir -p "$3"; cp "$de" "$a"; chmod u+w "$a"
    if [ "$1" != "$2" ]; then "$D/corrompe" "$a" "canal_$2" || exit 1; fi
    if [ "$4" = l1b ]; then "$D/corrompe" "$a" l1b || exit 1; fi
}

# prueba <carpeta> <receta> <opciones de hpsv...>
prueba() {
    local c="$1" r="$2"; shift 2
    if ../bin/hpsv "$@" -o "$D/s.png" > "$D/log" 2>&1 && python3 verifica_modos.py "$c" "$r" "$D/s.png"
    then echo "OK: $(basename "$c") $r"
    else echo "FAIL: $(basename "$c") $r"; tail -3 "$D/log"; MAL=1; fi
}

for n in l2 l1b; do
    c="$D/$n"
    for k in 02:02 03:05 13:13 11:11 14:14 15:15 11:07 15:08 14:09 13:10 14:12 01:01; do
        fabrica ${k%:*} ${k#*:} "$c" $n
    done
    ancla=$(ls "$c"/*M6C13_*)
    # En L1b, las radiancias fabricadas saturan un plano de ash y de so2.
    modos="airmass severestorm"; [ $n = l2 ] && modos="ash so2 $modos"
    for modo in $modos; do prueba "$c" $modo rgb -m $modo "$ancla"; done
    prueba "$c" gray gray --minmax 180,320 "$ancla"
    prueba "$c" gray_c01 gray --minmax 0,1 -s -2 "$(ls "$c"/*M6C01_*)"
done

# Disco completo: posición de cada píxel contra PROJ y huella contra los datos.
d=$(ls "$D"/l2/*M6C13_*)
"$D/corrompe" "$d" disco || exit 1
if ../bin/hpsv gray "$d" -o "$D/fija.tif" > "$D/log" 2>&1 &&
   ../bin/hpsv gray "$d" -G -o "$D/geo.tif" > "$D/log" 2>&1 &&
   ../bin/hpsv gray "$d" -G -c "-170 70 -40 -20" -o "$D/geoc.tif" > "$D/log" 2>&1 &&
   python3 -I verifica_reproyeccion.py "$D/fija.tif" "$D/geo.tif" "$D/geoc.tif" &&
   ../bin/hpsv gray "$d" -G -a -j -o "$D/huella.tif" > "$D/log" 2>&1 &&
   python3 verifica_huella.py "$D"/hpsv_G16_*.json "$D/huella.tif"
then echo "OK: disco completo"
else echo "FAIL: disco completo"; tail -3 "$D/log"; MAL=1; fi
exit $MAL
