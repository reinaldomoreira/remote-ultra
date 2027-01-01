QT *= qml
HEADERS *= $$APP/remote_ultra/hostcontrol.h $$APP/remote_ultra/hostlink.h $$APP/remote_ultra/hosttoggle.h $$APP/remote_ultra/thiscomputer.h
SOURCES *= $$APP/remote_ultra/hostcontrol.cpp $$APP/remote_ultra/hostcontrol_linux.cpp $$APP/remote_ultra/hostcontrol_mac.cpp $$APP/remote_ultra/hostcontrol_win.cpp \
    $$APP/remote_ultra/hostlink.cpp $$APP/remote_ultra/thiscomputer.cpp
win32: LIBS *= -ladvapi32 -lshell32 -lole32 -luuid
macx: SOURCES *= $$APP/remote_ultra/hosttoggle_macos.mm
macx: LIBS += -framework AppKit -framework ServiceManagement -framework Security
