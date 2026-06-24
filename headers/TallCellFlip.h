#ifndef TALLCELLFLIP_H
#define TALLCELLFLIP_H
// =============================================================================================
// Mode B / Etape 0 : PROTOTYPE JETABLE (porte de decision) du deferlement volumetrique.
//   Solveur PIC/FLIP staggered MAC sur GPU (compute) dans une DALLE 3D posee sur la bathymetrie,
//   + surfacage screen-space crade (depth->thickness->normales->fresnel/skybox).
//   Vague SCRIPTEE (dam-break sur la pente) : NON couplee a la SWE pour le proto.
// But : repondre OUI/NON a "overturning credible a un framerate acceptable ?" puis decider
//   (Etape 1 = solveur propre) ou jeter. Code volontairement isole pour pouvoir le supprimer net.
//
// ponytail / choix assumes (upgrades si l'Etape 0 dit OUI) :
//   - DALLE a cellules regulieres (pas encore les "tall cells" du bulk de Chentanez-Muller) ;
//   - Jacobi pour la pression (pas de solveur exact) ;
//   - P2G par atomicAdd point fixe (pas d'extension float) ;
//   - pas d'extrapolation de vitesse dans l'air (compense par le blend FLIP) ;
//   - pas d'occlusion par le terrain au surfacage, ni de compositing avec l'eau planaire.
//   Knobs via env FLUIDS_FLIP_* (origin/dims/h/dam) -> calibration sans recompiler.
// =============================================================================================
#include <QOpenGLExtraFunctions>
#include <QOpenGLShaderProgram>
#include <QMatrix4x4>
#include <QVector3D>
#include "GridGeometry.h"

class SWEFluid;   // Etape 2 : couplage SWE -> FLIP (onde incidente = inflow au bord mer)

class TallCellFlip : protected QOpenGLExtraFunctions {
public:
    TallCellFlip(GridGeometry* grid, float waterBase);
    ~TallCellFlip();

    void setSWE(SWEFluid* s) { m_swe = s; }   // source de l'onde incidente (lue cote CPU)
    void init();                       // cree buffers/programmes, seme la vague (contexte GL courant)
    void step(float dt);               // un pas du solveur (P2G->normalize->projection->G2P)
    void render(const QMatrix4x4& proj, const QMatrix4x4& view,
                const QVector3D& camPos, GLuint skyboxCubemap,
                GLuint targetFbo, int vpW, int vpH);

    bool      ready()    const { return m_ready; }
    int       particleCount() const { return m_nP; }
    QVector3D centroid() const { return m_centroid; }   // cadrage capture

private:
    GridGeometry* m_grid;
    float m_base;
    bool  m_ready = false;

    // --- domaine (dalle) ---
    int   m_nx=64, m_ny=24, m_nz=64;
    float m_h=1.0f;
    QVector3D m_origin;                 // coin monde (min x,y,z)
    int   m_nP=0;                       // nb de particules
    QVector3D m_centroid;

    int nCells() const { return m_nx*m_ny*m_nz; }
    int nU()     const { return (m_nx+1)*m_ny*m_nz; }
    int nV()     const { return m_nx*(m_ny+1)*m_nz; }
    int nW()     const { return m_nx*m_ny*(m_nz+1); }

    // --- buffers GPU ---
    GLuint m_posBuf=0, m_velBuf=0;      // vec4 x nP (pos sert aussi de VBO au rendu)
    GLuint m_cBuf=0;                    // S3/APIC : 3 lignes vec4 (cu,cv,cw) par particule
    GLuint m_sumU=0,m_wU=0,m_sumV=0,m_wV=0,m_sumW=0,m_wW=0;   // accumulateurs P2G (int)
    GLuint m_velU=0,m_origU=0,m_velV=0,m_origV=0,m_velW=0,m_origW=0;
    GLuint m_div=0, m_p0=0, m_p1=0;
    GLuint m_cellType=0, m_solidMask=0; // int : 0 air,1 fluide,2 solide
    GLuint m_count=0;                   // int nCells : particules/cellule (controle de volume)
    GLuint m_rank=0,m_deficit=0,m_surplus=0,m_rsCtr=0;  // S2 reseeding : rang/cellule + 2 listes + compteurs
    GLuint m_inflowBuf=0;               // float 2*max(nx,nz) : (vitesse onshore, surface Y) / colonne
    GLuint m_surfBuf=0;                 // C1 : float nx*nz, surface SWE par colonne (Y monde)

