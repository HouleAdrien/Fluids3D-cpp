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
#include <fstream>

// scatter.comp writes into the VBO assuming 16 tightly-packed floats per vertex at these offsets.
// These asserts break compilation if VertexData changes layout.
static_assert(sizeof(VertexData) == 16 * sizeof(float), "scatter.comp: VertexData doit faire 16 floats serres");
static_assert(offsetof(VertexData, position)    ==  0, "scatter.comp offset");
static_assert(offsetof(VertexData, normal)      == 12, "scatter.comp offset");
static_assert(offsetof(VertexData, waterHeight) == 32, "scatter.comp offset");
static_assert(offsetof(VertexData, velocity)    == 36, "scatter.comp offset");
static_assert(offsetof(VertexData, fluidHeight) == 48, "scatter.comp offset");
static_assert(offsetof(VertexData, isWaveFront) == 60, "scatter.comp offset");

SWEFluid::SWEFluid(GridGeometry* _grid,float _BaseWaterHeight, const TuningConfig& cfg) : indexBuf(QOpenGLBuffer::IndexBuffer) {
    initializeOpenGLFunctions();
    grid = _grid;
    gridDepth = grid->gridDepth;
    gridWidth = grid->gridWidth;
    BaseWaterHeight =_BaseWaterHeight;
    m_dx = grid->metresPerCell;   // SWE cell spacing in metres (1.0 at the default 300-cell grid)
    // Runtime tuning knobs (waves / breaking / roller) come from the centralized config.
    m_velClamp       = cfg.velClamp;
    m_bedFriction    = cfg.bedFriction;
    m_waveAmplitude  = cfg.waveAmplitude;
    m_wavePhaseSpeed = cfg.wavePhaseSpeed;
    m_crestLambda    = cfg.crestLambda;
    m_breakDepthRatio= cfg.breakDepthRatio;
    m_breakFroude    = cfg.breakFroude;
    m_breakEta1      = cfg.breakEta1;
    m_breakEta2      = cfg.breakEta2;
    m_breakCollapse  = cfg.breakCollapse;
    m_macStrength    = cfg.macStrength;
    m_pv             = cfg.pv;
    m_pm             = cfg.pm;
    m_tg             = cfg.tg;
    m_sheetG         = cfg.sheetG;
    m_sheetLead      = cfg.sheetLead;
    m_sheetLaunch    = cfg.sheetLaunch;
    m_sheetLife      = cfg.sheetLife;
    m_coupleGain     = cfg.coupleGain;
    arrayBuf.create();
    indexBuf.create();

    initGridGeometry();
}

SWEFluid::~SWEFluid() {
    arrayBuf.destroy();
    indexBuf.destroy();
    // Free GPU compute resources. Caller (cleanup/RebuildMesh) must make the context current.
    delete m_fvReconProg;
    delete m_fvUpdateProg;
    delete m_normalProg;
    delete m_scatterProg;
    delete m_foamProg;   // advected foam field
    delete m_spongeProg; // absorbing sponge layer
    delete m_dissipProg;
    delete m_breakFlagProg;
    if (m_gpuReady) {
        if (QOpenGLContext* ctx = QOpenGLContext::currentContext()) {
            QOpenGLExtraFunctions* ef = ctx->extraFunctions();
            ef->glDeleteBuffers(2, m_hBuf);
            ef->glDeleteBuffers(2, m_vBuf);
            ef->glDeleteBuffers(1, &m_slopeBuf);
            ef->glDeleteBuffers(1, &m_groundBuf);
            ef->glDeleteBuffers(1, &m_normalBuf);
            ef->glDeleteBuffers(1, &m_mapBuf);
            ef->glDeleteBuffers(2, m_foamBuf);   // advected foam field
            ef->glDeleteBuffers(1, &m_breakBuf);
            ef->glDeleteBuffers(1, &m_prevSurfBuf);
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

    // Wavemaker defaults to the ocean border (lowest average elevation). The UI combo can override.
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
    m_fvReconProg  = makeProg(":/fv_reconstruct.comp");
    m_fvUpdateProg = makeProg(":/fv_update.comp");
    m_normalProg = makeProg(":/normals.comp");
    m_scatterProg= makeProg(":/scatter.comp");
    m_waveProg   = makeProg(":/wavemaker.comp");
    m_dissipProg = makeProg(":/break_dissipate.comp");
    m_breakFlagProg = makeProg(":/break_flag.comp");   // Phase 1: Kennedy eta_t hysteresis flag
    m_foamProg   = makeProg(":/foam.comp");   // advected foam field
    m_spongeProg = makeProg(":/sponge.comp"); // absorbing sponge layer (anti-drawback)
    m_hCPU.resize(N); m_vCPU.resize(N * 2);
    ef->glGenBuffers(2, m_hBuf); ef->glGenBuffers(2, m_vBuf);
    for (int k = 0; k < 2; ++k) {
        ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_hBuf[k]);
        ef->glBufferData(GL_SHADER_STORAGE_BUFFER, N*sizeof(float),   nullptr, GL_DYNAMIC_DRAW);
        ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_vBuf[k]);
        ef->glBufferData(GL_SHADER_STORAGE_BUFFER, N*2*sizeof(float), nullptr, GL_DYNAMIC_DRAW);
    }
    // Reconstruction slopes for the FV step: 6 floats/cell (wx,hux,hvx,wy,huy,hvy).
    ef->glGenBuffers(1, &m_slopeBuf);
    ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_slopeBuf);
    ef->glBufferData(GL_SHADER_STORAGE_BUFFER, N*6*sizeof(float), nullptr, GL_DYNAMIC_DRAW);

    // Foam ping-pong buffers, initialized to 0.
    {
        std::vector<float> zeros(N, 0.0f);
        ef->glGenBuffers(2, m_foamBuf);
        for (int k=0;k<2;k++){
            ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_foamBuf[k]);
            ef->glBufferData(GL_SHADER_STORAGE_BUFFER, N*sizeof(float), zeros.data(), GL_DYNAMIC_DRAW);
        }
    }
    ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);

    // --- Static buffers for zero-copy ---
    m_vertexCount = static_cast<int>(vertices.size());

    // groundHeight per cell (bathymetry, fixed)
    std::vector<float> ground(N);
    for (int i = 0; i < N; ++i) ground[i] = globalGridInfos[i].groundHeight;

    // Phase 1: Kennedy breaking-flag buffer (init 0) + previous-surface buffer (init to the rest
    // free surface = max(base, ground), so the first step's eta_t doesn't spike).
    {
        std::vector<float> brk0(N, 0.0f), prev0(N);
        const float base = static_cast<float>(BaseWaterHeight);
        for (int i = 0; i < N; ++i) prev0[i] = std::max(base, ground[i]);
        ef->glGenBuffers(1, &m_breakBuf);
        ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_breakBuf);
        ef->glBufferData(GL_SHADER_STORAGE_BUFFER, N*sizeof(float), brk0.data(), GL_DYNAMIC_DRAW);
        ef->glGenBuffers(1, &m_prevSurfBuf);
        ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_prevSurfBuf);
        ef->glBufferData(GL_SHADER_STORAGE_BUFFER, N*sizeof(float), prev0.data(), GL_DYNAMIC_DRAW);
        ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
    }

    // cellToVertex: VBO vertex index for each cell, or -1 if dry OR a frozen border cell
    // (border cells are never rewritten by the compute shader).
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
    qDebug() << "GPU compute ready (zero-copy). Cells:" << N << "Vertices:" << m_vertexCount;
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

