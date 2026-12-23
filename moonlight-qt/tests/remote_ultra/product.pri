QT *= qml
HEADERS *= $$APP/remote_ultra/product.h
SOURCES *= $$APP/remote_ultra/product.cpp
win32: LIBS *= -lshell32 -lole32 -luuid