    // --- Etape 2 : couplage SWE (onde incidente -> wavemaker au bord mer de la dalle) ---
    SWEFluid* m_swe=nullptr;
    int       m_seaSide=0;              // 0:-x 1:+x 2:-z 3:+z (bord mer = bathy la plus basse)
    QVector3D m_onshore;               // direction vers la cote (unitaire, dans le plan xz)
    int       m_alongLen=0;            // nb de colonnes le long de la crete (nz si sea +-x, sinon nx)
    int       m_inletBand=8;           // epaisseur (cellules) de la bande wavemaker au bord mer
    float     m_inGain=0.4f;           // melange de la vitesse particule vers l'onshore SWE
    float     m_inLift=6.0f;           // rappel vertical vers la surface SWE (alimente la crete)
    GLuint m_groundBuf=0;               // float nx*nz (centres) pour collision/solide
    GLuint m_renderVAO=0;

    // --- programmes compute ---
    QOpenGLShaderProgram *m_p2g=nullptr,*m_norm=nullptr,*m_diverg=nullptr,
                         *m_jacobi=nullptr,*m_subtract=nullptr,*m_g2p=nullptr,
                         *m_extrap=nullptr,   // S1/2.1 : extrapolation vitesse dans l'air
                         *m_reseed=nullptr,   // S2/2.4 : maintien de densite
                         *m_gravProg=nullptr; // C1/3.1 : gravite grille (bulk submerge)
    // --- programmes rendu ---
    QOpenGLShaderProgram *m_depthProg=nullptr,*m_thickProg=nullptr,*m_surfProg=nullptr;
    QOpenGLShaderProgram *m_blurProg=nullptr;          // Etape 4 : lissage bilateral de la depth

    // --- FBO surfacage (Etape 3 : depth+thickness en DEMI-resolution = ~4x moins de fillrate) ---
    GLuint m_depthFbo=0,m_depthTex=0,m_depthRb=0;
    GLuint m_thickFbo=0,m_thickTex=0;
    GLuint m_blurFbo=0,m_depth2Tex=0;                  // ping-pong du lissage de depth
    int    m_fboW=0,m_fboH=0;                          // resolution viewport (pleine)
    int    m_halfW=0,m_halfH=0;                        // resolution des passes depth/thickness

    int    m_jacobiIters=30;
    int    m_ppc=4;                     // particules/cellule au repos (densite cible)
    float  m_volStiff=1.0f;             // raideur du controle de volume (anti-clumping)
    float  m_flipness=0.0f;             // S3 : 0 = APIC pur (anti-bruit) ; >0 melange un delta FLIP
    float  m_maxSpeed=60.0f;
    float  m_radius=0.9f;               // rayon de rendu des particules (monde)
    float  m_sor=1.7f;                  // S1/2.3a : facteur de sur-relaxation du Poisson
    int    m_extrapSweeps=4;            // S1/2.1 : balayages d'extrapolation vitesse dans l'air
    int    m_reseedEvery=8;             // S2/2.4 : reseeding tous les N pas (0 = off)
    int    m_stepCount=0;               // compteur de pas (cadence du reseeding)
    bool   m_hydro=false;               // C1/3.1 : gravite grille + warm-start hydrostatique (def off)

    QOpenGLShaderProgram* makeCompute(const char* path);
    QOpenGLShaderProgram* makeRender(const char* vs,const char* fs);
    GLuint makeBuf(GLsizeiptr bytes, const void* data, GLenum usage);
    void   ensureFbo(int w,int h);
    void   seedParticles();             // bathymetrie -> solide/sol + particules + dam-break
};
#endif // TALLCELLFLIP_H