void SWEFluid::dispatchPass(QOpenGLShaderProgram* prog, const std::function<void()>& setup) {
    QOpenGLExtraFunctions* ef = QOpenGLContext::currentContext()->extraFunctions();
    const int gx = (gridWidth+15)/16, gy = (gridDepth+15)/16;
    prog->bind();
    prog->setUniformValue("gridWidth", gridWidth);
    prog->setUniformValue("gridDepth", gridDepth);
    setup();   // pass-specific uniforms + SSBO bindings
    ef->glDispatchCompute(gx, gy, 1);
    ef->glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
    prog->release();
}

void SWEFluid::shallowWaterStepGPU(float dt) {
    if (!m_gpuReady) initCompute();
    m_lastDt = dt;   // detection threshold tH = pH*g*dt/dx used in scatter.comp
    QOpenGLExtraFunctions* ef = QOpenGLContext::currentContext()->extraFunctions();
    // Zero-copy: the field stays on the GPU between steps. Upload only when the CPU
    // has modified it (wave, current, init); never readback here.
    if (m_fieldDirty) { uploadFieldsToGPU(); m_fieldDirty = false; }
    const int dst = 1 - m_src;
    // 1) RECONSTRUCT: minmod-limited slopes of (w=h+B, hu, hv) from src -> slope buffer.
    dispatchPass(m_fvReconProg, [&]{
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m_hBuf[m_src]);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, m_vBuf[m_src]);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, m_groundBuf);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, m_slopeBuf);
    });
    // 2) UPDATE: central-upwind fluxes + well-balanced bed source + bed friction, src -> dst.
    dispatchPass(m_fvUpdateProg, [&]{
        m_fvUpdateProg->setUniformValue("dt", dt);
        m_fvUpdateProg->setUniformValue("dx", m_dx);
        m_fvUpdateProg->setUniformValue("g", -gravity);          // gravity is stored negative
        m_fvUpdateProg->setUniformValue("friction", m_bedFriction);
        m_fvUpdateProg->setUniformValue("velClamp", m_velClamp);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m_hBuf[m_src]);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, m_vBuf[m_src]);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, m_groundBuf);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, m_slopeBuf);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 4, m_hBuf[dst]);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 5, m_vBuf[dst]);
    });
    m_src = dst;

    // 3a) BREAKING FLAG (Kennedy eta_t hysteresis): persistent per-cell breaking state -> drives
    // foam + the render morph (scatter) without flicker. Cell-local -> updates in place.
    dispatchPass(m_breakFlagProg, [&]{
        m_breakFlagProg->setUniformValue("dt", dt);
        m_breakFlagProg->setUniformValue("g", -gravity);   // gravity is stored negative
        m_breakFlagProg->setUniformValue("c1", m_breakEta1);
        m_breakFlagProg->setUniformValue("c2", m_breakEta2);
        m_breakFlagProg->setUniformValue("waveBorder", static_cast<int>(currentBorder));
        m_breakFlagProg->setUniformValue("inletDepth", m_waveInletDepth);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m_hBuf[m_src]);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, m_groundBuf);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, m_prevSurfBuf);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, m_breakBuf);
    });

    // 3b) BREAKING DISSIPATION: removes energy where breaking occurs ->
    // prevents accumulation in the closed basin, reduces over-steepening at the shore.
    dispatchPass(m_dissipProg, [&]{
        m_dissipProg->setUniformValue("base", static_cast<float>(BaseWaterHeight));
        m_dissipProg->setUniformValue("breakDepthRatio", m_breakDepthRatio);
        m_dissipProg->setUniformValue("breakFroude", m_breakFroude);
        m_dissipProg->setUniformValue("dissip", m_breakDissip);
        m_dissipProg->setUniformValue("collapse", m_breakCollapse);
        m_dissipProg->setUniformValue("waveBorder", static_cast<int>(currentBorder));
        m_dissipProg->setUniformValue("inletDepth", m_waveInletDepth);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m_hBuf[m_src]);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, m_vBuf[m_src]);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, m_groundBuf);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, m_breakBuf);   // Phase 2: dissipation gated by the flag
    });

    // 4) GPU WAVEMAKER: imposes sinusoidal surface on the ocean-border inlet band, in-place.
    // Fully on GPU -> no CPU readback/re-upload per sub-step.
    if (currentEnabled) {
        m_wavePhase += m_wavePhaseSpeed * dt;   // temporal: m_wavePhaseSpeed = omega (rad/s), decoupled from sub-step count
        // Phase B: ramp amplitude up over the first ~1 s (t = phase/omega) so the startup transient
        // doesn't spike a fake break at the wavemaker.
        const float t = m_wavePhaseSpeed > 1e-4f ? m_wavePhase / m_wavePhaseSpeed : 1.f;
        const float ramp = std::min(1.f, t / 1.0f);
        const float eta = ramp * m_waveAmplitude * std::sin(m_wavePhase);
        // Along-crest modulation: non-uniform wave front -> localized breaking (see wavemaker.comp).
        const float crestK = m_crestLambda > 0.f ? 6.2831853f / m_crestLambda : 0.f;
        dispatchPass(m_waveProg, [&]{
            m_waveProg->setUniformValue("border", static_cast<int>(currentBorder));
            m_waveProg->setUniformValue("inletDepth", m_waveInletDepth);
            m_waveProg->setUniformValue("base", static_cast<float>(BaseWaterHeight));
            m_waveProg->setUniformValue("eta", eta);
            m_waveProg->setUniformValue("gravity", gravity);
            m_waveProg->setUniformValue("crestK", crestK);
            m_waveProg->setUniformValue("crestDrift", m_wavePhase * m_crestDriftSpd);
            ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m_hBuf[m_src]);
            ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, m_vBuf[m_src]);
            ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, m_groundBuf);
        });
    }

    // 4b) SPONGE LAYER: relaxes h/v toward rest near non-generating borders -> incident energy
    // exits instead of accumulating as sloshing (otherwise the sea level drops and exposes the beach).
    dispatchPass(m_spongeProg, [&]{
        m_spongeProg->setUniformValue("waveBorder", static_cast<int>(currentBorder));
        m_spongeProg->setUniformValue("band", m_spongeBand);
        m_spongeProg->setUniformValue("base", static_cast<float>(BaseWaterHeight));
        m_spongeProg->setUniformValue("strength", m_spongeStrength);
        m_spongeProg->setUniformValue("dt", dt);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m_hBuf[m_src]);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, m_vBuf[m_src]);
        ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, m_groundBuf);
    });

    // 5) FOAM: advection + sources (breaking/shore) + decay. Ping-pong.
    {
        const int fdst = 1 - m_foamSrc;
        dispatchPass(m_foamProg, [&]{
            m_foamProg->setUniformValue("dt", dt);
            m_foamProg->setUniformValue("dx", m_dx);
            m_foamProg->setUniformValue("base", static_cast<float>(BaseWaterHeight));
            m_foamProg->setUniformValue("breakDepthRatio", m_breakDepthRatio);
            m_foamProg->setUniformValue("breakFroude", m_breakFroude);
            m_foamProg->setUniformValue("genBreak", m_foamGenBreak);
            m_foamProg->setUniformValue("genShore", m_foamGenShore);
            m_foamProg->setUniformValue("decay", m_foamDecay);
            m_foamProg->setUniformValue("waveBorder", static_cast<int>(currentBorder));
            m_foamProg->setUniformValue("inletDepth", m_waveInletDepth);
            ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m_hBuf[m_src]);
            ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, m_vBuf[m_src]);
            ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, m_groundBuf);
            ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, m_foamBuf[m_foamSrc]);
            ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 4, m_foamBuf[fdst]);
            ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 5, m_breakBuf);
        });
        m_foamSrc = fdst;
    }
    // No readback: data stays on the GPU (zero-copy).
}

