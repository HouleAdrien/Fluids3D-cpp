#ifndef TALLCELLFLIP_H
#define TALLCELLFLIP_H
// =============================================================================================
// Mode B PROTOTYPE (decision gate) for volumetric wave breaking.
//   PIC/FLIP staggered MAC solver on GPU (compute shaders) inside a 3D slab placed on the
//   bathymetry, plus a quick-and-dirty screen-space surfacing (depth->thickness->normals->
//   fresnel/skybox).
//   The incoming SWE wave drives the slab via a sea-side wavemaker boundary.
// Goal: answer YES/NO to "credible overturning at an acceptable framerate?" and then decide
//   (full solver) or discard. Code is deliberately isolated so it can be cleanly removed.
//
// ponytail / assumed shortcuts (upgrade candidates if this prototype says YES):
//   - Regular-cell slab (not yet the "tall cells" of Chentanez-Muller for the bulk);
//   - Red-Black Gauss-Seidel for pressure (no exact solver);
//   - P2G via fixed-point atomicAdd (no float atomics extension);
//   - Velocity extrapolation into air across several sweeps (flood-fill, see m_extrap);
//   - No terrain occlusion in surfacing, no compositing with the planar water layer.
//   Knobs via env FLUIDS_FLIP_* (origin/dims/h/dam) -> calibrate without recompiling.
// =============================================================================================
#include <QOpenGLExtraFunctions>
#include <QOpenGLShaderProgram>
#include <QMatrix4x4>
#include <QVector3D>
#include "GridGeometry.h"
#include "TuningConfig.h"

class SWEFluid;   // SWE->FLIP coupling: incoming wave = inflow at the sea-side boundary

class TallCellFlip : protected QOpenGLExtraFunctions {
public:
    TallCellFlip(GridGeometry* grid, float waterBase, const TuningConfig& cfg);
    ~TallCellFlip();

    void setSWE(SWEFluid* s) { m_swe = s; }   // source of the incoming wave (read on CPU side)
    void init();                       // create buffers/programs, seed particles (current GL context)
    void step(float dt);               // one solver step (P2G->normalize->project->G2P)
    void render(const QMatrix4x4& proj, const QMatrix4x4& view,
                const QVector3D& camPos, GLuint skyboxCubemap,
                GLuint targetFbo, int vpW, int vpH);

    bool      ready()    const { return m_ready; }
    int       particleCount() const { return m_nP; }
    QVector3D centroid() const { return m_centroid; }   // capture framing

private:
    GridGeometry* m_grid;
    TuningConfig  m_cfg;   // centralized FLUIDS_* knobs (also read in seedParticles/step)
    float m_base;
    bool  m_ready = false;

    // --- domain (slab) ---
    int   m_nx=64, m_ny=24, m_nz=64;
    float m_h=1.0f;
    QVector3D m_origin;                 // world-space corner (min x,y,z)
    int   m_nP=0;                       // particle count
    QVector3D m_centroid;

    int nCells() const { return m_nx*m_ny*m_nz; }
    int nU()     const { return (m_nx+1)*m_ny*m_nz; }
    int nV()     const { return m_nx*(m_ny+1)*m_nz; }
    int nW()     const { return m_nx*m_ny*(m_nz+1); }

    // --- GPU buffers ---
    GLuint m_posBuf=0, m_velBuf=0;      // vec4 x nP (pos also used as VBO for rendering)
    GLuint m_cBuf=0;                    // APIC: 3 vec4 rows (cu,cv,cw) per particle
    GLuint m_sumU=0,m_wU=0,m_sumV=0,m_wV=0,m_sumW=0,m_wW=0;   // P2G accumulators (int)
    GLuint m_velU=0,m_origU=0,m_velV=0,m_origV=0,m_velW=0,m_origW=0;
    GLuint m_div=0, m_p0=0, m_p1=0;
    GLuint m_cellType=0, m_solidMask=0; // int: 0 air, 1 fluid, 2 solid
    GLuint m_count=0;                   // int nCells: particles-per-cell (volume control)
    GLuint m_rank=0,m_deficit=0,m_surplus=0,m_rsCtr=0;  // reseeding: per-cell rank + 2 lists + counters
    GLuint m_inflowBuf=0;               // float 2*max(nx,nz): (onshore velocity, surface Y) per column
    GLuint m_surfBuf=0;                 // float nx*nz: SWE surface Y per column (world space)

