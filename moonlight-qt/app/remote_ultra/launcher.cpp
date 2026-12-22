#include "launcher.h"

QStringList Launcher::arguments(const QString& hostUuid, const QString& appName, bool)
{
    return { "stream", hostUuid, appName };
}

bool Launcher::start(const QStringList&)
{
    return false;
}
