#pragma once

#include <QPair>
#include <QSet>
#include <QString>
#include <QStringList>

#include "microphone.h"

#include "SDL_compat.h"

// The menu over the stream (Ctrl+Alt+Shift+O). It only keeps state: the session feeds it events, draws
// text() on the overlay and carries out the chosen action.
class StreamMenu
{
public:
    enum class Action {
        None,
        SwitchMonitor, // to Result::monitor
        SetBitrate,    // to Result::bitrateKbps
        SetMicrophone, // to Result::microphoneOn
        SendFiles,
        SaveFiles,
        CancelFiles,
        CtrlAltDel,
        Quit,
    };

    struct Result
    {
        bool consumed = false; // the event must not reach the host
        Action action = Action::None;
        QString monitor;
        int bitrateKbps = 0;
        bool microphoneOn = false;
    };

    // monitors: app names of the host's monitors, empty on a stock host.
    // canReopen: false leaves out the choices that reopen the stream.
    StreamMenu(const QStringList& monitors, const QString& currentMonitor, int bitrateKbps, bool canReopen = true);

    // Without a state the menu leaves the microphone out, as it must for a stock host
    void setMicrophone(std::optional<MicrophoneData::State> state);
    // Which file choices the menu has. Taken over when it opens, so that no choice moves under the user's hand.
    void setFiles(bool available, bool busy);
    void setCtrlAltDel(bool available);

    Result handleEvent(const SDL_Event& event);
    bool isOpen() const;
    QString text() const;
    // text with lines of at most this many characters; the rest of a longer one goes to the next, indented as the items are
    static QString wrapped(const QString& text, int columns);
    // What to tell a person with this access (NvComputer::remoteUltraAccess) at the start. Empty: nothing.
    static QString accessNotice(const QString& access);
    // What to tell a person with a gamepad, given NvComputer::remoteUltraGamepads and their access. Empty: nothing.
    static QString gamepadNotice(const QString& gamepads, const QString& access);

    // Command line (without the program) that reopens the stream after a choice. current: the arguments of
    // this process, which has no `stream` command when it was started from the GUI.
    // app: the name, or the id of a monitor. bitrateKbps: 0 keeps the current one.
    // newOptions: added to the current ones, over which they win.
    static QStringList relaunchArguments(const QStringList& current, const QString& hostUuid,
                                         const QString& app, int bitrateKbps,
                                         const QStringList& newOptions = {});

private:
    enum class Page {
        Closed,
        Main,
        Monitor,
        Quality,
    };

    void open(Page page);
    QStringList items() const;
    QList<Action> mainActions() const; // one per item of the main page
    int currentItem() const;
    Result choose();

    QStringList m_Monitors;
    QString m_CurrentMonitor;
    int m_BitrateKbps;
    bool m_CanReopen;
    bool m_FilesAvailable = false;
    bool m_FilesBusy = false;
    bool m_CtrlAltDel = false;
    Page m_Page = Page::Closed;
    int m_Selected = 0;
    std::optional<MicrophoneData::State> m_Microphone;
    QSet<QPair<int, int>> m_SwallowedButtons; // gamepad and button, not released yet
};
