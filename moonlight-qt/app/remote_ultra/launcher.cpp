#include "launcher.h"
#include "reconnect.h"
#include "tunnelpath.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QProcess>

#define LAUNCHED_VARIABLE "REMOTE_ULTRA_LAUNCHED"
#define CONTINUED "continued"

QStringList Launcher::monitorOptions(bool exclusiveFullscreen)
{
    QStringList options { "--absolute-mouse" };
    if (exclusiveFullscreen) {
        options << "--display-mode" << "borderless";
    }
    return options;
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

bool Launcher::start(const QStringList& arguments, const QString& reconnectAttempt, bool continues)
{
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(LAUNCHED_VARIABLE, continues ? CONTINUED : "1");

    environment.remove(TunnelPath::ENVIRONMENT_VARIABLE);
    const QByteArray tunnels = TunnelPath::openComputers();
    if (!tunnels.isEmpty()) {
        environment.insert(TunnelPath::ENVIRONMENT_VARIABLE, QString::fromLatin1(tunnels));
    }

    if (!reconnectAttempt.isEmpty()) {
        environment.insert(Reconnect::ENVIRONMENT_VARIABLE, reconnectAttempt);
    }

    QProcess process;
    process.setProgram(program());
    process.setArguments(arguments);
    process.setProcessEnvironment(environment);
    return process.startDetached();
}

bool Launcher::startMainWindow(const QStringList& arguments)
{
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.remove(LAUNCHED_VARIABLE);
    environment.remove(TunnelPath::ENVIRONMENT_VARIABLE);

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

bool Launcher::isContinuedStream()
{
    return qgetenv(LAUNCHED_VARIABLE) == CONTINUED;
}
