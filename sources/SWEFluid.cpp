#include "../headers/SWEFluid.h"
#include <QVector2D>
#include <QVector3D>
#include <QOpenGLVertexArrayObject>
#include <vector>
#include <cstddef>
#include <cstring>
#include <math.h>

// scatter.comp ecrit dans le VBO en supposant 15 floats serres / sommet, a ces offsets.
// Ces asserts cassent la compilation si VertexData change de layout.
static_assert(sizeof(VertexData) == 15 * sizeof(float), "scatter.comp: VertexData doit faire 15 floats serres");
static_assert(offsetof(VertexData, position)    ==  0, "scatter.comp offset");
static_assert(offsetof(VertexData, normal)      == 12, "scatter.comp offset");
static_assert(offsetof(VertexData, waterHeight) == 32, "scatter.comp offset");
static_assert(offsetof(VertexData, velocity)    == 36, "scatter.comp offset");
static_assert(offsetof(VertexData, fluidHeight) == 48, "scatter.comp offset");

SWEFluid::SWEFluid(GridGeometry* _grid,int _BaseWaterHeight) : indexBuf(QOpenGLBuffer::IndexBuffer) {
    initializeOpenGLFunctions();
    grid = _grid;
    gridDepth = grid->gridDepth;
    gridWidth = grid->gridWidth;
    BaseWaterHeight =_BaseWaterHeight;
    // FLUIDS_CPU=1 force le chemin CPU (test de parite sans recompiler).
    if (!qEnvironmentVariable("FLUIDS_CPU").isEmpty()) m_useGPU = false;
    arrayBuf.create();
    indexBuf.create();

    initGridGeometry();
}

