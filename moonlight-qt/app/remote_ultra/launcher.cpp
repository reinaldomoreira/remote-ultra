#include "launcher.h"
#include "reconnect.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QProcess>

#define LAUNCHED_VARIABLE "REMOTE_ULTRA_LAUNCHED"

QStringList Launcher::monitorOptions(bool exclusiveFullscreen)
{
    QStringList options { "--absolute-mouse" };
    if (exclusiveFullscreen) {
        options << "--display-mode" << "borderless";
    }
    return options;
}

QStringList Launcher::arguments(const QString& hostUuid, const QString& app, bool exclusiveFullscreen)
{
    return QStringList("stream") + monitorOptions(exclusiveFullscreen) + QStringList({ "--", hostUuid, app });
}

QString Launcher::program()
{
    const QString path = QCoreApplication::applicationFilePath();

    // An AppImage runs from a mount that disappears with this process, so start the image itself. The
    // variables are inherited: they describe another program unless this one is inside the mount.
    const QString mount = QFileInfo(qEnvironmentVariable("APPDIR")).canonicalFilePath();
    if (!mount.isEmpty() && path.startsWith(mount + '/')) {
        return qEnvironmentVariable("APPIMAGE", path);
    }
    return path;
}

bool Launcher::start(const QStringList& arguments, const QString& reconnectAttempt)
{
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(LAUNCHED_VARIABLE, "1");

    if (!reconnectAttempt.isEmpty()) {
        environment.insert(Reconnect::ENVIRONMENT_VARIABLE, reconnectAttempt);
    }

    QProcess process;
    process.setProgram(program());
    process.setArguments(arguments);
    process.setProcessEnvironment(environment);
    return process.startDetached();
}

bool Launcher::isLaunchedProcess()
{
    return qEnvironmentVariableIsSet(LAUNCHED_VARIABLE);
}
