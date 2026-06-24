# Tuning knobs (`FLUIDS_*`)

Every knob is an environment variable, read at startup, so the scene can be calibrated
without recompiling. Unset = the default below. Most are read in three places:
`SWEFluid` (constructor), `TallCellFlip` (constructor + `seedParticles`), and
`GLWidget` (`initializeGL` / `runCaptureStep`).

Example (PowerShell): `$env:FLUIDS_AMP=6; $env:FLUIDS_BREAKRATIO=2.0; .\run.bat`

## SWE waves / breaking / roller (`SWEFluid`)

| Env var | Default | Type | Guard | Controls |
|---|---|---|---|---|
| `FLUIDS_VELCLAMP` | 2.0 | float | >0 | CFL clamp `|u| ≤ velClamp·√(g·h)`. Lower = more stable, less lively. |
| `FLUIDS_AMP` | 5.0 | float | >0 | Wavemaker free-surface amplitude (m). |
| `FLUIDS_PHASESPD` | 0.8 | float | >0 | Wavemaker ω (rad/s); lower = longer-period swell. |
| `FLUIDS_CRESTLAMBDA` | 45.0 | float | ≥0 | Along-crest wavelength (cells); 0 = uniform front (a wall). |
| `FLUIDS_BREAKRATIO` | 3.5 | float | >0 | Breaker index ratio; higher = wider surf zone, breaks earlier. |
| `FLUIDS_MAC` | 0.3 | float | ≥0 | MacCormack dose (0 = smooth semi-Lagrangian, 1 = full anti-diffusive). |
| `FLUIDS_PV` | 0.004 | float | ≥0 | Roller Eq.9: wave-height influence on jet speed `u_s`. |
| `FLUIDS_PM` | 0.60 | float | ≥0 | Roller: mass removed per impact + sheet thickness. |
| `FLUIDS_TG` | 0.040 | float | >0 | Roller particle emission interval (sim seconds). |
| `FLUIDS_SHEET_G` | -9.81 | float | — | Roller sheet gravity (m/s²). |
| `FLUIDS_SHEET_LEAD` | 1.50 | float | ≥0 | Jet-ahead factor; >1 throws the lip over the face (plunging). |
| `FLUIDS_SHEET_LAUNCH` | 0.25 | float | — | Initial vertical component of the jet (× `|u_s|`). |
| `FLUIDS_SHEET_LIFE` | 1.20 | float | >0 | Roller particle lifetime (sim seconds). |
| `FLUIDS_COUPLE` | 0.05 | float | ≥0 | Back-coupling gain (roller impact → SWE height); 0 = passive sheet. |

See [ROLLER_AND_SWE.md](ROLLER_AND_SWE.md) for the roller physics.

## FLIP volumetric slab — Mode B (`TallCellFlip`)

| Env var | Default | Type | Controls |
|---|---|---|---|
| `FLUIDS_FLIP_NX` | 64 | int | Slab cells in X. |
| `FLUIDS_FLIP_NY` | auto | int | Slab cells in Y; auto-fit to the water column unless set. |
| `FLUIDS_FLIP_NZ` | 64 | int | Slab cells in Z. |
| `FLUIDS_FLIP_H` | auto | float | Cell size; auto = `max(gridWidth/nx, gridDepth/nz)`. |
| `FLUIDS_FLIP_JACOBI` | 40 | int | RB-GS pressure sweeps. |
| `FLUIDS_FLIP_PPC` | 8 | int | Particles per cell (target density). |
| `FLUIDS_FLIP_VOLK` | 1.0 | float | Volume-control stiffness (anti-clumping); 0 = off. |
| `FLUIDS_FLIP_FLIPNESS` | 0.0 | float | 0 = pure APIC; >0 blends a FLIP delta. |
| `FLUIDS_FLIP_SOR` | 1.3 | float | Poisson over-relaxation (1 = GS; >1.5 unstable here). |
| `FLUIDS_FLIP_EXTRAP` | 4 | int | Air velocity-extrapolation sweeps. |
| `FLUIDS_FLIP_RESEED` | 8 | int | Reseed every N steps; 0 = off. |
| `FLUIDS_FLIP_HYDRO` | 0 | bool | Grid gravity + hydrostatic warm-start (default off). |
| `FLUIDS_FLIP_RADIUS` | auto | float | Particle render radius; auto = `0.9·h`. |
| `FLUIDS_FLIP_OX` / `_OZ` | 0.0 | float | Slab world origin X/Z. |
| `FLUIDS_FLIP_OY` | auto | float | Slab world origin Y; auto = `min(ground) − h`. |
| `FLUIDS_FLIP_INBAND` | 8 | int | Sea-border wavemaker band thickness (cells). |
| `FLUIDS_FLIP_INGAIN` | 0.4 | float | Particle-velocity blend toward SWE onshore flow. |
| `FLUIDS_FLIP_INLIFT` | 6.0 | float | Vertical pull toward the SWE surface (feeds the crest). |
| `FLUIDS_FLIP_DAMH` | 0.0 | float | Initial dam-break surcharge (m); 0 = start at rest. |
| `FLUIDS_FLIP_DAMFRAC` | 0.35 | float | Dam fraction of the slab. |
| `FLUIDS_FLIP_V0` | 0.0 | float | Initial onshore push (m/s). |
| `FLUIDS_FLIP_PROFILE` | off | bool | `=1` prints per-step GPU timing. |
| `FLUIDS_FLIP_SMOOTHD` | 0.5 | float | Depth-blur clamp (× particle radius) for surface smoothing. |
| `FLUIDS_FLIP_BLURITERS` | 3 | int | Depth-blur horizontal/vertical passes. |

## Render / mode select (`GLWidget`)

| Env var | Default | Type | Controls |
|---|---|---|---|
| `FLUIDS_BREAKMODE` | 0 | int | `=1` selects Mode B (volumetric FLIP) at startup. |
| `FLUIDS_FLIP_KEEPOCEAN` | off | bool | `=1` keeps the planar water visible alongside Mode B. |
| `FLUIDS_DEBUG_HEIGHT` | off | bool | `=1` enables the wave-amplitude heatmap (also a UI checkbox). |

## Capture mode (`GLWidget` / `main`)

Setting `FLUIDS_CAPTURE_DIR` switches the app into deterministic screenshot mode
(see [BUILD.md](BUILD.md#capture)).

| Env var | Default | Type | Controls |
|---|---|---|---|
| `FLUIDS_CAPTURE_DIR` | — | string | Output dir; non-empty arms capture mode (+ `log.txt`). |
| `FLUIDS_CAP_STEPS` | 40 | int | SWE steps advanced per shot. |
| `FLUIDS_CAP_SHOTS` | 16 | int | Number of shots before quitting. |
| `FLUIDS_CAP_SEEK` | off | bool | `=1` fast-forwards to the first breaker before shot 0. |
| `FLUIDS_CAP_AMP` | — | float | Overrides wave amplitude for the capture (>0). |
| `FLUIDS_CAP_BREAKRATIO` | — | float | Overrides breaker ratio for the capture (>0). |
| `FLUIDS_CAP_BREAKMODE` | — | int | Overrides breaking mode for the capture (0=A, 1=B). |
| `FLUIDS_CAP_RADIUS` | auto | float | Camera orbit radius (cells); auto = `0.46·max(grid)`. |
| `FLUIDS_CAP_HEIGHT` | 14.0 | float | Camera height above the rest sea level. |