SWEFluid::~SWEFluid() {
    arrayBuf.destroy();
    indexBuf.destroy();
    // Free GPU compute resources. Caller (cleanup/RebuildMesh) makes the context current.
    delete m_advectProg;
    delete m_heightProg;
    delete m_velProg;
    delete m_normalProg;
    delete m_scatterProg;
    if (m_gpuReady) {
        if (QOpenGLContext* ctx = QOpenGLContext::currentContext()) {
            QOpenGLExtraFunctions* ef = ctx->extraFunctions();
            ef->glDeleteBuffers(2, m_hBuf);
            ef->glDeleteBuffers(2, m_vBuf);
            ef->glDeleteBuffers(1, &m_groundBuf);
            ef->glDeleteBuffers(1, &m_normalBuf);
            ef->glDeleteBuffers(1, &m_mapBuf);
        }
    }
}
void SWEFluid::initGridGeometry() {
    QVector3D normal(0.0f, 1.0f, 0.0f); // Normal pointing upwards

    std::vector<GLushort> indices;
    vertexIndexMap = std::vector<std::vector<int>>(gridWidth, std::vector<int>(gridDepth, -1));
    int vertexCounter = 0;

    // Reserve to avoid reallocations and to match row-major layout exactly:
    // globalGridInfos[idx(x, z)] with idx(x, z) = z * gridWidth + x.
    globalGridInfos.reserve(static_cast<size_t>(gridWidth) * gridDepth);

    // Row-major iteration (z outer, x inner) so push_back order == idx(x, z).
    for (int z = 0; z < gridDepth; ++z) {
        for (int x = 0; x < gridWidth; ++x) {
            float terrainHeight = grid->getHeightAtPosition(x, z);

            // Visible water vertex (only where terrain is below the base water level)
            if (terrainHeight <= BaseWaterHeight) {
                VertexData vertex;
                vertex.position = QVector3D(x, terrainHeight, z);
                vertex.normal = normal;
                vertex.waterHeight = BaseWaterHeight - terrainHeight;
                vertex.velocity = QVector2D(0, 0);
                vertex.groundHeight = terrainHeight;
                vertex.fluidHeight = vertex.waterHeight + vertex.groundHeight;
                vertex.texCoord = QVector2D(static_cast<float>(x) / gridWidth, static_cast<float>(z) / gridDepth);
                vertex.isBorder = 0.0f;
                if (x > 0               && grid->getHeightAtPosition(x - 1, z) > BaseWaterHeight) vertex.isBorder = 1.0f;
                if (x < gridWidth - 1   && grid->getHeightAtPosition(x + 1, z) > BaseWaterHeight) vertex.isBorder = 1.0f;
                if (z > 0               && grid->getHeightAtPosition(x, z - 1) > BaseWaterHeight) vertex.isBorder = 1.0f;
                if (z < gridDepth - 1   && grid->getHeightAtPosition(x, z + 1) > BaseWaterHeight) vertex.isBorder = 1.0f;

                vertices.push_back(vertex);
                vertexIndexMap[x][z] = vertexCounter++;
            }

            // Full simulation cell (always pushed; used by the SWE step).
            // Bathymetry is injected into groundHeight so fluidHeight = h + ground
            // reflects the real sea floor (prerequisite for shoaling/breaking).
            // waterHeight is the water column depth: still sea => flat surface at
            // BaseWaterHeight, so h = BaseWaterHeight - ground (0 where land emerges).
            VertexData cell;
            cell.normal = normal;
            cell.groundHeight = terrainHeight;
            cell.waterHeight = std::max(0.0f, static_cast<float>(BaseWaterHeight) - terrainHeight);
            cell.velocity = QVector2D(0, 0);
            cell.isBorder = 0.0f;
            cell.fluidHeight = cell.waterHeight + cell.groundHeight;
            cell.position = QVector3D(x, cell.fluidHeight, z);
            cell.texCoord = QVector2D(static_cast<float>(x) / gridWidth, static_cast<float>(z) / gridDepth);
            globalGridInfos.push_back(cell);
        }
    }

    // Now create indices
    for (int x = 0; x < gridWidth - 1; ++x) {
        for (int z = 0; z < gridDepth - 1; ++z) {
            // Get the indices of the four corners of the current grid cell
            int topLeft = vertexIndexMap[x][z];
            int topRight = vertexIndexMap[x + 1][z];
            int bottomLeft = vertexIndexMap[x][z + 1];
            int bottomRight = vertexIndexMap[x + 1][z + 1];

            // Create two triangles if all four corners have vertices
            if (topLeft != -1 && topRight != -1 && bottomLeft != -1 && bottomRight != -1) {
                indices.push_back(topLeft);
                indices.push_back(bottomLeft);
                indices.push_back(topRight);

                indices.push_back(topRight);
                indices.push_back(bottomLeft);
                indices.push_back(bottomRight);
            }
        }
    }


    for (auto& vertex : vertices) {
        vertex.position.setY(vertex.fluidHeight);
    }

    arrayBuf.bind();
    arrayBuf.allocate(vertices.data(), static_cast<int>(vertices.size()) * sizeof(VertexData));

    indexBuf.bind();
    indexBuf.allocate(indices.data(), static_cast<int>(indices.size()) * sizeof(GLushort));
}


void SWEFluid::drawGridGeometry(QOpenGLShaderProgram* program) {
    arrayBuf.bind();
    indexBuf.bind();

    // Use offsetof everywhere so the GPU layout cannot silently drift if VertexData changes.
    auto bindAttr = [&](const char* name, int components, size_t off) {
        int loc = program->attributeLocation(name);
        if (loc < 0) return;
        program->enableAttributeArray(loc);
        program->setAttributeBuffer(loc, GL_FLOAT, static_cast<int>(off), components, sizeof(VertexData));
    };

    bindAttr("vertex",       3, offsetof(VertexData, position));
    bindAttr("normal",       3, offsetof(VertexData, normal));
    bindAttr("texCoord",     2, offsetof(VertexData, texCoord));
    bindAttr("waterHeight",  1, offsetof(VertexData, waterHeight));
    bindAttr("velocity",     2, offsetof(VertexData, velocity));
    bindAttr("groundHeight", 1, offsetof(VertexData, groundHeight));
    bindAttr("fluidHeight",  1, offsetof(VertexData, fluidHeight));
    bindAttr("isBorder",     1, offsetof(VertexData, isBorder));

    glDrawElements(GL_TRIANGLES, indexBuf.size() / sizeof(GLushort), GL_UNSIGNED_SHORT, nullptr);

    arrayBuf.release();
    indexBuf.release();
}

