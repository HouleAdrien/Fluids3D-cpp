#include "../headers/GridGeometry.h"
#include <QVector2D>
#include <QVector3D>
#include <QOpenGLVertexArrayObject>
#include <QFile>
#include <vector>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdint>


GridGeometry::GridGeometry(int _gridWidth,int _gridDepth,TerrainType terrainType) : indexBuf(QOpenGLBuffer::IndexBuffer) {
    initializeOpenGLFunctions();

    gridWidth = _gridWidth;
    gridDepth = _gridDepth;
    metresPerCell = kDomainMetres / static_cast<float>(gridDepth);  // fixed physical domain
    switch (terrainType) {
    case TerrainType::BeachSynthetic:
        // Procedural Dean profile — no PNG. getHeightAtPosition evaluates it analytically.
        m_synthetic = true;
        break;
    case TerrainType::BeachLitto3D:
        // Real 1 m Litto3D bathymetry (Hérault). Falls back to the synthetic profile if the
        // baked heightfield resource is missing.
        loadLittoField();
        if (!m_litto) m_synthetic = true;
        break;
    }



    arrayBuf.create();
    indexBuf.create();

    setTextureHeightMapsFromPaths(":/Images/sand.jpg", ":/Images/sand.jpg", ":/Images/rock.png", ":/Images/rock.png");


    initGridGeometry();
}

GridGeometry::~GridGeometry() {
    arrayBuf.destroy();
    indexBuf.destroy();

    delete gTextureHeight0;
    delete gTextureHeight1;
    delete gTextureHeight2;
    delete gTextureHeight3;
}

void GridGeometry::setHeightMap(const QImage& image) {
    heightMapTexture = image;
}


void GridGeometry::setTextureHeightMaps(const QImage& image0, const QImage& image1, const QImage& image2, const QImage& image3) {
    // Assuming gTextureHeight0, gTextureHeight1, gTextureHeight2, and gTextureHeight3 are QOpenGLTexture pointers in your class

        gTextureHeight0 = new QOpenGLTexture(image0);
        gTextureHeight1 = new QOpenGLTexture(image1);
        gTextureHeight2 = new QOpenGLTexture(image2);
        gTextureHeight3 = new QOpenGLTexture(image3);

}

void GridGeometry::setTextureHeightMapsFromPaths(const QString& path0, const QString& path1, const QString& path2, const QString& path3) {
    QImage image0(path0);
    QImage image1(path1);
    QImage image2(path2);
    QImage image3(path3);

   if(image0.isNull() ){
        qWarning() << "No image found for rockGrass.";
        return;
    }
   if(image1.isNull() ){
        qWarning() << "No image found for grass.";
        return;
   }
   if(image2.isNull() ){
        qWarning() << "No image found for rock.";
        return;
   }
   if(image3.isNull() ){
        qWarning() << "No image found for snow.";
        return;
   }

    setTextureHeightMaps(image0, image1, image2, image3);
}

