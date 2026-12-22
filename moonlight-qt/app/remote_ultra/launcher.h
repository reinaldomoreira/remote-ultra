#pragma once

#include <QString>
#include <QStringList>

// Opens a stream in a new process of this client.
namespace Launcher
{
    // Command line (without the program) that streams appName. exclusiveFullscreen is the user's window
    // mode preference: a monitor window uses borderless instead.
    QStringList arguments(const QString& hostUuid, const QString& appName, bool exclusiveFullscreen);

    // False if the process could not be started.
    bool start(const QStringList& arguments);
}
