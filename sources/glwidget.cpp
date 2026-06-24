#include "../headers/glwidget.h"
#include <QMouseEvent>
#include <QOpenGLShaderProgram>
#include <QCoreApplication>
#include <math.h>
#include <cmath>
#include <algorithm>
#include <cstdlib>  // For rand() and srand()
#include <ctime>    // For time()
#include <QPainter>
#include <QApplication>
#include <QScreen>
#include <QDir>

float skyboxVertices[] = {
    // Positions
    -250.0f,  250.0f, -250.0f,
    -250.0f, -250.0f, -250.0f,
    250.0f, -250.0f, -250.0f,
    250.0f, -250.0f, -250.0f,
    250.0f,  250.0f, -250.0f,
    -250.0f,  250.0f, -250.0f,

    -250.0f, -250.0f,  250.0f,
    -250.0f, -250.0f, -250.0f,
    -250.0f,  250.0f, -250.0f,
    -250.0f,  250.0f, -250.0f,
    -250.0f,  250.0f,  250.0f,
    -250.0f, -250.0f,  250.0f,

    250.0f, -250.0f, -250.0f,
    250.0f, -250.0f,  250.0f,
    250.0f,  250.0f,  250.0f,
    250.0f,  250.0f,  250.0f,
    250.0f,  250.0f, -250.0f,
    250.0f, -250.0f, -250.0f,

    -250.0f, -250.0f,  250.0f,
    -250.0f,  250.0f,  250.0f,
    250.0f,  250.0f,  250.0f,
    250.0f,  250.0f,  250.0f,
    250.0f, -250.0f,  250.0f,
    -250.0f, -250.0f,  250.0f,

    -250.0f,  250.0f, -250.0f,
    250.0f,  250.0f, -250.0f,
    250.0f,  250.0f,  250.0f,
    250.0f,  250.0f,  250.0f,
    -250.0f,  250.0f,  250.0f,
    -250.0f,  250.0f, -250.0f,

    -250.0f, -250.0f, -250.0f,
    -250.0f, -250.0f,  250.0f,
    250.0f, -250.0f,  250.0f,
    250.0f, -250.0f,  250.0f,
    250.0f, -250.0f, -250.0f,
    -250.0f, -250.0f, -250.0f

};



// Initialize geometry for the sun (quad)
float sunVertices[] = {
    // positions
    -0.5f, -0.5f, 0.0f,
    0.5f, -0.5f, 0.0f,
    0.5f,  0.5f, 0.0f,
    -0.5f,  0.5f, 0.0f
};

bool GLWidget::m_transparent = false;

GLWidget::GLWidget(QWidget *parent)
    : QOpenGLWidget(parent),
    m_currentFoV(60.0f),
    m_program(0),
    m_skyboxProgram(0),
    m_sunProgram(0),
    grid_program(0),
    m_sphereProgram(0),
    lastPos(0, 0)

{
    m_core = QSurfaceFormat::defaultFormat().profile() == QSurfaceFormat::CoreProfile;


    QSurfaceFormat format;
    format.setDepthBufferSize(24);
    format.setStencilBufferSize(8);
    format.setSamples(16);
    format.setAlphaBufferSize(8);
    format.setVersion(4, 3);   // 4.3 core required for compute shaders
    format.setProfile(QSurfaceFormat::CoreProfile);
    QSurfaceFormat::setDefaultFormat(format);
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
}

GLWidget::~GLWidget()
{
    cleanup();
}

QSize GLWidget::minimumSizeHint() const
{
    return QSize(800, 800);
}

QSize GLWidget::sizeHint() const
{
    return QSize(800, 800);
}


void GLWidget::cleanup()
{
    if (m_simTimer) {
        m_simTimer->stop();
        // m_simTimer is parented to `this`, so Qt will delete it.
    }

    makeCurrent();

    for (Sphere* s : spheres) delete s;
    spheres.clear();

    if (waterFrameBuffers) {
        waterFrameBuffers->cleanUp();
        delete waterFrameBuffers;
        waterFrameBuffers = nullptr;
    }
    delete swefluid;          swefluid = nullptr;
    delete m_flip;            m_flip = nullptr;
    delete grid;              grid = nullptr;
    delete camera;            camera = nullptr;

    delete m_program;         m_program = nullptr;
    delete grid_program;      grid_program = nullptr;
    delete m_skyboxProgram;   m_skyboxProgram = nullptr;
    delete m_sunProgram;      m_sunProgram = nullptr;
    delete m_sphereProgram;   m_sphereProgram = nullptr;

    doneCurrent();
}

QOpenGLShaderProgram* GLWidget::makeProgram(const char* vsPath, const char* fsPath)
{
    auto* p = new QOpenGLShaderProgram;
    if (!p->addShaderFromSourceFile(QOpenGLShader::Vertex, vsPath) ||
        !p->addShaderFromSourceFile(QOpenGLShader::Fragment, fsPath) ||
        !p->link())
        qWarning() << "Program link FAIL" << vsPath << fsPath << p->log();
    return p;
}