// Computes normals then writes the result directly into the drawn VBO.
// Call once per frame, after the sub-step loop. No CPU copy involved.
void SWEFluid::updateDrawBufferGPU() {
    if (!m_gpuReady) return;
    QOpenGLExtraFunctions* ef = QOpenGLContext::currentContext()->extraFunctions();
    const int gx = (gridWidth+15)/16, gy = (gridDepth+15)/16;

    // 1) Normales depuis la hauteur courante (m_hBuf[m_src]) -> m_normalBuf
    m_normalProg->bind();
    m_normalProg->setUniformValue("gridWidth", gridWidth);
    m_normalProg->setUniformValue("gridDepth", gridDepth);
    m_normalProg->setUniformValue("dx", m_dx);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m_hBuf[m_src]);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, m_normalBuf);
    ef->glDispatchCompute(gx, gy, 1);
    ef->glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);

    // 2) Scatter: writes pos.y / normal / waterHeight / velocity / fluidHeight into the VBO
    m_scatterProg->bind();
    m_scatterProg->setUniformValue("gridWidth", gridWidth);
    m_scatterProg->setUniformValue("gridDepth", gridDepth);
    m_scatterProg->setUniformValue("base", static_cast<float>(BaseWaterHeight));
    m_scatterProg->setUniformValue("dx", m_dx);
    m_scatterProg->setUniformValue("breakDepthRatio", m_breakDepthRatio);
    m_scatterProg->setUniformValue("breakFroude", m_breakFroude);
    m_scatterProg->setUniformValue("waveBorder", static_cast<int>(currentBorder));
    m_scatterProg->setUniformValue("inletDepth", m_waveInletDepth);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m_hBuf[m_src]);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, m_vBuf[m_src]);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, m_groundBuf);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, m_normalBuf);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 4, m_mapBuf);
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 5, arrayBuf.bufferId());  // SSBO bound as VBO (zero-copy)
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 6, m_foamBuf[m_foamSrc]); // foam field
    ef->glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 7, m_breakBuf);           // Phase 1 breaking flag
    ef->glDispatchCompute(gx, gy, 1);
    m_scatterProg->release();
    // The VBO will be read as vertex attributes on the next draw call.
    ef->glMemoryBarrier(GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT);
}