void SWEFluid::initCompute() {
    QOpenGLExtraFunctions* ef = QOpenGLContext::currentContext()->extraFunctions();
    const int N = gridWidth * gridDepth;
    auto makeProg = [](const char* path) {
        auto* p = new QOpenGLShaderProgram();
        if (!p->addShaderFromSourceFile(QOpenGLShader::Compute, path))
            qWarning() << "Compute compile FAIL" << path << p->log();
        if (!p->link()) qWarning() << "Compute link FAIL" << path << p->log();
        return p;
    };
    m_advectProg = makeProg(":/advect.comp");
    m_heightProg = makeProg(":/update_height.comp");
    m_velProg    = makeProg(":/update_velocities.comp");
    m_normalProg = makeProg(":/normals.comp");
    m_scatterProg= makeProg(":/scatter.comp");
    m_hCPU.resize(N); m_vCPU.resize(N * 2);
    ef->glGenBuffers(2, m_hBuf); ef->glGenBuffers(2, m_vBuf);
    for (int k = 0; k < 2; ++k) {
        ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_hBuf[k]);
        ef->glBufferData(GL_SHADER_STORAGE_BUFFER, N*sizeof(float),   nullptr, GL_DYNAMIC_DRAW);
        ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_vBuf[k]);
        ef->glBufferData(GL_SHADER_STORAGE_BUFFER, N*2*sizeof(float), nullptr, GL_DYNAMIC_DRAW);
    }
    ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);

    // --- Buffers statiques pour le zero-copy ---
    m_vertexCount = static_cast<int>(vertices.size());

    // groundHeight par cellule (bathymetrie, fixe)
    std::vector<float> ground(N);
    for (int i = 0; i < N; ++i) ground[i] = globalGridInfos[i].groundHeight;

    // cellToVertex : index du sommet dans le VBO, ou -1 si cellule seche OU bord fige
    // (les bords ne sont jamais reecrits, comme dans le chemin CPU).
    std::vector<int> cellToVertex(N, -1);
    for (int z = 0; z < gridDepth; ++z) {
        for (int x = 0; x < gridWidth; ++x) {
            const int vi = vertexIndexMap[x][z];
            if (vi >= 0 && vertices[vi].isBorder == 0.0f)
                cellToVertex[idx(x, z)] = vi;
        }
    }

    ef->glGenBuffers(1, &m_groundBuf);
    ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_groundBuf);
    ef->glBufferData(GL_SHADER_STORAGE_BUFFER, N*sizeof(float), ground.data(), GL_STATIC_DRAW);

    ef->glGenBuffers(1, &m_mapBuf);
    ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_mapBuf);
    ef->glBufferData(GL_SHADER_STORAGE_BUFFER, N*sizeof(int), cellToVertex.data(), GL_STATIC_DRAW);

    ef->glGenBuffers(1, &m_normalBuf);
    ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_normalBuf);
    ef->glBufferData(GL_SHADER_STORAGE_BUFFER, N*4*sizeof(float), nullptr, GL_DYNAMIC_DRAW);

    ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
    m_src = 0; m_gpuReady = true;
    qDebug() << "GPU compute pret (zero-copy). Cellules:" << N << "Sommets:" << m_vertexCount;
}

void SWEFluid::uploadFieldsToGPU() {
    QOpenGLExtraFunctions* ef = QOpenGLContext::currentContext()->extraFunctions();
    const int N = gridWidth * gridDepth;
    for (int i = 0; i < N; ++i) {
        m_hCPU[i]       = globalGridInfos[i].waterHeight;
        m_vCPU[i*2+0]   = globalGridInfos[i].velocity.x();
        m_vCPU[i*2+1]   = globalGridInfos[i].velocity.y();
    }
    ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_hBuf[m_src]);
    ef->glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, N*sizeof(float), m_hCPU.data());
    ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_vBuf[m_src]);
    ef->glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, N*2*sizeof(float), m_vCPU.data());
    ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
}