void GLWidget::initializeGL()
{
    connect(context(), &QOpenGLContext::aboutToBeDestroyed, this, &GLWidget::cleanup);

    initializeOpenGLFunctions();
    m_renderVAO.create();   // shared VAO for the legacy (no-VAO) geometry draws
    glClearColor(0, 0, 0, m_transparent ? 0 : 1);
    glEnable(GL_CLIP_DISTANCE0);
    // Define the sun's position
    QVector3D sunPosition = QVector3D(100, 200, 100);

    //FLUID
    m_program = makeProgram(":/vshader.glsl", ":/fshader.glsl");
    m_program->bind();

    m_mvp_matrix_loc = m_program->uniformLocation("mvp_matrix");
    m_normal_matrix_loc = m_program->uniformLocation("normal_matrix");
    m_model_matrix_loc = m_program->uniformLocation("model_matrix");
    m_light_pos_loc = m_program->uniformLocation("light_position");
    reflect_texture_loc = m_program->uniformLocation("reflectionTexture");
    refract_texture_loc = m_program->uniformLocation("refractionTexture");
    cameraposloc = m_program->uniformLocation("cameraPos");
    m_program->setUniformValue(reflect_texture_loc,0);
    m_program->setUniformValue(refract_texture_loc,1);

    QImage dudvmap(":/Images/waterDUDV.png");
    QOpenGLTexture* dudvmapTexture = new QOpenGLTexture(dudvmap);

    QImage normalMap(":/Images/normalMap.png");
    QOpenGLTexture* normalMapTexture = new QOpenGLTexture(normalMap);

    auto bindTexture= [&](QOpenGLTexture* texture, GLenum textureUnit, const char* uniformName, int unitIndex) {
        if (texture) {
            glActiveTexture(textureUnit);
            texture->bind();
            m_program->setUniformValue(uniformName, unitIndex);
        }
    };
    bindTexture(dudvmapTexture,GL_TEXTURE2,"dudvMap",2);
    bindTexture(normalMapTexture,GL_TEXTURE3,"normalMap",3);

    timeLocation = m_program->uniformLocation("time");


    // Set the light position to the sun's position
    m_program->setUniformValue(m_light_pos_loc, sunPosition);

    m_program->release();



    //TEST GRID
    grid_program = makeProgram(":/grid_vshader.glsl", ":/grid_fshader.glsl");
    grid_program->bind();

    grid_mvp_matrix_loc = grid_program->uniformLocation("mvp_matrix");
    grid_normal_matrix_loc = grid_program->uniformLocation("normal_matrix");
    grid_light_pos_loc = grid_program->uniformLocation("light_position");
    grid_plane_loc = grid_program->uniformLocation("plane");
    // Set the light position to the sun's position
    grid_program->setUniformValue(grid_light_pos_loc, sunPosition);

    grid_program->release();

    grid = new GridGeometry(300,300,TerrainType::Beach);   // wider domain, gentler slope — gives waves room to shoal

    swefluid = new SWEFluid(grid,18);
    readTuning();    // seed m_tuning from the first object's defaults/env vars (without overwriting them)

    // Mode B volumetric solver. initializeGL() may be called again on context recreation,
    // so we always recreate cleanly. FLUIDS_BREAKMODE=1 forces Mode B (useful in capture mode).
    delete m_flip; m_flip = new TallCellFlip(grid, 18.0f);
    m_flip->setSWE(swefluid);   // must be called BEFORE init(): seed fills up to the SWE water surface
    m_flip->init();
    m_flipSolo = (qEnvironmentVariable("FLUIDS_FLIP_KEEPOCEAN") != "1");
    if (qEnvironmentVariable("FLUIDS_BREAKMODE").toInt() == 1) {
        m_tuning.breakMode = 1;
        swefluid->setBreakMode(BreakMode::TallCellFlip);
    }

    camera= new Camera({100,20,100});
    m_view =  camera->GetViewMatrix();

    initializeSkybox();

    m_sphereProgram = makeProgram(":/sphere_vshader.glsl", ":/sphere_fshader.glsl");
    m_sphereProgram->bind();

    sphere_mvp_matrix_loc = m_sphereProgram->uniformLocation("mvp_matrix");
    sphere_normal_matrix_loc = m_sphereProgram->uniformLocation("normal_matrix");
    sphere_light_pos_loc = m_sphereProgram->uniformLocation("light_position");
    sphere_plane_loc = m_sphereProgram->uniformLocation("plane");
    // Set the light position to the sun's position
    m_sphereProgram->setUniformValue(sphere_light_pos_loc, sunPosition);


    m_sphereProgram->release();

    // Sun Shader Program
    m_sunProgram = makeProgram(":/sun_vshader.glsl", ":/sun_fshader.glsl");

    // Sun geometry setup
    sunVAO.create();
    sunVAO.bind();
    sunVBO.create();
    sunVBO.bind();
    sunVBO.allocate(sunVertices, sizeof(sunVertices));
    sunVAO.release();

    // Breaking-wave roller shader (whitewater).
    m_rollerProgram = makeProgram(":/wave_roller_vshader.glsl", ":/wave_roller_fshader.glsl");

    // Spray shader (additive point sprites). Source is inline (~15 lines); promote to a
    // dedicated .glsl file if it grows.
    m_sprayProgram = new QOpenGLShaderProgram;
    m_sprayProgram->addShaderFromSourceCode(QOpenGLShader::Vertex, R"(#version 150
in vec3 vertex;
in float life;
uniform mat4 mvp_matrix;
uniform float pointScale;
out float v_life;
void main(){
    gl_Position = mvp_matrix * vec4(vertex,1.0);
    v_life = life;
    gl_PointSize = clamp(pointScale*(1.0-0.5*life)/gl_Position.w, 2.0, 40.0);
})");
    m_sprayProgram->addShaderFromSourceCode(QOpenGLShader::Fragment, R"(#version 150
in float v_life;
out vec4 frag;
void main(){
    float r = length(gl_PointCoord - vec2(0.5));
    if(r > 0.5) discard;
    float a = smoothstep(0.5, 0.0, r) * (1.0 - v_life) * 0.9;  // soft disk, fades with age
    frag = vec4(vec3(1.0), a);                                  // white; additive blend = brightness
})");
    if (!m_sprayProgram->link())
        qWarning() << "Spray program link FAIL" << m_sprayProgram->log();

    waterFrameBuffers = new WaterFrameBuffers();
    waterFrameBuffers->initialize();
    m_model.setToIdentity();

    // Drive simulation at a steady ~60 Hz, independent of the render pipeline.
    // Previously updateSimulation() was called from inside RenderScene(), which
    // ran physics 3x per frame (reflection + refraction + main) and self-scheduled
    // unbounded repaints via update().
    m_simTimer = new QTimer(this);
    connect(m_simTimer, &QTimer::timeout, this, &GLWidget::updateSimulation);
    m_simTimer->start(16);

    // Capture mode driven by FLUIDS_CAPTURE_DIR (see capture.ps1).
    // Guard on !m_captureTimer: initializeGL() may be called again if the GL context is
    // recreated on first display — arm the capture (and the wavemaker) only once.
    // Wave-amplitude heatmap (FLUIDS_DEBUG_HEIGHT=1).
    m_debugHeight = (qEnvironmentVariable("FLUIDS_DEBUG_HEIGHT") == "1");

    m_captureDir = qEnvironmentVariable("FLUIDS_CAPTURE_DIR");
    if (!m_captureDir.isEmpty()) {
        bool ok = false;
        int s = qEnvironmentVariable("FLUIDS_CAP_STEPS").toInt(&ok); if (ok && s > 0) m_capSteps = s;
        int n = qEnvironmentVariable("FLUIDS_CAP_SHOTS").toInt(&ok); if (ok && n > 0) m_capShots = n;
        m_capSeek = (qEnvironmentVariable("FLUIDS_CAP_SEEK") == "1");
        // initializeGL() may be called again (GL context recreation) — swefluid is
        // rebuilt each time. Re-enable the wavemaker on the CURRENT object so the second
        // init does not leave it disabled and capture a flat sea.
        swefluid->SetCurrentEnabled(true);
        // Capture calibration: amplitude/break ratio are settable via env vars without recompiling,
        // so we can film a scene that actually breaks (roller + spray + foam).
        float a  = qEnvironmentVariable("FLUIDS_CAP_AMP").toFloat(&ok);        if (ok && a  > 0) SetWaveAmplitude(a);
        float br = qEnvironmentVariable("FLUIDS_CAP_BREAKRATIO").toFloat(&ok); if (ok && br > 0) SetBreakRatio(br);
        int   bm = qEnvironmentVariable("FLUIDS_CAP_BREAKMODE").toInt(&ok);    if (ok && bm >= 0) SetBreakMode(bm); // 0=roller A, 1=FLIP B
        swefluid->updateVertexBuffer();
        if (!m_captureTimer) {
            QDir().mkpath(m_captureDir);
            // Deterministic capture: simulation is stepped frame-by-frame inside runCaptureStep
            // (a FIXED step count per frame) rather than by a wall-clock timer — evolution is
            // frame-rate-independent and captures are reproducible.
            if (m_simTimer) m_simTimer->stop();
            m_captureTimer = new QTimer(this);
            connect(m_captureTimer, &QTimer::timeout, this, [this] { runCaptureStep(); });
            m_captureTimer->start(100);
            qDebug() << "[CAPTURE] actif ->" << m_captureDir;
        }
    }
}

