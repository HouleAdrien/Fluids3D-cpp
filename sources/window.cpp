#include "../headers/window.h"
#include "../headers/glwidget.h"
#include "../headers/mainwindow.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QPushButton>
#include <QFileDialog>
#include <QMessageBox>
#include <QSpacerItem>
#include <QComboBox>
#include <QLabel>
#include <QSlider>
#include <QGroupBox>
#include <QScrollArea>
#include <QCheckBox>
#include <functional>

Window::Window(MainWindow *mw) : mainWindow(mw), currentEnabled(false) {
    glWidget = new GLWidget;
    setAttribute(Qt::WA_DeleteOnClose);

    // ============================================================
    // Side panel
    // ============================================================
    QWidget *sidePanel = new QWidget;
    sidePanel->setObjectName("sidePanel");
    sidePanel->setMinimumWidth(280);
    sidePanel->setMaximumWidth(360);

    QVBoxLayout *dropdownLayout = new QVBoxLayout(sidePanel);
    dropdownLayout->setContentsMargins(20, 20, 20, 20);
    dropdownLayout->setSpacing(14);

    // Panel title
    QLabel *panelTitle = new QLabel(tr("Paramètres"));
    panelTitle->setObjectName("panelTitle");
    dropdownLayout->addWidget(panelTitle);

    // Helper : un slider flottant etiquete (slider entier -> valeur/scale). Evite de repeter
    // label+slider+connexion 7 fois. `apply` recoit la valeur flottante a chaque mouvement.
    auto addSlider = [this](QVBoxLayout* lay, const QString& name, const QString& unit,
                            float vmin, float vmax, float vdef, float scale, int decimals,
                            std::function<void(float)> apply) {
        QLabel*  lab = new QLabel;
        QSlider* s   = new QSlider(Qt::Horizontal);
        s->setMinimum(int(vmin*scale)); s->setMaximum(int(vmax*scale)); s->setValue(int(vdef*scale));
        auto refresh = [=](int v){ lab->setText(QString("%1 : %2%3").arg(name).arg(v/scale, 0, 'f', decimals).arg(unit)); };
        refresh(s->value());
        connect(s, &QSlider::valueChanged, this, [=](int v){ refresh(v); apply(v/scale); });
        lay->addWidget(lab); lay->addWidget(s);
    };

    // ============================================================
    // Scene group
    // ============================================================
    QGroupBox *sceneGroup = new QGroupBox(tr("Scène"));
    QVBoxLayout *sceneLayout = new QVBoxLayout(sceneGroup);
    sceneLayout->setSpacing(6);

    sceneLayout->addWidget(new QLabel(tr("Type de terrain")));
    dropdown1 = new QComboBox;
    dropdown1->addItems(QStringList{"Rivière", "Îles", "Canaux", "Pas de terrain", "Plage"});
    dropdown1->setCurrentIndex(4);  // Plage par defaut (scene plage GEBCO)
    sceneLayout->addWidget(dropdown1);
    connect(dropdown1, SIGNAL(currentIndexChanged(int)), this, SLOT(onFirstDropdownChanged(int)));

    // Wave-amplitude heatmap overlay (debug view; also settable via FLUIDS_DEBUG_HEIGHT=1).
    QCheckBox *debugHeightCheck = new QCheckBox(tr("Heatmap d'amplitude"));
    sceneLayout->addWidget(debugHeightCheck);
    connect(debugHeightCheck, &QCheckBox::toggled, this, [this](bool on){ glWidget->SetDebugHeight(on); });

    dropdownLayout->addWidget(sceneGroup);

    // ============================================================
    // Current group
    // ============================================================
    QGroupBox *currentGroup = new QGroupBox(tr("Vagues"));
    QVBoxLayout *currentLayout = new QVBoxLayout(currentGroup);
    currentLayout->setSpacing(6);

    // Direction des vagues auto-detectee (bord mer le plus profond) -> pas de combo.
    currentButton = new QPushButton(tr("Activer les vagues"));
    currentLayout->addSpacing(4);
    currentLayout->addWidget(currentButton);
    connect(currentButton, SIGNAL(clicked()), this, SLOT(onCurrentButtonClicked()));

    currentLayout->addSpacing(6);
    addSlider(currentLayout, tr("Amplitude"), tr(" m"), 0.5f, 8.0f, 3.5f, 10.f, 1,
              [this](float v){ glWidget->SetWaveAmplitude(v); });
    addSlider(currentLayout, tr("Fréquence"), tr(" rad/s"), 0.2f, 2.0f, 0.8f, 100.f, 2,
              [this](float v){ glWidget->SetWaveFrequency(v); });
    addSlider(currentLayout, tr("Longueur de crête"), tr(" cell (0=mur)"), 0.f, 120.f, 45.f, 1.f, 0,
              [this](float v){ glWidget->SetCrestLambda(v); });

    dropdownLayout->addWidget(currentGroup);

    // ============================================================
    // Deferlement group
    // ============================================================
    QGroupBox *breakGroup = new QGroupBox(tr("Déferlement"));
    QVBoxLayout *breakLayout = new QVBoxLayout(breakGroup);
    breakLayout->setSpacing(6);
    addSlider(breakLayout, tr("Seuil"), QString(), 1.0f, 5.0f, 2.5f, 10.f, 1,
              [this](float v){ glWidget->SetBreakRatio(v); });
    dropdownLayout->addWidget(breakGroup);

    // ============================================================
    // Rouleau group (nappe deferlante)
    // ============================================================
    QGroupBox *rollerGroup = new QGroupBox(tr("Rouleau"));
    QVBoxLayout *rollerLayout = new QVBoxLayout(rollerGroup);
    rollerLayout->setSpacing(6);
    addSlider(rollerLayout, tr("Avance"), QString(), 0.8f, 2.5f, 1.5f, 100.f, 2,
              [this](float v){ glWidget->SetSheetLead(v); });
    addSlider(rollerLayout, tr("Hauteur"), QString(), 0.0f, 1.5f, 0.25f, 100.f, 2,
              [this](float v){ glWidget->SetSheetLaunch(v); });
    addSlider(rollerLayout, tr("Durée"), tr(" s"), 0.1f, 2.0f, 1.20f, 100.f, 2,
              [this](float v){ glWidget->SetSheetLife(v); });
    // §0 : toggle de representation du deferlement (Mode A tube / Mode B volumetrique stub)
    rollerLayout->addWidget(new QLabel(tr("Type de déferlement")));
    QComboBox *breakModeCombo = new QComboBox;
    breakModeCombo->addItems(QStringList{tr("Tube paramétrique"), tr("Volumétrique")});
    rollerLayout->addWidget(breakModeCombo);
    connect(breakModeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int i){ glWidget->SetBreakMode(i); });
    dropdownLayout->addWidget(rollerGroup);

    // ============================================================
    // Simulation group
    // ============================================================
    QGroupBox *simGroup = new QGroupBox(tr("Simulation"));
    QVBoxLayout *simLayout = new QVBoxLayout(simGroup);
    simLayout->setSpacing(6);

    QLabel *labelSpeed = new QLabel(tr("Vitesse : 0.5x"));
    simulationSpeedSlider = new QSlider(Qt::Horizontal);
    simulationSpeedSlider->setMinimum(0);
    simulationSpeedSlider->setMaximum(100);
    simulationSpeedSlider->setValue(5);   // 0.5x : 1x faisait filer les vagues trop vite
    simulationSpeedSlider->setTickPosition(QSlider::NoTicks);
    simLayout->addWidget(labelSpeed);
    simLayout->addWidget(simulationSpeedSlider);
    connect(simulationSpeedSlider, &QSlider::valueChanged, this, &Window::onSimulationSpeedChanged);

    // Store label for updates
    simulationSpeedSlider->setProperty("speedLabel", QVariant::fromValue((void*)labelSpeed));
    onSimulationSpeedChanged(simulationSpeedSlider->value());  // sync glWidget (setValue avant connect n'emet rien)

    dropdownLayout->addWidget(simGroup);

    // ============================================================
    // Mesh group
    // ============================================================
    QGroupBox *meshGroup = new QGroupBox(tr("Maillage"));
    QVBoxLayout *meshLayout = new QVBoxLayout(meshGroup);
    meshLayout->setSpacing(6);

    // U2: slider de resolution (les indices 32 bits debloquent >256^2). Rebuild au
    // relachement seulement (RebuildMesh est cher). Snap a un multiple de 32.
    resolutionLabel = new QLabel;
    meshLayout->addWidget(resolutionLabel);
    resolutionSlider = new QSlider(Qt::Horizontal);
    resolutionSlider->setRange(64, 1024);
    resolutionSlider->setSingleStep(32);
    resolutionSlider->setPageStep(32);
    resolutionSlider->setValue(200);
    meshLayout->addWidget(resolutionSlider);
    onResolutionSliderMoved(resolutionSlider->value());   // init du label
    connect(resolutionSlider, &QSlider::valueChanged,    this, &Window::onResolutionSliderMoved);
    connect(resolutionSlider, &QSlider::sliderReleased,  this, &Window::onResolutionReleased);

    meshLayout->addSpacing(4);
    meshLayout->addWidget(new QLabel(tr("Taille de la zone")));
    gridSizeDropdown = new QComboBox;
    gridSizeDropdown->addItems(QStringList{"Petit (100m)", "Moyen (200m)", "Grand (400m)"});
    gridSizeDropdown->setCurrentIndex(1);
    meshLayout->addWidget(gridSizeDropdown);
    connect(gridSizeDropdown, SIGNAL(currentIndexChanged(int)), this, SLOT(onGridSizeChanged(int)));

    dropdownLayout->addWidget(meshGroup);

    // Push everything to the top
    dropdownLayout->addStretch(1);

    // ============================================================
    // Assemble main layout
    // ============================================================
    // Le panneau s'allonge (sliders vagues/deferlement/rouleau) -> scrollable verticalement.
    QScrollArea *sideScroll = new QScrollArea;
    sideScroll->setWidget(sidePanel);
    sideScroll->setWidgetResizable(true);
    sideScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    sideScroll->setFrameShape(QFrame::NoFrame);
    sideScroll->setMinimumWidth(300);
    sideScroll->setMaximumWidth(380);

    QHBoxLayout *container = new QHBoxLayout;
    container->setContentsMargins(0, 0, 0, 0);
    container->setSpacing(0);
    container->addWidget(glWidget, 1);
    container->addWidget(sideScroll, 0);

    QVBoxLayout *mainLayout = new QVBoxLayout;
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(0);
    mainLayout->addLayout(container);

    setLayout(mainLayout);
    setWindowTitle(tr("Fluids 3D — Simulation"));
    showMaximized();
}


