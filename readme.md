# Fluids3D-cpp

![Qt](https://img.shields.io/badge/Qt-6.11-green)
![OpenGL](https://img.shields.io/badge/OpenGL-4.3%20core-blue)
![C++](https://img.shields.io/badge/C++-17-orange)

A real-time 3D fluid simulator in C++ / Qt 6 / OpenGL 4.3. It runs a shallow-water
sea over real GEBCO bathymetry on the GPU (compute shaders, zero-copy) and renders
breaking waves at a coastline via two interchangeable models: a CPU roller/spray
"sheet" (Mode A) and a volumetric PIC/FLIP slab (Mode B). Spheres can be dropped in
to interact with the water.

## Documentation

- **[docs/BUILD.md](docs/BUILD.md)** — build (Qt 6 / MinGW) and run, plus the capture
  (screenshot) workflow.
- **[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)** — module map, ownership, the SWE GPU
  pass sequence, and the two breaking modes.
- **[docs/TUNING.md](docs/TUNING.md)** — every `FLUIDS_*` calibration knob.
- **[docs/ROLLER_AND_SWE.md](docs/ROLLER_AND_SWE.md)** — the roller/SWE physics.

## Quick start

```bat
run.bat        :: build + launch (GPU path)
```

See [docs/BUILD.md](docs/BUILD.md) if your Qt/MinGW paths differ.

## License

Academic project — free to use for learning and research.