void GLWidget::runCaptureStep() {
    const float cx = swefluid->gridWidth  * 0.5f;
    const float cz = swefluid->gridDepth  * 0.5f;
    QVector3D center(cx, float(swefluid->BaseWaterHeight), cz);
    const float dt = getFluidDeltaTime();

    makeCurrent();

    auto advance = [&](int steps){
        for (int s = 0; s < steps; ++s) swefluid->ShallowWaterStep(dt);
        swefluid->updateDrawBufferGPU();
        swefluid->updateBreakingWaves(steps * dt);   // actual sim time elapsed (front tracking)
        // Mode B: advance the volumetric solver in step with the capture.
        if (m_tuning.breakMode == 1 && m_flip) {
            swefluid->syncFieldFromGPU();   // fresh SWE field for the FLIP inflow
            for (int s = 0; s < steps; ++s) m_flip->step(0.016f);
        }
    };

    // Seek (first frame): fast-forward to the first breaking wave to frame a break (FLUIDS_CAP_SEEK=1).
    if (m_capSeek && m_captureShot == 0) {
        int seek = 0;
        while (!swefluid->hasRoller() && seek < 6000) { advance(m_capSteps); seek += m_capSteps; }
        qDebug() << "[CAPTURE] seek: breaking wave after" << seek << "steps";
    } else {
        advance(m_capSteps);
    }
    doneCurrent();
    time += getShaderDeltaTime();

    // Camera: low, close orbit around the center (grazing view of the surf zone,
    // close enough to see the relief and roller). ~1 full revolution over the sequence.
    // Frame the break: aim at the roller centroid (otherwise we look at the grid center = flat water).
    if (m_tuning.breakMode == 1 && m_flip) {        // Mode B: frame the FLIP slab (not the grid center)
        QVector3D fc = m_flip->centroid(); center.setX(fc.x()); center.setZ(fc.z());
    } else if (swefluid->hasRoller()) { QVector3D rc = swefluid->rollerCentroid(); center.setX(rc.x()); center.setZ(rc.z()); }
    const float ang   = 6.2831853f * float(m_captureShot) / float(m_capShots);
    // Adjustable framing (FLUIDS_CAP_RADIUS in cells, FLUIDS_CAP_HEIGHT above rest level) for
    // a close profile view of the surf zone (to judge roller curl).
    bool okR=false, okH=false;
    float rEnv = qEnvironmentVariable("FLUIDS_CAP_RADIUS").toFloat(&okR);
    float hEnv = qEnvironmentVariable("FLUIDS_CAP_HEIGHT").toFloat(&okH);
    const float radius= okR && rEnv>0 ? rEnv : 0.46f * float(std::max(swefluid->gridWidth, swefluid->gridDepth));
    const float hgt   = float(swefluid->BaseWaterHeight) + (okH ? hEnv : 14.0f);
    camera->Position  = center + QVector3D(radius * std::cos(ang), hgt - center.y(), radius * std::sin(ang));
    camera->LookAt(center);

    const QString f = QString("%1/shot_%2.png")
                          .arg(m_captureDir)
                          .arg(m_captureShot, 2, 10, QLatin1Char('0'));
    grabFramebuffer().save(f);
    qDebug() << "[CAPTURE]" << f << "|" << swefluid->fieldStats()
             << "| roller" << (swefluid->hasRoller() ? "OUI" : "non")
             << "| spray" << swefluid->sprayCount();

    if (++m_captureShot >= m_capShots) {
        if (m_captureTimer) { m_captureTimer->stop(); m_captureTimer->disconnect(); }
        if (m_simTimer)     { m_simTimer->stop();     m_simTimer->disconnect(); }
        qDebug() << "[CAPTURE] termine," << m_capShots << "images.";
        QCoreApplication::quit();
        return;
    }
}

