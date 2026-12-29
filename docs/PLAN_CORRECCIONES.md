# Plan de correcciones de la auditoría

Auditoría del 2026-12-29 sobre el commit `3710a86` (1.2.0). Aplicado hasta
ahora: H03 (fase 0), H01 y H02 (fase 1), H07,
H11 y H24 (fase 2).

## Reglas de trabajo

- Un commit por corrección; primero la prueba que falla, después el arreglo.
- Tras cada fase: `tests/run_all_tests.sh` y, con GPU,
  `CUDA=1 CUDA_ARCH=sm_XX tests/run_all_tests.sh`.
- Si se toca un kernel de CPU, se toca también el de `src/cuda/`.
- Las líneas citadas son las de `3710a86`.

## Material de apoyo

En `/home/aguilars/lanot/tmp/auditoria_hpsv/` (fuera del repositorio):

| Archivo | Uso |
|---|---|
| `parches_auditoria.patch` | H01, H02, H03, H05 y H06, probados en CPU y GPU. `git apply --check` lo acepta sobre `3710a86`. Separar en commits |
| `verifica_reproyeccion.py` | `python3 -I verifica_reproyeccion.py fijo.tif geo.tif`: compara contra PROJ. Lo correcto es 100 % en «pixel salida +0.5 floor». Los GeoTIFF deben ser `gray` y venir de la misma escena. Solo muestrea el 60 % superior de la imagen |
| `genera_nc_corruptos.py` | Crea, desde un C13 de `sample_data/`, los NetCDF que disparan H08 y H09. Escribe en el directorio actual |
| `falla_cuda.c` | `gcc -shared -fPIC falla_cuda.c -o falla_cuda.so -ldl`; con `LD_PRELOAD`, `FM=n` hace fallar el n-ésimo `cudaMalloc` y `FK=n` el n-ésimo kernel |

## Decisiones pendientes

- [x] **Reproyecciones ya generadas.** No se avisa: hoy no se reproyecta CONUS y
      el medio píxel no se nota a la vista. Basta una línea en el `CHANGELOG`
      para quien mida sobre los GeoTIFF.
- [ ] **AOD ya generados.** Qué periodo reprocesar (ver fase 0).
- [ ] **AOD de calidad baja.** Con H03 corregido, AOD >= 1 sale en rojo oscuro,
      igual que en Geo2Grid, pero casi todo es `DQF` = 2 (ver fase 0). Un filtro
      por `DQF` sería una opción nueva; no impide instalar.
- [ ] **Versión.** Las salidas cambian: versión nueva y nota en `CHANGELOG`.
- [ ] **Mediciones CPU/GPU.** H19 acelera la CPU y reduce la ventaja de CUDA en
      los modos con Rayleigh. Aplicarlo antes de medir más, o anotar la versión.

## Fase 0. H03, corrección aparte y urgente

Va primero porque afecta a producción: `crea_vistas_l2.sh` genera las vistas de
AOD con `aod550.cpt --minmax 0.0,1.0` (según notas, desde el 2026-08-05). No
toca la georreferencia, así que puede publicarse sola.

- [x] **H03 (crítico). Los valores saturados se pintan como NoData.**
  - Causa: `last_color` es a la vez el máximo y el índice reservado
    (`gray.c:55`, `gray_cuda.cu:63`). En `palette.c`, `rainbow` termina en negro.
  - Evidencia: `aod550.cpt --minmax 0.0,1.0`, 17 % de los píxeles válidos negros
    en una escena de AOD de 2024.
  - Prueba: AOD >= 1 usa el índice 254 y NoData el 255.
  - Alcance: ACHA, ACHT, CTP y LST autoescalan y solo pierden el valor máximo.
    ACTP es de tipo byte y sigue otra ruta (deducido del código).
  - Parche: solo los cambios de `gray.c`, `gray_cuda.cu` y `palette.c` de
    `parches_auditoria.patch`.
  - Verificado en CPU y GPU, con salidas idénticas: dos AOD de disco completo
    de G19, el AOD de CONUS de 2024 y L1b C13 de disco completo. Solo cambian
    los píxeles saturados.
