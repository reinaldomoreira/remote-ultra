# The client's account without its windows, for tooling/e2e-account.mjs (Linux only): the app's own sources, linked with
# the libraries of an app build, by default the one of scripts/build-appimage.sh.
QT += core gui network qml
CONFIG += c++17 cmdline link_pkgconfig
TEMPLATE = app
TARGET = account-client
PKGCONFIG += sdl2 openssl opus expat
DEFINES += SDL_MAIN_HANDLED

isEmpty(CLIENT_BUILD): CLIENT_BUILD = $$clean_path($$PWD/../../build/build-release)
APP = $$clean_path($$PWD/../../app)
INCLUDEPATH += $$APP $$APP/../moonlight-common-c/moonlight-common-c/src $$APP/../qmdnsengine/qmdnsengine/src/include $$APP/../qmdnsengine
LIBS += -L$$CLIENT_BUILD/moonlight-common-c -lmoonlight-common-c -L$$CLIENT_BUILD/qmdnsengine -lqmdnsengine
# It runs beside the client in its unpacked AppImage, with the same libraries
QMAKE_LFLAGS += -Wl,-rpath,\'\$$ORIGIN/../lib\'

SOURCES += main.cpp $$APP/path.cpp $$APP/wm.cpp $$APP/remote_ultra/accounthosts.cpp
RESOURCES += $$APP/remote_ultra/remote_ultra.qrc
SHARED = backend/boxartmanager backend/computermanager backend/identitymanager backend/nvaddress backend/nvapp \
    backend/nvcomputer backend/nvhttp backend/nvpairingmanager settings/compatfetcher settings/streamingpreferences \
    remote_ultra/account remote_ultra/accountformat remote_ultra/brand remote_ultra/clipboardworker remote_ultra/connectionpath \
    remote_ultra/hostlock remote_ultra/hostrequest remote_ultra/internet remote_ultra/invite remote_ultra/invitelink remote_ultra/launcher remote_ultra/mailboxclient \
    remote_ultra/microphone remote_ultra/networkreport remote_ultra/reconnect remote_ultra/recoverysheet remote_ultra/settingsfile \
    remote_ultra/tunnelpath
for(name, SHARED) {
    HEADERS += $$APP/$${name}.h
    SOURCES += $$APP/$${name}.cpp
}
# The real library: the account test opens tunnels. ENet is in moonlight-common-c, as in the app
TUNNEL = $$clean_path($$PWD/../../../tunnel)
INCLUDEPATH += $$APP/../moonlight-common-c/moonlight-common-c/enet/include
HEADERS += $$TUNNEL/tunnel.h
SOURCES += $$TUNNEL/packets.cpp $$TUNNEL/tunnel.cpp