void GLWidget::initializeSkybox()
{
    // Skybox Shader Program
    m_skyboxProgram = makeProgram(":/skybox_vshader.glsl", ":/skybox_fshader.glsl");

    // Filenames for each cubemap face
    QStringList faceFilenames = {
        ":/Images/right.png",   // Face 1: Right
        ":/Images/left.png",    // Face 2: Left
        ":/Images/top.png",     // Face 3: Top
        ":/Images/bottom.png",  // Face 4: Bottom
        ":/Images/front.png",   // Face 5: Front
        ":/Images/back.png"     // Face 6: Back
    };

    // Create the cubemap texture
    glGenTextures(1, &cubemapTexture);
    glBindTexture(GL_TEXTURE_CUBE_MAP, cubemapTexture);

    // Load each cubemap face
    for (int i = 0; i < faceFilenames.size(); ++i) {
        QImage faceImage(faceFilenames[i]);
        if (faceImage.isNull()) {
            qDebug() << "Failed to load cubemap face image:" << faceFilenames[i];
            return;
        }

        // Convert to the OpenGL-compatible format if necessary
        QImage glFormatImage = faceImage.convertToFormat(QImage::Format_RGB888);

        // Upload the face image into the cubemap texture
        glTexImage2D(
            GL_TEXTURE_CUBE_MAP_POSITIVE_X + i,
            0, GL_RGB, glFormatImage.width(), glFormatImage.height(), 0,
            GL_RGB, GL_UNSIGNED_BYTE, glFormatImage.bits()
            );
    }

    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);

    m_skyboxProgram->bind();
    glUniform1i(glGetUniformLocation(m_skyboxProgram->programId(), "skybox"), 0);
    m_skyboxProgram->release();

    // Skybox geometry setup
    skyboxVAO.create();
    skyboxVAO.bind();
    skyboxVBO.create();
    skyboxVBO.bind();
    skyboxVBO.allocate(skyboxVertices, sizeof(skyboxVertices));
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), (void*)0);
    skyboxVAO.release();
}