void SWEFluid::readFieldsFromGPU() {
    QOpenGLExtraFunctions* ef = QOpenGLContext::currentContext()->extraFunctions();
    const int N = gridWidth * gridDepth;
    ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_hBuf[m_src]);
    void* ph = ef->glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, N*sizeof(float), GL_MAP_READ_BIT);
    if (ph) { memcpy(m_hCPU.data(), ph, N*sizeof(float)); ef->glUnmapBuffer(GL_SHADER_STORAGE_BUFFER); }
    ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_vBuf[m_src]);
    void* pv = ef->glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, N*2*sizeof(float), GL_MAP_READ_BIT);
    if (pv) { memcpy(m_vCPU.data(), pv, N*2*sizeof(float)); ef->glUnmapBuffer(GL_SHADER_STORAGE_BUFFER); }
    ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
    for (int i = 0; i < N; ++i) {
        globalGridInfos[i].waterHeight = m_hCPU[i];
        globalGridInfos[i].velocity    = QVector2D(m_vCPU[i*2+0], m_vCPU[i*2+1]);
    }
}

void SWEFluid::shallowWaterStepGPU(float dt) {
    if (!m_gpuReady) initCompute();
    QOpenGLExtraFunctions* ef = QOpenGLContext::currentContext()->extraFunctions();
    const int gx = (gridWidth+15)/16, gy = (gridDepth+15)/16;
    // Zero-copy : le champ reste sur le GPU entre les pas. On n'uploade que si le CPU
    // l'a modifie (vague, courant, init), et on ne fait jamais de readback ici.
    if (m_fieldDirty) { uploadFieldsToGPU(); m_fieldDirty = false; }
    const int dst = 1 - m_src;
    // 1) ADVECT : src -> dst
    m_advectProg->bind();
    m_advectProg->setUniformValue("gridWidth", gridWidth);
    m_advectProg->setUniformValue("gridDepth", gridDepth);
    m_advectProg->setUniformValue("dt", dt);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m_hBuf[m_src]);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, m_vBuf[m_src]);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, m_hBuf[dst]);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, m_vBuf[dst]);
    ef->glDispatchCompute(gx, gy, 1);
    ef->glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
    m_src = dst;
    // 2) UPDATE_HEIGHT (sur place)
    m_heightProg->bind();
    m_heightProg->setUniformValue("gridWidth", gridWidth);
    m_heightProg->setUniformValue("gridDepth", gridDepth);
    m_heightProg->setUniformValue("dt", dt);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m_hBuf[m_src]);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, m_vBuf[m_src]);
    ef->glDispatchCompute(gx, gy, 1);
    ef->glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
    // 3) UPDATE_VELOCITIES (sur place)
    m_velProg->bind();
    m_velProg->setUniformValue("gridWidth", gridWidth);
    m_velProg->setUniformValue("gridDepth", gridDepth);
    m_velProg->setUniformValue("gravity", gravity);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m_hBuf[m_src]);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, m_vBuf[m_src]);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, m_groundBuf);  // surface = h + ground
    ef->glDispatchCompute(gx, gy, 1);
    ef->glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
    m_velProg->release();
    // Pas de readback : les donnees restent sur le GPU (zero-copy).
}

// Calcule les normales puis ecrit le resultat directement dans le VBO dessine.
// A appeler une fois par frame, apres la boucle de sous-pas. Aucune copie CPU.
void SWEFluid::updateDrawBufferGPU() {
    if (!m_gpuReady) return;
    QOpenGLExtraFunctions* ef = QOpenGLContext::currentContext()->extraFunctions();
    const int gx = (gridWidth+15)/16, gy = (gridDepth+15)/16;

    // 1) Normales depuis la hauteur courante (m_hBuf[m_src]) -> m_normalBuf
    m_normalProg->bind();
    m_normalProg->setUniformValue("gridWidth", gridWidth);
    m_normalProg->setUniformValue("gridDepth", gridDepth);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m_hBuf[m_src]);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, m_normalBuf);
    ef->glDispatchCompute(gx, gy, 1);
    ef->glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);

    // 2) Scatter : ecrit pos.y / normal / waterHeight / velocity / fluidHeight dans le VBO
    m_scatterProg->bind();
    m_scatterProg->setUniformValue("gridWidth", gridWidth);
    m_scatterProg->setUniformValue("gridDepth", gridDepth);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m_hBuf[m_src]);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, m_vBuf[m_src]);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, m_groundBuf);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, m_normalBuf);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 4, m_mapBuf);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 5, arrayBuf.bufferId());  // SSBO == VBO
    ef->glDispatchCompute(gx, gy, 1);
    m_scatterProg->release();
    // Le VBO va etre lu comme attributs de sommets au prochain dessin.
    ef->glMemoryBarrier(GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT);
}