// Readback from GPU field to globalGridInfos, for CPU consumers (spheres, current).
// Expensive: call only when necessary.
void SWEFluid::syncFieldFromGPU() {
    if (!m_gpuReady) return;
    readFieldsFromGPU();
}

void SWEFluid::dumpField(const QString& path) {
    syncFieldFromGPU();
    std::ofstream f(path.toStdString(), std::ios::binary);
    if (!f) return;
    const int32_t gw = gridWidth, gd = gridDepth;
    const float   base = float(BaseWaterHeight);
    const float   mpc  = m_dx;   // metres per cell -> the harness converts morph metres to cells
    f.write(reinterpret_cast<const char*>(&gw), 4);
    f.write(reinterpret_cast<const char*>(&gd), 4);
    f.write(reinterpret_cast<const char*>(&base), 4);
    f.write(reinterpret_cast<const char*>(&mpc), 4);
    const int N = gw * gd;
    std::vector<float> buf(N);
    auto plane = [&](auto get){ for (int i = 0; i < N; ++i) buf[i] = get(i);
                                f.write(reinterpret_cast<const char*>(buf.data()), N * 4); };
    plane([&](int i){ return globalGridInfos[i].groundHeight; });
    plane([&](int i){ return globalGridInfos[i].fluidHeight;  });
    plane([&](int i){ return globalGridInfos[i].velocity.x(); });
    plane([&](int i){ return globalGridInfos[i].velocity.y(); });
    // 5th plane: the EXACT morph gate the vshader receives (isWaveFront = max(foam, flag*0.7)).
    // Read the foam + Kennedy-flag GPU buffers so the offline cross-section uses the same fw as the app.
    {
        QOpenGLExtraFunctions* ef = QOpenGLContext::currentContext()->extraFunctions();
        std::vector<float> foam(N, 0.f), brk(N, 0.f);
        ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_foamBuf[m_foamSrc]);
        if (void* p = ef->glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, N*4, GL_MAP_READ_BIT)) {
            memcpy(foam.data(), p, N*4); ef->glUnmapBuffer(GL_SHADER_STORAGE_BUFFER); }
        ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_breakBuf);
        if (void* p = ef->glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, N*4, GL_MAP_READ_BIT)) {
            memcpy(brk.data(), p, N*4); ef->glUnmapBuffer(GL_SHADER_STORAGE_BUFFER); }
        ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
        plane([&](int i){ return std::max(foam[i], brk[i]*0.7f); });
    }
}

QVector3D SWEFluid::breakCentroid() {
    // Capture framing only: Kennedy flag-break produces no crest LINES (hasRoller()==false), so the
    // roller centroid is empty even when the surf is breaking. Use the foam field (the surf band) to
    // aim the capture camera. Falls back to the roller centroid / grid centre when no foam.
    if (!m_gpuReady) return m_rollerCentroid;
    const int N = gridWidth * gridDepth;
    QOpenGLExtraFunctions* ef = QOpenGLContext::currentContext()->extraFunctions();
    std::vector<float> foam(N, 0.f);
    ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_foamBuf[m_foamSrc]);
    if (void* p = ef->glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, N * 4, GL_MAP_READ_BIT)) {
        memcpy(foam.data(), p, N * 4); ef->glUnmapBuffer(GL_SHADER_STORAGE_BUFFER); }
    ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
    double sx = 0, sz = 0, sw = 0;
    for (int z = 0; z < gridDepth; ++z) for (int x = 0; x < gridWidth; ++x) {
        int i = z * gridWidth + x;
        // Weight by foam AND water depth -> the centroid is pulled to the OFFSHORE break line (deeper
        // breaking water) rather than the shallow shore-swash foam, so close captures frame a real curl.
        float depth = globalGridInfos[i].waterHeight;            // h = fluid - ground
        float dw = std::min(std::max((depth - 0.5f) / 1.5f, 0.f), 1.f);   // ~0 at shore, 1 by ~2 m
        float w = foam[i] * dw;
        if (w > 0.05f) { sx += x * w; sz += z * w; sw += w; }
    }
    if (sw < 1e-3) return m_rollerCentroid;
    return QVector3D(float(sx / sw), float(BaseWaterHeight), float(sz / sw));
}

