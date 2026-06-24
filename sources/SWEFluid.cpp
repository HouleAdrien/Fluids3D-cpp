#include "../headers/SWEFluid.h"
#include <QVector2D>
#include <QVector3D>
#include <QOpenGLVertexArrayObject>
#include <vector>
#include <cstddef>
#include <cstring>
#include <math.h>
#include <deque>
#include <array>
#include <algorithm>

// scatter.comp ecrit dans le VBO en supposant 16 floats serres / sommet, a ces offsets.
// Ces asserts cassent la compilation si VertexData change de layout.
static_assert(sizeof(VertexData) == 16 * sizeof(float), "scatter.comp: VertexData doit faire 16 floats serres");
static_assert(offsetof(VertexData, position)    ==  0, "scatter.comp offset");
static_assert(offsetof(VertexData, normal)      == 12, "scatter.comp offset");
static_assert(offsetof(VertexData, waterHeight) == 32, "scatter.comp offset");
static_assert(offsetof(VertexData, velocity)    == 36, "scatter.comp offset");
static_assert(offsetof(VertexData, fluidHeight) == 48, "scatter.comp offset");
static_assert(offsetof(VertexData, isWaveFront) == 60, "scatter.comp offset");

SWEFluid::SWEFluid(GridGeometry* _grid,int _BaseWaterHeight) : indexBuf(QOpenGLBuffer::IndexBuffer) {
    initializeOpenGLFunctions();
    grid = _grid;
    gridDepth = grid->gridDepth;
    gridWidth = grid->gridWidth;
    BaseWaterHeight =_BaseWaterHeight;
    // Knobs de tuning sans recompiler (vagues / deferlement).
    bool ok = false;
    float v;
    v = qEnvironmentVariable("FLUIDS_VELCLAMP").toFloat(&ok); if (ok && v > 0) m_velClamp = v;
    v = qEnvironmentVariable("FLUIDS_AMP").toFloat(&ok);      if (ok && v > 0) m_waveAmplitude = v;
    v = qEnvironmentVariable("FLUIDS_PHASESPD").toFloat(&ok); if (ok && v > 0) m_wavePhaseSpeed = v;
    v = qEnvironmentVariable("FLUIDS_CRESTLAMBDA").toFloat(&ok); if (ok && v >= 0) m_crestLambda = v;
    v = qEnvironmentVariable("FLUIDS_BREAKRATIO").toFloat(&ok); if (ok && v > 0) m_breakDepthRatio = v;
    v = qEnvironmentVariable("FLUIDS_MAC").toFloat(&ok);       if (ok && v >= 0) m_macStrength = v;
    // Knobs du rouleau deferlant (Thurey et al.) : pv/pm/tg + calibration de la nappe.
    v = qEnvironmentVariable("FLUIDS_PV").toFloat(&ok);        if (ok && v >= 0) m_pv = v;
    v = qEnvironmentVariable("FLUIDS_PM").toFloat(&ok);        if (ok && v >= 0) m_pm = v;
    v = qEnvironmentVariable("FLUIDS_TG").toFloat(&ok);        if (ok && v >  0) m_tg = v;
    v = qEnvironmentVariable("FLUIDS_SHEET_G").toFloat(&ok);   if (ok)           m_sheetG = v;
    v = qEnvironmentVariable("FLUIDS_SHEET_LEAD").toFloat(&ok);if (ok && v >= 0) m_sheetLead = v;
    v = qEnvironmentVariable("FLUIDS_SHEET_LAUNCH").toFloat(&ok); if (ok) m_sheetLaunch = v;
    v = qEnvironmentVariable("FLUIDS_SHEET_LIFE").toFloat(&ok);if (ok && v >  0) m_sheetLife = v;
    v = qEnvironmentVariable("FLUIDS_COUPLE").toFloat(&ok);    if (ok && v >= 0) m_coupleGain = v;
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
    delete m_foamProg;   // Layer 2
    delete m_spongeProg; // couche absorbante
    if (m_gpuReady) {
        if (QOpenGLContext* ctx = QOpenGLContext::currentContext()) {
            QOpenGLExtraFunctions* ef = ctx->extraFunctions();
            ef->glDeleteBuffers(2, m_hBuf);
            ef->glDeleteBuffers(2, m_vBuf);
            ef->glDeleteBuffers(1, &m_groundBuf);
            ef->glDeleteBuffers(1, &m_normalBuf);
            ef->glDeleteBuffers(1, &m_mapBuf);
            ef->glDeleteBuffers(2, m_foamBuf);   // Layer 2
        }
    }
}
void SWEFluid::initGridGeometry() {
    QVector3D normal(0.0f, 1.0f, 0.0f); // Normal pointing upwards

    std::vector<GLuint> indices;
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
    indexBuf.allocate(indices.data(), static_cast<int>(indices.size()) * sizeof(GLuint));

    // Wavemaker entre par defaut depuis la mer (bord le plus profond). Le combo UI peut changer.
    currentBorder = detectOceanBorder();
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
    bindAttr("isWaveFront",  1, offsetof(VertexData, isWaveFront));

    glDrawElements(GL_TRIANGLES, indexBuf.size() / sizeof(GLuint), GL_UNSIGNED_INT, nullptr);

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
    m_macProg    = makeProg(":/advect_maccormack.comp");
    m_heightProg = makeProg(":/update_height.comp");
    m_velProg    = makeProg(":/update_velocities.comp");
    m_normalProg = makeProg(":/normals.comp");
    m_scatterProg= makeProg(":/scatter.comp");
    m_waveProg   = makeProg(":/wavemaker.comp");
    m_dissipProg = makeProg(":/break_dissipate.comp");
    m_foamProg   = makeProg(":/foam.comp");   // Layer 2 : champ d'ecume advecte
    m_spongeProg = makeProg(":/sponge.comp"); // couche absorbante (anti-drawback)
    m_hCPU.resize(N); m_vCPU.resize(N * 2);
    ef->glGenBuffers(2, m_hBuf); ef->glGenBuffers(2, m_vBuf);
    for (int k = 0; k < 2; ++k) {
        ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_hBuf[k]);
        ef->glBufferData(GL_SHADER_STORAGE_BUFFER, N*sizeof(float),   nullptr, GL_DYNAMIC_DRAW);
        ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_vBuf[k]);
        ef->glBufferData(GL_SHADER_STORAGE_BUFFER, N*2*sizeof(float), nullptr, GL_DYNAMIC_DRAW);
    }
    // U3: buffers intermediaires phi^ (forward) pour MacCormack.
    ef->glGenBuffers(1, &m_hTmp);
    ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_hTmp);
    ef->glBufferData(GL_SHADER_STORAGE_BUFFER, N*sizeof(float),   nullptr, GL_DYNAMIC_DRAW);
    ef->glGenBuffers(1, &m_vTmp);
    ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_vTmp);
    ef->glBufferData(GL_SHADER_STORAGE_BUFFER, N*2*sizeof(float), nullptr, GL_DYNAMIC_DRAW);

    // Layer 2 : ping-pong d'ecume, initialise a 0.
    {
        std::vector<float> zeros(N, 0.0f);
        ef->glGenBuffers(2, m_foamBuf);
        for (int k=0;k<2;k++){
            ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_foamBuf[k]);
            ef->glBufferData(GL_SHADER_STORAGE_BUFFER, N*sizeof(float), zeros.data(), GL_DYNAMIC_DRAW);
        }
    }
    ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);

    // --- Buffers statiques pour le zero-copy ---
    m_vertexCount = static_cast<int>(vertices.size());

    // groundHeight par cellule (bathymetrie, fixe)
    std::vector<float> ground(N);
    for (int i = 0; i < N; ++i) ground[i] = globalGridInfos[i].groundHeight;

    // cellToVertex : index du sommet dans le VBO, ou -1 si cellule seche OU bord fige
    // (les bords ne sont jamais reecrits par le compute).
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
        globalGridInfos[i].fluidHeight = m_hCPU[i] + globalGridInfos[i].groundHeight;
    }
}

