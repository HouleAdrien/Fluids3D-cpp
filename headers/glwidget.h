#ifndef GLWIDGET_H
#define GLWIDGET_H

#include <QOpenGLWidget>
#include <QOpenGLFunctions>
#include <QOpenGLVertexArrayObject>
#include <QOpenGLBuffer>
#include <QMatrix4x4>
#include <QTimer>
#include "SWEFluid.h"
#include "TallCellFlip.h"
#include "GridGeometry.h"
#include "sphere.h"
#include "camera.h"
#include "WaterFrameBuffers.h"

QT_FORWARD_DECLARE_CLASS(QOpenGLShaderProgram)

class GLWidget : public QOpenGLWidget, protected QOpenGLFunctions
{
    Q_OBJECT

public:
    GLWidget(QWidget *parent = 0);
    ~GLWidget();
    GridGeometry* grid = nullptr;

    std::vector<Sphere*> spheres;
    static bool isTransparent() { return m_transparent; }
    static void setTransparent(bool t) { m_transparent = t; }

    QSize minimumSizeHint() const override;
    QSize sizeHint() const override;
    void setFoV(float fov);
    void ChangeTerrain(int index);
    void SetCurrentEnabled(bool enabled);
    void SetCurrentDirection(int direction);
    void SetSimulationSpeed(float speed);
    void RebuildMesh(int resolutionWidth, int resolutionDepth, int gridSize);
    // Wave-amplitude heatmap overlay (red=trough, green=rest, magenta=crest). Default comes
    // from FLUIDS_DEBUG_HEIGHT; this lets the UI toggle it live.
    void SetDebugHeight(bool b) { m_debugHeight = b; update(); }

    // Live tuning of waves / breaking / roller (driven by the UI). Saved so it can be
    // re-applied after a RebuildMesh (which recreates swefluid), like m_wavesEnabled.
    void SetWaveAmplitude(float v) { m_tuning.amplitude=v;   if(swefluid) swefluid->setWaveAmplitude(v); }
    void SetWaveFrequency(float v) { m_tuning.frequency=v;   if(swefluid) swefluid->setWaveFrequency(v); }
    void SetCrestLambda(float v)   { m_tuning.crestLambda=v; if(swefluid) swefluid->setCrestLambda(v); }
    void SetBreakRatio(float v)    { m_tuning.breakRatio=v;  if(swefluid) swefluid->setBreakDepthRatio(v); }
    void SetSheetLead(float v)     { m_tuning.sheetLead=v;   if(swefluid) swefluid->setSheetLead(v); }
    void SetSheetLaunch(float v)   { m_tuning.sheetLaunch=v; if(swefluid) swefluid->setSheetLaunch(v); }
    void SetSheetLife(float v)     { m_tuning.sheetLife=v;   if(swefluid) swefluid->setSheetLife(v); }
    void SetBreakMode(int m)       { m_tuning.breakMode=m;   if(swefluid) swefluid->setBreakMode(static_cast<BreakMode>(m)); }

public slots:
    void cleanup();
    void updateSimulation();


protected:
    void initializeGL() override;
    void paintGL() override;
    void resizeGL(int width, int height) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;

private:
    void setupVertexAttribs();
    void updateProjectionMatrix();
    // Compile+link a vertex/fragment program from qrc paths (warns on failure).
    QOpenGLShaderProgram* makeProgram(const char* vsPath, const char* fsPath);
    void updateSpheresPhysics(float dt);   // CPU + GPU upload; called once per paintGL.
    void renderSpheres();                  // Render-only; called by each RenderScene pass.
    void resolveSphereCollisions();
    void initializeSkybox();
    void RenderScene(bool withWater,QVector4D clippingPlane);

    float m_currentFoV;
    bool m_core;
    QPoint m_last_position;
    QOpenGLShaderProgram *m_program;
    QOpenGLShaderProgram* m_skyboxProgram;
    QOpenGLShaderProgram* m_sunProgram;
    QOpenGLShaderProgram* grid_program;
    QOpenGLShaderProgram* m_sphereProgram;
    QOpenGLShaderProgram* m_rollerProgram = nullptr;  // breaking-wave roller (whitewater)
    QOpenGLShaderProgram* m_sprayProgram  = nullptr;  // spray (additive point sprites)

    int m_mvp_matrix_loc;
    int m_normal_matrix_loc;
    int m_light_pos_loc;
    int m_model_matrix_loc;
    int reflect_texture_loc;
    int refract_texture_loc;
    int timeLocation;
    int cameraposloc;

    int grid_mvp_matrix_loc;
    int grid_normal_matrix_loc;
    int grid_light_pos_loc;
    int grid_plane_loc;

    int sphere_mvp_matrix_loc;
    int sphere_normal_matrix_loc;
    int sphere_light_pos_loc;
    int sphere_plane_loc;

