# Architecture

Fluids3D-cpp is a real-time fluid simulator: **C++17 / Qt 6 / OpenGL 4.3 core**
(4.3 is required for compute shaders). It simulates a shallow-water sea over real
bathymetry and renders breaking waves at a coastline. There are two interchangeable
breaking models, selected at runtime (see [Breaking modes](#breaking-modes)).

This file is the living module map. For the build/run loop see [BUILD.md](BUILD.md);
for the `FLUIDS_*` tuning knobs see [TUNING.md](TUNING.md); for the physics of the
roller/SWE see [ROLLER_AND_SWE.md](ROLLER_AND_SWE.md).

## Object ownership

```
main.cpp
  └─ MainWindow                       (headers/mainwindow.h, sources/mainwindow.cpp)
       └─ Window                      (side panel UI + GLWidget; sources/window.cpp)
            └─ GLWidget               (the OpenGL surface + sim driver)
                 ├─ GridGeometry      bathymetry/terrain heightfield + ray-pick
                 ├─ SWEFluid          shallow-water solver (GPU) + roller/spray (CPU) — Mode A
                 ├─ TallCellFlip      volumetric PIC/FLIP slab (GPU) — Mode B
                 ├─ Camera            view matrix / orbit / keyboard
                 ├─ WaterFrameBuffers reflection + refraction FBOs
                 └─ std::vector<Sphere*>  ball obstacles (mouse/`P`-key spawned)
```

`Window` builds the side panel (terrain combo, wave toggle, amplitude/frequency/
crest/break/roller sliders, breaking-mode combo, sim-speed, resolution, grid size,
amplitude-heatmap checkbox) and wires each control to a `GLWidget::Set*` method.
`RebuildMesh` destroys and recreates `grid`/`swefluid`/`m_flip` (e.g. on terrain or
resolution change), so GLWidget re-applies remembered state (`m_wavesEnabled`,
`m_tuning`) to the freshly built objects via `applyTuning()`.

## GLWidget — Qt glue + sim driver (`sources/glwidget.cpp`)

Responsibilities currently colocated here:

- **Lifecycle**: `initializeGL` (builds shader programs, scene objects, timers),
  `cleanup`, `resizeGL`. Note `initializeGL` can run twice if the GL context is
  recreated, so per-object setup is re-applied each call (not guarded once).
- **Shader programs** (render side): fluid (`m_program`), grid, sphere, sun, skybox,
  roller, spray. Built via `makeProgram(vs, fs)`. The spray program is compiled from
  inline source (no qrc file).
- **Render sequence**: `paintGL` → reflection pass, refraction pass, main pass, each
  via `RenderScene(withWater, clippingPlane)`. `RenderScene` draws: water grid (+roller),
  terrain grid, spheres, skybox, sun, and spray (last, additive). Mode B surfacing is
  composited on top in `paintGL` after the main pass.
- **Simulation driver**: `m_simTimer` (~60 Hz) → `updateSimulation`, which runs
  `m_swSubSteps` SWE steps, writes the draw VBO, updates the roller, and steps FLIP
  if Mode B is active. `updateSpheresPhysics` runs once per `paintGL`.
- **Screen capture**: `runCaptureStep` + `m_cap*` state (deterministic, fixed steps
  per shot, orbits the camera, saves a PNG per shot, then quits). Armed by
  `FLUIDS_CAPTURE_DIR`. See [BUILD.md](BUILD.md#capture) and TUNING.md (`FLUIDS_CAP_*`).
- **Input**: mouse (orbit / ray-pick to drop a sphere), wheel (zoom), keys
  (`H` random ripples, `P` drop sphere, camera moves).
- **Tuning**: `m_tuning` (SweTuning) mirrors the live wave/roller knobs so they
  survive a `RebuildMesh`; `readTuning`/`applyTuning` sync it with `swefluid`.

## SWEFluid — shallow water on the GPU (`sources/SWEFluid.cpp`) — Mode A

The SWE field (water height `h`, velocity `(u,v)`) lives on the GPU in SSBOs and is
**zero-copy**: compute shaders advance it and write the drawn VBO directly; the CPU
only reads back when a consumer needs it (`syncFieldFromGPU`, for spheres/roller).

`shallowWaterStepGPU(dt)` dispatches this pass sequence (shaders in `shaders/swe/`):

1. `advect.comp` — semi-Lagrangian advect, `src → tmp` (φ̂)
2. `advect_maccormack.comp` — MacCormack correction `(src, φ̂) → dst`
3. `update_height.comp` — integrate height (in place)
4. `update_velocities.comp` — integrate velocity under gravity + CFL clamp
5. `break_dissipate.comp` — remove energy where the wave breaks (anti-pile-up)
6. `wavemaker.comp` — impose the sinusoidal sea-border inflow (if waves enabled)
7. `sponge.comp` — absorbing layer on non-wavemaker borders (anti-seiche/drawback)
8. `foam.comp` — advect/generate/decay the foam field (ping-pong)

Then once per frame `updateDrawBufferGPU()` runs `normals.comp` + `scatter.comp`
(scatter writes pos.y/normal/height/velocity/foam straight into the draw VBO).

The **roller** (whitewater) is a CPU port of Thürey et al. 2007, built once per frame
in `updateBreakingWaves`: detect crest fronts (`detectFrontCPU`), chain/resample/
persist crest polylines (`updateWaveLines`), build the overturning parametric tube
mesh + emit lip spray (`buildRollerMesh`), integrate/kill spray (`updateSpray`). It
runs in its own calibrated units; see ROLLER_AND_SWE.md. Drawn by the roller/spray
programs in GLWidget.

GPU compute programs are built with the `makeProg` lambda in `initCompute`.

## TallCellFlip — volumetric FLIP slab (`sources/TallCellFlip.cpp`) — Mode B

A PIC/FLIP (APIC) staggered-MAC solver on the GPU, in a 3D slab sitting on the
bathymetry covering the whole water zone. `init()` builds compute/render programs
(shaders in `shaders/flip/`) and seeds particles; `step(dt)` runs P2G → normalize →
gravity → divergence → Jacobi/RB-GS pressure → subtract → extrapolate → (reseed) →
G2P. `render(...)` does half-res screen-space surfacing (depth → bilateral blur →
thickness → fresnel/skybox surface). Incident SWE waves drive the slab's sea-border
wavemaker (`setSWE`). See the header banner for the prototype's assumed shortcuts.

## Breaking modes

`enum class BreakMode { ParametricTube, TallCellFlip }` (in SWEFluid.h).
The "Type de déferlement" combo and `FLUIDS_BREAKMODE` / `FLUIDS_CAP_BREAKMODE`
select it via `GLWidget::SetBreakMode`:

- **Mode A — ParametricTube**: planar SWE water + CPU roller/spray sheet.
- **Mode B — TallCellFlip**: the volumetric slab surfaced on top. By default the
  planar water is hidden in Mode B (`m_flipSolo`); `FLUIDS_FLIP_KEEPOCEAN=1` shows both.

## Shaders (`shaders/`, registered in `shaders.qrc`)

The qrc aliases keep short resource paths (`:/name`) so C++ paths are unaffected by
the on-disk layout.

- `shaders/render/` — scene rendering: fluid (`vshader`/`fshader`), grid, sphere,
  sun, skybox, wave roller. (Spray is inline in glwidget.cpp.)
- `shaders/swe/` — the SWE compute passes listed above.
- `shaders/flip/` — Mode B FLIP compute passes + screen-space surfacing.
