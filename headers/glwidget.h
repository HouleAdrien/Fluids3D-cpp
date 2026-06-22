#ifndef GLWIDGET_H
#define GLWIDGET_H

#include <QOpenGLWidget>
#include <QOpenGLFunctions>
#include <QOpenGLVertexArrayObject>
#include <QOpenGLBuffer>
#include <QMatrix4x4>
#include <QTimer>
#include "SWEFluid.h"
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
    void renderTestPoint(const QVector3D& point);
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
    int m_swSubSteps = 8;

    // Paramètres de résolution de la grille
    int currentResolutionWidth = 200;
    int currentResolutionDepth = 200;
    int currentGridSize = 200;
    TerrainType currentTerrainType = TerrainType::Beach;

    // Time steps.
    // - Fluid: small dt is needed for SWE stability (CFL). Compensated by sub-stepping in updateSimulation().
    // - Physics (spheres): real-time dt per visible frame. With a 60 Hz paint cadence and correct
    //   semi-implicit Euler, this gives real Earth gravity at simulationSpeed = 1.0.
    // - Shader: arbitrary cosmetic time advance for the water surface dudv animation.
    float getFluidDeltaTime() const   { return 0.0002f * simulationSpeed; }
    float getPhysicsDeltaTime() const { return (1.0f / 60.0f) * simulationSpeed; }
    float getShaderDeltaTime() const  { return 0.05f * simulationSpeed; }

};

#endif
