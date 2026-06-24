#ifndef SWEFLUID_H
#define SWEFLUID_H

#include <QOpenGLFunctions>
#include <QOpenGLShaderProgram>
#include <QOpenGLBuffer>
#include <QVector3D>
#include <QVector2D>
#include "GridGeometry.h"
#include <vector>
#include <deque>
#include <cstdint>
#include <QElapsedTimer>
#include <QOpenGLExtraFunctions>
#include <QOpenGLContext>
#include <QDebug>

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
    float isWaveFront = 0.0f;  // U5/Phase3: 1.0 si front de vague (deferlement) detecte
};

enum class Border {
    South,
    East,
    West,
    North
};

// §0 : representation du deferlement, commutable a l'IHM.
//   ParametricTube : tube hybride (garde la SWE, nappe parametrique) — Mode A.
//   TallCellFlip   : volumetrique tall-cell + FLIP — Mode B (stub no-op pour l'instant).
enum class BreakMode { ParametricTube, TallCellFlip };


class SWEFluid : protected QOpenGLFunctions {
public:
    SWEFluid(GridGeometry* _grid,int _BaseWaterHeight);
    ~SWEFluid();

    int gridWidth, gridDepth;
    int BaseWaterHeight;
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
    QString fieldStats();   // debug: surface min/max + vitesse max (depuis globalGridInfos)

    // --- U5/Phase3 : rouleau deferlant (genere a partir des fronts detectes en §A) ---
    void updateBreakingWaves(float dt);              // CPU, 1x/frame : detecte + construit le rouleau
    void drawWaveRoller(QOpenGLShaderProgram* prog); // dessine le maillage du rouleau (whitewater)
    void drawSpray(QOpenGLShaderProgram* prog);      // §1B : gouttelettes (point sprites additifs)
    bool hasSpray() const { return m_sprayVertCount > 0; }
    int  sprayCount() const { return m_sprayVertCount; }
    void setBreakingEnabled(bool e) { m_breakingEnabled = e; }
    void setBreakMode(BreakMode m)  { m_breakMode = m; }
    BreakMode breakMode() const     { return m_breakMode; }
    bool hasRoller() const { return m_rollerVertCount > 0; }
    QVector3D rollerCentroid() const { return m_rollerCentroid; }  // pour cadrer la capture sur le break

    // --- Tuning live (exposes les knobs env-var a l'IHM ; appliques a chaud, sans rebuild) ---
    void setWaveAmplitude(float v)  { m_waveAmplitude  = v; }
    void setWaveFrequency(float v)  { m_wavePhaseSpeed = v; }
    void setCrestLambda(float v)    { m_crestLambda    = v; }
    void setBreakDepthRatio(float v){ m_breakDepthRatio= v; }
    void setSheetLead(float v)      { m_sheetLead      = v; }
    void setSheetLaunch(float v)    { m_sheetLaunch    = v; }
    void setSheetLife(float v)      { m_sheetLife      = v; }
    // Getters pour amorcer le tuning IHM depuis les defauts/env (sans les ecraser).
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

