/* Altera una copia de un CMI de sample_data/ para probar que el lector no
 * escribe fuera de sus búferes. Uso: corrompe_nc <copia.nc> <caso>
 *
 * El archivo sigue diciendo lo mismo y la imagen no debe cambiar:
 *   sweep        sweep_angle_axis de 4000 caracteres
 *   res          spatial_resolution de 4000 caracteres
 *   chunk_crudo  un chunk entero guardado sin comprimir
 * Otro producto con los mismos datos (tests/test_json.sh):
 *   lst          CMI pasa a ser LST y conserva band_id, como el NDVI
 * Otra escena con los mismos conteos (tests/test_modos.sh):
 *   canal_NN     dice ser el canal NN, 3 K más frío en los térmicos
 *   l1b          CMI pasa a ser Rad, en radiancias
 *   disco        la rejilla abarca el disco completo, con el limbo dentro
 * El archivo no se puede leer y hpsv tiene que decirlo:
 *   flotante     la variable es float, no enteros empacados
 *   dims         la variable tiene las dimensiones al revés
 *   escala       scale_factor con 1000 valores
 *   chunk_corto  un chunk sin comprimir de 4 bytes */
#include <hdf5.h>
#include <netcdf.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NC(e) do { int r_ = (e); if (r_ != NC_NOERR) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, nc_strerror(r_)); return 1; } } while (0)

/* Sustituye CMI por otra variable vacía con el tipo y las dimensiones dadas. */
static int cambia_cmi(int nc, nc_type tipo, const int dims[2]) {
    int vieja, nueva;
    NC(nc_inq_varid(nc, "CMI", &vieja));
    NC(nc_rename_var(nc, vieja, "CMI_vieja"));
    NC(nc_def_var(nc, "CMI", tipo, 2, dims, &nueva));
    NC(nc_copy_att(nc, vieja, "scale_factor", nc, nueva));
    NC(nc_copy_att(nc, vieja, "add_offset", nc, nueva));
    return 0;
}

