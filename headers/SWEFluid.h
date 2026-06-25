#ifndef SWEFLUID_H
#define SWEFLUID_H

#include <QOpenGLFunctions>
#include <QOpenGLShaderProgram>
#include <QOpenGLBuffer>
#include <QVector3D>
#include <QVector2D>
#include "GridGeometry.h"
#include "TuningConfig.h"
#include <vector>
#include <deque>
#include <cstdint>
#include <QElapsedTimer>
#include <QOpenGLExtraFunctions>
#include <QOpenGLContext>
#include <QDebug>
#include <functional>

struct VertexData {
    QVector3D position; // Position of the vertex
    QVector3D normal;   // Normal vector
    QVector2D texCoord; // Texture coordinate
    float waterHeight;  // Height of the water
    QVector2D velocity; // 2D velocity vector (vx, vz)
    float groundHeight; // Height of the ground
    float fluidHeight;  // Height of the fluid
    float isBorder;     // Is the point of fluid a border (0.0 or 1.0; float so GPU attribute layout is well-defined)
    float adjacentheight;
    float isWaveFront = 0.0f;  // 1.0 if a breaking wave front is detected at this vertex
};

enum class Border {
    South,
    East,
    West,
    North
};


class SWEFluid : protected QOpenGLFunctions {
public:
    SWEFluid(GridGeometry* _grid,float _BaseWaterHeight, const TuningConfig& cfg);
    ~SWEFluid();

    int gridWidth, gridDepth;
    float BaseWaterHeight;   // rest sea level in heightmap units; Phase E: the real GEBCO 0 m datum for Beach
    void initGridGeometry();
    void drawGridGeometry(QOpenGLShaderProgram* program);
    void ShallowWaterStep( float dt);
    void updateVertexBuffer();
    float getWaterHeight(float x, float z);
    void CreateInitialWave(Border border);
    void setWaterHeightAt(int x, int z, double height);
    void setSemiCircularWave(int centerX, int centerZ, double radius, double waveHeight) ;
    GridGeometry* grid;
    QVector2D getWaterVelocity(float x, float z);
    void SetCurrentEnabled(bool enabled);
    void SetCurrentBorder(Border border);
    QString fieldStats();   // debug: surface min/max + max velocity (from globalGridInfos)
    int     breakingCellCount();  // debug: # cells currently flagged breaking (reads m_breakBuf)

    // --- Breaking roller (generated from detected wave fronts) ---
    void updateBreakingWaves(float dt);              // CPU, once per frame: detect + build the roller
    void drawWaveRoller(QOpenGLShaderProgram* prog); // draw the roller mesh (whitewater)
    void drawSpray(QOpenGLShaderProgram* prog);      // spray droplets (additive point sprites)
    bool hasSpray() const { return m_sprayVertCount > 0; }
    int  sprayCount() const { return m_sprayVertCount; }
    void setBreakingEnabled(bool e) { m_breakingEnabled = e; }
    bool hasRoller() const { return m_breakingPts > 0; }           // breaking present (from crest lines, not the curtain)
    QVector3D rollerCentroid() const { return m_rollerCentroid; }  // centroid of the breaking crest (for capture framing)
    QVector3D breakCentroid();   // capture framing fallback: foam-field centroid (flag-break has no crest lines)

    // --- Live tuning (exposes env-var knobs to the UI; applied at runtime without rebuild) ---
    void setWaveAmplitude(float v)  { m_waveAmplitude  = v; }
    void setWaveFrequency(float v)  { m_wavePhaseSpeed = v; }
    void setCrestLambda(float v)    { m_crestLambda    = v; }
    void setBreakDepthRatio(float v){ m_breakDepthRatio= v; }
    void setSheetLead(float v)      { m_sheetLead      = v; }
    void setSheetLaunch(float v)    { m_sheetLaunch    = v; }
    void setSheetLife(float v)      { m_sheetLife      = v; }
    // Getters to initialize UI tuning from defaults/env without overwriting them.
    float waveAmplitude()  const { return m_waveAmplitude;  }
    float waveFrequency()  const { return m_wavePhaseSpeed; }
    float crestLambda()    const { return m_crestLambda;    }
    float breakDepthRatio()const { return m_breakDepthRatio;}
    float sheetLead()      const { return m_sheetLead;      }
    float sheetLaunch()    const { return m_sheetLaunch;    }
    float sheetLife()      const { return m_sheetLife;      }