    // --- Calcul SWE sur GPU (compute shaders, zero-copy). ---
    bool m_gpuReady = false;
    QOpenGLShaderProgram* m_advectProg = nullptr;
    QOpenGLShaderProgram* m_heightProg = nullptr;
    QOpenGLShaderProgram* m_velProg    = nullptr;
    GLuint m_hBuf[2] = {0,0};       // hauteur, ping-pong
    GLuint m_vBuf[2] = {0,0};       // vitesse, ping-pong
    GLuint m_hTmp = 0;              // U3: phi^ intermediaire (forward) pour MacCormack
    GLuint m_vTmp = 0;
    QOpenGLShaderProgram* m_macProg = nullptr;  // U3: passe 2 MacCormack (GPU-only)
    QOpenGLShaderProgram* m_waveProg = nullptr; // U2: batteur GPU (wavemaker.comp)
    QOpenGLShaderProgram* m_dissipProg = nullptr; // U5 §E: dissipation au deferlement
    // Layer 2 : champ d'ecume advecte (foam.comp). Ping-pong + 3 taux calibrables.
    QOpenGLShaderProgram* m_foamProg = nullptr;
    GLuint m_foamBuf[2] = {0,0};
    int    m_foamSrc = 0;
    // Couche absorbante (sponge) sur les bords non generateurs -> pas d'accumulation/seiche (drawback).
    QOpenGLShaderProgram* m_spongeProg = nullptr;
    int    m_spongeBand     = 20;    // epaisseur de la bande (cellules)
    float  m_spongeStrength = 3.0f;  // taux de relaxation vers le repos (1/s)
    float  m_foamGenBreak = 4.0f;  // generation au deferlement (1/s)
    float  m_foamGenShore = 2.5f;  // generation au rivage (1/s)
    float  m_foamDecay    = 0.7f;  // disparition (1/s) -> duree de vie ~1.4 s
    int    m_src = 0;
    std::vector<float> m_hCPU;
    std::vector<float> m_vCPU;      // (x,z) -> 2 floats / cellule
    void initCompute();
    void uploadFieldsToGPU();
    void readFieldsFromGPU();
    void shallowWaterStepGPU(float dt);   // 3 passes SWE sur GPU (sans copie CPU)

    // --- Etape 2 : zero-copy. Le compute ecrit directement dans le VBO dessine. ---
    QOpenGLShaderProgram* m_normalProg  = nullptr;
    QOpenGLShaderProgram* m_scatterProg = nullptr;
    GLuint m_groundBuf = 0;        // groundHeight par cellule (statique)
    GLuint m_normalBuf = 0;        // vec4 normales (ecrit par normals.comp)
    GLuint m_mapBuf    = 0;        // cellToVertex (statique, -1 = seche/bord)
    bool   m_fieldDirty = true;    // le champ CPU doit etre re-uploade vers le GPU
    int    m_vertexCount = 0;      // nb de sommets dans le VBO (cellules mouillees)

public:
    void updateDrawBufferGPU();    // normals + scatter dans le VBO (1x / frame)
    void syncFieldFromGPU();       // readback vers globalGridInfos (consommateurs CPU)
private:

    // Wavemaker ("batteur") : le "courant" genere des vagues regulieres depuis le bord
    // mer. currentBorder est auto-detecte sur le bord le plus profond ("directed by depth")
    // mais reste pilotable par le combo UI.
    bool currentEnabled = false;
    Border currentBorder = Border::North;
    float m_wavePhase = 0.0f;          // phase du batteur (rad), avance de omega*dt par sous-pas
    float m_wavePhaseSpeed = 0.8f;     // omega (rad/s) du batteur : ~0.8 -> periode ~8 s (houle). Plus bas = vagues plus longues.
    float m_waveAmplitude = 5.0f;      // amplitude de la surface libre, en m (knob) ; 5 -> deferle par defaut (avec sponge anti-drawback)
    float m_crestLambda   = 45.0f;     // longueur d'onde LE LONG de la crete (cellules ; 0 = front uniforme)
                                       // -> mer a cretes courtes : seuls les ventres deferlent (rouleaux localises)
    float m_crestDriftSpd = 0.20f;     // derive de l'enveloppe le long de la crete (x m_wavePhase)
    float m_velClamp      = 2.0f;      // U3 : borne |u| <= velClamp*sqrt(g*h). Depuis le fix *dt, |u| est
                                       // PHYSIQUE (~celerite) -> clamp CFL serre ~2 (avant 40 = vitesse non bornee).
    float m_macStrength   = 0.3f;      // U3 : dosage MacCormack (0=semi-lag lisse, 1=plein/anti-diffusif)
                                       // 0.3 = surface lisse (peu de sous-vagues) tout en deferlant.
    // U5/Phase3 : deferlement par breaker index bathymetrique (depth-limited), cf. scatter.comp
    // et detectFrontCPU. Deferle quand profondeur au repos < ratio * waveH.
    // McCowan : H/d ~ 0.78 (H = hauteur creux-a-crete). Ici waveH = crete au-dessus du repos
    // ~ H/2, donc 2*waveH/stillDepth > 0.78  <=>  stillDepth < 2.56*waveH. D'ou ratio ~2.5.
    float m_breakDepthRatio= 3.5f;     // ratio du breaker index (physique ~2.56 ; monte -> zone de surf plus large, deferle plus tot)
    float m_breakDissip    = 0.02f;    // U5 §E : fraction de waveH dissipee/pas sur un front deferlant
    float m_lastDt         = 0.016f;   // dernier dt de pas