void GLWidget::paintGL() {
    // GL context is current here; flush any pending CPU-side simulation state
    // to the GPU exactly once per frame.
    if (m_needsBufferUpload && swefluid) {
        swefluid->updateVertexBuffer();
        m_needsBufferUpload = false;
    }
    if (m_program) {
        m_program->bind();
        m_program->setUniformValue(timeLocation, time);
        m_program->release();
    }

    // Step sphere physics ONCE per visible frame. Doing it inside RenderScene would tick
    // it three times (reflection + refraction + main), tripling gravity.
    updateSpheresPhysics(getPhysicsDeltaTime());

    waterFrameBuffers->bindReflectionFrameBuffer();
    float distance = 2 * (camera->Position.y() - swefluid->BaseWaterHeight);
    camera->Position = {camera->Position.x(), camera->Position.y() - distance, camera->Position.z()};
    camera->InvertPitch();
    m_view = camera->GetViewMatrix();

    RenderScene(false, {0, 1, 0, -static_cast<float>(swefluid->BaseWaterHeight)});

    camera->Position = {camera->Position.x(), camera->Position.y() + distance, camera->Position.z()};
    camera->InvertPitch();
    m_view = camera->GetViewMatrix();

    waterFrameBuffers->bindRefractionFrameBuffer();
    RenderScene(false, {0, -1, 0, static_cast<float>(swefluid->BaseWaterHeight)});

    waterFrameBuffers->unbindCurrentFrameBuffer();

    // Main pass
    QSize viewportSize = this->size();
    glViewport(0, 0, viewportSize.width(), viewportSize.height());
    RenderScene(true, {0, -1, 0, 10000});

    // Mode B: screen-space surface reconstruction of the volumetric solver, composited ON TOP of
    // the scene. Device pixel ratio is accounted for (HiDPI) so the FBOs are the right size.
    if (m_tuning.breakMode == 1 && m_flip && m_flip->ready()) {
        const qreal dpr = devicePixelRatioF();
        const int pw = int(viewportSize.width()  * dpr), ph = int(viewportSize.height() * dpr);
        m_flip->render(m_projection, camera->GetViewMatrix(), camera->Position,
                       cubemapTexture, defaultFramebufferObject(), pw, ph);
    }
}


void GLWidget::RenderScene(bool withWater,QVector4D clippingPlane){
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    m_renderVAO.bind();   // core profile: a VAO must be bound for grid/fluid/sphere draws
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    m_view = camera->GetViewMatrix();

    // Mode B solo: planar water is NOT drawn (SWE still runs in the background, but the
    // FLIP-slab/planar compositing is deferred) — the "Type de déferlement" combo acts as a
    // toggle: A (planar + tube) / B (FLIP only). FLUIDS_FLIP_KEEPOCEAN=1 shows both.
    const bool drawPlanar = !(m_tuning.breakMode == 1 && m_flipSolo);

    if(withWater && drawPlanar){
        m_program->bind();

        // Update the MVP (Model-View-Projection) matrix
        m_program->setUniformValue(m_mvp_matrix_loc, m_projection * m_view * m_model);
        QMatrix3x3 normal_matrix = m_model.normalMatrix();
        m_program->setUniformValue(m_normal_matrix_loc, normal_matrix);
        m_program->setUniformValue(m_model_matrix_loc,m_model);

        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D ,waterFrameBuffers->getReflectionTexture());

        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D , waterFrameBuffers->getRefractionTexture());
        m_program->setUniformValue(cameraposloc, camera->Position);
        m_program->setUniformValue("debugHeight", m_debugHeight ? 1 : 0);
        m_program->setUniformValue("waterBase", static_cast<float>(swefluid->BaseWaterHeight));
        // Draw the fluid grid
        swefluid->drawGridGeometry(m_program);

        m_program->release();

        // Breaking-wave roller drawn over the water (whitewater, translucent).
        if (m_rollerProgram && swefluid->hasRoller()) {
            m_rollerProgram->bind();
            m_rollerProgram->setUniformValue("mvp_matrix", m_projection * m_view * m_model);
            m_rollerProgram->setUniformValue("normal_matrix", m_model.normalMatrix());
            m_rollerProgram->setUniformValue("light_position", sunPosition);
            swefluid->drawWaveRoller(m_rollerProgram);
            m_rollerProgram->release();
        }
    }

    //render grid

    grid_program->bind();

    grid_program->setUniformValue(grid_mvp_matrix_loc, m_projection * m_view * m_model);
    QMatrix3x3 grid_normal_matrix = m_model.normalMatrix();
    grid_program->setUniformValue(grid_normal_matrix_loc, grid_normal_matrix);
    grid_program->setUniformValue(grid_plane_loc,clippingPlane);
    // Draw the terrain grid
    grid->drawGridGeometry(grid_program);

    grid_program->release();


    m_sphereProgram->bind();

    m_sphereProgram->setUniformValue(sphere_mvp_matrix_loc, m_projection * m_view * m_model);
    QMatrix3x3 sphere_normal_matrix = m_model.normalMatrix();
    m_sphereProgram->setUniformValue(sphere_normal_matrix_loc, sphere_normal_matrix);
    m_sphereProgram->setUniformValue(sphere_plane_loc,clippingPlane);
    renderSpheres();
    m_sphereProgram->release();

    glDepthMask(GL_FALSE); // Disable writing to the depth buffer
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_CUBE_MAP, cubemapTexture);
    // Render Skybox
    m_skyboxProgram->bind();
    skyboxVAO.bind();
    QMatrix4x4 viewMatrixNoTranslation = m_view;
    viewMatrixNoTranslation.setColumn(3, QVector4D(0, 0, 0, 1));
    QMatrix4x4 mvpMatrixSkybox = m_projection * viewMatrixNoTranslation;
    m_skyboxProgram->setUniformValue("mvp_matrix", mvpMatrixSkybox);
    glDrawArrays(GL_TRIANGLES, 0, sizeof(skyboxVertices) / (3 * sizeof(float))); // Using the size of skyboxVertices array
    skyboxVAO.release();
    m_skyboxProgram->release();
    glBindTexture(GL_TEXTURE_CUBE_MAP, 0);
    glDepthMask(GL_TRUE);

    // Render Sun
    m_sunProgram->bind();
    sunVAO.bind();
    QMatrix4x4 mvpMatrixSun = m_projection * m_view;
    m_sunProgram->setUniformValue("mvp_matrix", mvpMatrixSun);
    QVector3D sunColor(1.5, 1.5, 1.2); // Intense yellow-white

    m_sunProgram->setUniformValue("lightColor", sunColor);
    glDrawArrays(GL_TRIANGLES, 0, sizeof(sunVertices) / (3 * sizeof(float))); // Using the size of sunVertices array
    sunVAO.release();
    m_sunProgram->release();

    // Spray is drawn LAST (after skybox/sun) so additive blend goes on top of the already-rendered sky.
    // Without this, droplets above the horizon additively blend against the dark clear color = black dots.
    // Depth test ON (occluded by the wave) but depth write OFF (translucent).
    if (withWater && m_sprayProgram && swefluid->hasSpray()) {
        glEnable(GL_PROGRAM_POINT_SIZE);
        glDepthMask(GL_FALSE);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE);
        m_sprayProgram->bind();
        m_sprayProgram->setUniformValue("mvp_matrix", m_projection * m_view * m_model);
        m_sprayProgram->setUniformValue("pointScale", 600.0f);
        swefluid->drawSpray(m_sprayProgram);
        m_sprayProgram->release();
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glDepthMask(GL_TRUE);
    }
    // No update() here: repaints are scheduled by updateSimulation() (timer-driven).
}