void SWEFluid::ShallowWaterStep(float dt) {
    // Zero-copy GPU: 3 SWE passes + wavemaker (wavemaker.comp) stay on the GPU. The drawn VBO
    // is rewritten once per frame by updateDrawBufferGPU() (normals + scatter).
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
    m_fieldDirty = true;   // GPU: re-upload the modified field on the next step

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


// Border with the lowest average elevation = ocean ("directed by depth").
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
    syncFieldFromGPU();   // reflect current GPU state into globalGridInfos
    float sMin = 1e9f, sMax = -1e9f, vMax = 0.0f, maxWaveH = 0.0f, maxBI = 0.0f;
    const float base = static_cast<float>(BaseWaterHeight);
    for (const auto& c : globalGridInfos) {
        if (c.waterHeight <= 1e-3f) continue;   // skip dry cells
        sMin = std::min(sMin, c.fluidHeight);
        sMax = std::max(sMax, c.fluidHeight);
        vMax = std::max(vMax, c.velocity.length());
        const float wh = c.fluidHeight - base;          // crest above still-water level
        const float sd = base - c.groundHeight;          // still-water depth
        if (wh > 0.0f) { maxWaveH = std::max(maxWaveH, wh); if (sd > 0.05f) maxBI = std::max(maxBI, wh/sd); }
    }
    // BI = max breaker index (waveH/stillDepth). Breaks when BI > 1/ratio.
    return QString("surf[%1..%2] dev=%3 vmax=%4 maxWaveH=%5 maxBI=%6 brkCells=%7")
        .arg(sMin, 0, 'f', 2).arg(sMax, 0, 'f', 2).arg(sMax - sMin, 0, 'f', 2)
        .arg(vMax, 0, 'f', 2).arg(maxWaveH, 0, 'f', 2).arg(maxBI, 0, 'f', 2)
        .arg(breakingCellCount());
}

// Count cells currently flagged breaking (Kennedy hysteresis). Reads m_breakBuf from the GPU.
int SWEFluid::breakingCellCount() {
    if (!m_gpuReady) return 0;
    QOpenGLExtraFunctions* ef = QOpenGLContext::currentContext()->extraFunctions();
    const int N = gridWidth * gridDepth;
    ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, m_breakBuf);
    void* p = ef->glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, N*sizeof(float), GL_MAP_READ_BIT);
    int n = 0;
    if (p) { const float* f = static_cast<const float*>(p);
             for (int i = 0; i < N; ++i) if (f[i] > 0.5f) ++n;
             ef->glUnmapBuffer(GL_SHADER_STORAGE_BUFFER); }
    ef->glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
    return n;
}

// ===== Breaking roller ===========================================================================
// Same front criterion as scatter.comp (Eq.4 + depth-limited), evaluated on the CPU field
// (refreshed by syncFieldFromGPU in updateBreakingWaves).
bool SWEFluid::detectFrontCPU(int i, int j) const {
    if (i < 1 || i >= gridWidth-1 || j < 1 || j >= gridDepth-1) return false;
    // Exclude the wavemaker inlet band (imposed surface, not real breaking).
    const int d = m_waveInletDepth;
    const bool inInlet =
        (currentBorder == Border::North && j < d)             ||
        (currentBorder == Border::South && j >= gridDepth - d) ||
        (currentBorder == Border::West  && i < d)             ||
        (currentBorder == Border::East  && i >= gridWidth - d);
    if (inInlet) return false;
    const VertexData& c = globalGridInfos[idx(i,j)];
    if (c.waterHeight <= 1e-3f) return false;                 // dry cell
    const float fxp = globalGridInfos[idx(i+1,j)].fluidHeight;
    const float fxm = globalGridInfos[idx(i-1,j)].fluidHeight;
    const float fzp = globalGridInfos[idx(i,j+1)].fluidHeight;
    const float fzm = globalGridInfos[idx(i,j-1)].fluidHeight;
    const QVector2D gradH(0.5f*(fxp-fxm), 0.5f*(fzp-fzm));
    const float waveH = c.fluidHeight - static_cast<float>(BaseWaterHeight);
    // Shared breaking criterion — keep IDENTICAL to scatter.comp breakOvershoot (Froude || gamma on d=h).
    if (waveH <= 0.0f) return false;
    if (c.waterHeight < 0.6f) return false;                              // too-thin swash film -> not a surf-zone breaker
    if (QVector2D::dotProduct(gradH, c.velocity) >= 0.0f) return false;   // advancing front face only
    const float dd     = std::max(c.waterHeight, 0.6f);                  // instantaneous water column d=h (floored)
    const float froude = c.velocity.length() / std::sqrt(9.81f * dd);
    const float gamma  = waveH / dd;
    return std::max(froude / std::max(m_breakFroude, 1e-3f),
                    gamma  / std::max(m_breakDepthRatio, 1e-3f)) > 1.0f;
}

// ===== Breaking roller after Thurey/Muller-Fischer/Schirm/Gross 2007 =========================
// Pipeline (once per frame):
//   updateWaveLines()  : detects fronts, chains/resamples crest polylines and PERSISTS them
//                        across frames (stable identity);
//   emitAndIntegrate() : emits a row of particles every t_g (Eq.9 us=(1+pv*g*(H-Hi))*ul),
//                        integrates each particle under gravity with Euler, handles lifetime+collision;
//   buildRollerMesh()  : builds the sheet mesh (thickness x'=x+pm*n, smooth normals, foam UV).
// Entirely CPU (the paper ran single-threaded CPU); only the front detection reads from the GPU field.

