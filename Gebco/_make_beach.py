import rasterio, numpy as np
from PIL import Image

SRC = r"D:\Fluids3D-cpp\Gebco\gebco_2026_n43.3_s43.0_w3.2_e3.5_geotiff.tif"
OUT = r"D:\Fluids3D-cpp\Gebco"
N = 512  # resolution upscalee

a = rasterio.open(SRC).read(1).astype(np.float32)   # (72,72) metres, +terre / -mer
zmin, zmax = float(a.min()), float(a.max())
print("source range: %.0f .. %.0f m  (0 = niveau mer)" % (zmin, zmax))

# normalisation lineaire -> [0,1], 0m reel tombe a sea01
norm = (a - zmin) / (zmax - zmin)
sea01 = (0.0 - zmin) / (zmax - zmin)
print("ligne d'eau (0 m) -> niveau de gris %.3f (red=%d)" % (sea01, round(sea01 * 255)))

# upscale bicubique lisse sur le float
img_f = Image.fromarray(norm, mode="F").resize((N, N), Image.BICUBIC)
up = np.asarray(img_f)

# heightmap grayscale (R=G=B) : le canal rouge est lu par getHeightAtPosition()
gray = np.clip(up * 255.0, 0, 255).astype(np.uint8)
Image.fromarray(gray, mode="L").convert("RGB").save(OUT + r"\beach_heightmap.png")

# preview coloree + hillshade pour juger le realisme
elev = up * (zmax - zmin) + zmin          # remet en metres
gy, gx = np.gradient(elev)
slope = np.hypot(gx, gy)
shade = np.clip(1.0 - slope / (slope.max() + 1e-6) * 0.8, 0.3, 1.0)
rgb = np.zeros((N, N, 3), np.float32)
sea = elev < 0
deep = np.clip(-elev / 70.0, 0, 1)
rgb[sea] = np.stack([0.05 + 0 * deep, 0.3 - 0.2 * deep, 0.6 - 0.2 * deep], -1)[sea]  # bleu, + sombre = profond
land = ~sea
t = np.clip(elev / max(zmax, 1), 0, 1)
rgb[land] = np.stack([0.85 - 0.3 * t, 0.75 - 0.2 * t, 0.55 - 0.3 * t], -1)[land]     # sable->vert
rgb *= shade[..., None]
Image.fromarray((np.clip(rgb, 0, 1) * 255).astype(np.uint8)).save(OUT + r"\beach_preview.png")
print("ecrit: beach_heightmap.png (%dx%d) + beach_preview.png" % (N, N))
