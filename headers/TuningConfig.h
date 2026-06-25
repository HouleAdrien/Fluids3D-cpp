#ifndef TUNINGCONFIG_H
#define TUNINGCONFIG_H

#include <optional>

// Single source of truth for all FLUIDS_* runtime tuning knobs. Loaded once from the
// environment via fromEnv(), then handed to each subsystem (SWEFluid, GLWidget) so none
// of them read the environment directly. Defaults here MUST match the
// historical per-site defaults exactly (behavior-preserving). See docs/TUNING.md.
//
// std::optional fields are "auto"/grid-dependent or "apply only if set": the consuming
// subsystem computes the default (often from the grid) when the option is empty.
struct TuningConfig {
    // --- SWE waves / breaking / roller (SWEFluid) ---
    float velClamp        = 2.0f;    // FLUIDS_VELCLAMP   (>0)
    float bedFriction     = 0.02f;   // FLUIDS_FRICTION   (>=0) — quadratic bed drag; drains stacked shore velocity
    float waveAmplitude   = 3.5f;    // FLUIDS_AMP        (>0)  — swell amplitude (m). Tuned for the synthetic
                                     // beach (sea 10 m, ~9.6 m deep at the wavemaker): taller swell -> bigger,
                                     // clearly-visible breakers/barrels without over-driving the sea.
    float wavePhaseSpeed  = 0.6f;    // FLUIDS_PHASESPD   (>0) — lower = longer swell, fewer crests in the surf at once
    float crestLambda     = 45.0f;   // FLUIDS_CRESTLAMBDA(>=0) — keeps breakers DISCRETE (anti-cylinder)
    float breakDepthRatio = 0.78f;   // FLUIDS_BREAKRATIO (>0) — Phase A: now the gamma=H/d threshold (McCowan ~0.78)
    float breakFroude     = 0.85f;   // FLUIDS_BREAK_FROUDE (>0) — kinematic |u|/sqrt(g*d) breaking threshold
    float breakEta1       = 0.65f;   // FLUIDS_BREAK_ETA1 (>0) — Kennedy onset: eta_t > c1*sqrt(g*d) starts breaking
    float breakEta2       = 0.15f;   // FLUIDS_BREAK_ETA2 (>0) — Kennedy cessation: eta_t < c2*sqrt(g*d) stops it (c1>c2 = hysteresis)
    float breakCollapse   = 6.0f;    // FLUIDS_BREAK_COLLAPSE (>=0) — Phase C: collapse gain when overshoot>>1 (cap 0.15/step)
    float macStrength     = 0.3f;    // FLUIDS_MAC        (>=0)
    float pv              = 0.004f;  // FLUIDS_PV         (>=0)
    float pm              = 0.60f;   // FLUIDS_PM         (>=0)
    float tg              = 0.040f;  // FLUIDS_TG         (>0)
    float sheetG          = -9.81f;  // FLUIDS_SHEET_G    (any)
    float sheetLead       = 2.00f;   // FLUIDS_SHEET_LEAD (>=0) — more overhang -> phimax toward closed barrel
    float sheetLaunch     = 0.35f;   // FLUIDS_SHEET_LAUNCH (any) — taller curl
    float sheetLife       = 1.20f;   // FLUIDS_SHEET_LIFE (>0)
    float coupleGain      = 0.05f;   // FLUIDS_COUPLE     (>=0)

    // --- render / mode select (GLWidget) ---
    int  gridRes       = 600;        // FLUIDS_GRID_RES (>0) — SWE grid N×N over the fixed ~300 m beach (0.5 m/cell).
                                     // metre-based dx keeps physics calibrated; finer = smoother barrel. ~4x the
                                     // 300 cost; drop to 300 if interactive perf is tight.
    bool sceneLitto    = false;      // FLUIDS_SCENE == 1 -> start on BeachLitto3D (else BeachSynthetic)
    bool debugHeight   = false;      // FLUIDS_DEBUG_HEIGHT == 1

    // --- capture mode (GLWidget) ---
    int  capSteps   = 40;            // FLUIDS_CAP_STEPS  (>0)
    int  capShots   = 16;            // FLUIDS_CAP_SHOTS  (>0)
    int  capWarmup  = 5000;          // FLUIDS_CAP_WARMUP (>=0): extra SWE steps before the FIRST
                                     // shot, so the sea reaches STEADY-STATE surf (seek only
                                     // reaches the first roller = a half-formed sea; even ~900 is
                                     // too short — 5000 ≈ developed wave trains + full breaking band,
                                     // ~16 s wall-clock).
    bool capSeek  = false;           // FLUIDS_CAP_SEEK == 1
    std::optional<float> capAmp;        // FLUIDS_CAP_AMP        (apply if >0)
    std::optional<float> capBreakRatio; // FLUIDS_CAP_BREAKRATIO (apply if >0)
    std::optional<float> capRadius;     // FLUIDS_CAP_RADIUS     (apply if >0)
    std::optional<float> capHeight;     // FLUIDS_CAP_HEIGHT     (apply if set)
    std::optional<float> capAngle;      // FLUIDS_CAP_ANGLE (deg) — LOCK the orbit at this angle so the
                                        // camera stays put while time advances = side-on time-lapse of
                                        // the surf zone (judge the barrel curl over many frames).

    static TuningConfig fromEnv();
};

#endif // TUNINGCONFIG_H
