#!/bin/bash
# Si la GPU falla a media corrida, la imagen debe rehacerse en CPU y salir igual.
# falla_cuda.c hace fallar, una por una, cada reserva y cada kernel.
#
# Se salta igual que test_cuda.sh: sin soporte CUDA en el binario o sin GPU.
cd "$(dirname "$0")" || exit 1

C13=../sample_data/OR_ABI-L2-CMIPC-M6C13_G16_s20242201301171_e20242201303555_c20242201304066.nc
C01=../sample_data/OR_ABI-L2-CMIPC-M6C01_G16_s20242201301171_e20242201303543_c20242201304004.nc

skip() {
    if [ "${CUDA:-}" = 1 ]; then
        echo "FAIL: se pidió CUDA=1 pero la suite no puede correr: $1" >&2
        exit 1
    fi
    echo "SKIP: $1"
    exit 0
}

ldd ../bin/hpsv | grep -q cudart || skip "binario sin soporte CUDA (compila con 'make CUDA=1')."
nvidia-smi -L > /dev/null 2>&1 || skip "no se detecta GPU NVIDIA (nvidia-smi -L falla)."

D=$(mktemp -d)
trap 'rm -rf "$D"' EXIT
gcc -shared -fPIC falla_cuda.c -o "$D/falla.so" -ldl || exit 1
export OMP_NUM_THREADS=${OMP_NUM_THREADS:-2}

# una <falla.so> <dir> <FM=n|FK=n> <opciones de hpsv...>: una corrida con un fallo
una() {
    local so="$1" d="$2" falla="$3"; shift 3
    local x="$d/$falla"
    if ! env "$falla" LD_PRELOAD="$so" ../bin/hpsv "$@" --cuda -o "$x.png" > "$x.log" 2>&1 ||
       ! ./compare_image.sh "$x.png" "$d/cpu.png" 0.1 >> "$x.log" 2>&1; then
        echo "FAIL: $(basename "$d") con $falla"; tail -3 "$x.log"
        return 1
    fi
    rm -f "$x.png"
}
export -f una

# barre <nombre> <opciones de hpsv...>
barre() {
    local d="$D/$1" nombre="$1" m k malos=0; shift
    mkdir "$d"
    ../bin/hpsv "$@" -o "$d/cpu.png" > "$d/log" 2>&1 || { cat "$d/log"; return 1; }
    FC="$d/n" LD_PRELOAD="$D/falla.so" ../bin/hpsv "$@" --cuda -o "$d/x.png" > "$d/log" 2>&1
    read -r m k < "$d/n"
    if [ "${m:-0}" -lt 2 ] || [ "${k:-0}" -lt 1 ]; then
        echo "FAIL: $nombre no usó la GPU ($m reservas, $k kernels)"; return 1
    fi
    # Dos corridas a la vez por producto; el kernel 1 es la sonda de
    # cuda_report_device(): si falla, la corrida se detiene a propósito, porque
    # el binario no es para esa tarjeta.
    { seq -f "FM=%g" 1 "$m"; seq -f "FK=%g" 2 "$k"; } |
        xargs -P 2 -I{} bash -c 'una "$@"' _ "$D/falla.so" "$d" {} "$@" || malos=1
    [ $malos -eq 0 ] && echo "OK: $nombre aguanta el fallo de cada una de sus $m reservas y $k kernels"
    return $malos
}

# El recorte acorta la escritura; la composición corre sobre la escena entera.
CLIP=(-G -c "-107,23,-94,15")
barre gray        gray "$C13" -g 1.5 "${CLIP[@]}" & p1=$!
barre pseudocolor pseudocolor "$C13" -p saturacion.cpt "${CLIP[@]}" & p2=$!
barre truecolor   rgb "$C01" --mode truecolor --rayleigh --sharpen --stretch -g 1.2 "${CLIP[@]}" & p3=$!
barre daynite     rgb "$C01" --mode daynite -l --ir-overlay "${CLIP[@]}" & p4=$!
rc=0
for p in $p1 $p2 $p3 $p4; do wait "$p" || rc=1; done
exit $rc
