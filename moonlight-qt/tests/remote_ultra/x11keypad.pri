HEADERS *= $$APP/remote_ultra/x11keypad.h
SOURCES *= $$APP/remote_ultra/x11keypad.cpp
unix:!macx:packagesExist(x11) {
    DEFINES += HAS_X11
    PKGCONFIG += x11
}
