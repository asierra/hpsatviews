#!/usr/bin/env python3
"""Recalcula una imagen de hpsv a partir de los conteos del NetCDF, con las
recetas publicadas de cada modo RGB, y exige lo mismo salvo un nivel de redondeo.

Uso: verifica_modos.py <carpeta> <modo> <imagen>
"""
import glob
import sys

import numpy as np
from osgeo import gdal

gdal.UseExceptions()
gdal.PushErrorHandler("CPLQuietErrorHandler")
carpeta, modo, imagen = sys.argv[1:]


def canal(n):
    """Reflectancia o temperatura de brillo a 2 km; NaN donde no hay dato."""
    ruta, = glob.glob(f"{carpeta}/*M6C{n:02d}_*.nc")
    l1b = "L1b" in ruta
    ds = gdal.Open(f'NETCDF:"{ruta}":{"Rad" if l1b else "CMI"}')
    b = ds.GetRasterBand(1)
    cal = b.GetMetadata()
    v = b.ReadAsArray().astype(np.int64) & 0xFFFF
    x = np.where(v == 0xFFFF, np.nan, v * b.GetScale() + b.GetOffset())

    if l1b and n >= 7:
        fk1, fk2, bc1, bc2 = (float(cal["planck_" + k]) for k in ("fk1", "fk2", "bc1", "bc2"))
        with np.errstate(divide="ignore", invalid="ignore"):
            t = (fk2 / np.log(fk1 / x + 1) - bc1) / bc2
        x = np.where(np.isnan(x), np.nan, np.where(x > 0, t, 0.0))
    elif l1b:
        x = x * float(cal["kappa0"])
    f = x.shape[1] // 2500
    return x.reshape(x.shape[0] // f, f, 2500, f).mean(axis=(1, 3))


# (combinación de canales, valor que da 0, valor que da 255)
RECETAS = {
    "gray": [("C13", 180, 320)],
    "gray_c01": [("C01", 0, 1)],
    "ash": [("C15-C13", -6.7, 2.6), ("C14-C11", -6.0, 6.3), ("C13", 243.6, 302.4)],
    "airmass": [("C08-C10", -26.2, 0.6), ("C12-C13", -43.2, 6.7), ("C08", 243.9, 208.5)],
    "severestorm": [("C08-C10", -35, 5), ("C07-C13", -5, 60), ("C05-C02", -0.75, 0.25)],
    "so2": [("C09-C10", -4, 2), ("C13-C11", -4, 5), ("C13", 233, 300)],
}
esperado = []
for combinacion, cero, tope in RECETAS[modo]:
    a, *b = (canal(int(c[1:])) for c in combinacion.split("-"))
    v = (a - b[0] if b else a)
    esperado.append(np.nan_to_num(np.clip((v - cero) / (tope - cero), 0, 1) * 255, nan=0))
esperado = np.array(esperado)
real = gdal.Open(imagen).ReadAsArray().reshape(-1, *esperado.shape[1:])
mal = (np.abs(real - np.floor(esperado)) > 1).mean()
variado = min(np.std(p) for p in real)
print(f"{modo}: {100 * mal:.3f}% de los valores difiere, desviación mínima {variado:.1f}")
sys.exit(int(mal > 0.0005 or variado < 1))
