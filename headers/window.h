#ifndef WINDOW_H
#define WINDOW_H

#include <QWidget>
#include <QLabel>
#include <QComboBox>
QT_BEGIN_NAMESPACE
class QSlider;
class QPushButton;
QT_END_NAMESPACE

class GLWidget;
class MainWindow;

class Window : public QWidget
{
    Q_OBJECT

public:
    Window(MainWindow *mw);
    ~Window();

private slots:
    void onFirstDropdownChanged(int index);
    void onSecondDropdownChanged(int index);
    void onCurrentButtonClicked();
    void onSimulationSpeedChanged(int value);
    void onResolutionSliderMoved(int value);   // update label live (no rebuild on every tick)
    void onResolutionReleased();               // rebuild on release (expensive operation)
    void onGridSizeChanged(int index);

private:
    GLWidget *glWidget;
    MainWindow *mainWindow;

    // Declare the dropdowns and button
    QComboBox *dropdown1;
    QComboBox *dropdown2;
    QPushButton *currentButton;
    bool currentEnabled;
    QSlider *simulationSpeedSlider;
    QSlider *resolutionSlider;      // replaces the old combo box (32-bit indices allow >256^2)
    QLabel  *resolutionLabel;
    QComboBox *gridSizeDropdown;
    int currentResolution() const; // slider value snapped to the nearest multiple of 32
};

#endif
