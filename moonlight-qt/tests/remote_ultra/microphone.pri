HEADERS *= $$APP/remote_ultra/microphone.h $$APP/remote_ultra/hostrequest.h
SOURCES *= $$APP/remote_ultra/microphone.cpp $$APP/remote_ultra/hostrequest.cpp
# As in app.pro
win32: LIBS *= -llibcrypto -lopus
macx {
    SOURCES *= $$APP/remote_ultra/microphone_macos.mm
    LIBS *= -lcrypto.3 -lopus.0 -framework AVFoundation
}
unix:!macx: PKGCONFIG *= openssl opus
