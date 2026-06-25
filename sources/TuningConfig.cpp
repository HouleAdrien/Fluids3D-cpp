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
    v = qEnvironmentVariable("FLUIDS_FRICTION").toFloat(&ok);    if (ok && v >= 0) c.bedFriction = v;
    v = qEnvironmentVariable("FLUIDS_AMP").toFloat(&ok);         if (ok && v >  0) c.waveAmplitude = v;
    v = qEnvironmentVariable("FLUIDS_PHASESPD").toFloat(&ok);    if (ok && v >  0) c.wavePhaseSpeed = v;
    v = qEnvironmentVariable("FLUIDS_CRESTLAMBDA").toFloat(&ok); if (ok && v >= 0) c.crestLambda = v;
    v = qEnvironmentVariable("FLUIDS_BREAKRATIO").toFloat(&ok);  if (ok && v >  0) c.breakDepthRatio = v;
    v = qEnvironmentVariable("FLUIDS_BREAK_FROUDE").toFloat(&ok);if (ok && v >  0) c.breakFroude = v;
    v = qEnvironmentVariable("FLUIDS_BREAK_ETA1").toFloat(&ok);  if (ok && v >  0) c.breakEta1 = v;
    v = qEnvironmentVariable("FLUIDS_BREAK_ETA2").toFloat(&ok);  if (ok && v >  0) c.breakEta2 = v;
    v = qEnvironmentVariable("FLUIDS_BREAK_COLLAPSE").toFloat(&ok);if (ok && v >= 0) c.breakCollapse = v;
    v = qEnvironmentVariable("FLUIDS_MAC").toFloat(&ok);         if (ok && v >= 0) c.macStrength = v;
    v = qEnvironmentVariable("FLUIDS_PV").toFloat(&ok);          if (ok && v >= 0) c.pv = v;
    v = qEnvironmentVariable("FLUIDS_PM").toFloat(&ok);          if (ok && v >= 0) c.pm = v;
    v = qEnvironmentVariable("FLUIDS_TG").toFloat(&ok);          if (ok && v >  0) c.tg = v;
    v = qEnvironmentVariable("FLUIDS_SHEET_G").toFloat(&ok);     if (ok)           c.sheetG = v;
    v = qEnvironmentVariable("FLUIDS_SHEET_LEAD").toFloat(&ok);  if (ok && v >= 0) c.sheetLead = v;
    v = qEnvironmentVariable("FLUIDS_SHEET_LAUNCH").toFloat(&ok);if (ok)           c.sheetLaunch = v;
    v = qEnvironmentVariable("FLUIDS_SHEET_LIFE").toFloat(&ok);  if (ok && v >  0) c.sheetLife = v;
    v = qEnvironmentVariable("FLUIDS_COUPLE").toFloat(&ok);      if (ok && v >= 0) c.coupleGain = v;

    // --- render / mode select ---
    if (auto o = envOptI("FLUIDS_GRID_RES"); o && *o > 0) c.gridRes = *o;
    c.sceneLitto    = envEq1("FLUIDS_SCENE");
    c.debugHeight   = envEq1("FLUIDS_DEBUG_HEIGHT");

    // --- capture (same guards as the old GLWidget capture block) ---
    if (auto o = envOptI("FLUIDS_CAP_STEPS"); o && *o > 0) c.capSteps = *o;
    if (auto o = envOptI("FLUIDS_CAP_SHOTS"); o && *o > 0) c.capShots = *o;
    if (auto o = envOptI("FLUIDS_CAP_WARMUP"); o && *o >= 0) c.capWarmup = *o;
    c.capSeek = envEq1("FLUIDS_CAP_SEEK");
    if (auto o = envOptF("FLUIDS_CAP_AMP");        o && *o >  0) c.capAmp = o;
    if (auto o = envOptF("FLUIDS_CAP_BREAKRATIO"); o && *o >  0) c.capBreakRatio = o;
    if (auto o = envOptF("FLUIDS_CAP_RADIUS");     o && *o >  0) c.capRadius = o;
    c.capHeight = envOptF("FLUIDS_CAP_HEIGHT");     // applied if present (any value)
    c.capAngle  = envOptF("FLUIDS_CAP_ANGLE");      // applied if present -> locks the orbit (deg)

    return c;
}