// Readback du champ GPU vers globalGridInfos, pour les consommateurs CPU (spheres,
// courant). Couteux : a n'appeler que lorsque c'est necessaire.
void SWEFluid::syncFieldFromGPU() {
    if (!m_useGPU || !m_gpuReady) return;
    readFieldsFromGPU();
}

void SWEFluid::ShallowWaterStep(float dt) {

    if (m_useGPU) {
        // Chemin GPU zero-copy : la simu reste sur le GPU. Le VBO dessine est mis a jour
        // une fois par frame par updateDrawBufferGPU() (normals + scatter) -> pas de tail CPU.
        shallowWaterStepGPU(dt);
        if (currentEnabled) {
            // ApplyCurrent travaille sur le champ CPU : readback -> applique -> re-upload.
            syncFieldFromGPU();
            ApplyCurrent(dt);
            m_fieldDirty = true;
        }
        return;
    }

    // ===== Chemin CPU de reference (parite / repli si pas de compute) =====
    std::vector<VertexData> tempVertices = globalGridInfos;

    // Steps 1, 2, and 3: Advect for water height and velocities
    Advect(tempVertices, globalGridInfos, dt);

    // Steps 4, 5, and 6: Update velocities and water height
    for (size_t i = 0; i < globalGridInfos.size(); ++i) {
        if (globalGridInfos[i].velocity.x() == 0 && globalGridInfos[i].velocity.y() == 0) {
            // Maintain existing water height if velocity is zero
            tempVertices[i].waterHeight = globalGridInfos[i].waterHeight;
        }
        globalGridInfos[i].velocity = tempVertices[i].velocity;
        globalGridInfos[i].waterHeight = tempVertices[i].waterHeight;
    }

    // Step 7: Update height
    Update_height(dt);

    // Step 8: Calculate total fluid height
    for (auto& vertex : globalGridInfos) {
        vertex.fluidHeight = vertex.waterHeight + vertex.groundHeight;
    }

    // Step 9: Update velocities
    Update_velocities(dt);

    // Step 10: Apply current if enabled
    ApplyCurrent(dt);

    // Update position based on fluid height
    for (auto& vertex : globalGridInfos) {
        vertex.position.setY(vertex.fluidHeight);
    }

    computeNormal();

    for (int z = 0; z < gridDepth; ++z) {
        for (int x = 0; x < gridWidth; ++x) {
            const int vi = vertexIndexMap[x][z];
            if (vi == -1) continue;
            if (vertices[vi].isBorder != 0.0f) continue;

            vertices[vi] = globalGridInfos[idx(x, z)];
            // Keep the water surface from sinking through the sea floor: the SWE step
            // can momentarily drive the column depth negative. Clamp the surface to the
            // ground (groundHeight now carries the real bathymetry).
            const float groundHeight = vertices[vi].groundHeight;
            if (vertices[vi].fluidHeight < groundHeight) {
                vertices[vi].waterHeight = 0.0f;
                vertices[vi].fluidHeight = groundHeight;
                vertices[vi].position.setY(groundHeight + 0.1f);
            }
        }
    }
}


void SWEFluid::Advect(std::vector<VertexData>& deplacement, const std::vector<VertexData>& source, float dt) {
    for (int j = 1; j < gridDepth - 1; ++j) {
        for (int i = 1; i < gridWidth - 1; ++i) {
            const int c = idx(i, j);
            float x = i - dt * source[c].velocity.x();
            float z = j - dt * source[c].velocity.y();

            deplacement[c].waterHeight = InterpolateWaterH(source, x, z);
            deplacement[c].velocity    = InterpolateVelocity(source, x, z);
        }
    }
}

void SWEFluid::Update_height(float dt) {
    for (int j = 1; j < gridDepth - 1; ++j) {
        for (int i = 1; i < gridWidth - 1; ++i) {
            auto& vertex = globalGridInfos[idx(i, j)];

            // Centered finite difference for divergence of velocity.
            const float dVx = (globalGridInfos[idx(i + 1, j)].velocity.x()
                             - globalGridInfos[idx(i - 1, j)].velocity.x()) / 2.0f;
            const float dVz = (globalGridInfos[idx(i, j + 1)].velocity.y()
                             - globalGridInfos[idx(i, j - 1)].velocity.y()) / 2.0f;

            const float div = dt * (dVx + dVz);
            vertex.waterHeight = vertex.waterHeight - (vertex.waterHeight * div);
        }
    }
}

