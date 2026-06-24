#ifndef TUNINGCONFIG_H
#define TUNINGCONFIG_H

#include <optional>

// Single source of truth for all FLUIDS_* runtime tuning knobs. Loaded once from the
// environment via fromEnv(), then handed to each subsystem (SWEFluid, TallCellFlip,
// GLWidget) so none of them read the environment directly. Defaults here MUST match the
// historical per-site defaults exactly (behavior-preserving). See docs/TUNING.md.
//
// std::optional fields are "auto"/grid-dependent or "apply only if set": the consuming
// subsystem computes the default (often from the grid) when the option is empty.
struct TuningConfig {
    // --- SWE waves / breaking / roller (SWEFluid) ---
    float velClamp        = 2.0f;    // FLUIDS_VELCLAMP   (>0)
    float waveAmplitude   = 5.0f;    // FLUIDS_AMP        (>0)
    float wavePhaseSpeed  = 0.8f;    // FLUIDS_PHASESPD   (>0)
    float crestLambda     = 45.0f;   // FLUIDS_CRESTLAMBDA(>=0)
    float breakDepthRatio = 3.5f;    // FLUIDS_BREAKRATIO (>0)
    float macStrength     = 0.3f;    // FLUIDS_MAC        (>=0)
    float pv              = 0.004f;  // FLUIDS_PV         (>=0)
    float pm              = 0.60f;   // FLUIDS_PM         (>=0)
    float tg              = 0.040f;  // FLUIDS_TG         (>0)
    float sheetG          = -9.81f;  // FLUIDS_SHEET_G    (any)
    float sheetLead       = 1.50f;   // FLUIDS_SHEET_LEAD (>=0)
    float sheetLaunch     = 0.25f;   // FLUIDS_SHEET_LAUNCH (any)
    float sheetLife       = 1.20f;   // FLUIDS_SHEET_LIFE (>0)
    float coupleGain      = 0.05f;   // FLUIDS_COUPLE     (>=0)

    // --- FLIP volumetric slab — Mode B (TallCellFlip) ---
    int   flipNX = 64;               // FLUIDS_FLIP_NX
    std::optional<int> flipNY;       // FLUIDS_FLIP_NY      (empty = auto-size)
    int   flipNZ = 64;               // FLUIDS_FLIP_NZ
    std::optional<float> flipH;      // FLUIDS_FLIP_H       (empty = max(gw/nx, gd/nz))
    int   flipJacobi = 40;           // FLUIDS_FLIP_JACOBI
    int   flipPPC = 8;               // FLUIDS_FLIP_PPC
    float flipVolK = 1.0f;           // FLUIDS_FLIP_VOLK
    float flipFlipness = 0.0f;       // FLUIDS_FLIP_FLIPNESS
    float flipSOR = 1.3f;            // FLUIDS_FLIP_SOR
    int   flipExtrap = 4;            // FLUIDS_FLIP_EXTRAP
    int   flipReseed = 8;            // FLUIDS_FLIP_RESEED
    bool  flipHydro = false;         // FLUIDS_FLIP_HYDRO
    std::optional<float> flipRadius; // FLUIDS_FLIP_RADIUS  (empty = 0.9*h)
    float flipOX = 0.0f;             // FLUIDS_FLIP_OX
    float flipOZ = 0.0f;             // FLUIDS_FLIP_OZ
    std::optional<float> flipOY;     // FLUIDS_FLIP_OY      (empty = min(ground) - h)
    int   flipInBand = 8;            // FLUIDS_FLIP_INBAND
    float flipInGain = 0.4f;         // FLUIDS_FLIP_INGAIN
    float flipInLift = 6.0f;         // FLUIDS_FLIP_INLIFT
    float flipDamH = 0.0f;           // FLUIDS_FLIP_DAMH
    float flipDamFrac = 0.35f;       // FLUIDS_FLIP_DAMFRAC
    float flipV0 = 0.0f;             // FLUIDS_FLIP_V0
    bool  flipProfile = false;       // FLUIDS_FLIP_PROFILE
    float flipSmoothD = 0.5f;        // FLUIDS_FLIP_SMOOTHD  (depth-blur clamp, x radius)
    int   flipBlurIters = 3;         // FLUIDS_FLIP_BLURITERS (depth-blur H/V passes)

    // --- render / mode select (GLWidget) ---
    bool breakModeB    = false;      // FLUIDS_BREAKMODE == 1
    bool flipKeepOcean = false;      // FLUIDS_FLIP_KEEPOCEAN == 1
    bool debugHeight   = false;      // FLUIDS_DEBUG_HEIGHT == 1

    // --- capture mode (GLWidget) ---
    int  capSteps = 40;              // FLUIDS_CAP_STEPS  (>0)
    int  capShots = 16;              // FLUIDS_CAP_SHOTS  (>0)
    bool capSeek  = false;           // FLUIDS_CAP_SEEK == 1
    std::optional<float> capAmp;        // FLUIDS_CAP_AMP        (apply if >0)
    std::optional<float> capBreakRatio; // FLUIDS_CAP_BREAKRATIO (apply if >0)
    std::optional<int>   capBreakMode;  // FLUIDS_CAP_BREAKMODE  (apply if >=0)
    std::optional<float> capRadius;     // FLUIDS_CAP_RADIUS     (apply if >0)
    std::optional<float> capHeight;     // FLUIDS_CAP_HEIGHT     (apply if set)

    static TuningConfig fromEnv();
};

#endif // TUNINGCONFIG_H
