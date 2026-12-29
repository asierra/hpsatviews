#ifndef HPSATVIEWS_HELP_ES_H
#define HPSATVIEWS_HELP_ES_H


/* =========================
 * Help general
 * ========================= */
static const char *HPSATVIEWS_HELP =
"Uso: hpsv <comando> <ancla> [opciones]\n"
"\n"
"El archivo netcdf <ancla> permite inferir la ruta y el instante de las "
"bandas necesarias.\n\n"
"Comandos:\n"
"  rgb                Composiciones multicanal (Color verdadero, AirMass, etc.).\n"
"  pseudocolor        Imagen con paleta de colores (CPT).\n"
"  gray               Imagen en escala de grises.\n"
"\n"
"Opciones comunes de salida y geometría:\n"
"  -o, --out <f>       Archivo de salida. Acepta patrones (ver abajo).\n"
"  -t, --geotiff       Salida en GeoTIFF (PNG por omisión).\n"
"  -c, --clip <val>    Recorte por clave o coordenadas.\n"
"      --list-clips    Lista las claves de recorte predefinidas y termina.\n"
"  -G, --geographics   Reproyección a Lat/Lon.\n"
"  -B, --both          Guardar el producto en proyección nativa y también el\n"
"                      reproyectado a geográficas. El reproyectado lleva sufijo _geo.\n"
"                      Con -c solo se recorta el reproyectado.\n"
"      --nearest       Reproyecta con vecino más cercano, sin interpolar\n"
"                      (por omisión: bilineal en RGB y en gray con -a).\n"
"  -f, --full-res      Usa la resolución nativa del canal más fino como referencia\n"
"                      (--expr multicanal; todos los modos rgb).\n"
"                      Con -G/-B, sin límite en el tamaño de la salida.\n"
"  -s, --scale <n>     Factor de escala entero (negativo reduce).\n"
"  -a, --alpha         Añade canal alfa para regiones sin datos o umbral.\n"
"  -g, --gamma <valor> Corrección gamma. En modo RGB acepta 3 valores\n"
"                      separados por ';': v1;v2;v3 (canales R;G;B).\n"
"  -h, --histo         Ecualización de histograma global. Si satura el\n"
"                      contraste, usar CLAHE.\n"
"  --clahe             Ecualización adaptativa de histograma (CLAHE) con\n"
"                      parámetros (8,8,4.0) por omisión.\n"
"  --clahe-params <params> Implica CLAHE con params. tiles_x,tiles_y,clip_limit.\n"
"  -j, --json          Escribe un Item de STAC que describe la salida, a su lado.\n"
"  --stac-collection <id>  Colección a la que pertenece el Item. Opcional: sin\n"
"                      ella el Item no lleva colección y el catálogo se la\n"
"                      asigna al ingerir.\n"
"  --cog               Para salida GeoTIFF, genera un Cloud Optimized GeoTIFF\n"
"                      completo (con overviews). Por defecto se escribe un GeoTIFF\n"
"                      tileado rápido sin ellos, mejor si el archivo se recorta o\n"
"                      procesa después.\n"
#ifdef HPSV_CUDA
"  --cuda              Usa kernels GPU (CUDA): color verdadero (con Rayleigh),\n"
"                      gray y pseudocolor. Usa CPU en los modos no soportados.\n"
#endif
"  --timing-csv ARCH   Agrega al archivo una fila por corrida con los tiempos\n"
"                      por etapa (crea el encabezado; admite concurrencia).\n"
"  -v, --verbose       Activa mensajes de diagnóstico detallados (DEBUG).\n"
"\n"
"Patrones para --out y nombrado automático:\n"
"  Si se omite -o, el nombre sigue el patrón: hpsv_{SAT}[_{SECTOR}]_{TS}_{CH}[_{OPS}].{EXT}\n"
"  Patrones disponibles con -o:\n"
"    {SAT}    Satélite (G16, G19)          {CH}     Canal o banda (C01, C02, etc.)\n"
"    {SECTOR} Sector (fd, conus, m1, m2)   {TS}     Instante (YYYYJJJhhmm)\n"
"    {YYYY} año  {MM} mes  {DD} día  {hh} hora  {mm} min  {ss} seg  {JJJ} día año\n"
"    {OPS}  Operaciones realizadas (-h, --clahe, -s, -G)\n"
"    {PROD} Nombre corto del modo (ej. truecolor, ash); reemplazado por --name\n"
"\n"
"Ejemplo:\n"
"  hpsv pseudo archivo.nc -o \"{SAT}_{CLIP}.png\" -c mexico\n"
"  -> G16_mexico.png\n"
"\n"
"Álgebra de Bandas (combinación lineal de bandas):\n"
"  --expr <f>      Suma y resta de términos \"a*CH1+b*CH2...\".\n"
"                  Soporta: +, - constantes numéricas y bandas (C01-C16).\n"
"                  Ej: \"2.0*C13-C15-200\" .\n"
"  --minmax <m>    Rango opcional [min,max] para ajustar el contraste.\n\n"
"Use 'hpsv help <comando>' para ayuda específica de un comando.\n";


