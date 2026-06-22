MOC_DIR = ./moc
OBJECTS_DIR = ./obj

INCLUDEPATH += $$PWD

HEADERS = $$files(headers/*.h)
SOURCES = main.cpp \
          $$files(sources/*.cpp)

RESOURCES += \
    Images.qrc \
    shaders.qrc \
    styles.qrc

greaterThan(QT_MAJOR_VERSION, 5) {
    QT += core gui opengl openglwidgets
} else {
    QT += widgets core gui opengl
}

LIBS += -lopengl32

# Disable LTO to avoid liblto_plugin.dll errors with MinGW
QMAKE_CXXFLAGS -= -fuse-linker-plugin
QMAKE_LFLAGS -= -fuse-linker-plugin