static int escribe_chunk(const char *ruta, int corto) {
    static short datos[1024 * 1024];
    hsize_t cero[2] = {0, 0}, lado[2] = {0, 0};
    hid_t f = H5Fopen(ruta, H5F_ACC_RDWR, H5P_DEFAULT);
    hid_t d = H5Dopen2(f, "CMI", H5P_DEFAULT), p = H5Dget_create_plist(d);
    if (f < 0 || d < 0 || H5Pget_chunk(p, 2, lado) < 0 ||
        lado[0] * lado[1] > sizeof datos / sizeof *datos) return 1;
    hid_t arch = H5Dget_space(d), mem = H5Screate_simple(2, lado, NULL);
    H5Sselect_hyperslab(arch, H5S_SELECT_SET, cero, NULL, lado, NULL);
    if (H5Dread(d, H5T_STD_I16LE, mem, arch, H5P_DEFAULT, datos) < 0) return 1;
    /* La máscara dice qué filtros se saltaron: shuffle (1) y deflate (2). */
    size_t n = corto ? 4 : lado[0] * lado[1] * sizeof *datos;
    if (H5Dwrite_chunk(d, H5P_DEFAULT, 0x3, cero, n, datos) < 0) return 1;
    H5Sclose(mem); H5Sclose(arch); H5Pclose(p); H5Dclose(d);
    return H5Fclose(f) < 0;
}

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    const char *caso = argv[2];
    char largo[4001];
    int nc, var, dims[2];

    if (strncmp(caso, "chunk_", 6) == 0) return escribe_chunk(argv[1], strcmp(caso, "chunk_corto") == 0);

    NC(nc_open(argv[1], NC_WRITE, &nc));
    NC(nc_redef(nc));
    memset(largo, ' ', sizeof largo);
    if (strcmp(caso, "sweep") == 0) {
        largo[0] = 'x';
        NC(nc_inq_varid(nc, "goes_imager_projection", &var));
        NC(nc_put_att_text(nc, var, "sweep_angle_axis", 4000, largo));
    } else if (strcmp(caso, "res") == 0) {
        memcpy(largo, "2km", 3);
        NC(nc_put_att_text(nc, NC_GLOBAL, "spatial_resolution", 4000, largo));
    } else if (strcmp(caso, "escala") == 0) {
        float muchos[1000];
        for (int i = 0; i < 1000; i++) muchos[i] = 1.0f;
        NC(nc_inq_varid(nc, "CMI", &var));
        NC(nc_put_att_float(nc, var, "scale_factor", NC_FLOAT, 1000, muchos));
    } else if (strcmp(caso, "lst") == 0) {
        NC(nc_inq_varid(nc, "CMI", &var));
        NC(nc_rename_var(nc, var, "LST"));
        NC(nc_put_att_text(nc, var, "standard_name", 19, "surface_temperature"));
        NC(nc_put_att_text(nc, var, "units", 1, "K"));
    } else if (strncmp(caso, "canal_", 6) == 0) {
        const int banda = atoi(caso + 6);
        float ao;
        NC(nc_inq_varid(nc, "CMI", &var));
        NC(nc_get_att_float(nc, var, "add_offset", &ao));
        ao -= banda >= 7 ? 3.0f : 0.0f;
        NC(nc_put_att_float(nc, var, "add_offset", NC_FLOAT, 1, &ao));
        NC(nc_enddef(nc));
        NC(nc_inq_varid(nc, "band_id", &var));
        NC(nc_put_var_int(nc, var, &banda));
    } else if (strcmp(caso, "l1b") == 0) {
        int banda;
        NC(nc_inq_varid(nc, "band_id", &var));
        NC(nc_get_var_int(nc, var, &banda));
        /* El desfase negativo deja algunas radiancias <= 0, que no tienen temperatura. */
        const float sf = banda >= 7 ? 0.03f : 0.15f, ao = banda >= 7 ? -45.0f : 0.0f;
        NC(nc_inq_varid(nc, "CMI", &var));
        NC(nc_rename_var(nc, var, "Rad"));
        NC(nc_put_att_float(nc, var, "scale_factor", NC_FLOAT, 1, &sf));
        NC(nc_put_att_float(nc, var, "add_offset", NC_FLOAT, 1, &ao));
        /* GDAL no lee variables escalares: verifica_modos.py las toma de aquí. */
        const char *cal[] = {"planck_fk1", "planck_fk2", "planck_bc1", "planck_bc2", "kappa0"};
        for (int i = 0; i < 5; i++) {
            int esc;
            float v;
            NC(nc_inq_varid(nc, cal[i], &esc));
            NC(nc_get_var_float(nc, esc, &v));
            NC(nc_put_att_float(nc, var, cal[i], NC_FLOAT, 1, &v));
        }
    } else if (strcmp(caso, "disco") == 0) {
        for (int e = 0; e < 2; e++) {
            size_t n;
            NC(nc_inq_dimid(nc, e ? "y" : "x", &dims[0]));
            NC(nc_inq_dimlen(nc, dims[0], &n));
            const float ao = e ? 0.155f : -0.155f, sf = -2.0f * ao / (float)n;
            NC(nc_inq_varid(nc, e ? "y" : "x", &var));
            NC(nc_put_att_float(nc, var, "scale_factor", NC_FLOAT, 1, &sf));
            NC(nc_put_att_float(nc, var, "add_offset", NC_FLOAT, 1, &ao));
        }
        NC(nc_put_att_text(nc, NC_GLOBAL, "spatial_resolution", 4, "10km"));
    } else if (strcmp(caso, "flotante") == 0 || strcmp(caso, "dims") == 0) {
        const int al_reves = caso[0] == 'd';
        NC(nc_inq_dimid(nc, al_reves ? "x" : "y", &dims[0]));
        NC(nc_inq_dimid(nc, al_reves ? "y" : "x", &dims[1]));
        if (cambia_cmi(nc, al_reves ? NC_SHORT : NC_FLOAT, dims)) return 1;
    } else {
        return 2;
    }
    NC(nc_close(nc));
    return 0;
}