    QMatrix4x4 m_projection;
    QMatrix4x4 m_view;
    Camera* camera;

    QMatrix4x4 m_model;
    static bool m_transparent;

    TuningConfig m_cfg = TuningConfig::fromEnv();   // all FLUIDS_* knobs, loaded once
    SWEFluid* swefluid = nullptr;
    TallCellFlip* m_flip = nullptr;   // Mode B: tall-cell+FLIP volumetric solver
    bool m_flipSolo = true;           // Mode B: hide planar water (FLUIDS_FLIP_KEEPOCEAN=1 shows both)
    WaterFrameBuffers* waterFrameBuffers = nullptr;


    // Core profile (4.3) requires a bound VAO for any draw. The grid/fluid/sphere
    // draws use raw setAttributeBuffer without their own VAO, so we bind this shared
    // one for them at the start of RenderScene. (skybox/sun have their own VAOs.)
    QOpenGLVertexArrayObject m_renderVAO;

    QOpenGLVertexArrayObject sunVAO;
    QOpenGLBuffer sunVBO;

    QOpenGLVertexArrayObject skyboxVAO;
    QOpenGLBuffer skyboxVBO;
    GLuint cubemapTexture;

    QVector3D sunPosition;

    QPoint lastPos;

    QVector3D rayOrigin;
    QVector3D rayEnd;

    float time = 0;
    float simulationSpeed = 1.0f;  // Simulation speed multiplier (0.0 - 10.0)

    // --- Capture mode (activated by the FLUIDS_CAPTURE_DIR env var) ---
    // Orbits the camera through several angles, saves one PNG per tick, then quits.
    // Useful for inspecting the scene without mouse interaction (e.g. comparing CPU vs GPU parity).
    QTimer* m_captureTimer = nullptr;
    QString m_captureDir;
    int m_captureShot = 0;
    void runCaptureStep();

    QTimer* m_simTimer = nullptr;        // Drives updateSimulation() at a fixed cadence.
    bool m_needsBufferUpload = false;    // Set by updateSimulation, consumed by paintGL.

    // SWE sub-steps per timer tick. Each ShallowWaterStep uses a small dt for stability (CFL),
    // so we run several per visible frame to get a sensible total simulated time per real second.
    // Tune up if wave motion feels slow; tune down if the surface explodes.
    // (Sphere physics no longer uses this — it gets one step with real dt per paint.)
    int m_swSubSteps = 3;   // since the physics fix: dt ~ real CFL scale (0.01), 3 sub-steps per frame is sufficient

    // UI tuning for waves/roller (defaults mirror SWEFluid). Re-applied after RebuildMesh.
    struct SweTuning {
        float amplitude = 5.0f, frequency = 0.8f, crestLambda = 45.0f, breakRatio = 3.5f;
        float sheetLead = 1.5f, sheetLaunch = 0.25f, sheetLife = 1.20f;
        int   breakMode = 0;   // 0 = parametric tube (Mode A), 1 = volumetric (Mode B)
    } m_tuning;
    void applyTuning();   // push m_tuning into swefluid (after a RebuildMesh)
    void readTuning();    // seed m_tuning from swefluid (captures defaults/env vars on first init)

    // Grid resolution parameters
    bool m_wavesEnabled = false;   // wavemaker state; re-applied after RebuildMesh (new object)
    bool m_debugHeight  = false;   // FLUIDS_DEBUG_HEIGHT=1: wave-amplitude heatmap overlay
    int  m_capSteps     = 40;      // FLUIDS_CAP_STEPS: sim steps between captured frames
    int  m_capShots     = 16;      // FLUIDS_CAP_SHOTS: total number of frames to capture
    bool m_capSeek      = false;   // FLUIDS_CAP_SEEK=1: fast-forward to first breaking wave
    int currentResolutionWidth = 300;
    int currentResolutionDepth = 300;
    int currentGridSize = 200;
    TerrainType currentTerrainType = TerrainType::Beach;

    // Time steps.
    // - Fluid: small dt is needed for SWE stability (CFL). Compensated by sub-stepping in updateSimulation().
    // - Physics (spheres): real-time dt per visible frame. With a 60 Hz paint cadence and correct
    //   semi-implicit Euler, this gives real Earth gravity at simulationSpeed = 1.0.
    // - Shader: arbitrary cosmetic time advance for the water surface dudv animation.
    float getFluidDeltaTime() const   { return 0.01f * simulationSpeed; }   // CFL: dt < dx/sqrt(g*h) ~ 0.07; 0.01 keeps a safe margin
    float getPhysicsDeltaTime() const { return (1.0f / 60.0f) * simulationSpeed; }
    float getShaderDeltaTime() const  { return 0.05f * simulationSpeed; }

};

#endif
