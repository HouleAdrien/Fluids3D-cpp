#ifndef GRIDGEOMETRY_H
#define GRIDGEOMETRY_H
#include <QOpenGLFunctions>
#include <QOpenGLShaderProgram>
#include <QOpenGLBuffer>
#include <QImage>
#include <QOpenGLTexture>

struct GridVertexData {
    QVector3D position; // Position of the vertex
    QVector3D normal;   // Normal vector
    QVector2D texCoord; // Texture coordinate
};

enum class TerrainType {
    BeachSynthetic,   // procedural Dean profile + sandbar (dramatic, resolved barrels)
    BeachLitto3D      // real 1 m Hérault bathymetry (Phase 3 ingest)
};


class GridGeometry : protected QOpenGLFunctions
{
public:
    GridGeometry(int _gridWidth,int _gridDepth,TerrainType terrainType);
    ~GridGeometry();

    void initGridGeometry();
    void drawGridGeometry(QOpenGLShaderProgram* program);

    void setTextureHeightMaps(const QImage& image0, const QImage& image1, const QImage& image2, const QImage& image3);
    void setTextureHeightMapsFromPaths(const QString& path0, const QString& path1, const QString& path2, const QString& path3);
    void setHeightMap(const QImage& image);
    float getHeightAtPosition(float x, float z);
    QVector3D getVertex(int index) const;
    GLuint getIndex(int index) const;
    QVector2D getGradientAtPosition(float x, float z);
    bool intersectsRay(const QVector3D &rayOrigin, const QVector3D &rayDirection, float rayLength, QVector3D &intersectionPoint);
    QImage heightMapTexture;
    float maxHeight = 30;

    // Synthetic Dean beach: when set, getHeightAtPosition evaluates the analytic profile
    // directly (in metres) instead of sampling the 8-bit heightmap.
    static constexpr float kSynSeaLevel  = 10.0f;    // still-water level for the synthetic scene (m)
    static constexpr float kDomainMetres = 300.0f;   // physical size of the beach (m), FIXED across resolutions
    // metres-per-cell = kDomainMetres / gridRes. Decouples physical scale from cell count: raising the
    // grid resolution (FLUIDS_GRID_RES) refines the surf/barrel over the SAME 300 m beach instead of
    // shrinking it. The SWE solver and the render morph carry this as dx so the physics stays calibrated.
    float metresPerCell = 1.0f;
    bool m_synthetic = false;
    float syntheticHeight(float x, float z) const;

    // Real Litto3D bathymetry (Phase 3/4): a float heightfield in sim metres, loaded from a binary
    // resource (debug/litto_ingest.py output). When set, getHeightAtPosition bilinear-samples it.
    bool m_litto = false;
    int  m_littoNx = 0, m_littoNz = 0;
    std::vector<float> m_littoField;   // row-major (z outer), sim metres
    void  loadLittoField();
    float littoHeight(float x, float z) const;

    int gridWidth , gridDepth ;
private:
    QOpenGLBuffer arrayBuf;
    QOpenGLBuffer indexBuf;


    QOpenGLTexture* gTextureHeight0;   // Texture for height range 0
    QOpenGLTexture* gTextureHeight1;   // Texture for height range 1
    QOpenGLTexture* gTextureHeight2;   // Texture for height range 2
    QOpenGLTexture* gTextureHeight3;

    std::vector<GridVertexData> vertices;
     std::vector<GLuint> indices;

};

#endif // GRIDGEOMETRY_H