void GLWidget::updateSpheresPhysics(float dt) {
    // Single physics step per visible frame. Called from paintGL() before the FBO passes,
    // so the GL context is current (UpdateParticles uploads the sphere VBO at its end).
    // Spheres read the water field on the CPU (getWaterHeight/Velocity). In GPU zero-copy
    // mode that field lives on the GPU, so sync it back first (only when spheres exist).
    if (!spheres.empty() && swefluid) swefluid->syncFieldFromGPU();
    for (Sphere* sphere : spheres) {
        sphere->UpdateParticles(dt);
    }
    resolveSphereCollisions();
}

void GLWidget::renderSpheres() {
    for (Sphere* sphere : spheres) {
        sphere->render(m_sphereProgram);
    }
}

void GLWidget::resolveSphereCollisions() {
    const float radius = 0.5f;
    const float diameter = radius * 2.0f;

    // Assuming gridWidth and gridDepth are accessible here
    float maxX = grid->gridWidth - radius;
    float maxZ = grid->gridDepth - radius;
    float minX = 0 + radius;
    float minZ = 0 + radius;

    for (int i = 0; i < spheres.size(); ++i) {
        for (int j = i + 1; j < spheres.size(); ++j) {
            QVector3D& pos1 = spheres[i]->vertices[0].position;
            QVector3D& pos2 = spheres[j]->vertices[0].position;

            QVector3D delta = pos2 - pos1;
            float distance = delta.length();

            if (distance < diameter) {
                QVector3D midpoint = (pos1 + pos2) * 0.5f;
                QVector3D direction = delta.normalized();

                QVector3D iNewPos = midpoint - direction * radius;
                QVector3D jNewPos = midpoint + direction * radius;

                // Boundary check for iNewPos
                iNewPos.setX(qMax(minX, qMin(iNewPos.x(), maxX)));
                iNewPos.setZ(qMax(minZ, qMin(iNewPos.z(), maxZ)));

                // Boundary check for jNewPos
                jNewPos.setX(qMax(minX, qMin(jNewPos.x(), maxX)));
                jNewPos.setZ(qMax(minZ, qMin(jNewPos.z(), maxZ)));

                spheres[i]->vertices[0].position = iNewPos;
                spheres[j]->vertices[0].position = jNewPos;

                // Update all vertices of the moved spheres
                for(int k = 1; k < spheres[i]->vertices.size(); k++) {
                    spheres[i]->vertices[k].position = iNewPos + spheres[i]->vertices[k].offset;
                }
                for(int k = 1; k < spheres[j]->vertices.size(); k++) {
                    spheres[j]->vertices[k].position = jNewPos + spheres[j]->vertices[k].offset;
                }
            }
        }
    }
}


