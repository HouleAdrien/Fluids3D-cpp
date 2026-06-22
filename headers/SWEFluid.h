#ifndef SWEFLUID_H
#define SWEFLUID_H

#include <QOpenGLFunctions>
#include <QOpenGLShaderProgram>
#include <QOpenGLBuffer>
#include <QVector3D>
#include <QVector2D>
#include "GridGeometry.h"
#include <vector>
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
};

enum class Border {
    South,
    East,
    West,
    North
};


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
    void ApplyCurrent(float dt);
    QString fieldStats();   // debug: surface min/max + vitesse max (depuis globalGridInfos)

    // Row-major linear index for the gridWidth x gridDepth field.
    // x in [0, gridWidth), z in [0, gridDepth). All physics arrays (globalGridInfos,
    // tempVertices passed through Advect) use this layout.
    inline int idx(int x, int z) const noexcept { return z * gridWidth + x; }
private:
    void computeNormal();
    QVector3D calculateNormal(float heightLeft, float heightRight, float heightDown, float heightUp);
    void calculateAdjacentHeight();

    void SpreadBorderToGround();
    std::vector<std::vector<int>> vertexIndexMap;
    void Advect(std::vector<VertexData>& deplacement, const std::vector<VertexData>& source, float dt );
    void Update_height( float dt);
    void Update_velocities( float dt);
    float InterpolateWaterH(const std::vector<VertexData>& source, float x, float y);
    QVector2D InterpolateVelocity(const std::vector<VertexData>& source, float x, float y) ;
    QOpenGLBuffer arrayBuf;
    QOpenGLBuffer indexBuf;
    std::vector<VertexData> vertices;
    std::vector<VertexData> globalGridInfos;

    float gravity=-9.81f;

    // --- Calcul SWE sur GPU (compute shaders). m_useGPU = interrupteur CPU/GPU. ---
    bool m_useGPU = true;          // false => ancien chemin CPU (debug/parite)
    bool m_gpuReady = false;
    QOpenGLShaderProgram* m_advectProg = nullptr;
    QOpenGLShaderProgram* m_heightProg = nullptr;
    QOpenGLShaderProgram* m_velProg    = nullptr;
    GLuint m_hBuf[2] = {0,0};       // hauteur, ping-pong
    GLuint m_vBuf[2] = {0,0};       // vitesse, ping-pong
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
    bool usesGPU() const { return m_useGPU; }
    void updateDrawBufferGPU();    // normals + scatter dans le VBO (1x / frame)
    void syncFieldFromGPU();       // readback vers globalGridInfos (consommateurs CPU)
private:

    // Wavemaker ("batteur") : le "courant" genere des vagues regulieres depuis le bord
    // mer. currentBorder est auto-detecte sur le bord le plus profond ("directed by depth")
    // mais reste pilotable par le combo UI.
    bool currentEnabled = false;
    Border currentBorder = Border::North;
    float m_wavePhase = 0.0f;          // avance d'un cran a chaque sous-pas
    float m_wavePhaseSpeed = 0.03f;    // -> frequence des vagues (plus bas = vagues plus longues/espacees)
    float m_waveAmplitude = 6.0f;      // amplitude de la surface libre, en m (knob)
    int   m_waveInletDepth = 3;        // epaisseur de la bande generatrice (cellules)
    Border detectOceanBorder() const;  // bord de plus faible elevation = la mer
};

#endif // SWEFLUID_H
