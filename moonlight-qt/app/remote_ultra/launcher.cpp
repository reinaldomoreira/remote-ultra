#include "launcher.h"
#include "reconnect.h"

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

bool Launcher::start(const QStringList& arguments, const QString& reconnectAttempt)
{
    QProcess process;
    // An AppImage runs from a mount that disappears with this process, so start the image itself
    process.setProgram(qEnvironmentVariable("APPIMAGE", QCoreApplication::applicationFilePath()));
    process.setArguments(arguments);
    if (!reconnectAttempt.isEmpty()) {
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        environment.insert(Reconnect::ENVIRONMENT_VARIABLE, reconnectAttempt);
        process.setProcessEnvironment(environment);
    }
    return process.startDetached();
}