    // --- SWE coupling (incoming wave -> wavemaker at the sea-side boundary of the slab) ---
    SWEFluid* m_swe=nullptr;
    int       m_seaSide=0;              // 0:-x 1:+x 2:-z 3:+z (sea side = lowest mean bathymetry)
    QVector3D m_onshore;               // onshore direction (unit vector in xz plane)
    int       m_alongLen=0;            // columns along the crest (nz if sea +-x, else nx)
    int       m_inletBand=8;           // wavemaker band thickness (cells) at the sea-side boundary
    float     m_inGain=0.4f;           // blend weight: particle velocity toward SWE onshore velocity
    float     m_inLift=6.0f;           // vertical pull toward SWE surface (feeds the crest)
    GLuint m_groundBuf=0;               // float nx*nz (cell centers) for collision/solid
    GLuint m_renderVAO=0;

    // --- compute programs ---
    QOpenGLShaderProgram *m_p2g=nullptr,*m_norm=nullptr,*m_diverg=nullptr,
                         *m_jacobi=nullptr,*m_subtract=nullptr,*m_g2p=nullptr,
                         *m_extrap=nullptr,   // velocity extrapolation into air (flood-fill)
                         *m_reseed=nullptr,   // reseeding: maintain particle density
                         *m_gravProg=nullptr; // grid-side gravity (submerged bulk)
    // --- render programs ---
    QOpenGLShaderProgram *m_depthProg=nullptr,*m_thickProg=nullptr,*m_surfProg=nullptr;
    QOpenGLShaderProgram *m_blurProg=nullptr;          // bilateral depth smoothing

    // --- surfacing FBOs (depth+thickness at HALF resolution = ~4x less fillrate) ---
    GLuint m_depthFbo=0,m_depthTex=0,m_depthRb=0;
    GLuint m_thickFbo=0,m_thickTex=0;
    GLuint m_blurFbo=0,m_depth2Tex=0;                  // ping-pong buffer for depth blur
    int    m_fboW=0,m_fboH=0;                          // full viewport resolution
    int    m_halfW=0,m_halfH=0;                        // resolution for depth/thickness passes

    int    m_jacobiIters=30;
    int    m_ppc=4;                     // particles per cell at rest (target density)
    float  m_volStiff=1.0f;             // volume control stiffness (anti-clumping)
    float  m_flipness=0.0f;             // 0 = pure APIC (anti-noise); >0 blends in a FLIP delta
    float  m_maxSpeed=60.0f;
    float  m_radius=0.9f;               // particle render radius (world units)
    float  m_sor=1.7f;                  // SOR over-relaxation factor for Poisson (1=pure GS; >1.5 unstable here)
    int    m_extrapSweeps=4;            // air-velocity extrapolation sweep count
    int    m_reseedEvery=8;             // reseeding period in steps (0 = off)
    int    m_stepCount=0;               // step counter (drives reseeding cadence)
    bool   m_hydro=false;               // grid-side gravity + hydrostatic warm-start (default off)

    QOpenGLShaderProgram* makeCompute(const char* path);
    QOpenGLShaderProgram* makeRender(const char* vs,const char* fs);
    GLuint makeBuf(GLsizeiptr bytes, const void* data, GLenum usage);
    void   ensureFbo(int w,int h);
    void   seedParticles();             // bathymetry -> solid/ground + particles + initial conditions
};
#endif // TALLCELLFLIP_H
