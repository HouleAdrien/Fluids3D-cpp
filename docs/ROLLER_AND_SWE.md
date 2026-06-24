# Shallow-Water Simulation + Breaking-Wave Roller — Reference

This document explains the water pipeline in this project: the GPU shallow-water
simulation (SWE), the zero-copy draw path, the breaking-wave **roller** (a port of
Thürey/Müller-Fischer/Schirm/Gross, *Real-time Breaking Waves for Shallow Water
Simulations*, 2007), and every runtime calibration knob.

Everything water-related lives in `SWEFluid` (`headers/SWEFluid.h`,
`sources/SWEFluid.cpp`) and the `*.comp` / `wave_roller_*.glsl` shaders. The widget
(`sources/glwidget.cpp`) drives it once per frame.

---

## 1. Big picture

```
                 GPU (stays resident, "zero-copy")              CPU (once/frame)
  ┌─────────────────────────────────────────────┐   ┌──────────────────────────────┐
  │ ShallowWaterStep ×N substeps                 │   │ updateBreakingWaves(dtSim)   │
  │   advect → maccormack → height → velocity    │   │   syncFieldFromGPU (readback)│
  │   → break_dissipate → wavemaker              │   │   updateWaveLines  (detect)  │
  │                                              │   │   emitAndIntegrate (particles)│
  │ updateDrawBufferGPU                          │   │   buildRollerMesh  (geometry)│
  │   normals → scatter (writes the drawn VBO)   │   │   → recordImpact back-couples│
  └─────────────────────────────────────────────┘   └──────────────────────────────┘
```

- The SWE field (height `h`, velocity `u`, ground `o`) lives in GPU buffers and never
  round-trips to the CPU during stepping.
- The drawn vertex buffer (VBO) is written **directly** by a compute shader
  (`scatter.comp`) — no CPU upload per frame. This is the "zero-copy" path.
- The roller runs on the **CPU** (as in the paper). It needs the field, so
  `updateBreakingWaves` does a single `syncFieldFromGPU()` readback per frame into
  `globalGridInfos`.
- There is **no CPU SWE fallback** any more — the GPU compute path is the only path.
  (`updateVertexBuffer` still exists, but only for one-time init and interactive
  keypress edits, e.g. `setWaterHeightAt`.)

Heights/positions are in **grid cells** (1 cell = 1 world unit via the model matrix).
`Δx = 1`. The vertical axis is height in metres; gravity acts on it.

---

## 2. The field (`VertexData`, 16 tightly-packed floats)

`scatter.comp` writes the simulation result straight into the interleaved VBO, so the
layout is load-bearing and guarded by `static_assert`s in `SWEFluid.cpp`:

| offset | field          | written by      |
|-------:|----------------|-----------------|
| 0,1,2  | position       | y by scatter; x,z at init |
| 3,4,5  | normal         | scatter (from `normals.comp`) |
| 6,7    | texCoord       | init only |
| 8      | waterHeight `h`| scatter |
| 9,10   | velocity `u`   | scatter |
| 11     | groundHeight `o`| init only (bathymetry) |
| 12     | fluidHeight `H = h+o` | scatter |
| 13     | isBorder       | init only |
| 14     | adjacentheight | unused dynamic |
| 15     | isWaveFront    | scatter (breaking flag, for shading) |

`globalGridInfos` is the CPU mirror (row-major, `idx(x,z)=z*gridWidth+x`), refreshed
by `syncFieldFromGPU()` only when a CPU consumer needs it (roller, sphere buoyancy).

---

## 3. GPU SWE step (`shallowWaterStepGPU`)

Solves the shallow-water equations on a staggered grid with semi-Lagrangian advection
(Stam) + a MacCormack anti-diffusion corrector. Passes, in order, per substep:

1. **`advect.comp`** — semi-Lagrangian forward advect of `h,u` → intermediate `hTmp,vTmp` (φ̂).
2. **`advect_maccormack.comp`** — MacCormack corrector `(src, φ̂) → dst`, limited by
   `macStrength` (0 = smooth semi-Lagrangian, 1 = full anti-diffusive). Ping-pongs `m_src`.
3. **`update_height.comp`** — `Hₜ = −∇·(hu)` (in place).
4. **`update_velocities.comp`** — `uₜ = −g∇H` (in place). `v += gravity·∇surf` with
   `gravity = −9.81`, so flow accelerates **downhill** = the wave's travel direction.
   A CFL limiter clamps `|u| ≤ velClamp·√(g·h)` to kill numerical spikes at the shore
   without choking real waves.