// Bilinear interpolation of the fluid surface height in grid coordinates (for sheet/water collision).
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
    m_breakingPts = 0;           // reset here so the early-return path (disabled) leaves hasRoller() false
    auto clearSpray = [&]{ m_spray.clear(); m_sprayVerts.clear(); m_sprayVertCount = 0; };
    if (!m_breakingEnabled || !currentEnabled) { m_lines.clear(); clearSpray(); return; }
    // dtSim = real sim time elapsed since the last call (= nSteps * dtSWE), set by the caller.
    // This is what keeps the sheet tracking the front (rather than an invented dt).
    m_dtSim = dtSim > 0.f ? dtSim : m_dtSim;
    syncFieldFromGPU();          // ramene h / vitesse / fluidHeight sur le CPU (1x / frame)
    m_impacted = false;
    updateWaveLines();           // §4 : detecte + persiste les polylignes de crete
    // Advance the break stage of each line (round->breaking while re-detected) and
    // kill lines that have not been re-detected for too long (collapse is handled in the mesh
    // via unmatchedT).
    const float deathT = std::max(m_sheetLife, 0.10f);
    for (auto& L : m_lines)
        if (L.matched) L.breakStage = std::min(1.0f, L.breakStage + m_dtSim / std::max(m_sheetLife, 0.05f));
    m_lines.erase(std::remove_if(m_lines.begin(), m_lines.end(),
        [&](const WaveLine& L){ return L.unmatchedT > deathT; }), m_lines.end());
    buildRollerMesh();           // foam-only by default: emits spray at the lip, no curtain mesh
    updateSpray();               // integrate + kill droplets, fill the point-sprite mesh
    if (m_impacted) m_fieldDirty = true;
    m_rollerVertCount = static_cast<int>(m_rollerVerts.size());   // curtain verts (0 in foam-only) -> drawWaveRoller no-op
    // "Breaking present" + framing centroid come from the detected crest LINES, so capture-seek and
    // camera framing still work when the curtain isn't drawn (the breaking shape lives in the SWE mesh).
    QVector3D c(0,0,0); int np = 0;
    for (const auto& L : m_lines) for (const auto& p : L.pts) { c += QVector3D(p.p.x(), 0.f, p.p.y()); ++np; }
    m_breakingPts = np;
    if (np > 0) { c /= float(np); c.setY(static_cast<float>(BaseWaterHeight)); m_rollerCentroid = c; }
}

// Back-coupling on impact (Thurey §5): H(x)-=pm, +pm/8 to each of the 8 neighbors -> conserves
// volume. Applied to globalGridInfos.waterHeight (never digs below bathymetry).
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

// --- Detection + chaining + resample + PERSISTENCE of crest lines ---------------------------
void SWEFluid::updateWaveLines() {
    auto cellPos = [&](int c){ return QVector2D(float(c % gridWidth), float(c / gridWidth)); };
    auto fwdOf   = [&](int c){ QVector2D v = globalGridInfos[c].velocity; float l = v.length();
                               return l > 1e-6f ? v / l : QVector2D(1.f, 0.f); };

    // Crest cells: front cells whose forward neighbor (in the flow direction) is no longer a front.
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
        qDebug() << "[ROLLER] too many fronts:" << cells.size() << "-> truncated to" << m_rollerCap;
        cells.resize(m_rollerCap);
    }

    // Greedy chaining into polylines along the crest tangent t=(-g2, g1).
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
                    QVector2D t(-f.y(), f.x());        // crest tangent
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

    // Raw polyline -> resampled polyline at ~constant step, capped at m_sheetColsCap points
    // (enough for per-point connectivity without exploding the mesh on a long crest).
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

    // Persistence: match each detected polyline to the nearest existing line (same breaker = same id),
    // then REPOSITION its points on the detected front while PRESERVING their particle trails
    // (points "slide" with the wave). Growth/shrinkage at the ends = point insertion/removal
    // (-> connection shapes from the paper).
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
        for (int i = 0; i < std::min(K,M); ++i) { L.pts[i].p = F[i].p; L.pts[i].ul = F[i].ul; } // preserve trail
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

    // ADVECTION of lines not re-detected this frame. Instead of killing them immediately
    // (-> flickering roller at every detection gap), advance them at the front velocity
    // (raw u_l) during a grace window (m_sheetGrace). This is the "forward projection" from the paper (Fig.4).
    for (auto& L : m_lines) {
        if (L.matched) { L.unmatchedT = 0.f; continue; }
        L.unmatchedT += m_dtSim;
        for (auto& pt : L.pts) pt.p += pt.ul * m_dtSim;   // u_l = front velocity (wave propagation direction)
    }
}

