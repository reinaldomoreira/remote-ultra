QT *= qml
HEADERS *= $$APP/remote_ultra/invitelink.h $$APP/remote_ultra/hostlock.h $$APP/remote_ultra/launcher.h
SOURCES *= $$APP/remote_ultra/invitelink.cpp $$APP/remote_ultra/hostlock.cpp $$APP/remote_ultra/launcher.cpp
win32: LIBS *= -luser32 # who may come to the front