void GLWidget::updateSimulation() {
    // Timer slot. The SWE step now runs on the GPU (compute shaders), which needs the
    // widget's GL context to be current — the timer slot has none by default, so wrap
    // the step in makeCurrent()/doneCurrent(). paintGL() still does the vertex upload.
    if (!swefluid) return;

    makeCurrent();
    const float dt = getFluidDeltaTime();
    for (int i = 0; i < m_swSubSteps; ++i) {
        swefluid->ShallowWaterStep(dt);
    }
    // Zero-copy: the compute shader writes directly into the VBO once per frame.
    swefluid->updateDrawBufferGPU();
    // Build the breaking-wave roller from the fronts (once per frame, context is current).
    swefluid->updateBreakingWaves(m_swSubSteps * dt);   // actual sim time elapsed (front tracking)
    // Mode B: step the volumetric solver (scripted wave, decoupled from SWE).
    if (m_tuning.breakMode == 1 && m_flip) {
        swefluid->syncFieldFromGPU();   // fresh SWE field for the FLIP inflow
        const float dtF = 0.016f * simulationSpeed;
        for (int i = 0; i < 2; ++i) m_flip->step(dtF);
    }
    doneCurrent();

    time += getShaderDeltaTime();

    update(); // Schedule a repaint of the widget.
}

void GLWidget::resizeGL(int w, int h) {
    if (h == 0) h = 1; // Prevent division by zero
    m_projection.setToIdentity();
    m_projection.perspective(m_currentFoV, float(w) / float(h), 0.01f, 10000.0f);
}

void GLWidget::setFoV(float fov)
{
    m_currentFoV = fov;
    updateProjectionMatrix();
}

void GLWidget::updateProjectionMatrix()
{
    m_projection.setToIdentity();
    m_projection.perspective(m_currentFoV, float(width()) / float(height()),   0.01f, 10000.0f);
    update();
}


void GLWidget::wheelEvent(QWheelEvent *event) {
    QPoint numDegrees = event->angleDelta() / 8;
    if (!numDegrees.isNull()) {
        QPoint numSteps = numDegrees / 15;
        float zoomSpeed = 0.1f; // Adjust as needed
        camera->ProcessKeyboard(numSteps.y() > 0 ? Qt::Key_Up : Qt::Key_Down, zoomSpeed);
    }
    update();
}

void GLWidget::mousePressEvent(QMouseEvent *event) {
    if (event->button() == Qt::LeftButton) {
        // Get the mouse position in normalized device coordinates (NDC)
        QPointF mousePos = event->localPos();
        float ndcX = (2.0 * mousePos.x()) / width() - 1.0;
        float ndcY = 1.0 - (2.0 * mousePos.y()) / height();

        // Construct a ray in view space
        QVector4D rayViewSpace(ndcX, ndcY, -1.0, 1.0);

        // Get the inverse projection and view matrices
        QMatrix4x4 projectionMatrix = m_projection;
        QMatrix4x4 viewMatrix = camera->GetViewMatrix();

        // Calculate the inverse matrices
        QMatrix4x4 invProjection = projectionMatrix.inverted();
        QMatrix4x4 invView = viewMatrix.inverted();

        // Transform the ray to world space
        QVector4D rayClipSpace = invProjection * rayViewSpace;
        rayClipSpace = QVector4D(rayClipSpace.x(), rayClipSpace.y(), -1.0, 0.0);
        QVector4D rayWorldSpace = invView * rayClipSpace;
        QVector3D rayDirection(rayWorldSpace.x(), rayWorldSpace.y(), rayWorldSpace.z());
        rayDirection.normalize();

        // Ray origin is the camera position
        QVector3D rayOrigin = camera->Position;

        // Check for intersections with the terrain
        QVector3D intersectionPoint;
        if (grid->intersectsRay(rayOrigin, rayDirection, 1000.0f, intersectionPoint)) {
            // Do something with the intersection point
          //  qDebug() << "Terrain intersection point:" << intersectionPoint;
            Sphere* newSphere = new Sphere(grid,{ intersectionPoint.x(), intersectionPoint.y() + 30, intersectionPoint.z()},0.5f,12,swefluid);
            spheres.push_back(newSphere);
        }else{
         //   qDebug() << "No interssection";
        }
    }
}



void GLWidget::mouseMoveEvent(QMouseEvent *event) {
    if (event->buttons() & Qt::RightButton) {
        QPoint currentPos = event->pos();

        if (!lastPos.isNull()) {
             // Calculate the difference in position
             float deltaX = currentPos.x() - lastPos.x();
             float deltaY = currentPos.y() - lastPos.y();

             const float sensitivity = 2.0f; // Adjust sensitivity as needed

             // Update camera based on the delta movement
             camera->ProcessMouseMovement(deltaX * sensitivity, (-deltaY) * sensitivity);
        }

        lastPos = currentPos;
        update();
    }
}



