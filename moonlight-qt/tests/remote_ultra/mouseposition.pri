# The real mouse handling, without the rest of the input handler, which needs a session
INCLUDEPATH *= $$clean_path($$PWD/../../moonlight-common-c/moonlight-common-c/src) \
    $$clean_path($$PWD/../../qmdnsengine/qmdnsengine/src/include) $$clean_path($$PWD/../../qmdnsengine)
HEADERS *= $$APP/streaming/streamutils.h
SOURCES *= $$APP/streaming/input/mouse.cpp $$APP/remote_ultra/mouseposition.cpp $$APP/streaming/streamutils.cpp
macx: LIBS += -framework ApplicationServices
