#include "launcher.h"

#include <QCoreApplication>
#include <QProcess>

QStringList Launcher::arguments(const QString& hostUuid, const QString& appName, bool exclusiveFullscreen)
{
    QStringList arguments { "stream", hostUuid, appName, "--absolute-mouse" };
    if (exclusiveFullscreen) {
        arguments << "--display-mode" << "borderless";
    }
    return arguments;
}

bool Launcher::start(const QStringList& arguments)
{
    // An AppImage runs from a mount that disappears with this process, so start the image itself
    return QProcess::startDetached(qEnvironmentVariable("APPIMAGE", QCoreApplication::applicationFilePath()),
                                   arguments);
}