// --- Emission (Eq.9) + Euler integration under gravity + lifetime + collision ----------------
// Each crest point carries a trail of particles. Sub-stepped in sim time (h<=t_g) so that
// sheet density is independent of the call rate (capture: 40 steps vs live: 8).
void SWEFluid::emitAndIntegrate() {
    const float base = static_cast<float>(BaseWaterHeight);
    const float g    = 9.81f;                       // magnitude (Eq.9)
    const int   nsub = std::max(1, int(std::ceil(m_dtSim / std::max(m_tg, 1e-6f))));
    const float h    = m_dtSim / float(nsub);       // sous-pas <= t_g

    for (auto& L : m_lines) {
        // Emit while the line is re-detected OR being advected within the grace window.
        const bool emitting = (L.matched || L.unmatchedT < m_sheetGrace) && L.pts.size() >= 2;
        for (int sub = 0; sub < nsub; ++sub) {
            // -- emission: one particle per crest point every t_g (in sim time) --
            if (emitting) {
                L.emitAccum += h;
                if (L.emitAccum >= m_tg) {
                    L.emitAccum -= m_tg;
                    for (auto& pt : L.pts) {
                        float H = fluidAtGrid(pt.p.x(), pt.p.y());
                        float waveH = std::max(H - base, 0.f);
                        // u_l (fluid velocity) already points downwave = WAVE PROPAGATION DIRECTION
                        // (see update_velocities: v += gravity*grad(surf), gravity<0 -> downslope).
                        // m_sheetLead > 1: the sheet moves FASTER than the crest -> it projects
                        // forward (lip ahead) instead of lagging behind (which looked counter-directional).
                        // Eq.9: x (1+pv*g*(H-Hi)).
                        QVector2D us = pt.ul * m_sheetLead * (1.0f + m_pv * g * waveH);
                        Particle q;
                        QVector2D pos2 = pt.p - us * m_tg;     // recule de t_g*us -> recouvre la surface
                        q.pos = QVector3D(pos2.x(), H, pos2.y());
                        // launch: horizontal (us) + vertical impulse -> plunging arc (curl).
                        q.vel = QVector3D(us.x(), m_sheetLaunch * us.length(), us.y());
                        pt.trail.push_front(q);
                    }
                }
            }
            // -- Euler integration (v += g*h; x += v*h) + collision with SWE surface --
            for (auto& pt : L.pts)
                for (auto& q : pt.trail) {
                    if (q.landed) continue;
                    q.age += h;
                    q.vel.setY(q.vel.y() + m_sheetG * h);
                    q.pos += q.vel * h;
                    float surf = fluidAtGrid(q.pos.x(), q.pos.z());
                    if (q.pos.y() <= surf) {                  // absorbed by water -> foam + coupling
                        q.pos.setY(surf); q.landed = true;
                        recordImpact(q.pos.x(), q.pos.z());
                    } else if (q.pos.y() > base + 18.f) {     // guard against floating fragments
                        q.landed = true;                      // (velocity spike): discard without impact
                    }
                }
            // -- purge: remove absorbed or expired particles (keeps the sheet clean,
            //    no flat "slab" glued to the surface). Trails of different lengths between
            //    neighboring points = natural connection shapes. --
            for (auto& pt : L.pts)
                pt.trail.erase(std::remove_if(pt.trail.begin(), pt.trail.end(),
                    [&](const Particle& q){ return q.landed || q.age > m_sheetLife; }), pt.trail.end());
        }
    }
    // -- remove lines past their grace period with all trails empty (matched or in-grace = keep;
    //    death only after grace expiry AND all trails empty) --
    m_lines.erase(std::remove_if(m_lines.begin(), m_lines.end(), [&](const WaveLine& L){
        if (L.unmatchedT < m_sheetGrace) return false;
        for (auto& pt : L.pts) if (!pt.trail.empty()) return false;
        return true;
    }), m_lines.end());
}