    // Row-major linear index for the gridWidth x gridDepth field.
    // x in [0, gridWidth), z in [0, gridDepth). globalGridInfos uses this layout.
    inline int idx(int x, int z) const noexcept { return z * gridWidth + x; }
private:
    std::vector<std::vector<int>> vertexIndexMap;
    QOpenGLBuffer arrayBuf;
    QOpenGLBuffer indexBuf;
    std::vector<VertexData> vertices;
    std::vector<VertexData> globalGridInfos;

    float gravity=-9.81f;

    // --- SWE computed on GPU (compute shaders, zero-copy). ---
    bool m_gpuReady = false;
    // FV solver (Kurganov-Petrova central-upwind, well-balanced): 2 passes replace the old
    // advect/maccormack/update_height/update_velocities chain.
    QOpenGLShaderProgram* m_fvReconProg  = nullptr;  // piecewise-linear minmod reconstruction
    QOpenGLShaderProgram* m_fvUpdateProg = nullptr;  // central-upwind flux + well-balanced update
    GLuint m_hBuf[2] = {0,0};       // height, ping-pong
    GLuint m_vBuf[2] = {0,0};       // velocity, ping-pong
    GLuint m_slopeBuf = 0;          // reconstruction slopes (6 floats/cell: wx,hux,hvx,wy,huy,hvy)
    QOpenGLShaderProgram* m_waveProg = nullptr; // GPU wavemaker (wavemaker.comp)
    QOpenGLShaderProgram* m_dissipProg = nullptr; // breaking dissipation
    // Phase 1: Kennedy eta_t breaking flag with hysteresis (persistent -> no flicker).
    QOpenGLShaderProgram* m_breakFlagProg = nullptr;
    GLuint m_breakBuf    = 0;        // persistent breaking flag [0/1] per cell
    GLuint m_prevSurfBuf = 0;        // previous free surface per cell (for eta_t)
    float  m_breakEta1   = 0.65f;    // onset coefficient (c1)
    float  m_breakEta2   = 0.15f;    // cessation coefficient (c2)
    // Advected foam field (foam.comp). Ping-pong + 3 calibrated rates.
    QOpenGLShaderProgram* m_foamProg = nullptr;
    GLuint m_foamBuf[2] = {0,0};
    int    m_foamSrc = 0;
    // Absorbing sponge layer on non-generating borders -> prevents accumulation and sloshing (seiche).
    QOpenGLShaderProgram* m_spongeProg = nullptr;
    int    m_spongeBand     = 20;    // sponge band thickness (cells)
    float  m_spongeStrength = 3.0f;  // relaxation rate toward rest (1/s)
    float  m_foamGenBreak = 11.0f; // foam generation at breaking (1/s)  — Phase 2: lots more whitewater
    float  m_foamGenShore = 7.0f;  // foam generation at the shore (1/s) — Phase 2: strong swash band
    float  m_foamDecay    = 0.35f; // foam decay (1/s) -> lifetime ~2.8 s — longer trails behind the break
    int    m_src = 0;
    std::vector<float> m_hCPU;
    std::vector<float> m_vCPU;      // (x,z) -> 2 floats / cell
    void initCompute();
    void uploadFieldsToGPU();
    void readFieldsFromGPU();
    void shallowWaterStepGPU(float dt);   // 3 SWE passes on GPU (no CPU copy)
    // Bind a compute program, set gridWidth/gridDepth, run setup (pass-specific uniforms +
    // SSBO binds), dispatch over the grid, barrier, release. Collapses the per-pass boilerplate.
    void dispatchPass(QOpenGLShaderProgram* prog, const std::function<void()>& setup);

    // --- Zero-copy: the compute shader writes directly into the drawn VBO. ---
    QOpenGLShaderProgram* m_normalProg  = nullptr;
    QOpenGLShaderProgram* m_scatterProg = nullptr;
    GLuint m_groundBuf = 0;        // groundHeight per cell (static)
    GLuint m_normalBuf = 0;        // vec4 normals (written by normals.comp)
    GLuint m_mapBuf    = 0;        // cellToVertex (static, -1 = dry/border)
    bool   m_fieldDirty = true;    // CPU field needs re-upload to GPU
    int    m_vertexCount = 0;      // number of vertices in the VBO (wet cells)

public:
    void updateDrawBufferGPU();    // normals + scatter into the VBO (once per frame)
    void syncFieldFromGPU();       // readback to globalGridInfos (for CPU consumers)
    // Debug: dump the whole field (ground/fluid/vx/vz) as raw float32 for offline cross-section
    // analysis (apply the vshader morph in Python and watch real waves break in profile).
    // Header: int32 gw, int32 gd, float base; then 4 planes of gw*gd float32.
    void dumpField(const QString& path);
private:

