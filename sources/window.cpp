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

    dropdownLayout->addWidget(sceneGroup);

    // ============================================================
    // Current group
    // ============================================================
    QGroupBox *currentGroup = new QGroupBox(tr("Courant"));
    QVBoxLayout *currentLayout = new QVBoxLayout(currentGroup);
    currentLayout->setSpacing(6);

    currentLayout->addWidget(new QLabel(tr("Direction")));
    dropdown2 = new QComboBox;
    dropdown2->addItems(QStringList{"Nord", "Sud", "Est", "Ouest"});
    currentLayout->addWidget(dropdown2);
    connect(dropdown2, SIGNAL(currentIndexChanged(int)), this, SLOT(onSecondDropdownChanged(int)));

    currentButton = new QPushButton(tr("Activer le courant"));
    currentLayout->addSpacing(4);
    currentLayout->addWidget(currentButton);
    connect(currentButton, SIGNAL(clicked()), this, SLOT(onCurrentButtonClicked()));

    dropdownLayout->addWidget(currentGroup);

    // ============================================================
    // Simulation group
    // ============================================================
    QGroupBox *simGroup = new QGroupBox(tr("Simulation"));
    QVBoxLayout *simLayout = new QVBoxLayout(simGroup);
    simLayout->setSpacing(6);

    QLabel *labelSpeed = new QLabel(tr("Vitesse : 1.0x"));
    simulationSpeedSlider = new QSlider(Qt::Horizontal);
    simulationSpeedSlider->setMinimum(0);
    simulationSpeedSlider->setMaximum(100);
    simulationSpeedSlider->setValue(10);
    simulationSpeedSlider->setTickPosition(QSlider::NoTicks);
    simLayout->addWidget(labelSpeed);
    simLayout->addWidget(simulationSpeedSlider);
    connect(simulationSpeedSlider, &QSlider::valueChanged, this, &Window::onSimulationSpeedChanged);

    // Store label for updates
    simulationSpeedSlider->setProperty("speedLabel", QVariant::fromValue((void*)labelSpeed));

    dropdownLayout->addWidget(simGroup);

    // ============================================================
    // Mesh group
    // ============================================================
    QGroupBox *meshGroup = new QGroupBox(tr("Maillage"));
    QVBoxLayout *meshLayout = new QVBoxLayout(meshGroup);
    meshLayout->setSpacing(6);

    meshLayout->addWidget(new QLabel(tr("Résolution (vertices)")));
    resolutionDropdown = new QComboBox;
    resolutionDropdown->addItems(QStringList{"100×100 (Rapide)", "200×200 (Normal)", "400×400 (Détaillé)", "800×800 (Ultra)"});
    resolutionDropdown->setCurrentIndex(1);
    meshLayout->addWidget(resolutionDropdown);
    connect(resolutionDropdown, SIGNAL(currentIndexChanged(int)), this, SLOT(onResolutionChanged(int)));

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
    QHBoxLayout *container = new QHBoxLayout;
    container->setContentsMargins(0, 0, 0, 0);
    container->setSpacing(0);
    container->addWidget(glWidget, 1);
    container->addWidget(sidePanel, 0);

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
        currentButton->setText(tr("Désactiver le courant"));
    } else {
        currentButton->setText(tr("Activer le courant"));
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

// Slot for resolution dropdown
void Window::onResolutionChanged(int index) {
    int resolution;
    switch (index) {
    case 0: resolution = 100; break;
    case 1: resolution = 200; break;
    case 2: resolution = 400; break;
    case 3: resolution = 800; break;
    default: resolution = 200; break;
    }

    int gridSize = 200;
    int sizeIndex = gridSizeDropdown->currentIndex();
    switch (sizeIndex) {
    case 0: gridSize = 100; break;
    case 1: gridSize = 200; break;
    case 2: gridSize = 400; break;
    }

    glWidget->RebuildMesh(resolution, resolution, gridSize);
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

    int resolution = 200;
    int resIndex = resolutionDropdown->currentIndex();
    switch (resIndex) {
    case 0: resolution = 100; break;
    case 1: resolution = 200; break;
    case 2: resolution = 400; break;
    case 3: resolution = 800; break;
    }

    glWidget->RebuildMesh(resolution, resolution, gridSize);
}

Window::~Window() {
    delete glWidget;
}