    // --- U5/Phase3 : rouleau deferlant facon Thurey et al. 2007 (systeme STATEFUL) ---
    // Le maillage rendu reste un soup de triangles interleaves (pos/normal/uv).
    struct RollerVertex { float px,py,pz; float nx,ny,nz; float u,v; }; // 8 floats, interleave
    bool  m_breakingEnabled = true;
    BreakMode m_breakMode   = BreakMode::ParametricTube;
    std::vector<RollerVertex> m_rollerVerts;   // triangles non-indexes (whitewater)
    QOpenGLBuffer m_rollerBuf;                  // VBO dynamique du rouleau
    bool  m_rollerBufReady = false;
    int   m_rollerVertCount = 0;
    QVector3D m_rollerCentroid;                // centre des sommets du rouleau (cadrage capture)
    int   m_rollerCap       = 4000;            // garde-fou perf (cellules de front) ; log si depasse
    bool  detectFrontCPU(int i, int j) const;  // meme critere que scatter.comp, cote CPU
    int   m_waveInletDepth = 3;        // epaisseur de la bande generatrice (cellules)
    Border detectOceanBorder() const;  // bord de plus faible elevation = la mer

    // Nappe (wave sheet) facon papier : chaque POINT de la ligne de crete porte une trainee
    // de particules (une emise tous les t_g). La nappe se construit en cousant les trainees
    // de points VOISINS -> connectivite PAR POINT (Fig.5). Les insertions/suppressions de
    // points (resample) donnent naturellement les "connection shapes" (trainees de longueurs
    // differentes -> on coud sur min(len)).
    struct Particle { QVector3D pos, vel; float age = 0.f; bool landed = false; };
    struct LinePt {
        QVector2D p, ul;                 // coord grille + vitesse fluide (= u_l) au point
        std::deque<Particle> trail;      // particules emises (front = la plus recente, a la crete)
    };
    struct WaveLine {
        std::vector<LinePt> pts;         // points de crete PERSISTANTS (trainees attachees)
        float emitAccum = 0.0f;          // accumulateur d'emission (-> t_g), en temps sim
        bool  matched   = false;         // un front detecte l'a rafraichie cette frame
        float unmatchedT = 0.0f;         // §B/Fig4 : temps sim sans redetection -> advection + grace avant mort
        float breakStage = 0.0f;         // §1A : 0=crete ronde .. 1=tube enroule (ramp pendant le break)
    };
    std::vector<WaveLine> m_lines;

