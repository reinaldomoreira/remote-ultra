# Globbed when qmake runs: rerun it after adding a file.
HEADERS += $$files($$PWD/*.h)
SOURCES += $$files($$PWD/*.cpp)
macx: SOURCES += $$files($$PWD/*.mm)
