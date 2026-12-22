#pragma once

#include "SDL_compat.h"

#include <QString>
#include <QStringList>

// The menu over the stream (Ctrl+Alt+Shift+O). It only keeps state: the session feeds it events, draws
// text() on the overlay and carries out the chosen action.
class StreamMenu
{
public:
    enum class Action {
        None,
        SwitchMonitor, // to Result::monitor
        SetBitrate,    // to Result::bitrateKbps
        Quit,
    };

    struct Result
    {
        bool consumed = false; // the event must not reach the host
        Action action = Action::None;
        QString monitor;
        int bitrateKbps = 0;
    };

    // monitors: app names of the host's monitors, empty on a stock host.
    StreamMenu(const QStringList& monitors, const QString& currentMonitor, int bitrateKbps);

    Result handleEvent(const SDL_Event& event);
    bool isOpen() const;
    QString text() const;

    // Command line (without the program) that reopens the stream after a choice. current: the arguments of
    // this process, which has no `stream` command when it was started from the GUI.
    static QStringList relaunchArguments(const QStringList& current, const QString& hostUuid,
                                         const QString& appName, int bitrateKbps);
};