5. **`break_dissipate.comp`** — removes a fraction of the above-rest height at cells that
   satisfy the breaker index (energy loss in whitewater; keeps the closed basin bounded).
6. **`wavemaker.comp`** *(if current enabled)* — imposes a sinusoidal free surface on a
   strip of the sea-side border (the "batteur"), launching regular shorebound waves.

`m_swSubSteps` (default 8) substeps run per visible frame. The SWE `dt` is tiny
(`getFluidDeltaTime() ≈ 2e-4`); see §7 for why that matters to the roller.

### Draw (`updateDrawBufferGPU`, once/frame)
1. **`normals.comp`** — surface normals from the height field → `m_normalBuf`.
2. **`scatter.comp`** — packs `h,u,H,normal,isWaveFront` into the drawn VBO for wet cells
   (`cellToVertex[c] ≥ 0`; dry/border cells skipped).

---

## 4. Breaking detection (depth-limited breaker index)

A cell is a breaking **front** when the wave is steep relative to the local still depth
**and** advancing into shallower water. Same criterion in `scatter.comp` (GPU, for the
`isWaveFront` shading flag) and `SWEFluid::detectFrontCPU` (CPU, for the roller):

```
waveH      = H − base                 # crest above rest level
stillDepth = base − ground            # rest depth
advancing  = dot(∇H, u) < 0           # front face only (not the back of the wave)
breaks  ⇔  waveH > 0  &&  advancing  &&  stillDepth < breakDepthRatio · waveH
```

This is a McCowan-type `H/d ≈ 0.78` depth limit; `breakDepthRatio ≈ 2.5` because here
`waveH` is crest-above-rest (~H/2). The wavemaker inlet strip is excluded (its surface is
imposed, not a real break).

---

## 5. The roller (Thürey et al. 2007) — CPU, `updateBreakingWaves`

The 2D height field cannot overturn, so breaking is faked with a stateful **wave-sheet
particle system** layered on top. Pipeline:

### 5.1 Wave lines — `updateWaveLines()`
- Collect **crest cells**: front cells whose downstream neighbour is no longer a front.
- Greedily **chain** them into polylines along the crest tangent `t = (g₂,−g₁)` (⊥ ∇H).
- **Resample** each polyline to ~`Δx` spacing (arc-length uniform; subsumes the paper's
  insert>2Δx / merge<Δx/2 rules). Capped at `m_sheetColsCap` points.
- **Persist** lines across frames: each detected polyline is matched to the nearest
  existing `WaveLine` by centroid, then its **persistent points are repositioned onto the
  new front** (orientation-aligned, index-anchored) so each point — and its attached
  particle trail — rides the same wave over time.