    // Wavemaker: the "current" generates regular waves from the ocean border.
    // currentBorder is auto-detected as the deepest border ("directed by depth")
    // but remains controllable from the UI combo.
    bool currentEnabled = false;
    Border currentBorder = Border::North;
    float m_wavePhase = 0.0f;          // wavemaker phase (rad), advances by omega*dt per sub-step
    float m_wavePhaseSpeed = 0.8f;     // omega (rad/s): ~0.8 -> period ~8 s (swell). Lower = longer waves.
    float m_waveAmplitude = 5.0f;      // free-surface amplitude in metres; 5 breaks by default (with sponge anti-drawback)
    float m_crestLambda   = 45.0f;     // wavelength along the crest (cells; 0 = uniform front)
                                       // -> short-crested sea: only the antinodes break (localized rollers)
    float m_crestDriftSpd = 0.20f;     // envelope drift speed along the crest (x m_wavePhase)
    float m_bedFriction   = 0.02f;     // quadratic bed drag Cf (update_velocities); drains stacked shore velocity
    float m_velClamp      = 2.0f;      // |u| <= velClamp*sqrt(g*h). After the *dt fix, |u| is
                                       // PHYSICAL (~celerity) -> tight CFL clamp ~2 (previously 40 = unbounded speed).
    float m_macStrength   = 0.3f;      // MacCormack blend weight (0=smooth semi-Lagrangian, 1=full/anti-diffusive)
                                       // 0.3 = smooth surface (few sub-waves) while still breaking.
    // Bathymetric breaker index (depth-limited breaking), see scatter.comp and detectFrontCPU.
    // Breaks when still-water depth < ratio * waveH.
    // Phase A: shared breaker criterion = Froude || gamma on INSTANTANEOUS depth d=h (see scatter.comp
    // breakOvershoot). m_breakDepthRatio is now the gamma=H/d threshold (McCowan ~0.78), NOT a ratio.
    float m_breakDepthRatio= 0.78f;    // gamma=H/d threshold (lower -> earlier/wider breaking)
    float m_breakFroude    = 0.85f;    // kinematic Froude |u|/sqrt(g*d) threshold
    float m_breakCollapse  = 6.0f;     // Phase C: collapse gain in break_dissipate when overshoot>>1 (cap 0.15/step)
    float m_breakDissip    = 0.02f;    // base bleed fraction of waveH per step on a breaking front
    float m_lastDt         = 0.016f;   // last step dt
    float m_dx             = 1.0f;     // cell spacing in metres (grid->metresPerCell); SWE gradients/advection
                                       // scale by dx so the physics is identical to 1 cell=1 m at dx=1.

    // --- Breaking roller after Thurey et al. 2007 (STATEFUL system) ---
    // The rendered mesh is a triangle soup (pos/normal/uv interleaved).
    struct RollerVertex { float px,py,pz; float nx,ny,nz; float u,v; }; // 8 floats, interleaved
    bool  m_breakingEnabled = true;
    std::vector<RollerVertex> m_rollerVerts;   // non-indexed triangles (whitewater)
    QOpenGLBuffer m_rollerBuf;                  // dynamic VBO for the roller
    bool  m_rollerBufReady = false;
    int   m_rollerVertCount = 0;
    int   m_breakingPts     = 0;               // # detected crest points -> drives hasRoller() in foam-only mode
    bool  m_rollerFoamOnly  = true;            // true: roller = spray/foam ONLY, no curtain sheet. The breaking
                                               // SHAPE comes from morphing the SWE surface (vshader), not a 2nd mesh.
    QVector3D m_rollerCentroid;                // centroid of the breaking crest (for capture framing)
    int   m_rollerCap       = 4000;            // performance guard (front cells); logged if exceeded
    bool  detectFrontCPU(int i, int j) const;  // same criterion as scatter.comp, on the CPU side
    int   m_waveInletDepth = 3;        // thickness of the wavemaker inlet band (cells)
    Border detectOceanBorder() const;  // border with lowest average elevation = ocean

    // Wave sheet after the paper: each point on the crest line carries a trail of particles
    // (one emitted every t_g). The sheet is built by stitching together trails from NEIGHBORING
    // points -> per-point connectivity (Fig.5). Insertion/removal of points (resample) naturally
    // produces "connection shapes" (trails of different lengths -> stitch on min(len)).
    struct Particle { QVector3D pos, vel; float age = 0.f; bool landed = false; };
    struct LinePt {
        QVector2D p, ul;                 // grid coord + fluid velocity (= u_l) at the point
        std::deque<Particle> trail;      // emitted particles (front = most recent, at the crest)
    };
    struct WaveLine {
        std::vector<LinePt> pts;         // PERSISTENT crest points (trails attached)
        float emitAccum = 0.0f;          // emission accumulator (-> t_g), in sim time
        bool  matched   = false;         // a detected front refreshed this line this frame
        float unmatchedT = 0.0f;         // sim time without re-detection -> advect + grace before death (Fig.4)
        float breakStage = 0.0f;         // 0=round crest .. 1=rolled tube (ramp during breaking)
    };
    std::vector<WaveLine> m_lines;

