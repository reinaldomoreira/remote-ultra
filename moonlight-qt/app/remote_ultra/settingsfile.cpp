#include "settingsfile.h"

#include <QDir>
#include <QFileInfo>
#include <QtDebug>

void SettingsFile::limitToOwner(const QSettings& settings)
{
#ifdef Q_OS_UNIX
#ifdef Q_OS_DARWIN
    if (settings.format() == QSettings::NativeFormat) {
        return; // the system's preferences service writes that file, for its owner only
    }
#endif

    // Qt lets everyone read a file that it creates, and keeps the permissions of one that is there
    QFile file(settings.fileName());
    if (!file.exists()) {
        QDir().mkpath(QFileInfo(file).path());
        if (file.open(QIODevice::Append)) {
            file.close();
        }
    }
    const QFileDevice::Permissions owner = QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner;
    if (!file.setPermissions(file.permissions() & owner)) {
        qWarning() << "Unable to limit the settings file to its owner:" << file.errorString();
    }
#else
    Q_UNUSED(settings) // the registry; a portable copy has the permissions of its folder
#endif
}