- **Advect on detection gaps (paper Fig. 4):** a line that isn't re-detected this frame is **not**
  killed — for `m_sheetGrace` sim-seconds it keeps emitting while its points are advected forward at
  the front velocity `u_l` (the paper's forward-projection). This bridges the frequent 1–2 frame gaps
  where a localized breaker dips just under the criterion, which otherwise made the roller **flicker**
  on/off. Only after the grace expires *and* its trails empty does the line die.

### 5.2 Particles — `emitAndIntegrate()`
- Each persistent crest point owns a **trail** of particles (a `std::deque<Particle>`,
  newest at the crest).
- Every `t_g` (sim-seconds) emit one particle per point. **Eq. 9** sets its speed:
  `u_s = (1 + p_v·g·(H − H_i))·u_l` — crest particles (higher `H`) move faster, which is
  what curls the sheet. Direction is `u_l` (downhill = the wave's direction); magnitude is
  scaled by `m_sheetLead > 1` so the lip throws **ahead** of the crest (see §7).
  The particle launches forward (`u_s`) plus a vertical kick (`m_sheetLaunch·|u_s|`) so the
  lip arcs up and plunges instead of sagging.
- Integrate every particle with explicit **Euler under gravity** (`v += g·h; x += v·h`),
  sub-stepped at `h ≤ t_g` so sheet density is independent of how many SWE steps elapsed.
- A particle is **culled** when it hits the water (collision → absorbed, emits foam,
  back-couples) or exceeds `m_sheetLife`. (A hard safety cull drops anything that flies
  above `base + 18` — insurance against velocity spikes.)

### 5.3 Mesh — `buildRollerMesh()`
- **Per-point connectivity**: stitch adjacent points' trails — point `k`↔`k+1` (across the
  crest) and particle `i`↔`i+1` (along age within a trail). Neighbouring trails of unequal
  length naturally give the paper's insert/merge "connection shapes" (`min(len)`).
- Each quad is duplicated, offset by `−p_m·n`, for **sheet thickness** (`x' = x + p_m·n`).
- **UVs**: `u` = position along the crest, `v` = particle age (0 = crest … 1 = lip).
  `wave_roller_fshader.glsl` keys whitewater foam to `v`, so foam concentrates at the lip
  and the crest end stays a thin translucent water film.

### 5.4 Back-coupling — `recordImpact()`
When a particle lands, return its mass to the SWE, volume-conserving:
`H(x) −= p_m`, and `+p_m/8` to each of the 8 neighbours. Applied directly to
`globalGridInfos.waterHeight` and flagged `m_fieldDirty` so the next SWE step re-uploads
it — no extra shader/buffer. Scaled by `m_coupleGain` (0 = passive sheet).

---

## 6. Runtime knobs (env vars — no recompile)

All read once in the `SWEFluid` constructor. **Paper note:** only `pH = 1/4` and
`pd = 2Δx` are numeric in the paper; `p_v`, `p_m`, `t_g` are user-defined, so the defaults
below are tuned by eye, not "paper-exact".

### SWE / wavemaker
| env | member | default | effect |
|-----|--------|--------:|--------|
| `FLUIDS_VELCLAMP`  | `m_velClamp`       | 2     | CFL bound `|u| ≤ velClamp·√(g·h)`. Physical since the velocity fix (was 40 to cap a runaway field). |
| `FLUIDS_AMP`       | `m_waveAmplitude`  | 3.5   | wavemaker surface amplitude (m). |
| `FLUIDS_CRESTLAMBDA`| `m_crestLambda`   | 45    | along-crest amplitude wavelength (cells; 0 = uniform front). Short-crested sea → only the antinodes break → **localized rollers instead of one continuous wall**. Lower = more/tighter rollers (≈30 looks dashed); the envelope drifts along the crest so rollers migrate. Floor 0.35 lowers mean wave height — bump `FLUIDS_AMP` for stronger breaking. |
| `FLUIDS_PHASESPD`  | `m_wavePhaseSpeed` | 0.8   | wavemaker angular frequency ω (rad/s); phase advances `ω·dt`. ~0.8 → period ~8 s. Lower = longer/sparser waves. |
| `FLUIDS_MAC`       | `m_macStrength`    | 0.3   | MacCormack dosage (0 smooth … 1 anti-diffusive). |
| `FLUIDS_BREAKRATIO`| `m_breakDepthRatio`| 2.5   | breaker index (lower = thinner breaking band). |

### Roller
| env | member | default | effect |
|-----|--------|--------:|--------|
| `FLUIDS_PV`           | `m_pv`         | 0.01    | Eq. 9 height influence on `u_s`. |
| `FLUIDS_PM`           | `m_pm`         | 0.6     | impact mass + sheet thickness (`x'=x+p_m·n`). |
| `FLUIDS_TG`           | `m_tg`         | 0.01    | emission interval (sim-seconds) → trail depth. |
| `FLUIDS_SHEET_G`      | `m_sheetG`     | −9.81   | sheet gravity (m/s² — physical since the velocity fix; was −44000 in sim units). |
| `FLUIDS_SHEET_LEAD`   | `m_sheetLead`  | 1.2     | speed vs the crest. **<1 trails backward, >1 leads forward.** |
| `FLUIDS_SHEET_LAUNCH` | `m_sheetLaunch`| 0.60    | vertical launch (× `|u_s|`) → curl height. |
| `FLUIDS_SHEET_LIFE`   | `m_sheetLife`  | 0.15    | particle lifetime (sim-seconds) → sheet depth. |
| (none)                | `m_sheetGrace` | 0.05    | **§5.1** unmatched wave line survives this long (sim-s) by advecting forward instead of dying → kills roller flicker between detections. |
| `FLUIDS_COUPLE`       | `m_coupleGain` | 0.05    | back-coupling strength (0 = passive; too high over-damps the sea). |

**Arc shape note:** `launch/G` sets the arc *footprint* (trail length — too strong a `G` collapses
it and the mesh vanishes, `roller non`); `launch²/G` sets arc *height*. To make the curl rounder
without losing the trail, raise `launch` **and** `|G|` together (footprint held, height up). Defaults
went 0.45/−22000 → 0.90/−44000 for a taller arc at equal footprint.

**Tuning order:** get direction right first (`SHEET_LEAD ≥ 1`), then curl height
(`SHEET_LAUNCH` ↑, `SHEET_G`), then depth (`SHEET_LIFE`), then feedback (`COUPLE`).
Keep `life > ~2·launch·|u_s|/|G|` or particles die at their arc apex and float in mid-air.

**Live UI:** the side panel exposes Amplitude / Fréquence / Longueur de crête (Vagues), Seuil
(Déferlement), and Avance / Hauteur / Durée = lead/launch/life (Rouleau) as live sliders —
applied hot via `SWEFluid` setters, re-applied after a `RebuildMesh` (`GLWidget::applyTuning`).
`GLWidget::readTuning` seeds the sliders from the constructed object so `FLUIDS_*` env still wins
at startup. `m_sheetG` / `m_sheetGrace` stay env/code-only.

### Debug / capture (`sources/glwidget.cpp`)
| env | effect |
|-----|--------|
| `FLUIDS_CAPTURE_DIR` | enable capture mode; write `shot_NN.png` + `log.txt` here. |
| `FLUIDS_CAP_SEEK=1`  | advance until the first roller appears, then shoot (frames a break). |
| `FLUIDS_CAP_STEPS`   | SWE steps between shots (default 40). Coarse values overshoot the transient roller → `roller non`. |
| `FLUIDS_CAP_SHOTS`   | number of shots (orbit camera). |
| `FLUIDS_CAP_RADIUS`  | orbit radius (cells; default `0.46·max(W,D)`). Small (~55) = close side-on view to judge the roller curl. |
| `FLUIDS_CAP_HEIGHT`  | camera height above rest level (default 14). Low (~8) = grazing profile of the surf. |
| `FLUIDS_DEBUG_HEIGHT=1` | wave-amplitude heatmap. |

Run: `./capture.ps1 -Qt "C:\Qt\6.11.1\mingw_64\bin" -Mingw "C:\Qt\Tools\mingw1310_64\bin"`.
Per-frame log line reports `surf[min..max] dev vmax maxWaveH maxBI` + `roller OUI/non`.

---

## 7. Time scale & units (physical since the velocity fix)

**History:** `update_velocities.comp` originally lacked a `dt` factor (`v += g·∇surf`), so the
velocity field ran away and pinned at the CFL clamp (`velClamp·√(g·h)`, with `velClamp = 40`).
`|u|` sat at ~hundreds — a pure numerical artifact, not flow. That **killed nonlinear steepening**:
fronts couldn't pile up, so waves stayed straight and never physically broke; "breaking" was just a
geometric depth flag, and the roller had no coherent steepening crest to ride.

**Fix:** `update_velocities` now does `v += g·∇surf·dt` (consistent with `update_height`). `|u|` is
now **physical** (~celerity `√(g·h)` ≈ 10-20 m/s; log `vmax` dropped 530 → ~15). Consequences:

- `velClamp` is now a real CFL bound (~`2`), not a runaway cap.
- The SWE `dt` is at the real CFL scale (`getFluidDeltaTime ≈ 0.01·speed`, `dt < Δx/√(g·h) ≈ 0.07`),
  with `m_swSubSteps = 3`. Waves take real seconds to cross the domain and shoal.
- The wavemaker phase is **time-based**: `m_wavePhase += ω·dt` with `m_wavePhaseSpeed = ω` (rad/s).
- The roller integrates in **real elapsed sim-time** `dtSim = nSubSteps·dt` (passed by `glwidget`)
  with **physical gravity** `m_sheetG ≈ −9.81` and durations in real seconds — no more "sim-unit"
  large numbers. `m_sheetLead > 1` still makes the lip outrun the (now physically-fast) crest.

---

## 8. File map

| file | role |
|------|------|
| `headers/SWEFluid.h`, `sources/SWEFluid.cpp` | all water sim + roller |
| `advect.comp`, `advect_maccormack.comp`      | semi-Lagrangian + MacCormack advection |
| `update_height.comp`, `update_velocities.comp` | SWE height/velocity update |
| `break_dissipate.comp` | energy dissipation at breaking fronts |
| `wavemaker.comp`       | sea-side wave generator (batteur) |
| `normals.comp`, `scatter.comp` | surface normals + zero-copy VBO write |
| `wave_roller_vshader.glsl`, `wave_roller_fshader.glsl` | roller mesh + foam shading |
| `sources/glwidget.cpp` | per-frame driver, render passes, capture harness |
| `capture.ps1`, `run.bat` | build + launch (capture / normal) |
```