- [x] **Revisar la calidad (`DQF`) de los AOD >= 1.** `hpsv` no
      lee `DQF` ni `valid_range`. Medido el 2026-12-29:

      | Archivo | AOD >= 1 | de ellos, `DQF` = 2 (baja) |
      |---|---|---|
      | CG AODF G19 2025-316 16:00 | 254 211 (3.5 % de los válidos) | 99.2 % |
      | CG AODF G19 2026-163 21:00 | 318 411 (5.3 %) | 99.5 % |
      | OR AODC G16 2024-058 13:31 | 262 537 (17.3 %) | 100.0 % |

      En el archivo de NOAA, 148 994 de esos píxeles tienen códigos crudos
      65531–65533, por encima de su `valid_range` (0–65530). No son basura: el
      PUG vol. 5 (5.10.5, p. 279) dice que lo que rebasa el rango se recorta al
      máximo, y 5.0 se empaqueta como 65533. No enmascarar por `valid_range`.
      En los CG, 56 719 y 129 239 están en ese mismo tope de 5.0.

      Referencia: Geo2Grid 1.2 (sección 10.2.2) pinta AOD de 0.0 a 1.0 y en rojo
      oscuro lo que pasa de 1.0, y su lector no aplica `DQF` ni `valid_range`.
      En el CG de 2026-163, los 318 411 píxeles con AOD >= 1 salen `127 0 0`
      en Geo2Grid y en `hpsv` corregido. `aod550.cpt` no necesita cambios.
- [ ] Instalar en los servidores que generan AOD y anotar la fecha.
- [ ] Revisar una vista real: falta ver cómo pinta `mapdrawer` el índice NoData.
- [ ] Avisar a quienes consultan AOD: entre el 2026-08-05 y la corrección, las
      zonas con AOD >= 1 aparecen como «sin dato»; los L2 no están afectados.
- [ ] Reprocesar según los NetCDF de AOD que se conserven. El script salta las
      vistas existentes y toma solo el archivo más reciente: hace falta una
      versión por intervalo.

## Fase 1. Georreferencia

- [x] **H01 (crítico). `-G -c` mal etiquetado si el recorte rebasa la escena.**
  - Causa: `reprojection.c:132-135` y `226-229` acotan la extensión a la escena;
    `processing.c:588` y `rgb.c:1624` etiquetan con el recorte completo.
  - Evidencia: con `-c "-100 30 -85 5"` en CONUS, 4.79° de error a media imagen.
    El recorte `mexico` sobre CONUS cae en este caso.
  - Arreglo: usar el recorte completo; lo que no cubre la escena queda NoData.
  - Prueba: `verifica_reproyeccion.py` con ese recorte (hoy 7 %, corregido 100 %).
  - Efecto: la imagen cambia de tamaño en esos recortes.
- [x] **H02 (crítico). Medio píxel de corrimiento en todo `-G`.**
  - Causa: la geotransformación es de esquina (`reader_nc.c:227`) y el muestreo
    la trata como de centro (`reprojection.c:331`, `reproject_cuda.cu:71`).
  - Arreglo: restar 0.5 a `col` y `row` en las dos rutas.
  - Prueba: la misma (hoy 57.5 %, corregido 100 %).
  - Efecto: se regeneraron `ref_gray_geo_alpha.png` (difería 1.5 %, tolerancia
    1 %) y `ref_pseudo_geo_phase.png` (3.7 %).
- Verificado el 2026-12-29 con `tests/verifica_reproyeccion.py`: 100 % contra
  PROJ en CONUS y en L1b de disco completo, con y sin recorte, `gray` y `rgb`,
  y CPU y GPU idénticas byte a byte. La prueba quedó en la suite.
- Visto de paso, sin corregir:
  - La fórmula de visibilidad del PUG deja pasar puntos hasta 0.19° más allá del
    limbo, que salen con dato (0.2 % de los píxeles de un disco completo).
  - La huella STAC con `-c` es el recorte completo aunque la escena no lo cubra
    (corregido con H14).

## Fase 2. Datos

- [x] **H07 (alto). Se ignora `_Unsigned`** (`reader_nc.c:320`).
  - Evidencia: AOD de 2019-03-01, 16 % de los válidos salen negativos. Los
    archivos revisados de 2021 en adelante ya usan `ushort`.
  - Cuidar: resolver el tipo antes del bucle, no por píxel, y `_FillValue`.
  - El NDVI de CSPP declara `_Unsigned` por error: sus conteos son con signo.
    Se respeta el atributo salvo que `valid_range` lo contradiga. Revisado un
    archivo por producto, satélite, banda y año de los que hay en disco: solo
    cambia el AOD de NOAA de 2019.