// Synthetic Dean equilibrium beach: depth d(y) = A * y^(2/3) offshore of an interior
// shoreline (concave-up so the inner surf is steeper than offshore -> it plunges), plus a
// Gaussian sandbar where plunging concentrates, and a gently rising dry beach behind the
// shoreline. Shore-normal axis = z; sea at z=0 (North -> deepest border -> wavemaker),
// land toward high z. 1 cell = 1 m. ponytail: constants in-line; promote to FLUIDS_* if
// scene tuning across rebuilds gets painful.
float GridGeometry::syntheticHeight(float /*x*/, float z) const {
    // Compact + steep, all in METRES (resolution-independent). The semi-Lagrangian SWE advection
    // diffuses waves over distance, so the surf zone must sit CLOSE to the wavemaker (~80-120 m) or
    // the swell decays before it can shoal. A prominent, steep-faced sandbar concentrates plunging.
    const float A         = 0.38f;                  // Dean sediment scale (deeper -> taller breakers)
    const float zShore    = 0.42f * kDomainMetres;  // shoreline near interior (~126 m from North)
    const float landSlope = 0.10f;                  // dry beach rise behind the shoreline (m/m)
    const float barDist   = 30.0f;                  // sandbar offshore distance (m from shore)
    const float barAmp    = 2.2f;                   // bar height above the Dean bed (m) — steep face
    const float barWidth  = 14.0f;                  // bar half-width (m)

    const float zM = z * metresPerCell;             // cell index -> metres
    const float y  = zShore - zM;                   // distance offshore (>0 seaward of shoreline), m
    if (y <= 0.0f) {                                // dry beach
        return kSynSeaLevel + landSlope * (-y);
    }
    float depth = A * std::pow(y, 2.0f / 3.0f);
    depth -= barAmp * std::exp(-((y - barDist) * (y - barDist)) / (2.0f * barWidth * barWidth));
    depth = std::max(0.0f, depth);                  // never above sea level offshore
    return kSynSeaLevel - depth;
}

// Load the baked Litto3D heightfield (debug/litto_ingest.py output) from the qrc resource.
// Format: int32 nx, int32 nz, float domainMetres, then nz*nx float32 ground (sim metres, row-major).
void GridGeometry::loadLittoField() {
    QFile f(":/Images/litto_scene.f32");
    if (!f.open(QIODevice::ReadOnly)) { qWarning() << "Litto3D: resource missing, falling back to synthetic."; return; }
    QByteArray hdr = f.read(12);
    if (hdr.size() < 12) { qWarning() << "Litto3D: bad header."; return; }
    const int32_t* hi = reinterpret_cast<const int32_t*>(hdr.constData());
    m_littoNx = hi[0]; m_littoNz = hi[1];
    const float domainMetres = *reinterpret_cast<const float*>(hdr.constData() + 8);
    const qint64 n = qint64(m_littoNx) * m_littoNz;
    QByteArray body = f.read(n * 4);
    if (body.size() != n * 4 || n <= 0) { qWarning() << "Litto3D: bad body size."; m_littoNx = m_littoNz = 0; return; }
    m_littoField.resize(static_cast<size_t>(n));
    memcpy(m_littoField.data(), body.constData(), n * 4);
    metresPerCell = domainMetres / static_cast<float>(gridDepth);   // fixed physical domain for this scene
    m_litto = true;
    qDebug() << "Litto3D loaded" << m_littoNx << "x" << m_littoNz << "domain" << domainMetres << "m, mpc" << metresPerCell;
}

// Bilinear sample of the Litto3D field. x,z are sim cell indices; map to the native raster.
float GridGeometry::littoHeight(float x, float z) const {
    const float fx = std::clamp(x / gridWidth, 0.0f, 1.0f) * (m_littoNx - 1);
    const float fz = std::clamp(z / gridDepth, 0.0f, 1.0f) * (m_littoNz - 1);
    const int x0 = std::clamp(int(std::floor(fx)), 0, m_littoNx - 1), x1 = std::min(x0 + 1, m_littoNx - 1);
    const int z0 = std::clamp(int(std::floor(fz)), 0, m_littoNz - 1), z1 = std::min(z0 + 1, m_littoNz - 1);
    const float tx = fx - x0, tz = fz - z0;
    auto at = [&](int px, int pz){ return m_littoField[static_cast<size_t>(pz) * m_littoNx + px]; };
    const float r0 = at(x0, z0) * (1 - tx) + at(x1, z0) * tx;
    const float r1 = at(x0, z1) * (1 - tx) + at(x1, z1) * tx;
    return r0 * (1 - tz) + r1 * tz;
}