    // Paper constants + calibration (all tunable via FLUIDS_* env vars without recompiling).
    // Paper: only pH=1/4 and pd=2dx are given numerically; pv, pm, tg are "user-defined".
    // IMPORTANT: the sheet integrates in REAL SIM TIME (dt_sim = nSteps*dtSWE, provided by
    // the caller) with the fluid velocity. After the *dt fix in update_velocities, |u| is
    // PHYSICAL (~celerity, tens of m/s) -> sheet gravity and durations are now physical
    // (sheetG ~ real -g), unlike the large "sim-unit" values used before.
    float m_pv     = 0.004f;     // Eq.9: influence of height on u_s (small -> avoids over-inflating the jet)
    float m_pm     = 0.60f;      // mass removed on impact + sheet thickness x'=x+pm*n
    float m_tg     = 0.040f;     // emission interval in SIM SECONDS (-> rows of the sheet)
    float m_sheetG    = -9.81f;  // sheet gravity (m/s^2, physical since the velocity fix).
    float m_sheetLead = 1.50f;   // factor on u_l: the forward jet relative speed = (lead-1)*|ul| tips the lip
                                 // over the face (plunging breaker). Higher = projects further forward.
    float m_sheetLaunch = 0.25f; // initial VERTICAL component (x |us|). Keep small relative to forward speed,
                                 // otherwise the sheet launches straight up (vertical jet) instead of plunging forward.
    // Key to the curl (#3): the particle must LIVE long enough to complete its arc
    // (rise -> tip -> plunge -> land ~ 2*launch*|us|/|g|), otherwise only the rising front
    // is visible — a ~90-degree wall that falls back without rolling. The footprint stays compact
    // because the sheet is carried by the crest (particles sink on impact = the plunge).
    float m_sheetLife = 1.20f;   // particle lifetime in SIM SECONDS (long enough to complete the arc)
    float m_sheetGrace = 0.05f;  // sim duration a line without re-detection survives by advecting
                                 // (instead of dying immediately) -> suppresses roller flicker between detections (Fig.4).
    int   m_sheetColsCap = 64;   // max points per line (mesh resolution along the crest)
    float m_dtSim = 0.0016f;     // sim time elapsed since the last update (set by the caller)
    void  updateWaveLines();     // detect fronts -> refresh/persist m_lines
    void  emitAndIntegrate();    // emit per t_g + Euler integration + collision
    void  buildRollerMesh();     // build the sheet mesh (thickness pm*n, normals, foam UV)
    float fluidAtGrid(float gx, float gz) const;  // bilinear fluid height (for collision)
    // Back-coupling: on particle impact, H(x)-=pm and +pm/8 to each of the 8 neighbors (conserves
    // volume). Applied directly to globalGridInfos.waterHeight -> re-uploaded next step
    // (m_fieldDirty): no new shader/buffer needed (the CPU field is already the upload source).
    void  recordImpact(float gx, float gz);
    float m_coupleGain = 0.05f;  // back-coupling gain (0 = passive sheet; knob FLUIDS_COUPLE)
    bool  m_impacted   = false;

    // --- Spray / splashes. Ballistic droplets launched from the tube lip during rolling
    // (high breakStage). Flat system (no trails): emission in buildRollerMesh,
    // integration + point-sprite mesh in updateSpray. Additive rendering.
    struct SprayParticle { QVector3D pos, vel; float age = 0.f, life = 0.9f; };
    struct SprayVert { float px, py, pz, t; };   // pos + age/life (0=fresh .. 1=dead) for the shader
    std::vector<SprayParticle> m_spray;
    std::vector<SprayVert>     m_sprayVerts;
    QOpenGLBuffer m_sprayBuf;
    bool  m_sprayBufReady  = false;
    int   m_sprayVertCount = 0;
    float m_sprayLife = 0.9f;     // droplet lifetime (sim s)
    int   m_sprayCap  = 3000;     // performance guard: stop emitting beyond this count
    uint32_t m_rng = 0x9e3779b9u; // deterministic LCG (reproducible captures); avoids global std::rand
    float frand();                // deterministic [0,1)
    void  emitSprayAt(const QVector3D& lip, const QVector3D& fwd, float speed);
    void  updateSpray();          // integrate, kill, fill m_sprayVerts
};

#endif // SWEFLUID_H