- [x] **H11 (alto). Signo del ángulo de dispersión en `--ray-analytic`**
      (`rayleigh.c:252`).
  - Arreglo: `cos_scat = -(mu_s*mu_v + sinθs·sinθv·cosφ)`.
  - Evidencia: SZA=VZA=60°, RAA=0: LUT 0.234, actual 0.174, corregido 0.274.
  - Verificado con vectores y posición solar independiente: el error medio del
    coseno baja de 0.77 a 0.0005 en disco completo. Contra las tablas, C01, el
    RMSE con SZA de 30 a 50° baja de 0.031 a 0.009.
- [x] **H24 (medio, nuevo). `--ray-analytic` no relajaba sobre nubes**, aunque el
      README dice que las dos variantes lo hacen: las nubes salían crema.
  - Arreglo: la misma reducción que las tablas, en una función compartida.

## Fase 3. Fallos silenciosos

- [x] **H04 (alto). Código 0 aunque no se escriba la salida.** Se ignora el
      retorno de los writers en `processing.c:456-466, 629-639` y
      `rgb.c:1179-1182`. Prueba: `-o /no/existe/x.png` y `-o /dev/full`.
- [x] **H05 (alto). `--cuda -c` sin `-G`** no escribe nada en `daynite` ni en
      `truecolor --rayleigh` (`rgb.c:990, 1638`): la malla no está en host.
- [x] **H06 (alto). El fallback de CUDA da imágenes erróneas.** Sin VRAM,
      `daynite` pierde la noche y `-G` sale de 10×10; si falla un kernel de
      Rayleigh se omite la corrección. Prueba: recorrer `FM` y `FK` con
      `falla_cuda.c` y comparar con la CPU.
- [x] **H10 (alto). Clave de recorte inexistente** produce la escena completa
      con código 0 (`config.c:167`, llamada en `485`). Debe abortar.
  - Junto con esto, un recorte que no toca la escena también es un error; antes
    salía una imagen vacía con código 0.
- Verificado: `test_fallos.sh` (36 casos) y `test_cuda_fallos.sh`, que hace
  fallar una por una las reservas y los kernels de cuatro productos.
- Decidido: con `-B -c` solo se recorta la geográfica. `rgb` ya lo hacía; `gray`
  y `pseudocolor` recortaban también la rejilla fija y se igualaron.

## Fase 4. Memoria

- [x] **H08 (alto).** Atributos largos desbordan la pila (`reader_nc.c:205, 239`).
      Usar `nc_inq_attlen`.
- [x] **H09 (alto).** Variable `float` o chunk corto sin deflate
      (`reader_nc.c:320`, `reader_nc_chunk.c:317`). Validar tipo, dimensiones y
      `rawsize == chunk_bytes`.
- [x] **H12 (medio).** Ruta de paleta de más de 255 caracteres
      (`reader_cpt.c:150`). Usar `snprintf`.
- [x] **H17 (medio).** Índices de 32 bits en `image_upsample_bilinear`
      (`image.c:435`) con salidas de más de 4 GiB. Usar `size_t`.

Prueba de H08, H09 y H12: binario con `-fsanitize=address,undefined`.

- Verificado: `test_memoria.sh`; con el binario anterior, 4 archivos alterados y la
  paleta de ruta larga terminaban en violación de segmento, y otros 2 archivos
  daban una imagen falsa con código 0.
  Con `-fsanitize=address,undefined`, ningún aviso en las suites que corren en CPU.
- H08 era más amplio: un atributo numérico con varios valores, o una variable
  escalar que resulta ser un arreglo, también desbordaban. Corregido en todo el
  lector.
- H09: ante un chunk de tamaño equivocado no sirve pasar a `nc_get_var`, porque
  HDF5 lo acepta y devuelve basura. Ahora es un error.
- Sin cambios en los 294 archivos de comparación, uno por producto, satélite,
  banda y año de los que hay en disco.

## Fase 5. Rendimiento

- [x] **H19 (medio).** Efeméride solar recalculada en cada píxel
      (`reader_nc.c:962`). Sacarla del bucle: 0.69 s a 0.17 s, PNG idéntico.
