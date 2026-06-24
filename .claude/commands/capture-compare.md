---
description: Build and run a fixed-seed capture for before/after visual regression diffing
argument-hint: "[baseline|after] (optional; default baseline)"
---

Run the visual regression gate for this fluid sim. This is the de-facto test (there
are no unit tests; rendering/physics changes must be eyeballed).

Phase = `$ARGUMENTS` (default `baseline`). Output dir = `.capture_<phase>` at repo root.

Steps:

1. Build debug into `build/` with the project toolchain:
   `PATH` includes `C:\Qt\6.11.1\mingw_64\bin` and `C:\Qt\Tools\mingw1310_64\bin`,
   then `qmake ../fluid3D.pro -spec win32-g++ "CONFIG+=debug" && mingw32-make -j8`.
   Abort if the build fails.

2. Run a deterministic capture for BOTH breaking modes (fixed steps/shots so frames
   are reproducible). For mode in 0 (A) and 1 (B):
   ```
   FLUIDS_CAPTURE_DIR=./.capture_<phase>/mode<m> \
   FLUIDS_CAP_STEPS=40 FLUIDS_CAP_SHOTS=12 FLUIDS_CAP_SEEK=1 \
   FLUIDS_CAP_AMP=6 FLUIDS_CAP_BREAKRATIO=2.5 FLUIDS_CAP_BREAKMODE=<m> \
   ./build/debug/fluid3D.exe
   ```
   The app advances a fixed number of steps per shot, saves `shot_NN.png` + `log.txt`,
   then quits on its own.

3. Report the per-mode frame count and the last few `fieldStats` lines from `log.txt`.

4. If a `baseline` capture already exists and this is the `after` run, diff the PNG
   sequences mode-by-mode and report whether they are frame-identical. Refactors and
   config-centralization changes MUST be identical; flag any drift.

Note: capture needs a real GPU/display — it is not headless. If no display is
available, build only, and tell the user to run the capture themselves.