void SWEFluid::shallowWaterStepGPU(float dt) {
    if (!m_gpuReady) initCompute();
    m_lastDt = dt;   // U5: seuil de detection tH = pH*g*dt/dx (utilise dans scatter.comp)
    QOpenGLExtraFunctions* ef = QOpenGLContext::currentContext()->extraFunctions();
    const int gx = (gridWidth+15)/16, gy = (gridDepth+15)/16;
    // Zero-copy : le champ reste sur le GPU entre les pas. On n'uploade que si le CPU
    // l'a modifie (vague, courant, init), et on ne fait jamais de readback ici.
    if (m_fieldDirty) { uploadFieldsToGPU(); m_fieldDirty = false; }
    const int dst = 1 - m_src;
    // 1) ADVECT forward (semi-lagrangien) : src -> tmp (phi^)
    m_advectProg->bind();
    m_advectProg->setUniformValue("gridWidth", gridWidth);
    m_advectProg->setUniformValue("gridDepth", gridDepth);
    m_advectProg->setUniformValue("dt", dt);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m_hBuf[m_src]);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, m_vBuf[m_src]);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, m_hTmp);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, m_vTmp);
    ef->glDispatchCompute(gx, gy, 1);
    ef->glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
    // 1b) MACCORMACK : (src, phi^) -> dst, corrige + limite la diffusion (U3, GPU-only).
    m_macProg->bind();
    m_macProg->setUniformValue("gridWidth", gridWidth);
    m_macProg->setUniformValue("gridDepth", gridDepth);
    m_macProg->setUniformValue("dt", dt);
    m_macProg->setUniformValue("macStrength", m_macStrength);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m_hBuf[m_src]);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, m_vBuf[m_src]);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, m_hTmp);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, m_vTmp);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 4, m_hBuf[dst]);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 5, m_vBuf[dst]);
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
    m_velProg->setUniformValue("dt", dt);
    m_velProg->setUniformValue("velClamp", m_velClamp);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m_hBuf[m_src]);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, m_vBuf[m_src]);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, m_groundBuf);  // surface = h + ground
    ef->glDispatchCompute(gx, gy, 1);
    ef->glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
    m_velProg->release();

    // 3b) DISSIPATION AU DEFERLEMENT (U5 §E) : retire de l'energie la ou ca deferle ->
    // pas d'accumulation dans le bassin ferme, rivage moins sur-raide.
    m_dissipProg->bind();
    m_dissipProg->setUniformValue("gridWidth", gridWidth);
    m_dissipProg->setUniformValue("gridDepth", gridDepth);
    m_dissipProg->setUniformValue("base", static_cast<float>(BaseWaterHeight));
    m_dissipProg->setUniformValue("breakDepthRatio", m_breakDepthRatio);
    m_dissipProg->setUniformValue("dissip", m_breakDissip);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m_hBuf[m_src]);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, m_vBuf[m_src]);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, m_groundBuf);
    ef->glDispatchCompute(gx, gy, 1);
    ef->glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
    m_dissipProg->release();

    // 4) BATTEUR GPU : impose la surface sinusoidale sur la bande du bord mer, sur place.
    // Tout sur le GPU -> pas de readback/re-upload CPU par sous-pas.
    if (currentEnabled) {
        m_wavePhase += m_wavePhaseSpeed * dt;   // TEMPOREL : m_wavePhaseSpeed = omega (rad/s), decouple du nb de sous-pas
        const float eta = m_waveAmplitude * std::sin(m_wavePhase);
        m_waveProg->bind();
        m_waveProg->setUniformValue("gridWidth", gridWidth);
        m_waveProg->setUniformValue("gridDepth", gridDepth);
        m_waveProg->setUniformValue("border", static_cast<int>(currentBorder));
        m_waveProg->setUniformValue("inletDepth", m_waveInletDepth);
        m_waveProg->setUniformValue("base", static_cast<float>(BaseWaterHeight));
        m_waveProg->setUniformValue("eta", eta);
        m_waveProg->setUniformValue("gravity", gravity);
        // Modulation le long de la crete : front non uniforme -> deferlement localise (cf. wavemaker.comp).
        const float crestK = m_crestLambda > 0.f ? 6.2831853f / m_crestLambda : 0.f;
        m_waveProg->setUniformValue("crestK", crestK);
        m_waveProg->setUniformValue("crestDrift", m_wavePhase * m_crestDriftSpd);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m_hBuf[m_src]);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, m_vBuf[m_src]);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, m_groundBuf);
        ef->glDispatchCompute(gx, gy, 1);
        ef->glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
        m_waveProg->release();
    }

    // 4b) COUCHE ABSORBANTE : relache h/v vers le repos pres des bords non generateurs -> l'energie
    // incidente sort au lieu de s'accumuler en seiche (sinon la mer se creuse et decouvre la plage).
    {
        m_spongeProg->bind();
        m_spongeProg->setUniformValue("gridWidth", gridWidth);
        m_spongeProg->setUniformValue("gridDepth", gridDepth);
        m_spongeProg->setUniformValue("waveBorder", static_cast<int>(currentBorder));
        m_spongeProg->setUniformValue("band", m_spongeBand);
        m_spongeProg->setUniformValue("base", static_cast<float>(BaseWaterHeight));
        m_spongeProg->setUniformValue("strength", m_spongeStrength);
        m_spongeProg->setUniformValue("dt", dt);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m_hBuf[m_src]);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, m_vBuf[m_src]);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, m_groundBuf);
        ef->glDispatchCompute(gx, gy, 1);
        ef->glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
        m_spongeProg->release();
    }

    // 5) ECUME (Layer 2) : advection + sources (deferlement/rivage) + decroissance. Ping-pong.
    {
        const int fdst = 1 - m_foamSrc;
        m_foamProg->bind();
        m_foamProg->setUniformValue("gridWidth", gridWidth);
        m_foamProg->setUniformValue("gridDepth", gridDepth);
        m_foamProg->setUniformValue("dt", dt);
        m_foamProg->setUniformValue("base", static_cast<float>(BaseWaterHeight));
        m_foamProg->setUniformValue("breakDepthRatio", m_breakDepthRatio);
        m_foamProg->setUniformValue("genBreak", m_foamGenBreak);
        m_foamProg->setUniformValue("genShore", m_foamGenShore);
        m_foamProg->setUniformValue("decay", m_foamDecay);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m_hBuf[m_src]);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, m_vBuf[m_src]);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, m_groundBuf);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, m_foamBuf[m_foamSrc]);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 4, m_foamBuf[fdst]);
        ef->glDispatchCompute(gx, gy, 1);
        ef->glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
        m_foamProg->release();
        m_foamSrc = fdst;
    }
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
    m_scatterProg->setUniformValue("base", static_cast<float>(BaseWaterHeight));
    m_scatterProg->setUniformValue("breakDepthRatio", m_breakDepthRatio);
    m_scatterProg->setUniformValue("waveBorder", static_cast<int>(currentBorder));
    m_scatterProg->setUniformValue("inletDepth", m_waveInletDepth);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m_hBuf[m_src]);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, m_vBuf[m_src]);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, m_groundBuf);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, m_normalBuf);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 4, m_mapBuf);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 5, arrayBuf.bufferId());  // SSBO == VBO
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 6, m_foamBuf[m_foamSrc]); // Layer 2 : ecume
    ef->glDispatchCompute(gx, gy, 1);
    m_scatterProg->release();
    // Le VBO va etre lu comme attributs de sommets au prochain dessin.
    ef->glMemoryBarrier(GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT);
}

