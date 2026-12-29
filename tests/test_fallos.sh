#!/bin/bash
# Una corrida que no produce lo que se pidió tiene que salir con código != 0.
cd "$(dirname "$0")" || exit 1

SD=../sample_data
C13=$(ls $SD/OR_ABI-L2-CMIPC-M6C13_G16_s20242201301171_*.nc)
C01=$(ls $SD/OR_ABI-L2-CMIPC-M6C01_G16_s20242201301171_*.nc)
D=$(mktemp -d)
trap 'rm -rf "$D"' EXIT
MAL=0

# falla <descripción> <comando...>: exige código != 0 y que no sea una señal.
falla() {
    local desc="$1"; shift
    "$@" > "$D/log" 2>&1
    local rc=$?
    if [ $rc -eq 0 ] || [ $rc -ge 126 ]; then
        echo "FAIL: $desc (código $rc)"; MAL=1
    elif ! grep -q ERROR "$D/log"; then
        echo "FAIL: $desc: falló sin decir por qué"; MAL=1
    else
        echo "OK: $desc"
    fi
}

# Archivo truncado a la mitad: con SIGXFSZ ignorada, write() devuelve EFBIG.
lleno() { ( trap '' XFSZ; ulimit -f 64; exec "$@" ); }

for cmd in "gray $C13" "pseudocolor $C13" "pseudocolor $C13 -a" "gray $C13 -G" "rgb $C01 --mode truecolor" "rgb $C13 --mode night -B"; do
    corto=${cmd//$SD\/OR_ABI-L2-CMIPC-M6/}; corto=${corto//_G16*.nc/}
    for ext in png tif; do
        falla "$corto, directorio inexistente (.$ext)" ../bin/hpsv $cmd -o "$D/no/existe/x.$ext"
        falla "$corto, disco lleno (.$ext)" lleno ../bin/hpsv $cmd -o "$D/lleno.$ext"
    done
done
falla "PNG a /dev/full" ../bin/hpsv gray "$C13" -o /dev/full

# El Item STAC también cuenta como salida.
mkdir "$D/stac"
../bin/hpsv gray "$C13" -j -o "$D/stac/x.png" > /dev/null 2>&1 || { echo "FAIL: gray -j"; MAL=1; }
item=$(ls "$D"/stac/*.json)
ln -sf /dev/full "$item"
falla "Item STAC sin espacio" ../bin/hpsv gray "$C13" -j -o "$D/stac/x.png"

# Recortes que no se pueden cumplir. La escena es CONUS.
for cmd in "gray $C13" "gray $C13 -G" "rgb $C01 --mode truecolor" "rgb $C01 --mode truecolor -G"; do
    corto=${cmd//$SD\/OR_ABI-L2-CMIPC-M6/}; corto=${corto//_G16*.nc/}
    falla "$corto, clave de recorte inexistente" ../bin/hpsv $cmd -c no_existe_xyz -o "$D/clip.png"
    falla "$corto, recorte fuera de la escena" ../bin/hpsv $cmd -c "20,-30,30,-40" -o "$D/clip.png"
    [ -e "$D/clip.png" ] && { echo "FAIL: $corto escribió una imagen con un recorte inválido"; MAL=1; rm "$D/clip.png"; }
done
falla "recorte con esquinas al revés" ../bin/hpsv gray "$C13" -c "-90,25,-100,15" -o "$D/clip.png"

# Y el control: un recorte que sobresale de la escena sigue siendo válido.
if ../bin/hpsv gray "$C13" -c "-100,25,-90,10" -o "$D/bien.png" > "$D/log" 2>&1 && [ -s "$D/bien.png" ]; then
    echo "OK: recorte válido"
else
    echo "FAIL: recorte válido"; cat "$D/log"; MAL=1
fi

[ $MAL -eq 0 ] && echo "OK: todos los fallos se reportan"
exit $MAL
