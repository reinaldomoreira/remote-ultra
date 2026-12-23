QT *= websockets
HEADERS *= $$APP/remote_ultra/account.h $$APP/remote_ultra/accountformat.h $$APP/remote_ultra/internet.h $$APP/remote_ultra/launcher.h \
    $$APP/remote_ultra/mailboxclient.h $$APP/remote_ultra/recoverysheet.h $$APP/remote_ultra/settingsfile.h $$APP/settings/streamingpreferences.h $$PWD/accountmailbox.h
SOURCES *= $$APP/remote_ultra/account.cpp $$APP/remote_ultra/accountformat.cpp $$APP/remote_ultra/internet.cpp $$APP/remote_ultra/launcher.cpp \
    $$APP/remote_ultra/mailboxclient.cpp $$APP/remote_ultra/recoverysheet.cpp $$APP/remote_ultra/settingsfile.cpp $$APP/settings/streamingpreferences.cpp $$APP/backend/nvaddress.cpp
win32: LIBS *= -ladvapi32
DEFINES += ACCOUNT_VECTORS=\\\"$$clean_path($$PWD/../../../tooling/account-vectors)\\\"
