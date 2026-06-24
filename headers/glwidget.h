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

    // Tuning live des vagues / deferlement / rouleau (pilote par l'IHM). Memorise pour
    // re-appliquer apres un RebuildMesh (qui recree swefluid), comme m_wavesEnabled.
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
    QOpenGLShaderProgram* m_rollerProgram = nullptr;  // U5/Phase3 : rouleau deferlant
    QOpenGLShaderProgram* m_sprayProgram  = nullptr;  // §1B : spray (point sprites additifs)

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

    SWEFluid* swefluid = nullptr;
    TallCellFlip* m_flip = nullptr;   // Mode B (Etape 0) : solveur volumetrique tall-cell+FLIP
    bool m_flipSolo = true;           // Mode B : cacher l'eau planaire (FLUIDS_FLIP_KEEPOCEAN=1 -> les deux)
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
    float simulationSpeed = 1.0f;  // Vitesse de simulation (0.0 - 10.0)

    // --- Mode capture (active par la var d'env FLUIDS_CAPTURE_DIR) ---
    // Pose la camera sur plusieurs angles, sauve un PNG par tick, puis quitte l'app.
    // Sert a inspecter la scene sans souris (ex: comparer parite CPU vs GPU).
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
    int m_swSubSteps = 3;   // depuis le fix physique : dt ~ echelle CFL reelle (0.01), 3 sous-pas/frame suffisent

    // Tuning IHM des vagues/rouleau (defauts = ceux de SWEFluid). Re-applique apres RebuildMesh.
    struct SweTuning {
        float amplitude = 5.0f, frequency = 0.8f, crestLambda = 45.0f, breakRatio = 3.5f;
        float sheetLead = 1.5f, sheetLaunch = 0.25f, sheetLife = 1.20f;
        int   breakMode = 0;   // 0 = tube parametrique (Mode A), 1 = volumetrique (Mode B stub)
    } m_tuning;
    void applyTuning();   // pousse m_tuning vers swefluid (apres un RebuildMesh)
    void readTuning();    // amorce m_tuning depuis swefluid (capte les defauts/env au 1er init)

    // Paramètres de résolution de la grille
    bool m_wavesEnabled = false;   // etat du batteur, re-applique apres RebuildMesh (nouvel objet)
    bool m_debugHeight  = false;   // FLUIDS_DEBUG_HEIGHT=1 : heatmap d'amplitude des vagues
    int  m_capSteps     = 40;      // FLUIDS_CAP_STEPS : pas de simu entre 2 images
    int  m_capShots     = 16;      // FLUIDS_CAP_SHOTS : nombre d'images
    bool m_capSeek      = false;   // FLUIDS_CAP_SEEK=1 : avance jusqu'au 1er deferlement
    int currentResolutionWidth = 300;
    int currentResolutionDepth = 300;
    int currentGridSize = 200;
    TerrainType currentTerrainType = TerrainType::Beach;

    // Time steps.
    // - Fluid: small dt is needed for SWE stability (CFL). Compensated by sub-stepping in updateSimulation().
    // - Physics (spheres): real-time dt per visible frame. With a 60 Hz paint cadence and correct
    //   semi-implicit Euler, this gives real Earth gravity at simulationSpeed = 1.0.
    // - Shader: arbitrary cosmetic time advance for the water surface dudv animation.
    float getFluidDeltaTime() const   { return 0.01f * simulationSpeed; }   // CFL : dt < dx/sqrt(g*h) ~ 0.07 ; 0.01 garde de la marge
    float getPhysicsDeltaTime() const { return (1.0f / 60.0f) * simulationSpeed; }
    float getShaderDeltaTime() const  { return 0.05f * simulationSpeed; }

};

#endif
