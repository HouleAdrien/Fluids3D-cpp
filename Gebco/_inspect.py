import rasterio, numpy as np
p = r"D:\Fluids3D-cpp\Gebco\gebco_2026_n43.3_s43.0_w3.2_e3.5_geotiff.tif"
ds = rasterio.open(p)
a = ds.read(1).astype(float)
print("shape", a.shape, "dtype", ds.dtypes[0])
print("min %.1f max %.1f mean %.1f" % (a.min(), a.max(), a.mean()))
print("land cells (>0): %d / %d" % ((a > 0).sum(), a.size))
print("bounds", ds.bounds)
col = a.mean(axis=1)   # moyenne par ligne (Nord -> Sud)
print("profil N->S (moy par ligne, m):")
print(np.array2string(col, precision=0, max_line_width=200))
row = a.mean(axis=0)   # moyenne par colonne (Ouest -> Est)
print("profil W->E (moy par colonne, m):")
print(np.array2string(row, precision=0, max_line_width=200))
