#include <QApplication>
#include <QScreen>
#include <QSurfaceFormat>
#include <QCommandLineParser>
#include <QCommandLineOption>
#include <QFile>
#include <QDir>
#include <QTextStream>
#include <QStyleFactory>

#include "headers/glwidget.h"
#include "headers/mainwindow.h"

static void applyModernStyle(QApplication &app)
{
    app.setStyle(QStyleFactory::create("Fusion"));
    QFile qssFile(":/styles/dark.qss");
    if (qssFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
        app.setStyleSheet(QString::fromUtf8(qssFile.readAll()));
        qssFile.close();
    }
}

// En mode capture, on copie les qDebug() dans <dir>/log.txt (en plus de stderr)
// pour que les logs soient lisibles a froid apres la capture.
static QTextStream* g_logStream = nullptr;
static void captureMsgHandler(QtMsgType, const QMessageLogContext&, const QString& msg)
{
    fprintf(stderr, "%s\n", msg.toLocal8Bit().constData());
    if (g_logStream) { *g_logStream << msg << '\n'; g_logStream->flush(); }
}

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);

    const QString capDir = qEnvironmentVariable("FLUIDS_CAPTURE_DIR");
    if (!capDir.isEmpty()) {
        QDir().mkpath(capDir);
        static QFile logFile(capDir + "/log.txt");
        if (logFile.open(QIODevice::WriteOnly | QIODevice::Text)) {
            static QTextStream ts(&logFile);
            g_logStream = &ts;
        }
        qInstallMessageHandler(captureMsgHandler);
    }

    applyModernStyle(app);

    QCoreApplication::setApplicationName("Qt OpenGL Fluids simulation using SWE");
    QCoreApplication::setOrganizationName("QtProject");
    QCoreApplication::setApplicationVersion(QT_VERSION_STR);
    QCommandLineParser parser;
    parser.setApplicationDescription(QCoreApplication::applicationName());
    parser.addHelpOption();
    parser.addVersionOption();
    QCommandLineOption multipleSampleOption("multisample", "Multisampling");
    parser.addOption(multipleSampleOption);
    QCommandLineOption coreProfileOption("coreprofile", "Use core profile");
    parser.addOption(coreProfileOption);
    QCommandLineOption transparentOption("transparent", "Transparent window");
    parser.addOption(transparentOption);

    parser.process(app);

    QSurfaceFormat fmt;
    fmt.setDepthBufferSize(24);
    if (parser.isSet(multipleSampleOption))
        fmt.setSamples(4);
    // OpenGL 4.3 core: requis pour les compute shaders (SWE sur GPU).
    fmt.setVersion(4, 3);
    fmt.setProfile(QSurfaceFormat::CoreProfile);
    QSurfaceFormat::setDefaultFormat(fmt);

    MainWindow mainWindow;

    GLWidget::setTransparent(parser.isSet(transparentOption));
    if (GLWidget::isTransparent()) {
        mainWindow.setAttribute(Qt::WA_TranslucentBackground);
        mainWindow.setAttribute(Qt::WA_NoSystemBackground, false);
    }
    mainWindow.resize(mainWindow.sizeHint());

    // Replace QDesktopWidget with QScreen
    QRect screenGeometry = QApplication::primaryScreen()->geometry();
    int desktopArea = screenGeometry.width() * screenGeometry.height();
    int widgetArea = mainWindow.width() * mainWindow.height();

    if (((float)widgetArea / (float)desktopArea) < 0.75f)
        mainWindow.show();
    else
        mainWindow.showMaximized();

    return app.exec();
}
