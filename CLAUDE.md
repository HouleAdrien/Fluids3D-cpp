# CLAUDE.md

Real-time fluid simulator (C++17 / Qt 6 / OpenGL 4.3 core). Shallow-water sea on the
GPU + two breaking models (Mode A roller, Mode B FLIP).

## Build & run

```sh
# build (debug) into build/, then launch:
run.bat
# or manually:
cd build && qmake ../fluid3D.pro -spec win32-g++ "CONFIG+=debug" && mingw32-make -j8
```

Toolchain: Qt `C:\Qt\6.11.1\mingw_64\bin`, MinGW `C:\Qt\Tools\mingw1310_64\bin`.
Always at least compile-gate a change (`mingw32-make`) before claiming it works.

## Physics is behavior-sensitive

This is a real-time GL sim with **no unit tests**. The regression gate is a visual
capture compare, NOT a build alone. After ANY change that can affect the simulation
or rendering:

1. Capture a baseline before the change and again after (`/capture-compare`, or set
   `FLUIDS_CAPTURE_DIR`; see docs/BUILD.md).
2. Diff the PNG sequences. Run both modes: `FLUIDS_CAP_BREAKMODE=0` and `=1`.
3. Refactors and config moves must be **frame-identical** to baseline.

Capture needs a real GPU/display — it is not headless. If you cannot run it, say so
and ask the user to eyeball the captures.

## Where things live

- `docs/ARCHITECTURE.md` — module map, ownership, SWE GPU pass sequence, Mode A/B.
- `docs/TUNING.md` — every `FLUIDS_*` knob (defaults + meaning).
- `docs/BUILD.md` — build + capture details.
- `docs/ROLLER_AND_SWE.md` — roller/SWE physics.

Load only the doc relevant to the task. Big files: `sources/SWEFluid.cpp` (SWE + roller),
`sources/glwidget.cpp` (render + sim driver), `sources/TallCellFlip.cpp` (Mode B).

## Habits

- Use `Explore` agents to find code before editing large files.
- Run `/code-review` on the diff before committing.
- End commit messages with the Co-Authored-By trailer.