void SWEFluid::Update_velocities(float dt) {
    (void)dt; // Currently velocity update is an Euler step without dt scaling on the gradient.
    const float dampingFactor = 1.0f;

    for (int j = 0; j < gridDepth; ++j) {
        for (int i = 0; i < gridWidth; ++i) {
            auto& vertex = globalGridInfos[idx(i, j)];

            const int left  = (i == 0)              ? 0          : i - 1;
            const int right = (i == gridWidth - 1)  ? i          : i + 1;
            const int down  = (j == 0)              ? 0          : j - 1;
            const int up    = (j == gridDepth - 1)  ? j          : j + 1;

            // Drive flow from the gradient of the free SURFACE (fluidHeight = water + ground),
            // not the water column depth. On a sloped bottom a still sea has a flat surface but
            // a sloped column, so using waterHeight here self-accelerates the sea from rest.
            const float xGrad = (globalGridInfos[idx(right, j)].fluidHeight
                               - globalGridInfos[idx(left,  j)].fluidHeight) / 2.0f;
            const float zGrad = (globalGridInfos[idx(i, up)].fluidHeight
                               - globalGridInfos[idx(i, down)].fluidHeight) / 2.0f;

            vertex.velocity.setX((vertex.velocity.x() + (gravity * xGrad)) * dampingFactor);
            vertex.velocity.setY((vertex.velocity.y() + (gravity * zGrad)) * dampingFactor);
        }
    }
}


float SWEFluid::InterpolateWaterH(const std::vector<VertexData>& source, float x, float z) {
    // Clamp indices to within the grid boundaries
    int x0 = std::max(0, std::min(static_cast<int>(floor(x)), gridWidth - 1));
    int x1 = std::max(0, std::min(x0 + 1, gridWidth - 1));
    int z0 = std::max(0, std::min(static_cast<int>(floor(z)), gridDepth - 1));
    int z1 = std::max(0, std::min(z0 + 1, gridDepth - 1));

    // Retrieve water heights at the corners
    float q00 = source[z0 * gridWidth + x0].waterHeight;
    float q10 = source[z0 * gridWidth + x1].waterHeight;
    float q01 = source[z1 * gridWidth + x0].waterHeight;
    float q11 = source[z1 * gridWidth + x1].waterHeight;

    // Bilinear interpolation
    float r0 = ((x1 - x) * q00) + ((x - x0) * q10);
    float r1 = ((x1 - x) * q01) + ((x - x0) * q11);
    return ((z1 - z) * r0) + ((z - z0) * r1);
}


QVector2D SWEFluid::InterpolateVelocity(const std::vector<VertexData>& source, float x, float z) {
    // Clamp indices to within the grid boundaries
    int x0 = std::max(0, std::min(static_cast<int>(floor(x)), gridWidth - 1));
    int x1 = std::max(0, std::min(x0 + 1, gridWidth - 1));
    int z0 = std::max(0, std::min(static_cast<int>(floor(z)), gridDepth - 1));
    int z1 = std::max(0, std::min(z0 + 1, gridDepth - 1));

    QVector2D v00 = source[z0 * gridWidth + x0].velocity;
    QVector2D v10 = source[z0 * gridWidth + x1].velocity;
    QVector2D v01 = source[z1 * gridWidth + x0].velocity;
    QVector2D v11 = source[z1 * gridWidth + x1].velocity;

    QVector2D r0 = ((x1 - x) * v00) + ((x - x0) * v10);
    QVector2D r1 = ((x1 - x) * v01) + ((x - x0) * v11);

    return ((z1 - z) * r0) + ((z - z0) * r1);
}



void SWEFluid::computeNormal() {
    for (int z = 1; z < gridDepth - 1; ++z) {
        for (int x = 1; x < gridWidth - 1; ++x) {
            const float heightLeft  = getWaterHeight(x - 1, z);
            const float heightRight = getWaterHeight(x + 1, z);
            const float heightDown  = getWaterHeight(x,     z - 1);
            const float heightUp    = getWaterHeight(x,     z + 1);

            globalGridInfos[idx(x, z)].normal =
                calculateNormal(heightLeft, heightRight, heightDown, heightUp);
        }
    }
}

