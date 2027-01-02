# Globbed when qmake runs: rerun it after adding a file.
HEADERS += $$files($$PWD/*.h)
SOURCES += $$files($$PWD/*.cpp)
macx: SOURCES += $$files($$PWD/*.mm)

win32: LIBS += -ladvapi32 # the login session, for the clipboard record, and the services
win32: LIBS += -lshell32 -lole32 -luuid # the program folder, to find the host, and its helper
win32: LIBS += -lmsi # version and product of an update

macx: LIBS += -framework ServiceManagement -framework Security # the host as a login item

# Direct connections with no open ports. ENet is part of moonlight-common-c
HEADERS += $$files($$PWD/../../../tunnel/*.h)
SOURCES += $$files($$PWD/../../../tunnel/*.cpp)
INCLUDEPATH += $$PWD/../../moonlight-common-c/moonlight-common-c/enet/include

RESOURCES += $$PWD/remote_ultra.qrc

# The product's name for the file properties on Windows, as $$brand.name
BRAND_JSON = $$cat($$PWD/../../../packaging/brand.json, blob)
!parseJson(BRAND_JSON, brand): error("packaging/brand.json is missing or not valid")
