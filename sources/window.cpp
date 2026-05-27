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

Window::Window(MainWindow *mw) : mainWindow(mw), currentEnabled(false) {
    glWidget = new GLWidget;
    setAttribute(Qt::WA_DeleteOnClose);

    QHBoxLayout *container = new QHBoxLayout; // Layout principal

    QVBoxLayout *dropdownLayout = new QVBoxLayout; // Layout pour les dropdowns et labels

    // Créer le premier menu déroulant et label
    QLabel *label1 = new QLabel(tr("Scène :"));
    dropdown1 = new QComboBox;
    dropdown1->addItems(QStringList{"rivière", "îles", "canaux", "pas de terrain"});
    dropdownLayout->addWidget(label1);
    dropdownLayout->addWidget(dropdown1);
    connect(dropdown1, SIGNAL(currentIndexChanged(int)), this, SLOT(onFirstDropdownChanged(int)));

    // Créer le deuxième menu déroulant et label
    QLabel *label2 = new QLabel(tr("Direction du courant :"));
    dropdown2 = new QComboBox;
    dropdown2->addItems(QStringList{"Nord", "Sud", "Est", "Ouest"});
    dropdownLayout->addWidget(label2);
    dropdownLayout->addWidget(dropdown2);
    connect(dropdown2, SIGNAL(currentIndexChanged(int)), this, SLOT(onSecondDropdownChanged(int)));

    // Créer le bouton pour activer/désactiver le courant
    currentButton = new QPushButton(tr("Activer le courant"));
    dropdownLayout->addWidget(currentButton);
    connect(currentButton, SIGNAL(clicked()), this, SLOT(onCurrentButtonClicked()));

    // Créer le slider de vitesse de simulation
    QLabel *labelSpeed = new QLabel(tr("Vitesse de simulation : 1.0x"));
    simulationSpeedSlider = new QSlider(Qt::Horizontal);
    simulationSpeedSlider->setMinimum(0);      // 0.0x
    simulationSpeedSlider->setMaximum(100);    // 10.0x
    simulationSpeedSlider->setValue(10);       // Valeur par défaut 1.0x
    simulationSpeedSlider->setTickPosition(QSlider::TicksBelow);
    simulationSpeedSlider->setTickInterval(10);
    dropdownLayout->addWidget(labelSpeed);
    dropdownLayout->addWidget(simulationSpeedSlider);
    connect(simulationSpeedSlider, &QSlider::valueChanged, this, &Window::onSimulationSpeedChanged);

    // Store label for updates
    simulationSpeedSlider->setProperty("speedLabel", QVariant::fromValue((void*)labelSpeed));

    // Créer le dropdown de résolution
    QLabel *labelResolution = new QLabel(tr("Résolution (vertices) :"));
    resolutionDropdown = new QComboBox;
    resolutionDropdown->addItems(QStringList{"100x100 (Rapide)", "200x200 (Normal)", "400x400 (Détaillé)", "800x800 (Ultra)"});
    resolutionDropdown->setCurrentIndex(1); // 200x200 par défaut
    dropdownLayout->addWidget(labelResolution);
    dropdownLayout->addWidget(resolutionDropdown);
    connect(resolutionDropdown, SIGNAL(currentIndexChanged(int)), this, SLOT(onResolutionChanged(int)));

    // Créer le dropdown de taille de zone
    QLabel *labelGridSize = new QLabel(tr("Taille de la zone :"));
    gridSizeDropdown = new QComboBox;
    gridSizeDropdown->addItems(QStringList{"Petit (100m)", "Moyen (200m)", "Grand (400m)"});
    gridSizeDropdown->setCurrentIndex(1); // Moyen par défaut
    dropdownLayout->addWidget(labelGridSize);
    dropdownLayout->addWidget(gridSizeDropdown);
    connect(gridSizeDropdown, SIGNAL(currentIndexChanged(int)), this, SLOT(onGridSizeChanged(int)));

    QSpacerItem* verticalSpacer = new QSpacerItem(20, 300, QSizePolicy::Minimum, QSizePolicy::Expanding);
    dropdownLayout->addItem(verticalSpacer); // Ajoutez l'espaceur en bas

    // Ajouter glWidget et le layout vertical au layout horizontal
    container->addWidget(glWidget);
    container->addLayout(dropdownLayout);

    // Ajuster les proportions entre glWidget et le layout de dropdown
    container->setStretchFactor(glWidget, 3); // 75% pour glWidget
    container->setStretchFactor(dropdownLayout, 1); // 25% pour les dropdowns et labels

    QVBoxLayout *mainLayout = new QVBoxLayout; // Layout général
    mainLayout->addLayout(container);

    setLayout(mainLayout);
    setWindowTitle(tr("Qt OpenGL"));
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
    // Convertir 0-100 en 0.0-10.0
    float speed = value / 10.0f;
    glWidget->SetSimulationSpeed(speed);

    // Mettre à jour le label
    QLabel* label = (QLabel*)simulationSpeedSlider->property("speedLabel").value<void*>();
    if (label) {
        label->setText(tr("Vitesse de simulation : %1x").arg(speed, 0, 'f', 1));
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

    int gridSize = 200; // Taille par défaut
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

    int resolution = 200; // Résolution par défaut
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