float GridGeometry::getHeightAtPosition(float x, float z) {
    if (m_litto)     return littoHeight(x, z);
    if (m_synthetic) return syntheticHeight(x, z);

    // Ensure that x and z are within the bounds of the grid
    if (x < 0.0f || x >= gridWidth || z < 0.0f || z >= gridDepth) {
        return 0.0f; // Return a default height or an out-of-bounds value
    }

    // Bilinear sample of the heightmap's red channel. The map is 8-bit (256 levels) over
    // maxHeight, so nearest sampling terraces the terrain into visible steps and makes the
    // wet/dry coastline a staircase. Bilinear interpolates the 4 nearest texels -> smooth
    // slope -> smooth shoreline. (Phase 1, docs/REALISM_PLAN.md)
    const int   W = heightMapTexture.width(), H = heightMapTexture.height();
    const float fx = x / static_cast<float>(gridWidth)  * W - 0.5f;
    const float fz = z / static_cast<float>(gridDepth)  * H - 0.5f;
    const int   x0 = std::clamp(int(std::floor(fx)), 0, W - 1), x1 = std::clamp(x0 + 1, 0, W - 1);
    const int   z0 = std::clamp(int(std::floor(fz)), 0, H - 1), z1 = std::clamp(z0 + 1, 0, H - 1);
    const float tx = std::clamp(fx - std::floor(fx), 0.0f, 1.0f);
    const float tz = std::clamp(fz - std::floor(fz), 0.0f, 1.0f);
    auto red = [&](int px, int pz){ return float(heightMapTexture.pixelColor(px, pz).red()); };
    const float r0 = red(x0, z0) * (1.0f - tx) + red(x1, z0) * tx;
    const float r1 = red(x0, z1) * (1.0f - tx) + red(x1, z1) * tx;
    return (r0 * (1.0f - tz) + r1 * tz) / 255.0f * maxHeight;
}

QVector2D GridGeometry::getGradientAtPosition(float x, float z) {
    // Step size for gradient calculation
    float stepSize = 1.0f;

    // Ensure that x and z are within the bounds of the grid
    if (x < 0.0f || x >= gridWidth || z < 0.0f || z >= gridDepth) {
        return QVector2D(0.0f, 0.0f); // Return zero gradient for out-of-bounds
    }

    // Calculate heights at neighboring positions
    float heightX1 = getHeightAtPosition(x + stepSize, z);
    float heightX2 = getHeightAtPosition(x - stepSize, z);
    float heightZ1 = getHeightAtPosition(x, z + stepSize);
    float heightZ2 = getHeightAtPosition(x, z - stepSize);

    // Calculate gradient
    float dX = (heightX1 - heightX2) / (2.0f * stepSize);
    float dZ = (heightZ1 - heightZ2) / (2.0f * stepSize);

    return QVector2D(dX, dZ);
}


bool GridGeometry::intersectsRay(const QVector3D &rayOrigin, const QVector3D &rayDirection, float rayLength, QVector3D &intersectionPoint) {
    float tolerance = 0.2f; // Tolerance for intersection
    float stepSize = 1.0f; // Tune this value as needed

    for (float t = 0.0f; t <= rayLength; t += stepSize) {
        QVector3D pointOnRay = rayOrigin + rayDirection.normalized() * t;
        float x = pointOnRay.x();
        float z = pointOnRay.z();
        if(x>0 && z> 0 && x<gridWidth && z < gridDepth)
        {
            float terrainHeight = getHeightAtPosition(x,z);

            // Check if the ray's y-coordinate is within the tolerance range of the terrain height
            if (std::abs(pointOnRay.y() - terrainHeight) <= tolerance) {
                intersectionPoint = QVector3D(pointOnRay.x(), terrainHeight, pointOnRay.z());
                return true; // Ray intersects the terrain within the tolerance range
            }
        }

    }

    return false; // No intersection found within the tolerance range
}



