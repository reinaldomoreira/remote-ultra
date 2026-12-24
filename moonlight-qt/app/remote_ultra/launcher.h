#pragma once

#include <QString>
#include <QStringList>

// Opens a stream in a new process of this client.
namespace Launcher
{
    // The `stream` options of a monitor window. exclusiveFullscreen is the user's window mode preference: a
    // monitor window uses borderless instead.
    QStringList monitorOptions(bool exclusiveFullscreen);

    // The program to start.
    QString program();

    // reconnectAttempt: an encoded Reconnect::Attempt, empty if the user opens the stream.
    // continues: the new process takes over the stream of this one.
    // False if the process could not be started.
    bool start(const QStringList& arguments, const QString& reconnectAttempt = QString(), bool continues = false);

    // Opens the app itself, also from a process that start() created.
    bool startMainWindow(const QStringList& arguments);

    // True in a process that start() created.
    bool isLaunchedProcess();

    // True in one that continues the stream of the process that started it.
    bool isContinuedStream();
}
