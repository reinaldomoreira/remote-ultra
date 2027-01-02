# Unit tests of the client. Every tst_*.cpp here is picked up; a feature lists the app sources it tests in
# its own <feature>.pri (use *=, two features may need the same file):
#     HEADERS *= $$APP/remote_ultra/launcher.h
#     SOURCES *= $$APP/remote_ultra/launcher.cpp
QT += core gui network testlib
CONFIG += c++17 cmdline
CONFIG -= app_bundle debug_and_release
TEMPLATE = app
TARGET = tst_remote_ultra

APP = $$clean_path($$PWD/../../app)
LIBS_DIR = $$clean_path($$PWD/../../libs)
INCLUDEPATH += $$APP
DEFINES += SDL_MAIN_HANDLED

win32 {
    INCLUDEPATH += $$LIBS_DIR/windows/include $$LIBS_DIR/windows/include/x64 $$LIBS_DIR/windows/include/x64/SDL2
    LIBS += -L$$LIBS_DIR/windows/lib/x64 -lSDL2 -llibcrypto
}
macx {
    INCLUDEPATH += $$LIBS_DIR/mac/include $$LIBS_DIR/mac/include/SDL2
    LIBS += -L$$LIBS_DIR/mac/lib -lSDL2 -lssl.3 -lcrypto.3
    QMAKE_RPATHDIR += $$LIBS_DIR/mac/lib
}
unix:!macx {
    CONFIG += link_pkgconfig
    PKGCONFIG += sdl2 openssl
}

HEADERS += certificates.h fakehost.h runner.h
SOURCES += main.cpp $$files($$PWD/tst_*.cpp)
for(feature, $$list($$files($$PWD/*.pri))): include($$feature)
