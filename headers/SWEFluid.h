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

    // Current settings - NOUVEAU SYSTÈME D'IMPULSIONS
    bool currentEnabled = false;
    Border currentBorder = Border::North;
    float currentStrength = 8.0f;      // Amplitude de l'impulsion
    float currentTimer = 0.0f;          // Timer pour les impulsions
    float currentInterval = 0.5f;       // Intervalle entre impulsions (0.5s)
};

#endif // SWEFLUID_H