QVector3D SWEFluid::calculateNormal(float heightLeft, float heightRight, float heightDown, float heightUp) {
    QVector3D rightVector(1.0f, heightRight - heightLeft, 0.0f);
    QVector3D upVector(0.0f, heightUp - heightDown, 1.0f);
    QVector3D normal = QVector3D::crossProduct(upVector, rightVector).normalized();

    return normal;
}


void SWEFluid::updateVertexBuffer() {
    arrayBuf.bind();
    arrayBuf.allocate(vertices.data(), static_cast<int>(vertices.size()) * sizeof(VertexData));
    arrayBuf.release();
}

float SWEFluid::getWaterHeight(float x, float z) {
    // Clamp the float inputs to a valid integer cell BEFORE using them as indices.
    // The previous version indexed vertexIndexMap with raw floats, which crashed for
    // any out-of-range query.
    const int gridX = std::max(0, std::min(static_cast<int>(round(x)), gridWidth  - 1));
    const int gridZ = std::max(0, std::min(static_cast<int>(round(z)), gridDepth - 1));

    if (vertexIndexMap[gridX][gridZ] != -1) {
        return globalGridInfos[idx(gridX, gridZ)].waterHeight;
    }
    return BaseWaterHeight;
}


QVector2D SWEFluid::getWaterVelocity(float x, float z) {
    const int gridX = std::max(0, std::min(static_cast<int>(round(x)), gridWidth  - 1));
    const int gridZ = std::max(0, std::min(static_cast<int>(round(z)), gridDepth - 1));

    // Read from globalGridInfos (kept fresh by syncFieldFromGPU in GPU mode), not the
    // CPU vertices array which is stale under zero-copy. Matches getWaterHeight().
    if (vertexIndexMap[gridX][gridZ] != -1) {
        return globalGridInfos[idx(gridX, gridZ)].velocity;
    }
    return QVector2D();
}



void SWEFluid::CreateInitialWave(Border border) {
    // Define the initial wave height
    const float initialWaveHeight = 15.0f;

    // Depending on the border, initialize the wave
    switch (border) {
    case Border::South:
        setSemiCircularWave(1, 100, 20,initialWaveHeight);
        break;
    case Border::East:
         setSemiCircularWave(100,1, 20,initialWaveHeight);
        break;
    case Border::West:
        setSemiCircularWave(100,198, 20,initialWaveHeight);
        break;
    case Border::North:
        setSemiCircularWave(198, 100, 20,initialWaveHeight);
        break;
    }
}

void SWEFluid::setSemiCircularWave(int centerX, int centerZ, double radius, double waveHeight) {
    for (int x = 1; x < gridWidth-1; x++) {
        for (int z = 1; z < gridDepth-1; z++) {
            double distance = sqrt(pow(x - centerX, 2) + pow(z - centerZ, 2));
            if (distance <= radius && z <= centerZ) {
                setWaterHeightAt(x, z, waveHeight);
            }
        }
    }
}


void SWEFluid::setWaterHeightAt(int x, int z, double height) {
    if (x < 0 || x >= gridWidth || z < 0 || z >= gridDepth) return;

    const int index = idx(x, z);
    auto& cell = globalGridInfos[index];

    cell.waterHeight += height;
    cell.position.setY(cell.groundHeight + cell.waterHeight);
    m_fieldDirty = true;   // GPU: re-uploader le champ modifie au prochain pas

    const int vertexIndex = vertexIndexMap[x][z];
    if (vertexIndex != -1) {
        vertices[vertexIndex].waterHeight = cell.waterHeight;
        vertices[vertexIndex].fluidHeight = cell.groundHeight + cell.waterHeight;
        vertices[vertexIndex].position.setY(vertices[vertexIndex].fluidHeight);
    }
}

void SWEFluid::SetCurrentEnabled(bool enabled) {
    currentEnabled = enabled;
}

void SWEFluid::SetCurrentBorder(Border border) {
    currentBorder = border;
}

