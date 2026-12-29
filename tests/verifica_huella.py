#!/usr/bin/env python3
"""La huella del Item, contra los píxeles con datos de un GeoTIFF en lat/lon con
alfa: no debe dejar datos fuera ni reclamar área vacía. Uso: item.json img.tif"""
import json
import sys

import numpy as np
from osgeo import gdal, ogr, osr

gdal.UseExceptions()
item, tif = json.load(open(sys.argv[1])), gdal.Open(sys.argv[2])
gt, w, h = tif.GetGeoTransform(), tif.RasterXSize, tif.RasterYSize
datos = tif.GetRasterBand(tif.RasterCount).ReadAsArray() > 0

ring = [list(p) for p in item["geometry"]["coordinates"][0]]
for a, b in zip(ring, ring[1:]):        # sin saltos en el antimeridiano
    b[0] += 360 * round((a[0] - b[0]) / 360)
srs = osr.SpatialReference()
srs.ImportFromEPSG(4326)
vec = ogr.GetDriverByName("Memory").CreateDataSource("v")
capa = vec.CreateLayer("v", srs, ogr.wkbPolygon)
for vuelta in (-360, 0, 360):
    pol, r = ogr.Geometry(ogr.wkbPolygon), ogr.Geometry(ogr.wkbLinearRing)
    for x, y in ring:
        r.AddPoint_2D(x + vuelta, y)
    pol.AddGeometry(r)
    f = ogr.Feature(capa.GetLayerDefn())
    f.SetGeometry(pol)
    capa.CreateFeature(f)
ras = gdal.GetDriverByName("MEM").Create("", w, h, 1)
ras.SetGeoTransform(gt)
ras.SetProjection(srs.ExportToWkt())
gdal.RasterizeLayer(ras, [1], capa, burn_values=[1])
huella = ras.ReadAsArray() > 0

fuera = (datos & ~huella).sum() / max(datos.sum(), 1)
vacia = (huella & ~datos).sum() / max(huella.sum(), 1)
print("%s: datos fuera de la huella %.2f%%, huella sin datos %.2f%%"
      % (item["id"], 100 * fuera, 100 * vacia))
sys.exit(int(not datos.any() or fuera > 0.01 or vacia > 0.02))
