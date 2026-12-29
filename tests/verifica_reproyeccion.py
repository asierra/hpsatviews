#!/usr/bin/env python3
"""Comprueba contra PROJ que un GeoTIFF en lat/lon dice la verdad sobre dónde
está cada píxel: el centro de cada píxel de salida, llevado a la rejilla fija con
la georreferencia que declaran los dos archivos, tiene que caer en el píxel de
origen cuyo valor lleva.

Uso: verifica_reproyeccion.py <rejilla_fija.tif> <geo.tif> [<geo.tif> ...]

Los archivos deben ser de la misma escena y con vecino más cercano (gray, o rgb
con --nearest). Lo que cae fuera de la escena o del disco debe valer 0.
"""
import sys

import numpy as np
from osgeo import gdal, osr

gdal.UseExceptions()
MINIMO = 99.9   # % de coincidencia; los empates a medio píxel pueden caer de otro lado
N = 200000


def bandas(ds):
    a = ds.ReadAsArray()
    return a[None] if a.ndim == 2 else a


def srs(wkt=None):
    s = osr.SpatialReference()
    if wkt:
        s.ImportFromWkt(wkt)
    else:
        s.ImportFromEPSG(4326)
    s.SetAxisMappingStrategy(osr.OAMS_TRADITIONAL_GIS_ORDER)
    return s


fija = gdal.Open(sys.argv[1])
src, gt = bandas(fija), fija.GetGeoTransform()
h, w = src.shape[1:]
lon0 = float(srs(fija.GetProjection()).ExportToProj4().split('+lon_0=')[1].split()[0])
ct = osr.CoordinateTransformation(srs(), srs(fija.GetProjection()))
# Un punto fuera del disco no es un error aquí: sale como inf.
gdal.PushErrorHandler("CPLQuietErrorHandler")
gdal.DontUseExceptions()
osr.DontUseExceptions()

falla = False
for nombre in sys.argv[2:]:
    ds = gdal.Open(nombre)
    out, G = bandas(ds), ds.GetGeoTransform()
    rng = np.random.default_rng(1)
    j = rng.integers(0, out.shape[1], N)
    i = rng.integers(0, out.shape[2], N)
    P = np.array(ct.TransformPoints(
        np.c_[G[0] + (i + 0.5) * G[1], G[3] + (j + 0.5) * G[5]].tolist()))
    c = (P[:, 0] - gt[0]) / gt[1]
    r = (P[:, 1] - gt[3]) / gt[5]
    visible = np.isfinite(c) & np.isfinite(r)
    # hpsv decide qué es visible con la fórmula del PUG, algo más laxa que PROJ:
    # pasa puntos hasta 0.19° más allá del limbo (a 81.3° del nadir). Esa franja
    # no se juzga.
    dlon = np.radians(G[0] + (i + 0.5) * G[1] - lon0)
    lat = np.radians(G[3] + (j + 0.5) * G[5])
    franja = ~visible & (np.degrees(np.arccos(np.cos(lat) * np.cos(dlon))) < 82.0)
    c, r = np.where(visible, c, -9.0), np.where(visible, r, -9.0)
    # El borde de la escena (un píxel) no se juzga: el bilineal necesita vecino.
    dentro = (c >= 1) & (c < w - 1) & (r >= 1) & (r < h - 1)
    fuera = ((c < -1) | (c > w + 1) | (r < -1) | (r > h + 1)) & ~franja
    v = out[:, j, i]
    esperado = src[:, np.floor(r[dentro]).astype(int), np.floor(c[dentro]).astype(int)]
    pct = 100.0 * np.mean((v[:, dentro] == esperado).all(axis=0)) if dentro.any() else 0.0
    ruido = int((v[:, fuera] != 0).any(axis=0).sum())
    ok = pct >= MINIMO and ruido == 0
    falla |= not ok
    print(f"{'OK' if ok else 'FAIL'}: {nombre} contra PROJ: {pct:.2f}% de "
          f"{int(dentro.sum())} píxeles en su lugar, {ruido} con dato de {int(fuera.sum())} fuera de la escena")
sys.exit(falla)
