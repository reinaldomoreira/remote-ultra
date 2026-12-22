#pragma once

#include <QString>
#include <QStringList>

// Opens a stream in a new process of this client.
namespace Launcher
{
    // The `stream` options of a monitor window. exclusiveFullscreen is the user's window mode preference: a
    // monitor window uses borderless instead.
    QStringList monitorOptions(bool exclusiveFullscreen);

    // Command line (without the program) that streams a monitor. app: its id, see NvApp::isMonitorWithId().
    QStringList arguments(const QString& hostUuid, const QString& app, bool exclusiveFullscreen);

    // The program to start.
    QString program();

    // False if the process could not be started.
    bool start(const QStringList& arguments);

    // True in a process that start() created.
    bool isLaunchedProcess();
}