    // Constantes du papier + calibration (toutes pilotables par FLUIDS_* sans recompiler).
    // Papier : seuls pH=1/4 et pd=2dx sont chiffres ; pv, pm, tg sont "user-defined".
    // IMPORTANT : la nappe s'integre en TEMPS SIM REEL (dt_sim = nbPas*dtSWE, passe par
    // l'appelant) avec la vitesse fluide. Depuis le fix *dt de update_velocities, |u| est
    // PHYSIQUE (~celerite, dizaines de m/s) -> gravite/durees de nappe sont desormais physiques
    // (sheetG ~ -g reel), plus les grands nombres "unites sim" d'avant.
    float m_pv     = 0.004f;     // Eq.9 : influence de la hauteur sur u_s (petit -> n'inflate pas trop le jet)
    float m_pm     = 0.60f;      // masse retiree/impact + epaisseur de nappe x'=x+pm*n
    float m_tg     = 0.040f;     // intervalle d'emission, en SECONDES SIM (-> rangees de la nappe)
    float m_sheetG    = -9.81f;  // gravite de la nappe (m/s^2 physique depuis le fix vitesse).
    float m_sheetLead = 1.50f;   // facteur sur u_l : le jet AVANT relatif = (lead-1)*|ul| fait basculer la lèvre
                                 // par-dessus la face (déferlement plongeant). Haut = projette loin devant.
    float m_sheetLaunch = 0.25f; // composante VERTICALE initiale (x |us|). PETIT par rapport a l'avance, sinon
                                 // la nappe part droit en l'air (jet vertical) au lieu de plonger vers l'avant.
    // CLE du basculement (#3) : la particule doit VIVRE assez longtemps pour finir son arc
    // (monter -> basculer -> replonger -> toucher l'eau ~ 2*launch*|us|/|g|), sinon on ne voit que
    // le front montant = un mur a ~90 qui retombe sans s'enrouler. L'empreinte reste compacte car la
    // nappe est portee par la crete (les particules culent a l'impact = la replonge).
    float m_sheetLife = 1.20f;   // duree de vie d'une particule, en SECONDES SIM (assez pour boucler l'arc)
    float m_sheetGrace = 0.05f;  // §B/Fig4 : duree (sim) ou une ligne non redetectee survit en s'advecant
                                 // (au lieu d'etre tuee) -> tue le clignotement du rouleau entre 2 detections.
    int   m_sheetColsCap = 64;   // points max/ligne (resolution du maillage le long de la crete)
    float m_dtSim = 0.0016f;     // temps sim ecoule depuis le dernier update (fixe par l'appelant)
    void  updateWaveLines();     // §B : detecte fronts -> rafraichit/persiste m_lines
    void  emitAndIntegrate();    // §5 : emission par t_g + integration Euler + collision
    void  buildRollerMesh();     // §6 : maillage nappe (epaisseur pm*n, normales, UV mousse)
    float fluidAtGrid(float gx, float gz) const;  // hauteur fluide bilineaire (collision)
    // Couplage retour : a l'impact d'une particule, H(x)-=pm et +pm/8 aux 8 voisins (conserve le
    // volume). Applique directement a globalGridInfos.waterHeight -> re-uploade au pas suivant
    // (m_fieldDirty) : pas de nouveau shader/buffer (le champ CPU est deja la source d'upload).
    void  recordImpact(float gx, float gz);
    float m_coupleGain = 0.05f;  // dosage du couplage retour (0 = nappe passive ; knob FLUIDS_COUPLE)
    bool  m_impacted   = false;

    // --- §1B : spray / eclaboussures. Gouttelettes balistiques jetees a la levre des tubes en
    // cours d'enroulement (breakStage eleve). Systeme plat (pas de trainees) : emission dans
    // buildRollerMesh, integration + maillage point-sprite dans updateSpray. Rendu additif.
    struct SprayParticle { QVector3D pos, vel; float age = 0.f, life = 0.9f; };
    struct SprayVert { float px, py, pz, t; };   // pos + age/life (0=neuf .. 1=mort) pour le shader
    std::vector<SprayParticle> m_spray;
    std::vector<SprayVert>     m_sprayVerts;
    QOpenGLBuffer m_sprayBuf;
    bool  m_sprayBufReady  = false;
    int   m_sprayVertCount = 0;
    float m_sprayLife = 0.9f;     // duree de vie (s sim) d'une gouttelette
    int   m_sprayCap  = 3000;     // garde-fou : au-dela on n'emet plus
    uint32_t m_rng = 0x9e3779b9u; // LCG deterministe (capture reproductible) ; pas de std::rand global
    float frand();                // [0,1) deterministe
    void  emitSprayAt(const QVector3D& lip, const QVector3D& fwd, float speed);
    void  updateSpray();          // §1B : integre, tue, remplit m_sprayVerts
};

#endif // SWEFLUID_H