- [x] **H22 (bajo, probable).** `reprojection_find_bounding_box` hace 84 barridos
      de la malla. Usar la proyección directa; comprobar que el recorte no cambia.

- Medido aquí con 6 hilos: geometría solar de 0.72 a 0.17 s en CONUS y de 6.0 a
  1.3 s en disco completo, las dos a 1 km; `gray -c mexico` en disco completo, de
  3.3 a 0.7 s. Salidas idénticas byte por byte.
- H22 no usa la proyección directa: con orillas fuera de la escena o del disco no
  da el mismo recorte. Se sigue buscando el píxel más cercano, descartando
  bloques de la malla; `recorte_exacto.c` lo compara con la búsqueda exhaustiva.
- Las cifras de CPU anteriores, incluida la campaña de medición y las tablas del
  README, ya no son comparables con esta versión.

## Fase 6. Metadatos y mantenimiento

- [x] **H13 (medio).** `rgb -B -c` no recorta la rejilla fija (`rgb.c:1507`).
  - Decidido que así debe ser; se igualaron `gray` y `pseudocolor` (fase 3).
- [x] **H14 (medio).** La huella STAC de `rgb -G` es un rectángulo
      (`rgb.c:1671`). Seguir `processing.c:668`.
  - Con `-G -c`, en los tres comandos, la huella es la parte del recorte que
    cubre la escena. `verifica_huella.py` la compara con los píxeles con datos.
- [x] **H15 (medio).** Los L2 sin banda se declaran `reflectance`
      (`metadata.c:173-179`). Leer `units` y `standard_name`.
  - El NDVI trae `band_id` y se declaraba C03, también en el id, en el nombre
    generado y en la etiqueta `band` del GeoTIFF. Ahora es NDVI.
- [x] **H16 (medio).** Satélite, sector y producto se buscan en toda la ruta
      (`reader_nc.c:35-68, 130`, `config.c:61-84`). Usar el nombre base.
  - Visto de paso, sin corregir: el sector sólo se reconoce en `Rad` y `CMIP`.
    Los demás L2 salen sin él, y el disco completo y CONUS de un mismo minuto
    comparten id.
- [x] **H18 (medio).** El tope de 10000 se aplica por eje
      (`reprojection.c:155, 251`). Escala común y `LOG_WARN`.
  - El tope pasó a ser de 100 millones de píxeles en total: misma memoria, y
    CONUS a 1 km sale completo. El disco completo casi no cambia.
  - `-f` quita el tope, en los tres comandos; no hizo falta otra opción.
  - Efecto: se regeneró `ref_gray_geo_alpha.png`, que tenía la deformación.
- [x] **H20 (medio).** Huecos de la suite: propiedad contra PROJ, códigos de
      salida, `--cuda -c`, modos sin cubrir, L1b y disco completo.
  - `test_modos.sh` fabrica los canales, la L1b y el disco completo con copias de
    `sample_data/`, y recalcula cada imagen por su cuenta en Python. No encontró
    errores. `night` y `daynite` siguen sin comparación exacta en CPU.
- [x] **H21 (bajo).** `-march=native` fijo (`Makefile:66`). Hacerlo variable.
  - `make MARCH=x86-64-v3`. En un i5-8400 da la misma imagen y tarda lo mismo.
- [x] **H23 (bajo, probable).** Plan de reproyección, efeméride y `CUDA_CHECK`
      duplicados. Salidas idénticas byte por byte en CPU y CUDA.

## Rendimiento de referencia

RTX 5060 Ti y 6 núcleos, CONUS, mediana de 7 corridas. «Después» incluye H01,
H02, H03, H05 y H06, no H19. Volver a medir en tahan y tsom04.

| Caso | Antes | Después |
|---|---|---|
| `gray -G` | 0.579 s | 0.581 s |
| `gray -G -c mexico` (26 % más píxeles) | 0.266 s | 0.284 s |
| `pseudocolor` | 0.231 s | 0.233 s |
| `truecolor --rayleigh -G` | 4.181 s | 4.157 s |
| `daynite -G --cuda` | 0.984 s | 1.018 s |
| `truecolor --rayleigh -G --cuda` | 1.924 s | 2.030 s |

En CUDA los mínimos casi coinciden, así que la diferencia parece ruido.

## Sin verificar

Suite completa bajo ASan/UBSan, detección de fugas, TSan, L1b y disco completo.