void GridGeometry::initGridGeometry() {
    QVector3D normal(0.0f, 1.0f, 0.0f); // Normal pointing upwards


    for (int z = 0; z < gridDepth; ++z) {
        for (int x = 0; x < gridWidth; ++x) {
            // Calculate texture coordinates based on original dimensions
            QVector2D texCoord(static_cast<float>(x) / gridWidth, static_cast<float>(z) / gridDepth);

            // Calculate height based on original dimensions
            float height = getHeightAtPosition(static_cast<float>(x) , static_cast<float>(z) );

            vertices.push_back({QVector3D(x , height, z ), normal, texCoord});
        }
    }


    for (int z = 0; z < gridDepth - 1; ++z) {
        for (int x = 0; x < gridWidth - 1; ++x) {
            // First triangle in the quad
            indices.push_back(z * gridWidth + x);
            indices.push_back((z + 1) * gridWidth + x);
            indices.push_back(z * gridWidth + x + 1);

            // Second triangle in the quad
            indices.push_back(z * gridWidth + x + 1);
            indices.push_back((z + 1) * gridWidth + x);
            indices.push_back((z + 1) * gridWidth + x + 1);
        }
    }

    arrayBuf.bind();
    arrayBuf.allocate(vertices.data(), static_cast<int>(vertices.size()) * sizeof(GridVertexData));

    indexBuf.bind();
    indexBuf.allocate(indices.data(), static_cast<int>(indices.size()) * sizeof(GLuint));
}

void GridGeometry::drawGridGeometry(QOpenGLShaderProgram* program) {
    arrayBuf.bind();
    indexBuf.bind();

    quintptr offset = 0;

    // Position attribute
    int vertexLocation = program->attributeLocation("vertex");
    program->enableAttributeArray(vertexLocation);
    program->setAttributeBuffer(vertexLocation, GL_FLOAT, offset, 3, sizeof(GridVertexData));

    offset += sizeof(QVector3D);

    // Normal attribute
    int normalLocation = program->attributeLocation("normal");
    program->enableAttributeArray(normalLocation);
    program->setAttributeBuffer(normalLocation, GL_FLOAT, offset, 3, sizeof(GridVertexData));

    offset += sizeof(QVector3D); // Offset for the normal vector

    // Texture coordinate attribute (if needed)
    int texcoordLocation = program->attributeLocation("texCoord");
    program->enableAttributeArray(texcoordLocation);
    program->setAttributeBuffer(texcoordLocation, GL_FLOAT, offset, 2, sizeof(GridVertexData));
    auto checkGLError = [this](const char* action) {
        GLenum err = glGetError();
        if (err != GL_NO_ERROR) {
            qWarning() << "OpenGL error after" << action << ":" << err;
        }
    };

    // Texture binding and checking
    auto bindTextureWithCheck = [&](QOpenGLTexture* texture, GLenum textureUnit, const char* uniformName, int unitIndex) {
        if (texture) {
            glActiveTexture(textureUnit);
            texture->bind();
            program->setUniformValue(uniformName, unitIndex);
            checkGLError(uniformName);
        }
    };

    program->setUniformValue("maxHeight", maxHeight);

    bindTextureWithCheck(gTextureHeight0, GL_TEXTURE1, "gTextureHeight0", 1);
    bindTextureWithCheck(gTextureHeight1, GL_TEXTURE2, "gTextureHeight1", 2);
    bindTextureWithCheck(gTextureHeight2, GL_TEXTURE3, "gTextureHeight2", 3);
    bindTextureWithCheck(gTextureHeight3, GL_TEXTURE4, "gTextureHeight3", 4);

    glDrawElements(GL_TRIANGLES, indexBuf.size() / sizeof(GLuint), GL_UNSIGNED_INT, nullptr);

    arrayBuf.release();
    indexBuf.release();
}


// Implement the getVertex and getIndex methods
QVector3D GridGeometry::getVertex(int index) const {
    if (index < 0 || index >= static_cast<int>(vertices.size())) {
        return QVector3D(); 
    }
    return vertices[index].position;
}

GLuint GridGeometry::getIndex(int index) const {
    if (index < 0 || index >= static_cast<int>(indices.size())) {
        return 0; 
    }
    return indices[index];
}
