# Build & Run

## Requirements

- **Qt 6** (developed against 6.11.1) with the **MinGW** kit.
- **OpenGL 4.3 core** capable GPU/driver (required for compute shaders).
- Windows (the helper scripts assume MinGW paths; the code itself is portable Qt).

The toolchain paths used by the scripts:

- Qt: `C:\Qt\6.11.1\mingw_64\bin`
- MinGW: `C:\Qt\Tools\mingw1310_64\bin`

If yours differ, edit `run.bat` / `capture.ps1` (or pass `-Qt`/`-Mingw` to
`capture.ps1`).

## Build & run (normal mode)

```bat
run.bat          :: GPU path (default): qmake + mingw32-make into build\, then launch
run.bat cpu      :: force the CPU path (FLUIDS_CPU=1)
```

`run.bat` builds a debug binary into `build\debug\fluid3D.exe` and launches it with
the side-panel UI.

### Manual build

```sh
mkdir build && cd build
qmake ../fluid3D.pro -spec win32-g++ "CONFIG+=debug"
mingw32-make -j8
./debug/fluid3D.exe
```

`Makefile` and `*.pro.user` are qmake-generated and gitignored; the canonical build
lives under `build/` (also gitignored).

## Capture (headless screenshots)

The app has a deterministic capture mode: it advances the sim a fixed number of steps
per shot, orbits the camera, saves one PNG per shot, writes a `log.txt`, then quits.
It is armed by setting `FLUIDS_CAPTURE_DIR`.

```powershell
.\capture.ps1                 # builds, captures into .\.capture\
.\capture.ps1 -Qt "C:\..." -Mingw "C:\..."
```

Or manually:

```sh
FLUIDS_CAPTURE_DIR=./.capture FLUIDS_CAP_STEPS=40 FLUIDS_CAP_SHOTS=16 ./build/debug/fluid3D.exe
```

This is the **regression gate** for behavior-sensitive changes: capture before a
change and after, and compare the PNG sequences (run both Mode A and Mode B with
`FLUIDS_CAP_BREAKMODE=0/1`). The full list of `FLUIDS_CAP_*` framing/seek knobs is in
[TUNING.md](TUNING.md).

> Note: capture still needs a GL context, so it must run on a machine with a real
> GPU/display — it is not headless in the CI sense.
