# The app list and the real `stream` command line, against stubs of what they reach but the tests never use
QT *= qml
INCLUDEPATH *= $$clean_path($$PWD/../../moonlight-common-c/moonlight-common-c/src)
HEADERS *= $$APP/backend/nvapp.h $$APP/backend/nvhttp.h $$APP/settings/streamingpreferences.h \
    $$APP/remote_ultra/launcher.h $$APP/remote_ultra/menu.h
SOURCES *= $$APP/backend/nvapp.cpp $$APP/backend/nvaddress.cpp $$APP/backend/nvcomputer.cpp $$APP/backend/nvhttp.cpp \
    $$APP/settings/streamingpreferences.cpp $$APP/cli/commandlineparser.cpp \
    $$APP/remote_ultra/launcher.cpp $$APP/remote_ultra/menu.cpp \
    $$PWD/clientmodel_stubs.cpp