// Readback du champ GPU vers globalGridInfos, pour les consommateurs CPU (spheres,
// courant). Couteux : a n'appeler que lorsque c'est necessaire.
void SWEFluid::syncFieldFromGPU() {
    if (!m_gpuReady) return;
    readFieldsFromGPU();
}

void SWEFluid::ShallowWaterStep(float dt) {
    // Zero-copy GPU : 3 passes SWE + batteur (wavemaker.comp) restent sur le GPU. Le VBO
    // dessine est recrit 1x/frame par updateDrawBufferGPU() (normals + scatter).
    shallowWaterStepGPU(dt);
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


// Bord de plus faible elevation moyenne = la mer (sens "directed by depth").
Border SWEFluid::detectOceanBorder() const {
    double n = 0, s = 0, w = 0, e = 0;
    for (int x = 0; x < gridWidth; ++x) {
        n += globalGridInfos[idx(x, 0)].groundHeight;
        s += globalGridInfos[idx(x, gridDepth - 1)].groundHeight;
    }
    for (int z = 0; z < gridDepth; ++z) {
        w += globalGridInfos[idx(0, z)].groundHeight;
        e += globalGridInfos[idx(gridWidth - 1, z)].groundHeight;
    }
    double best = n; Border b = Border::North;
    if (s < best) { best = s; b = Border::South; }
    if (w < best) { best = w; b = Border::West;  }
    if (e < best) { best = e; b = Border::East;  }
    return b;
}

QString SWEFluid::fieldStats() {
    syncFieldFromGPU();   // refleter l'etat GPU courant sur globalGridInfos
    float sMin = 1e9f, sMax = -1e9f, vMax = 0.0f, maxWaveH = 0.0f, maxBI = 0.0f;
    const float base = static_cast<float>(BaseWaterHeight);
    for (const auto& c : globalGridInfos) {
        if (c.waterHeight <= 1e-3f) continue;   // ignorer les cellules seches
        sMin = std::min(sMin, c.fluidHeight);
        sMax = std::max(sMax, c.fluidHeight);
        vMax = std::max(vMax, c.velocity.length());
        const float wh = c.fluidHeight - base;          // crete au-dessus du repos
        const float sd = base - c.groundHeight;          // profondeur au repos
        if (wh > 0.0f) { maxWaveH = std::max(maxWaveH, wh); if (sd > 0.05f) maxBI = std::max(maxBI, wh/sd); }
    }
    // BI = breaker index max (waveH/stillDepth). Deferle si BI > 1/ratio.
    return QString("surf[%1..%2] dev=%3 vmax=%4 maxWaveH=%5 maxBI=%6")
        .arg(sMin, 0, 'f', 2).arg(sMax, 0, 'f', 2).arg(sMax - sMin, 0, 'f', 2)
        .arg(vMax, 0, 'f', 2).arg(maxWaveH, 0, 'f', 2).arg(maxBI, 0, 'f', 2);
}

// ===== U5/Phase3 : rouleau deferlant =========================================================
// Meme critere de front que scatter.comp (Eq.4 + depth-limited), evalue sur le champ CPU
// (rafraichi par syncFieldFromGPU dans updateBreakingWaves).
bool SWEFluid::detectFrontCPU(int i, int j) const {
    if (i < 1 || i >= gridWidth-1 || j < 1 || j >= gridDepth-1) return false;
    // Exclut la bande du batteur (surface imposee, pas un vrai deferlement).
    const int d = m_waveInletDepth;
    const bool inInlet =
        (currentBorder == Border::North && j < d)             ||
        (currentBorder == Border::South && j >= gridDepth - d) ||
        (currentBorder == Border::West  && i < d)             ||
        (currentBorder == Border::East  && i >= gridWidth - d);
    if (inInlet) return false;
    const VertexData& c = globalGridInfos[idx(i,j)];
    if (c.waterHeight <= 1e-3f) return false;                 // cellule seche
    const float fxp = globalGridInfos[idx(i+1,j)].fluidHeight;
    const float fxm = globalGridInfos[idx(i-1,j)].fluidHeight;
    const float fzp = globalGridInfos[idx(i,j+1)].fluidHeight;
    const float fzm = globalGridInfos[idx(i,j-1)].fluidHeight;
    const QVector2D gradH(0.5f*(fxp-fxm), 0.5f*(fzp-fzm));
    const float stillDepth = static_cast<float>(BaseWaterHeight) - c.groundHeight;
    const float waveH      = c.fluidHeight - static_cast<float>(BaseWaterHeight);
    const bool advancing   = QVector2D::dotProduct(gradH, c.velocity) < 0.0f;
    // Breaker index bathymetrique (meme critere physique que scatter.comp).
    return waveH > 0.0f && advancing && (stillDepth < m_breakDepthRatio * waveH);
}

// ===== Rouleau deferlant facon Thurey/Muller-Fischer/Schirm/Gross 2007 ========================
// Pipeline (1x/frame) :
//   updateWaveLines()  §4  : detecte les fronts, chaine/resample des polylignes de crete et les
//                            PERSISTE d'une frame a l'autre (id stable) ;
//   emitAndIntegrate() §5  : emet une rangee de particules tous les t_g (Eq.9 us=(1+pv*g*(H-Hi))*ul),
//                            integre chaque particule en Euler sous gravite, gere duree de vie+collision ;
//   buildRollerMesh()  §6  : construit la nappe (epaisseur x'=x+pm*n, normales lissees, UV mousse).
// Tout est CPU (le papier tournait mono-thread CPU) ; seule la detection s'appuie sur le champ GPU.

// Hauteur de surface fluide, interpolation bilineaire en coord grille (pour la collision nappe/eau).
float SWEFluid::fluidAtGrid(float gx, float gz) const {
    const float base = static_cast<float>(BaseWaterHeight);
    int i0 = int(std::floor(gx)), j0 = int(std::floor(gz));
    if (i0 < 0 || j0 < 0 || i0 >= gridWidth-1 || j0 >= gridDepth-1) return base;
    float fx = gx - i0, fz = gz - j0;
    auto surf = [&](int i,int j){ const VertexData& c = globalGridInfos[idx(i,j)];
        return c.waterHeight > 1e-3f ? c.fluidHeight : c.groundHeight; };
    float a = surf(i0,j0),   b = surf(i0+1,j0);
    float c = surf(i0,j0+1), d = surf(i0+1,j0+1);
    return (a*(1-fx)+b*fx)*(1-fz) + (c*(1-fx)+d*fx)*fz;
}

void SWEFluid::updateBreakingWaves(float dtSim) {
    m_rollerVerts.clear();
    m_rollerVertCount = 0;
    auto clearSpray = [&]{ m_spray.clear(); m_sprayVerts.clear(); m_sprayVertCount = 0; };
    if (!m_breakingEnabled || !currentEnabled) { m_lines.clear(); clearSpray(); return; }
    // §0 : Mode B (volumetrique) pas encore implemente -> stub no-op (aucun rouleau dessine).
    if (m_breakMode == BreakMode::TallCellFlip) { m_lines.clear(); clearSpray(); return; }
    // dtSim = temps sim REEL ecoule depuis le dernier appel (= nbPas * dtSWE), fixe par
    // l'appelant. C'est lui qui fait suivre la nappe au front (et non un dt invente).
    m_dtSim = dtSim > 0.f ? dtSim : m_dtSim;
    syncFieldFromGPU();          // ramene h / vitesse / fluidHeight sur le CPU (1x / frame)
    m_impacted = false;
    updateWaveLines();           // §4 : detecte + persiste les polylignes de crete
    // §1A : avance le stade de chaque ligne (round->breaking pendant qu'elle est redetectee) et
    // tue celles non redetectees depuis trop longtemps (la collapse est geree dans le maillage
    // via unmatchedT). C'est ce qui remplace le cycle de vie des particules de l'ancien emit.
    const float deathT = std::max(m_sheetLife, 0.10f);
    for (auto& L : m_lines)
        if (L.matched) L.breakStage = std::min(1.0f, L.breakStage + m_dtSim / std::max(m_sheetLife, 0.05f));
    m_lines.erase(std::remove_if(m_lines.begin(), m_lines.end(),
        [&](const WaveLine& L){ return L.unmatchedT > deathT; }), m_lines.end());
    buildRollerMesh();           // §1A : tube parametrique surplombant (emet aussi le spray a la levre)
    updateSpray();               // §1B : integre + tue les gouttelettes, remplit le maillage point-sprite
    if (m_impacted) m_fieldDirty = true;
    m_rollerVertCount = static_cast<int>(m_rollerVerts.size());
    QVector3D c(0,0,0);
    for (const auto& v : m_rollerVerts) c += QVector3D(v.px, v.py, v.pz);
    if (m_rollerVertCount > 0) m_rollerCentroid = c / float(m_rollerVertCount);
}

// Couplage retour a l'impact (Thurey §5) : H(x)-=pm, +pm/8 a chacun des 8 voisins -> conserve
// le volume. Applique a globalGridInfos.waterHeight (ne creuse jamais sous la bathymetrie).
void SWEFluid::recordImpact(float gx, float gz) {
    if (m_coupleGain <= 0.f) return;
    int i = int(std::lround(gx)), j = int(std::lround(gz));
    if (i < 1 || j < 1 || i >= gridWidth-1 || j >= gridDepth-1) return;
    float pm   = m_pm * m_coupleGain;
    float take = std::min(pm, std::max(globalGridInfos[idx(i,j)].waterHeight - 0.05f, 0.f));
    if (take <= 0.f) return;
    globalGridInfos[idx(i,j)].waterHeight -= take;
    for (int dz = -1; dz <= 1; ++dz)
        for (int dx = -1; dx <= 1; ++dx) {
            if (!dx && !dz) continue;
            globalGridInfos[idx(i+dx,j+dz)].waterHeight += take * 0.125f;
        }
    m_impacted = true;
}

// --- §4 : detection + chainage + resample + PERSISTANCE des lignes de crete ------------------
void SWEFluid::updateWaveLines() {
    auto cellPos = [&](int c){ return QVector2D(float(c % gridWidth), float(c / gridWidth)); };
    auto fwdOf   = [&](int c){ QVector2D v = globalGridInfos[c].velocity; float l = v.length();
                               return l > 1e-6f ? v / l : QVector2D(1.f, 0.f); };

    // §4.1 cellules de crete : front dont la cellule devant (sens du courant) n'est plus un front.
    std::vector<int> cells;
    for (int j = 1; j < gridDepth-1; ++j)
        for (int i = 1; i < gridWidth-1; ++i) {
            if (!detectFrontCPU(i,j)) continue;
            QVector2D f2 = fwdOf(idx(i,j));
            int ai = i + int(std::lround(f2.x())), aj = j + int(std::lround(f2.y()));
            if (ai<0||ai>=gridWidth||aj<0||aj>=gridDepth || detectFrontCPU(ai,aj)) continue;
            cells.push_back(idx(i,j));
        }
    if (int(cells.size()) > m_rollerCap) {
        qDebug() << "[ROLLER] trop de fronts:" << cells.size() << "-> tronque a" << m_rollerCap;
        cells.resize(m_rollerCap);
    }

    // §4.2 chainage glouton en polylignes le long de la tangente a la crete t=(g2,-g1).
    std::vector<std::vector<int>> raw;
    if (!cells.empty()) {
        std::vector<char> used(static_cast<size_t>(gridWidth) * gridDepth, 0);
        auto findNear = [&](QVector2D target, float radius)->int{
            int best=-1; float bd=radius*radius;
            for (int c : cells){ if (used[c]) continue;
                float d=(cellPos(c)-target).lengthSquared(); if(d<bd){bd=d;best=c;} }
            return best;
        };
        for (int start : cells) {
            if (used[start]) continue;
            std::deque<int> line; line.push_back(start); used[start]=1;
            for (int dir = 0; dir < 2; ++dir) {
                int cur = start; QVector2D tprev(0.f,0.f);
                for (int step = 0; step < 4096; ++step) {
                    QVector2D f = fwdOf(cur);
                    QVector2D t(-f.y(), f.x());        // tangente a la crete
                    if (dir == 1) t = -t;
                    if (tprev.lengthSquared() > 0.f) t = (t + tprev*2.f).normalized();
                    int nxt = findNear(cellPos(cur) + t*2.0f, 5.0f);
                    if (nxt < 0) break;
                    used[nxt]=1;
                    if (dir==0) line.push_back(nxt); else line.push_front(nxt);
                    tprev = t; cur = nxt;
                }
            }
            if (line.size() >= 2) raw.push_back(std::vector<int>(line.begin(), line.end()));
        }
    }

    // §4.3 polyligne brute -> polyligne resamplee a pas ~constant, bornee a m_sheetColsCap points
    // (assez pour la connectivite par point sans exploser le maillage sur une longue crete).
    struct PU { QVector2D p, ul; };
    auto resample = [&](const std::vector<int>& rc)->std::vector<PU>{
        std::vector<PU> src; src.reserve(rc.size());
        for (int c : rc) src.push_back({ cellPos(c), globalGridInfos[c].velocity });
        std::vector<PU> out;
        if (src.size() < 2) return out;
        float total = 0.f;
        for (size_t k = 1; k < src.size(); ++k) total += (src[k].p - src[k-1].p).length();
        const float step = std::max(1.0f, total / float(m_sheetColsCap));  // ~dx, agrandi si tres long
        out.push_back(src.front());
        float acc = 0.f;
        for (size_t k = 1; k < src.size(); ++k) {
            QVector2D a = src[k-1].p, b = src[k].p;
            float seg = (b-a).length();
            if (seg < 1e-4f) continue;
            QVector2D ua = src[k-1].ul, ub = src[k].ul;
            while (acc + step <= seg) {
                acc += step; float tt = acc/seg;
                out.push_back({ a + (b-a)*tt, ua + (ub-ua)*tt });
            }
            acc -= seg;
        }
        if (out.size() < 2) out.push_back(src.back());
        return out;
    };

    // §4.4 persistance : on rattache chaque polyligne detectee a la ligne existante la plus
    // proche (meme breaker = meme id), puis on REPOSITIONNE ses points sur le front detecte en
    // CONSERVANT leurs trainees de particules (les points "glissent" avec la vague). Croissance/
    // decroissance aux extremites = insertion/suppression de points (-> connection shapes du papier).
    auto centroidPU  = [&](const std::vector<PU>& p){
        QVector2D s(0,0); for (auto& q:p) s += q.p; return p.empty()? s : s/float(p.size()); };
    auto centroidPts = [&](const std::vector<LinePt>& p){
        QVector2D s(0,0); for (auto& q:p) s += q.p; return p.empty()? s : s/float(p.size()); };
    auto applyTo = [&](WaveLine& L, std::vector<PU>& F){
        if (!L.pts.empty() && F.size() >= 2) {   // aligne l'orientation de F sur la ligne existante
            float keep = (F.front().p-L.pts.front().p).lengthSquared() + (F.back().p-L.pts.back().p).lengthSquared();
            float rev  = (F.front().p-L.pts.back().p).lengthSquared()  + (F.back().p-L.pts.front().p).lengthSquared();
            if (rev < keep) std::reverse(F.begin(), F.end());
        }
        int K = int(L.pts.size()), M = int(F.size());
        for (int i = 0; i < std::min(K,M); ++i) { L.pts[i].p = F[i].p; L.pts[i].ul = F[i].ul; } // garde trail
        if (M > K) for (int i = K; i < M; ++i) { LinePt np; np.p=F[i].p; np.ul=F[i].ul; L.pts.push_back(std::move(np)); }
        else if (M < K) L.pts.erase(L.pts.begin()+M, L.pts.end());
        L.matched = true;
    };
    for (auto& L : m_lines) L.matched = false;
    const float matchR2 = 10.0f*10.0f;
    for (auto& rc : raw) {
        std::vector<PU> F = resample(rc);
        if (F.size() < 2) continue;
        QVector2D ctr = centroidPU(F);
        WaveLine* best = nullptr; float bd = matchR2;
        for (auto& L : m_lines) {
            if (L.matched) continue;
            float d = (centroidPts(L.pts) - ctr).lengthSquared();
            if (d < bd) { bd = d; best = &L; }
        }
        if (best) applyTo(*best, F);
        else {
            WaveLine nl; nl.matched = true; nl.pts.reserve(F.size());
            for (auto& q : F) { LinePt p; p.p=q.p; p.ul=q.ul; nl.pts.push_back(std::move(p)); }
            m_lines.push_back(std::move(nl));
        }
    }

    // §B/Fig4 : ADVECTION des lignes non redetectees cette frame. Au lieu de les laisser mourir
    // (-> rouleau clignotant a chaque trou de detection), on les fait avancer a la vitesse du front
    // (u_l brut) pendant une fenetre de grace (m_sheetGrace). C'est la "forward projection" du papier.
    for (auto& L : m_lines) {
        if (L.matched) { L.unmatchedT = 0.f; continue; }
        L.unmatchedT += m_dtSim;
        for (auto& pt : L.pts) pt.p += pt.ul * m_dtSim;   // u_l = vitesse du front (sens de la vague)
    }
}

// --- §5 : emission (Eq.9) + integration Euler sous gravite + duree de vie + collision --------
// Chaque point de crete porte une trainee de particules. Sous-pas en temps SIM (h<=t_g) pour
// que la densite de la nappe soit independante de la cadence d'appel (capture 40 pas vs live 8).
void SWEFluid::emitAndIntegrate() {
    const float base = static_cast<float>(BaseWaterHeight);
    const float g    = 9.81f;                       // magnitude (Eq.9)
    const int   nsub = std::max(1, int(std::ceil(m_dtSim / std::max(m_tg, 1e-6f))));
    const float h    = m_dtSim / float(nsub);       // sous-pas <= t_g

    for (auto& L : m_lines) {
        // Emet tant que la ligne est redetectee OU advectee dans la fenetre de grace (#2).
        const bool emitting = (L.matched || L.unmatchedT < m_sheetGrace) && L.pts.size() >= 2;
        for (int sub = 0; sub < nsub; ++sub) {
            // -- emission : une particule par point de crete tous les t_g (en temps sim) --
            if (emitting) {
                L.emitAccum += h;
                if (L.emitAccum >= m_tg) {
                    L.emitAccum -= m_tg;
                    for (auto& pt : L.pts) {
                        float H = fluidAtGrid(pt.p.x(), pt.p.y());
                        float waveH = std::max(H - base, 0.f);
                        // u_l (vitesse fluide) pointe deja vers l'aval = le SENS DE LA VAGUE
                        // (cf. update_velocities : v += gravity*grad(surf), gravity<0 -> descente).
                        // m_sheetLead > 1 : la nappe se jette PLUS VITE que la crete -> elle la
                        // devance (lip vers l'avant) au lieu de trainer derriere (ce qui donnait
                        // l'impression d'aller a contre-sens). Eq.9 : x (1+pv*g*(H-Hi)).
                        QVector2D us = pt.ul * m_sheetLead * (1.0f + m_pv * g * waveH);
                        Particle q;
                        QVector2D pos2 = pt.p - us * m_tg;     // recule de t_g*us -> recouvre la surface
                        q.pos = QVector3D(pos2.x(), H, pos2.y());
                        // lancement : horizontal (us) + elan vertical -> arc plongeant (curl).
                        q.vel = QVector3D(us.x(), m_sheetLaunch * us.length(), us.y());
                        pt.trail.push_front(q);
                    }
                }
            }
            // -- integration Euler (v += g*h ; x += v*h) + collision avec la surface SWE --
            for (auto& pt : L.pts)
                for (auto& q : pt.trail) {
                    if (q.landed) continue;
                    q.age += h;
                    q.vel.setY(q.vel.y() + m_sheetG * h);
                    q.pos += q.vel * h;
                    float surf = fluidAtGrid(q.pos.x(), q.pos.z());
                    if (q.pos.y() <= surf) {                  // absorbee par l'eau -> ecume + couplage
                        q.pos.setY(surf); q.landed = true;
                        recordImpact(q.pos.x(), q.pos.z());
                    } else if (q.pos.y() > base + 18.f) {     // garde-fou anti-fragment flottant
                        q.landed = true;                      // (pic de vitesse) : on la retire, sans impact
                    }
                }
            // -- purge : retire les particules absorbees ou trop vieilles (garde la nappe nette,
            //    pas de "slab" plat colle a la surface). Trainees de longueurs differentes entre
            //    points voisins = connection shapes naturelles. --
            for (auto& pt : L.pts)
                pt.trail.erase(std::remove_if(pt.trail.begin(), pt.trail.end(),
                    [&](const Particle& q){ return q.landed || q.age > m_sheetLife; }), pt.trail.end());
        }
    }
    // -- supprime les lignes hors grace dont toutes les trainees sont vides (matched ou advectee
    //    en grace = on garde ; la mort n'arrive qu'apres expiration de la grace ET trainees vides) --
    m_lines.erase(std::remove_if(m_lines.begin(), m_lines.end(), [&](const WaveLine& L){
        if (L.unmatchedT < m_sheetGrace) return false;
        for (auto& pt : L.pts) if (!pt.trail.empty()) return false;
        return true;
    }), m_lines.end());
}

// --- §1A : maillage du TUBE PARAMETRIQUE. Par segment de crete on balaie une SECTION
// TRANSVERSALE explicite (plan vertical avance/haut), qui peut SURPLOMBER : un arc de cercle
// partant du sommet de crete, jete vers l'avant, par-dessus, puis replongeant -> multivalue en
// Y = vrai tube qui s'enroule (impossible avec une parabole balistique ou un heightfield).
//   - phimax (extension angulaire = ampleur du surplomb) <- breakStage (round->breaking) x Avance.
//   - R (taille du curl)         <- waveH x Hauteur, retreci par la collapse (unmatchedT).
// UV.u = position le long de la crete, UV.v = tau (0=crete .. 1=lip) -> mousse au lip (cf. fshader).
// Epaisseur : double-face decalee de -n*thick.
void SWEFluid::buildRollerMesh() {
    auto push = [&](const QVector3D& p, const QVector3D& n, float u, float v){
        m_rollerVerts.push_back({p.x(),p.y(),p.z(), n.x(),n.y(),n.z(), u, v});
    };
    const float PI     = 3.14159265f;
    const float base   = static_cast<float>(BaseWaterHeight);
    const float deathT = std::max(m_sheetLife, 0.10f);
    const float TH0    = 0.75f*PI;                    // 135 deg : depart crete, jet avant+haut
    const float cT0 = std::cos(TH0), sT0 = std::sin(TH0);
    const int   NS  = 12;                             // pas le long de l'arc (resolution du curl)
    const QVector3D up(0,1,0);

    // Section dans le plan local (X=avance, Y=haut), origine = sommet de crete. tau in [0,1].
    auto curl = [&](float tau, float phimax, float R)->QVector2D{
        float th = TH0 - phimax*tau;
        return QVector2D(R*(std::cos(th)-cT0), R*(std::sin(th)-sT0));
    };

    for (auto& L : m_lines) {
        const int K = int(L.pts.size());
        if (K < 2) continue;
        const float collapse = std::min(L.unmatchedT / deathT, 1.0f);   // 0 tant que redetectee
        const float stage    = std::max(L.breakStage, 0.02f);
        const float roundPhi = 0.25f*PI;                                // crete a peine bombee
        const float fullPhi  = std::clamp(m_sheetLead, 0.4f, 2.6f)*PI;  // ~270deg a Avance=1.5 -> curl complet
        // Enroulement plus franc : rampe en sqrt(stage) -> la levre passe la verticale des un stage
        // MODERE et forme un vrai tube (barrel), au lieu de la nappe qui se contente de se dresser
        // (probleme "sheet stands up"). Les stades faibles restent peu bombes (sqrt(0.02)~=0.14).
        const float phimax   = roundPhi + std::sqrt(stage)*(fullPhi - roundPhi);

        // Repere par point : origine monde (sur la surface), avance f (XZ), rayon du curl.
        struct PP { QVector3D o, f; float R, uln; };
        std::vector<PP> pp(K);
        for (int k = 0; k < K; ++k) {
            const QVector2D g = L.pts[k].p, ul = L.pts[k].ul;
            const float uln = ul.length();
            const QVector3D f = uln > 1e-5f ? QVector3D(ul.x()/uln, 0.f, ul.y()/uln) : QVector3D(1,0,0);
            const float yc = fluidAtGrid(g.x(), g.y());
            const float waveH = std::max(yc - base, 0.f);
            const float R = std::max(waveH, 0.30f) * (0.60f + m_sheetLaunch*1.6f) * (1.0f - 0.7f*collapse);
            pp[k] = { QVector3D(g.x(), yc, g.y()), f, R, uln };
        }
        auto W = [&](int k, float tau)->QVector3D{
            const QVector2D c = curl(tau, phimax, pp[k].R);
            return pp[k].o + pp[k].f*c.x() + up*c.y();
        };

        // §1B : spray a la levre. Quand le tube s'enroule (stage>0.5), la levre (W(.,1)) qui plonge
        // projette des gouttelettes vers l'avant. On emet ~1 point/2 cellules de crete, throttle par
        // frand (densite stable, count borne par m_sprayCap). Vitesse = avance levre + scatter.
        // Emission a la levre, CADENCEE EN TEMPS (∝ dtSim) -> densite identique en capture (1 appel,
        // grand dt) et en live (60 appels/s, petit dt). ~22 gouttelettes/s/point, x stage.
        if (stage > 0.3f) {
            const float perPt = 22.0f * m_dtSim * stage;   // nb attendu / point / appel
            for (int k = 0; k < K; ++k) {
                if (int(m_spray.size()) >= m_sprayCap) break;
                const int n = int(perPt) + (frand() < (perPt - int(perPt)) ? 1 : 0);
                for (int e = 0; e < n; ++e)
                    emitSprayAt(W(k, 1.0f), pp[k].f, pp[k].uln * (0.5f + 0.5f*stage));
            }
        }

        for (int k = 0; k < K-1; ++k) {
            const float uA = float(k)/(K-1), uB = float(k+1)/(K-1);
            const float thick = 0.12f * 0.5f * (pp[k].R + pp[k+1].R);
            for (int i = 0; i < NS; ++i) {
                const float t0 = float(i)/NS, t1 = float(i+1)/NS;
                QVector3D a0=W(k,t0), a1=W(k,t1), b0=W(k+1,t0), b1=W(k+1,t1);
                QVector3D nrm = QVector3D::crossProduct(a1-a0, b0-a0);
                if (nrm.lengthSquared() < 1e-8f) nrm = up; else nrm.normalize();
                // face exterieure
                push(a0,nrm,uA,t0); push(a1,nrm,uA,t1); push(b1,nrm,uB,t1);
                push(a0,nrm,uA,t0); push(b1,nrm,uB,t1); push(b0,nrm,uB,t0);
                // face interieure (epaisseur), enroulement inverse
                const QVector3D la0=a0-nrm*thick, la1=a1-nrm*thick, lb0=b0-nrm*thick, lb1=b1-nrm*thick, ln=-nrm;
                push(lb0,ln,uB,t0); push(lb1,ln,uB,t1); push(la1,ln,uA,t1);
                push(lb0,ln,uB,t0); push(la1,ln,uA,t1); push(la0,ln,uA,t0);
            }
        }
    }
}

void SWEFluid::drawWaveRoller(QOpenGLShaderProgram* prog) {
    if (m_rollerVertCount == 0) return;
    if (!m_rollerBufReady) { m_rollerBuf.create(); m_rollerBufReady = true; }
    m_rollerBuf.bind();
    m_rollerBuf.allocate(m_rollerVerts.data(), m_rollerVertCount * static_cast<int>(sizeof(RollerVertex)));
    const int stride = sizeof(RollerVertex);
    auto bind = [&](const char* name, int comps, int off){
        int loc = prog->attributeLocation(name);
        if (loc < 0) return;
        prog->enableAttributeArray(loc);
        prog->setAttributeBuffer(loc, GL_FLOAT, off, comps, stride);
    };
    bind("vertex", 3, 0);
    bind("normal", 3, 3*sizeof(float));
    bind("foamUV", 2, 6*sizeof(float));
    glDrawArrays(GL_TRIANGLES, 0, m_rollerVertCount);
    m_rollerBuf.release();
}

// ===== §1B : spray / eclaboussures =============================================================
// LCG deterministe (Numerical Recipes) -> [0,1). Seed fixe : capture reproductible (pas de std::rand).
float SWEFluid::frand() {
    m_rng = m_rng * 1664525u + 1013904223u;
    return float(m_rng >> 8) / float(1u << 24);
}

// Emet une gouttelette a la levre : avance (fwd*speed) + elan vertical + scatter aleatoire.
// La levre du tube est au niveau/sous la surface -> on releve le depart juste au-dessus de l'eau
// locale, sinon la gouttelette demarre noyee et meurt avant d'arc-er.
void SWEFluid::emitSprayAt(const QVector3D& lip, const QVector3D& fwd, float speed) {
    SprayParticle q;
    q.pos  = lip;
    q.pos.setY(std::max(lip.y(), fluidAtGrid(lip.x(), lip.z()) + 0.15f));
    // Gerbe up+avant coherente (pas un blob aleatoire) : monte ET part devant la levre, leger
    // eparpillement lateral -> plume d'eclaboussures plutot qu'une bande.
    const float fw = 0.4f + 0.4f*frand();   // avance 0.4..0.8 x vitesse front
    const float up = 0.45f + 0.5f*frand();  // verticale 0.45..0.95 (comparable -> arc visible)
    const QVector3D lat((frand()-0.5f), 0.f, (frand()-0.5f));
    q.vel  = (fwd*fw + QVector3D(0,up,0) + lat*0.5f) * speed;
    q.life = m_sprayLife * (0.6f + 0.8f*frand());
    m_spray.push_back(q);
}

// Integre (gravite), tue (age/vie ou retombee sous la surface), remplit le maillage point-sprite.
// Sous-pas (<=0.02 s) : en capture m_dtSim peut valoir ~0.2 s -> sans cela les gouttelettes
// teleportent a travers leur arc et passent a tort sous la surface (spray invisible).
void SWEFluid::updateSpray() {
    const int   nsub = std::max(1, int(std::ceil(m_dtSim / 0.02f)));
    const float dt   = m_dtSim / float(nsub);
    m_sprayVerts.clear();
    m_sprayVerts.reserve(m_spray.size());
    for (auto& q : m_spray) {
        for (int s = 0; s < nsub && q.age < q.life; ++s) {
            q.age += dt;
            q.vel.setY(q.vel.y() + m_sheetG*dt);     // m_sheetG = -9.81 (gravite physique)
            q.pos += q.vel*dt;
            if (q.pos.y() < fluidAtGrid(q.pos.x(), q.pos.z())) q.age = q.life;  // absorbee -> a tuer
        }
        if (q.age < q.life)
            m_sprayVerts.push_back({ q.pos.x(), q.pos.y(), q.pos.z(),
                                     std::min(q.age/std::max(q.life,1e-3f), 1.0f) });
    }
    m_spray.erase(std::remove_if(m_spray.begin(), m_spray.end(),
        [](const SprayParticle& q){ return q.age >= q.life; }), m_spray.end());
    m_sprayVertCount = int(m_sprayVerts.size());
}

void SWEFluid::drawSpray(QOpenGLShaderProgram* prog) {
    if (m_sprayVertCount == 0) return;
    if (!m_sprayBufReady) { m_sprayBuf.create(); m_sprayBufReady = true; }
    m_sprayBuf.bind();
    m_sprayBuf.allocate(m_sprayVerts.data(), m_sprayVertCount * int(sizeof(SprayVert)));
    const int stride = sizeof(SprayVert);
    int locP = prog->attributeLocation("vertex");
    int locT = prog->attributeLocation("life");
    if (locP >= 0) { prog->enableAttributeArray(locP); prog->setAttributeBuffer(locP, GL_FLOAT, 0, 3, stride); }
    if (locT >= 0) { prog->enableAttributeArray(locT); prog->setAttributeBuffer(locT, GL_FLOAT, 3*sizeof(float), 1, stride); }
    glDrawArrays(GL_POINTS, 0, m_sprayVertCount);
    m_sprayBuf.release();
}