// Slot for first dropdown value change
void Window::onFirstDropdownChanged(int index) {
    glWidget->ChangeTerrain(index);
}

// Slot for second dropdown value change
void Window::onSecondDropdownChanged(int index) {
    glWidget->SetCurrentDirection(index);
}

// Slot for current button clicked
void Window::onCurrentButtonClicked() {
    currentEnabled = !currentEnabled;
    glWidget->SetCurrentEnabled(currentEnabled);

    if (currentEnabled) {
        currentButton->setText(tr("Désactiver les vagues"));
    } else {
        currentButton->setText(tr("Activer les vagues"));
    }
}

// Slot for simulation speed slider
void Window::onSimulationSpeedChanged(int value) {
    float speed = value / 10.0f;
    glWidget->SetSimulationSpeed(speed);

    QLabel* label = (QLabel*)simulationSpeedSlider->property("speedLabel").value<void*>();
    if (label) {
        label->setText(tr("Vitesse : %1x").arg(speed, 0, 'f', 1));
    }
}

// U2: valeur du slider snappee a un multiple de 32 (>=64).
int Window::currentResolution() const {
    int r = (resolutionSlider->value() / 32) * 32;
    return r < 64 ? 64 : r;
}

// Slider deplace : juste rafraichir le label (pas de rebuild a chaque tick).
void Window::onResolutionSliderMoved(int) {
    int r = currentResolution();
    resolutionLabel->setText(tr("Résolution : %1×%1 vertices").arg(r));
}

// Relachement : reconstruire le mesh (operation chere).
void Window::onResolutionReleased() {
    int gridSize = 200;
    switch (gridSizeDropdown->currentIndex()) {
    case 0: gridSize = 100; break;
    case 1: gridSize = 200; break;
    case 2: gridSize = 400; break;
    }
    int r = currentResolution();
    glWidget->RebuildMesh(r, r, gridSize);
}

// Slot for grid size dropdown
void Window::onGridSizeChanged(int index) {
    int gridSize;
    switch (index) {
    case 0: gridSize = 100; break;
    case 1: gridSize = 200; break;
    case 2: gridSize = 400; break;
    default: gridSize = 200; break;
    }
    int r = currentResolution();
    glWidget->RebuildMesh(r, r, gridSize);
}

Window::~Window() {
    delete glWidget;
}
