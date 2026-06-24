#include "../headers/TuningConfig.h"
#include <QString>

// Each read below mirrors the exact guard/default that used to live at the original site,
// so loading with no env vars set reproduces the previous defaults byte-for-byte.

static int   envI(const char* k, int d)   { bool ok=false; int   v=qEnvironmentVariable(k).toInt(&ok);   return ok ? v : d; }
static float envF(const char* k, float d) { bool ok=false; float v=qEnvironmentVariable(k).toFloat(&ok); return ok ? v : d; }
static bool  envEq1(const char* k)         { return qEnvironmentVariable(k) == "1"; }
static std::optional<int>   envOptI(const char* k){ bool ok=false; int   v=qEnvironmentVariable(k).toInt(&ok);   return ok ? std::optional<int>(v)   : std::nullopt; }
static std::optional<float> envOptF(const char* k){ bool ok=false; float v=qEnvironmentVariable(k).toFloat(&ok); return ok ? std::optional<float>(v) : std::nullopt; }

TuningConfig TuningConfig::fromEnv() {
    TuningConfig c;

    // --- SWE (same guards as the old SWEFluid constructor) ---
    bool ok = false; float v;
    v = qEnvironmentVariable("FLUIDS_VELCLAMP").toFloat(&ok);    if (ok && v >  0) c.velClamp = v;
    v = qEnvironmentVariable("FLUIDS_AMP").toFloat(&ok);         if (ok && v >  0) c.waveAmplitude = v;
    v = qEnvironmentVariable("FLUIDS_PHASESPD").toFloat(&ok);    if (ok && v >  0) c.wavePhaseSpeed = v;
    v = qEnvironmentVariable("FLUIDS_CRESTLAMBDA").toFloat(&ok); if (ok && v >= 0) c.crestLambda = v;
    v = qEnvironmentVariable("FLUIDS_BREAKRATIO").toFloat(&ok);  if (ok && v >  0) c.breakDepthRatio = v;
    v = qEnvironmentVariable("FLUIDS_MAC").toFloat(&ok);         if (ok && v >= 0) c.macStrength = v;
    v = qEnvironmentVariable("FLUIDS_PV").toFloat(&ok);          if (ok && v >= 0) c.pv = v;
    v = qEnvironmentVariable("FLUIDS_PM").toFloat(&ok);          if (ok && v >= 0) c.pm = v;
    v = qEnvironmentVariable("FLUIDS_TG").toFloat(&ok);          if (ok && v >  0) c.tg = v;
    v = qEnvironmentVariable("FLUIDS_SHEET_G").toFloat(&ok);     if (ok)           c.sheetG = v;
    v = qEnvironmentVariable("FLUIDS_SHEET_LEAD").toFloat(&ok);  if (ok && v >= 0) c.sheetLead = v;
    v = qEnvironmentVariable("FLUIDS_SHEET_LAUNCH").toFloat(&ok);if (ok)           c.sheetLaunch = v;
    v = qEnvironmentVariable("FLUIDS_SHEET_LIFE").toFloat(&ok);  if (ok && v >  0) c.sheetLife = v;
    v = qEnvironmentVariable("FLUIDS_COUPLE").toFloat(&ok);      if (ok && v >= 0) c.coupleGain = v;

    // --- FLIP (same defaults as the old TallCellFlip ctor/seedParticles) ---
    c.flipNX      = envI("FLUIDS_FLIP_NX", 64);
    c.flipNY      = envOptI("FLUIDS_FLIP_NY");      // empty -> auto-size in seedParticles
    c.flipNZ      = envI("FLUIDS_FLIP_NZ", 64);
    c.flipH       = envOptF("FLUIDS_FLIP_H");       // empty -> max(gw/nx, gd/nz)
    c.flipJacobi  = envI("FLUIDS_FLIP_JACOBI", 40);
    c.flipPPC     = envI("FLUIDS_FLIP_PPC", 8);
    c.flipVolK    = envF("FLUIDS_FLIP_VOLK", 1.0f);
    c.flipFlipness= envF("FLUIDS_FLIP_FLIPNESS", 0.0f);
    c.flipSOR     = envF("FLUIDS_FLIP_SOR", 1.3f);
    c.flipExtrap  = envI("FLUIDS_FLIP_EXTRAP", 4);
    c.flipReseed  = envI("FLUIDS_FLIP_RESEED", 8);
    c.flipHydro   = envI("FLUIDS_FLIP_HYDRO", 0) != 0;
    c.flipRadius  = envOptF("FLUIDS_FLIP_RADIUS");  // empty -> 0.9*h
    c.flipOX      = envF("FLUIDS_FLIP_OX", 0.0f);
    c.flipOZ      = envF("FLUIDS_FLIP_OZ", 0.0f);
    c.flipOY      = envOptF("FLUIDS_FLIP_OY");      // empty -> gmin - h
    c.flipInBand  = envI("FLUIDS_FLIP_INBAND", 8);
    c.flipInGain  = envF("FLUIDS_FLIP_INGAIN", 0.4f);
    c.flipInLift  = envF("FLUIDS_FLIP_INLIFT", 6.0f);
    c.flipDamH    = envF("FLUIDS_FLIP_DAMH", 0.0f);
    c.flipDamFrac = envF("FLUIDS_FLIP_DAMFRAC", 0.35f);
    c.flipV0      = envF("FLUIDS_FLIP_V0", 0.0f);
    c.flipProfile = envEq1("FLUIDS_FLIP_PROFILE");
    c.flipSmoothD = envF("FLUIDS_FLIP_SMOOTHD", 0.5f);
    c.flipBlurIters = envI("FLUIDS_FLIP_BLURITERS", 3);

    // --- render / mode select ---
    c.breakModeB    = (qEnvironmentVariable("FLUIDS_BREAKMODE").toInt() == 1);
    c.flipKeepOcean = envEq1("FLUIDS_FLIP_KEEPOCEAN");
    c.debugHeight   = envEq1("FLUIDS_DEBUG_HEIGHT");

    // --- capture (same guards as the old GLWidget capture block) ---
    if (auto o = envOptI("FLUIDS_CAP_STEPS"); o && *o > 0) c.capSteps = *o;
    if (auto o = envOptI("FLUIDS_CAP_SHOTS"); o && *o > 0) c.capShots = *o;
    c.capSeek = envEq1("FLUIDS_CAP_SEEK");
    if (auto o = envOptF("FLUIDS_CAP_AMP");        o && *o >  0) c.capAmp = o;
    if (auto o = envOptF("FLUIDS_CAP_BREAKRATIO"); o && *o >  0) c.capBreakRatio = o;
    if (auto o = envOptI("FLUIDS_CAP_BREAKMODE");  o && *o >= 0) c.capBreakMode = o;
    if (auto o = envOptF("FLUIDS_CAP_RADIUS");     o && *o >  0) c.capRadius = o;
    c.capHeight = envOptF("FLUIDS_CAP_HEIGHT");     // applied if present (any value)

    return c;
}