void GLWidget::keyPressEvent(QKeyEvent *event) {
    if (event->key() == Qt::Key_H) {
        srand(::time(NULL));

        int numberOfCircles = 3;
        int borderThickness = 1;

        // Use coordinates relative to the grid size
        int gridWidth = swefluid->gridWidth;
        int gridDepth = swefluid->gridDepth;

        for (int i = 0; i < numberOfCircles; ++i) {
             // Random positions within 75% of the grid (to avoid the borders)
             int centerX = (rand() % (gridWidth * 3 / 4)) + (gridWidth / 8);
             int centerY = (rand() % (gridDepth * 3 / 4)) + (gridDepth / 8);
             int diameter = gridWidth / 20; // Diameter proportional to the grid size
             int radius = diameter / 2;

             for (int x = centerX - radius; x <= centerX + radius; ++x) {
                for (int y = centerY - radius; y <= centerY + radius; ++y) {
                    int dx = x - centerX;
                    int dy = y - centerY;
                    int distanceSquared = dx * dx + dy * dy;
                    if (distanceSquared <= radius * radius && distanceSquared >= (radius - borderThickness) * (radius - borderThickness)) {
                        swefluid->setWaterHeightAt(x, y, 15);
                    }
                }
             }
        }

        swefluid->updateVertexBuffer();
    }

    if (event->key() == Qt::Key_P) {
        // Position relative to the grid center
        int gridWidth = swefluid->gridWidth;
        int gridDepth = swefluid->gridDepth;
        float centerX = gridWidth / 2.0f;
        float centerZ = gridDepth / 2.0f;

        Sphere* newSphere = new Sphere(grid, {centerX, 50, centerZ}, 0.5f, 12, swefluid);
        spheres.push_back(newSphere);
    }

    camera->ProcessKeyboard(event->key() ,1.0f);

    update();

}

void GLWidget::ChangeTerrain(int index){
    // Determine terrain type
    switch (index) {
    case 0: currentTerrainType = TerrainType::River; break;
    case 1: currentTerrainType = TerrainType::Island; break;
    case 2: currentTerrainType = TerrainType::Canal; break;
    case 3: currentTerrainType = TerrainType::None; break;
    case 4: currentTerrainType = TerrainType::Beach; break;
    default: currentTerrainType = TerrainType::Beach; break;
    }

    // Rebuild with the current parameters
    RebuildMesh(currentResolutionWidth, currentResolutionDepth, currentGridSize);
}

void GLWidget::SetCurrentEnabled(bool enabled) {
    m_wavesEnabled = enabled;   // saved so RebuildMesh (which recreates swefluid) can re-apply it
    if (swefluid) {
        swefluid->SetCurrentEnabled(enabled);
    }
}

void GLWidget::SetCurrentDirection(int direction) {
    if (swefluid) {
        Border border;
        switch (direction) {
        case 0: border = Border::North; break;
        case 1: border = Border::South; break;
        case 2: border = Border::East; break;
        case 3: border = Border::West; break;
        default: border = Border::North; break;
        }
        swefluid->SetCurrentBorder(border);
    }
}

void GLWidget::SetSimulationSpeed(float speed) {
    simulationSpeed = speed;
}

// Seed m_tuning from swefluid: captures defaults (and FLUIDS_* env vars read in the constructor)
// so that UI sliders start at the correct values without overwriting the environment.
void GLWidget::readTuning() {
    if (!swefluid) return;
    m_tuning.amplitude   = swefluid->waveAmplitude();
    m_tuning.frequency   = swefluid->waveFrequency();
    m_tuning.crestLambda = swefluid->crestLambda();
    m_tuning.breakRatio  = swefluid->breakDepthRatio();
    m_tuning.sheetLead   = swefluid->sheetLead();
    m_tuning.sheetLaunch = swefluid->sheetLaunch();
    m_tuning.sheetLife   = swefluid->sheetLife();
    m_tuning.breakMode   = static_cast<int>(swefluid->breakMode());
}

// Push the current UI tuning into swefluid (after a RebuildMesh that recreated the object).
void GLWidget::applyTuning() {
    if (!swefluid) return;
    swefluid->setWaveAmplitude(m_tuning.amplitude);
    swefluid->setWaveFrequency(m_tuning.frequency);
    swefluid->setCrestLambda(m_tuning.crestLambda);
    swefluid->setBreakDepthRatio(m_tuning.breakRatio);
    swefluid->setSheetLead(m_tuning.sheetLead);
    swefluid->setSheetLaunch(m_tuning.sheetLaunch);
    swefluid->setSheetLife(m_tuning.sheetLife);
    swefluid->setBreakMode(static_cast<BreakMode>(m_tuning.breakMode));
}

void GLWidget::RebuildMesh(int resolutionWidth, int resolutionDepth, int gridSize) {
    // Save the new parameters
    currentResolutionWidth = resolutionWidth;
    currentResolutionDepth = resolutionDepth;
    currentGridSize = gridSize;

    // Destroy old resources
    foreach (Sphere*sphere, spheres) {
        delete sphere;
    }
    spheres.clear();
    // GL context must be current to free the old GL resources (VBOs + GPU compute
    // buffers/programs in SWEFluid) and to build the new ones.
    makeCurrent();
    delete swefluid;
    delete grid;

    // Note: GridGeometry takes RESOLUTION, not world size.
    grid = new GridGeometry(resolutionWidth, resolutionDepth, currentTerrainType);
    swefluid = new SWEFluid(grid, 18);
    swefluid->SetCurrentEnabled(m_wavesEnabled);   // re-apply wavemaker state to the new object
    applyTuning();                                 // re-apply UI tuning (waves/roller)
    delete m_flip; m_flip = new TallCellFlip(grid, 18.0f);  // Mode B follows the new grid
    m_flip->setSWE(swefluid); m_flip->init();
    doneCurrent();

    // Force a repaint
    update();
}