void SWEFluid::ApplyCurrent(float dt) {
    if (!currentEnabled) return;

    // Mettre à jour le timer
    currentTimer += dt;

    // Créer une impulsion toutes les 0.5s environ
    if (currentTimer >= currentInterval) {
        currentTimer = 0.0f;  // Reset timer

        float totalWaterAdded = 0.0f;
        float totalWaterRemoved = 0.0f;

        // ÉTAPE 1 : Ajouter de l'eau au bord d'ENTRÉE (inlet)
        for (int x = 0; x < gridWidth; ++x) {
            for (int z = 0; z < gridDepth; ++z) {
                bool onInlet = false;
                QVector2D impulseVelocity(0, 0);

                // Bord d'entrée selon la direction
                switch (currentBorder) {
                case Border::North:
                    if (z <= 2) {
                        onInlet = true;
                        impulseVelocity = QVector2D(0, currentStrength);
                    }
                    break;
                case Border::South:
                    if (z >= gridDepth - 3) {
                        onInlet = true;
                        impulseVelocity = QVector2D(0, -currentStrength);
                    }
                    break;
                case Border::East:
                    if (x >= gridWidth - 3) {
                        onInlet = true;
                        impulseVelocity = QVector2D(-currentStrength, 0);
                    }
                    break;
                case Border::West:
                    if (x <= 2) {
                        onInlet = true;
                        impulseVelocity = QVector2D(currentStrength, 0);
                    }
                    break;
                }

                if (onInlet && grid->getHeightAtPosition(x, z) <= BaseWaterHeight) {
                    const int index = idx(x, z);

                    // Ajouter de l'eau à l'entrée
                    float waterToAdd = currentStrength * 0.3f;
                    globalGridInfos[index].waterHeight += waterToAdd;
                    globalGridInfos[index].velocity += impulseVelocity * 1.5f;
                    totalWaterAdded += waterToAdd;

                    // Mettre à jour vertices
                    const int vertexIndex = vertexIndexMap[x][z];
                    if (vertexIndex != -1) {
                        vertices[vertexIndex].waterHeight = globalGridInfos[index].waterHeight;
                        vertices[vertexIndex].velocity = globalGridInfos[index].velocity;
                        vertices[vertexIndex].fluidHeight = globalGridInfos[index].groundHeight + globalGridInfos[index].waterHeight;
                        vertices[vertexIndex].position.setY(vertices[vertexIndex].fluidHeight);
                    }
                }
            }
        }

        // ÉTAPE 2 : Retirer de l'eau au bord de SORTIE (outlet) pour conserver la masse
        for (int x = 0; x < gridWidth; ++x) {
            for (int z = 0; z < gridDepth; ++z) {
                bool onOutlet = false;

                // Bord de sortie (opposé à l'entrée)
                switch (currentBorder) {
                case Border::North:
                    if (z >= gridDepth - 3) onOutlet = true;  // Sortie au sud
                    break;
                case Border::South:
                    if (z <= 2) onOutlet = true;  // Sortie au nord
                    break;
                case Border::East:
                    if (x <= 2) onOutlet = true;  // Sortie à l'ouest
                    break;
                case Border::West:
                    if (x >= gridWidth - 3) onOutlet = true;  // Sortie à l'est
                    break;
                }

                if (onOutlet && grid->getHeightAtPosition(x, z) <= BaseWaterHeight) {
                    const int index = idx(x, z);

                    // Retirer de l'eau à la sortie (même quantité qu'ajoutée)
                    float waterToRemove = currentStrength * 0.3f;
                    globalGridInfos[index].waterHeight = qMax(0.0f, globalGridInfos[index].waterHeight - waterToRemove);
                    totalWaterRemoved += waterToRemove;

                    // Mettre à jour vertices
                    const int vertexIndex = vertexIndexMap[x][z];
                    if (vertexIndex != -1) {
                        vertices[vertexIndex].waterHeight = globalGridInfos[index].waterHeight;
                        vertices[vertexIndex].fluidHeight = globalGridInfos[index].groundHeight + globalGridInfos[index].waterHeight;
                        vertices[vertexIndex].position.setY(vertices[vertexIndex].fluidHeight);
                    }
                }
            }
        }

        // Debug: vérifier conservation de masse (optionnel)
        // qDebug() << "Water added:" << totalWaterAdded << "Water removed:" << totalWaterRemoved;
    }
}