/* =========================
 * Help comando: rgb
 * ========================= */
static const char *HPSATVIEWS_HELP_RGB =
"Uso: hpsv rgb <ancla> [opciones]\n"
"\n"
"Modos (--mode):\n"
"  daynite (def), truecolor, night, airmass, ash, severestorm, so2, custom.\n"
"\n"
"Opciones RGB:\n"
"  --rayleigh      Corrección atmosférica (para truecolor/daynite).\n"
"  --ray-analytic  Usa corrección Rayleigh analítica (en lugar de LUTs).\n"
"  --stretch       Realce de contraste lineal por tramos (shadow boost).\n"
"  --sharpen       Nitidez por ratio (truecolor/daynite).\n"
"  -f, --full-res  Usa la resolución nativa del canal más fino.\n"
"  -T, --cloud-temp <K> Clasifica píxeles más fríos que este umbral (Kelvin) como\n"
"                  noche, independientemente de la geometría solar (solo daynite).\n"
"                  0 = desactivado (defecto). Valor típico: 230.\n"
"  --ir-overlay    Superpone la paleta IR en el lado diurno de daynite: los topes\n"
"                  fríos se ven sobre el color verdadero en vez de sustituirlo.\n"
"  --ir-range <T1,T2> Rampa de la superposición en Kelvin: IR puro bajo T1, color\n"
"                  verdadero intacto sobre T2 (defecto: 220,240). Requiere --ir-overlay.\n"
"  -l, --citylights Fondo de luces de ciudad (modo night/daynite).\n"
"  -N, --name <etiqueta> Nombre descriptivo del producto, escrito en los metadatos\n"
"                  JSON y GeoTIFF como campo 'product'. También disponible como\n"
"                  {PROD} en los patrones de -o. Acepta 'corto:Descripción larga'\n"
"                  para fijarlos independientemente (ej. 'ndvi:Vegetación C05-C04').\n"
"                  Útil con --mode custom para dar nombre a la composición.\n"
"\n"
"El modo custom utiliza álgebra de bandas para cada canal. Se requieren\n"
"las opciones --expr y --minmax pero es preciso separarlos con punto y coma (;).\n"
"Ej: \"C13-C14; C13; -1.0*C15 + 300\".\n";

/* =========================
 * Help comando: pseudocolor / gray
 * ========================= */
static const char *HPSATVIEWS_HELP_PSEUDOCOLOR =
"Uso: hpsv pseudocolor <ancla> -p <paleta> [opciones]\n"
"\n"
"Opciones:\n"
"  -p, --cpt <nombre>  Paleta de colores (def. rainbow interno).\n"
"  -i, --invert        Invierte la polaridad de los datos.\n";

static const char *HPSATVIEWS_HELP_GRAY =
"Uso: hpsv gray <ancla> [opciones]\n"
"\n"
"Opciones:\n"
"  -i, --invert        Invierte escala (blanco es negro).\n";

#endif /* HPSATVIEWS_HELP_ES_H */
