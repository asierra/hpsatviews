/* Reescribe los conteos de CMI de una copia de un archivo de sample_data/ para
 * probar la lectura de _Unsigned. Los valores físicos no cambian, así que hpsv
 * debe producir la misma imagen que con el original.
 *
 *   sin_signo  conteos x16 (hasta 65520) en un short con _Unsigned="true", como
 *              los L2 de NOAA de 2019. La mitad se lee negativa si se ignora.
 *   con_signo  conteos - 2048, con signo, pero también con _Unsigned="true",
 *              como el NDVI de CSPP. Aquí hay que ignorar el atributo.
 *
 * Uso: reempaca_cmi <copia.nc> <sin_signo|con_signo> */
#include <netcdf.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NC(e) do { int r_ = (e); if (r_ != NC_NOERR) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, nc_strerror(r_)); return 1; } } while (0)

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    const int sin_signo = strcmp(argv[2], "sin_signo") == 0;
    int ncid, var, dims[2];
    size_t h, w;
    short fill, *v;
    float sf, ao;

    NC(nc_open(argv[1], NC_WRITE, &ncid));
    NC(nc_inq_varid(ncid, "CMI", &var));
    NC(nc_inq_vardimid(ncid, var, dims));
    NC(nc_inq_dimlen(ncid, dims[0], &h));
    NC(nc_inq_dimlen(ncid, dims[1], &w));
    NC(nc_get_att_short(ncid, var, "_FillValue", &fill));
    NC(nc_get_att_float(ncid, var, "scale_factor", &sf));
    NC(nc_get_att_float(ncid, var, "add_offset", &ao));
    if (!(v = malloc(h * w * sizeof *v))) return 1;
    NC(nc_get_var_short(ncid, var, v));
    for (size_t i = 0; i < h * w; i++)
        if (v[i] != fill) v[i] = sin_signo ? (short)(unsigned short)(v[i] * 16) : (short)(v[i] - 2048);
    NC(nc_put_var_short(ncid, var, v));
    free(v);

    short rango_u[2] = {0, (short)(unsigned short)65520}, rango_s[2] = {-2048, 2047};
    if (sin_signo) sf /= 16.0f;
    else ao += 2048 * sf;
    NC(nc_redef(ncid));
    NC(nc_put_att_text(ncid, var, "_Unsigned", 4, "true"));
    NC(nc_put_att_short(ncid, var, "valid_range", NC_SHORT, 2, sin_signo ? rango_u : rango_s));
    NC(nc_put_att_float(ncid, var, "scale_factor", NC_FLOAT, 1, &sf));
    NC(nc_put_att_float(ncid, var, "add_offset", NC_FLOAT, 1, &ao));
    NC(nc_close(ncid));
    return 0;
}