// --- Parametric tube mesh. For each crest segment, a cross-section is swept in the local
// vertical plane (forward/up), which can OVERHANG: a circular arc starting from the crest
// top, projected forward, over, then plunging back -> multi-valued in Y = a true rolling tube
// (impossible with a ballistic parabola or a height field).
//   - phimax (angular extent = overhang amount) <- breakStage (round->breaking) x Lead.
//   - R (curl size)              <- waveH, shrunk by collapse (unmatchedT).
// UV.u = position along crest, UV.v = tau (0=crest .. 1=lip) -> foam at lip (see fshader).
// Thickness: double-sided offset by -n*thick.
void SWEFluid::buildRollerMesh() {
    auto push = [&](const QVector3D& p, const QVector3D& n, float u, float v){
        m_rollerVerts.push_back({p.x(),p.y(),p.z(), n.x(),n.y(),n.z(), u, v});
    };
    const float PI     = 3.14159265f;
    const float base   = static_cast<float>(BaseWaterHeight);
    const float deathT = std::max(m_sheetLife, 0.10f);
    const float TH0    = 0.75f*PI;                    // 135 deg: start at crest, jet forward+up
    const float cT0 = std::cos(TH0), sT0 = std::sin(TH0);
    const int   NS  = 12;                             // steps along the arc (curl resolution)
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
        // Stronger curl: ramp in sqrt(stage) -> the lip passes vertical at a MODERATE stage
        // and forms a true tube (barrel), instead of the sheet merely standing up.
        // Low stages remain gently domed (sqrt(0.02)~=0.14).
        const float phimax   = roundPhi + std::sqrt(stage)*(fullPhi - roundPhi);

        // Per-point frame: world origin (on the surface), forward direction f (XZ), curl radius.
        struct PP { QVector3D o, f; float R, uln; };
        std::vector<PP> pp(K);
        auto ss = [](float t){ t = std::clamp(t, 0.f, 1.f); return t*t*(3.f-2.f*t); };  // smoothstep
        for (int k = 0; k < K; ++k) {
            const QVector2D g = L.pts[k].p, ul = L.pts[k].ul;
            const float uln = ul.length();
            const QVector3D f = uln > 1e-5f ? QVector3D(ul.x()/uln, 0.f, ul.y()/uln) : QVector3D(1,0,0);
            const float yc = fluidAtGrid(g.x(), g.y());
            const float waveH = std::max(yc - base, 0.f);
            float R = std::max(waveH, 0.30f) * (0.60f + m_sheetLaunch*1.6f) * (1.0f - 0.7f*collapse);
            // Phase 4B (docs/REALISM_PLAN.md): kill the "extruded cylinder" look.
            // (a) Taper the curl radius toward the crest-line ENDS -> each roller is a finite
            //     curling segment that fades out, not a pipe with flat ends. (Lines >=5 pts only,
            //     so short rollers don't vanish.)
            if (K >= 5) {
                const float s = float(k) / float(K - 1), edge = 0.22f;
                R *= ss(s / edge) * ss((1.f - s) / edge);
            }
            // (b) Vary the radius ALONG the crest with a stable position-based modulation
            //     (two offset sines) -> lumpy, irregular curl instead of a uniform tube. Stable in
            //     world space so it doesn't flicker frame-to-frame.
            R *= 0.68f + 0.32f * (0.5f + 0.5f*std::sin(g.x()*0.35f + g.y()*0.21f))
                                * (0.6f + 0.4f*std::sin(g.x()*0.11f - g.y()*0.17f));
            pp[k] = { QVector3D(g.x(), yc, g.y()), f, R, uln };
        }
        auto W = [&](int k, float tau)->QVector3D{
            const QVector2D c = curl(tau, phimax, pp[k].R);
            return pp[k].o + pp[k].f*c.x() + up*c.y();
        };

        // Spray at the lip. When the tube is rolling (stage>0.3), the plunging lip (W(.,1))
        // projects droplets forward. Emit ~1 per 2 crest cells, throttled by frand
        // (stable density, count bounded by m_sprayCap). Speed = lip advance + scatter.
        // Time-cadenced emission (proportional to dtSim) -> same density in capture (1 call,
        // large dt) and live (60 calls/s, small dt). ~22 droplets/s/point x stage.
        if (stage > 0.2f) {
            const float perPt = 40.0f * m_dtSim * stage;   // boosted: spray is now the primary whitewater
            for (int k = 0; k < K; ++k) {
                if (int(m_spray.size()) >= m_sprayCap) break;
                const int n = int(perPt) + (frand() < (perPt - int(perPt)) ? 1 : 0);
                for (int e = 0; e < n; ++e)
                    emitSprayAt(W(k, 1.0f), pp[k].f, pp[k].uln * (0.5f + 0.5f*stage));
            }
        }

        // Curtain sheet: OFF by default (m_rollerFoamOnly). The breaking shape is morphed into the
        // SWE surface (vshader); overlaying a second sheet mesh looked like crumpled cellophane and
        // doubled the geometry. Kept behind the flag for comparison only.
        if (m_rollerFoamOnly) continue;
        for (int k = 0; k < K-1; ++k) {
            const float uA = float(k)/(K-1), uB = float(k+1)/(K-1);
            const float thick = 0.12f * 0.5f * (pp[k].R + pp[k+1].R);
            for (int i = 0; i < NS; ++i) {
                const float t0 = float(i)/NS, t1 = float(i+1)/NS;
                QVector3D a0=W(k,t0), a1=W(k,t1), b0=W(k+1,t0), b1=W(k+1,t1);
                QVector3D nrm = QVector3D::crossProduct(a1-a0, b0-a0);
                if (nrm.lengthSquared() < 1e-8f) nrm = up; else nrm.normalize();
                // outer face
                push(a0,nrm,uA,t0); push(a1,nrm,uA,t1); push(b1,nrm,uB,t1);
                push(a0,nrm,uA,t0); push(b1,nrm,uB,t1); push(b0,nrm,uB,t0);
                // inner face (thickness), reversed winding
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

// ===== Spray / splashes =========================================================================
// Deterministic LCG (Numerical Recipes) -> [0,1). Fixed seed: reproducible captures (no std::rand).
float SWEFluid::frand() {
    m_rng = m_rng * 1664525u + 1013904223u;
    return float(m_rng >> 8) / float(1u << 24);
}

// Emit a droplet at the lip: forward (fwd*speed) + vertical impulse + random scatter.
// The tube lip is at or below the surface -> lift the starting position just above the local
// water level, otherwise the droplet starts submerged and dies before arcing.
void SWEFluid::emitSprayAt(const QVector3D& lip, const QVector3D& fwd, float speed) {
    SprayParticle q;
    q.pos  = lip;
    q.pos.setY(std::max(lip.y(), fluidAtGrid(lip.x(), lip.z()) + 0.15f));
    // Coherent up+forward spray (not a random blob): rises AND projects ahead of the lip,
    // slight lateral scatter -> a splash plume rather than a flat band.
    const float fw = 0.4f + 0.4f*frand();   // avance 0.4..0.8 x vitesse front
    const float up = 0.45f + 0.5f*frand();  // verticale 0.45..0.95 (comparable -> arc visible)
    const QVector3D lat((frand()-0.5f), 0.f, (frand()-0.5f));
    q.vel  = (fwd*fw + QVector3D(0,up,0) + lat*0.5f) * speed;
    q.life = m_sprayLife * (0.6f + 0.8f*frand());
    m_spray.push_back(q);
}

// Integrate (gravity), kill (age/life or dropped below surface), fill point-sprite mesh.
// Sub-stepped (<=0.02 s): in capture mode m_dtSim can be ~0.2 s -> without this, droplets
// teleport through their arc and incorrectly go below the surface (invisible spray).
void SWEFluid::updateSpray() {
    const int   nsub = std::max(1, int(std::ceil(m_dtSim / 0.02f)));
    const float dt   = m_dtSim / float(nsub);
    m_sprayVerts.clear();
    m_sprayVerts.reserve(m_spray.size());
    for (auto& q : m_spray) {
        for (int s = 0; s < nsub && q.age < q.life; ++s) {
            q.age += dt;
            q.vel.setY(q.vel.y() + m_sheetG*dt);     // m_sheetG = -9.81 (physical gravity)
            q.pos += q.vel*dt;
            if (q.pos.y() < fluidAtGrid(q.pos.x(), q.pos.z())) q.age = q.life;  // absorbed -> kill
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
