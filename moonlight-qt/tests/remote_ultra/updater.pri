QT *= qml
HEADERS *= $$APP/remote_ultra/updater.h $$APP/remote_ultra/updatefeed.h
SOURCES *= $$APP/remote_ultra/updater.cpp $$APP/remote_ultra/updatefeed.cpp
DEFINES += PACKAGING_DIR=\\\"$$clean_path($$PWD/../../../packaging)\\\"
win32: LIBS *= -llibcrypto -lmsi
macx: LIBS *= -lcrypto.3
unix:!macx: PKGCONFIG *= openssl
