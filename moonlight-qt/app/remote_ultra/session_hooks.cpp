// The parts of Session that serve monitor windows, the stream menu and reconnection.
#include "streaming/session.h"
#include "cli/commandlineparser.h"
#include "clipboardwindow.h"
#include "ctrlaltdel.h"
#include "launcher.h"
#include "streamtext.h"
#include "tunnelpath.h"
#include "updater.h"
#include "utils.h"
#include "windowstate.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkInterface>
#include <QNetworkProxy>
#include <QReadLocker>
#include <QRegularExpression>
#include <QUdpSocket>

#include <climits>

// Longer than a launch takes, so that a stuck process doesn't block the others forever
#define LAUNCH_LOCK_TIMEOUT_MS 60000

// Time for a window of the same monitor that was just closed to end its connection
#define WINDOW_LOCK_TIMEOUT_MS 3000

#define ADDRESS_CHECK_INTERVAL_MS 500

#define LOWERED_NOTICE_MS 10000

#define ACCESS_NOTICE_MS 10000

// Tells a process that continues a stream that the microphone was on
#define MICROPHONE_VARIABLE "REMOTE_ULTRA_MICROPHONE_CUT_OFF"

// Tells a process that continues a stream that its window was minimized
#define MINIMIZED_VARIABLE "REMOTE_ULTRA_MINIMIZED"

// Tells a process that continues a stream that the user knows that gamepads don't work
#define GAMEPAD_TOLD_VARIABLE "REMOTE_ULTRA_GAMEPAD_TOLD"

// How long the outcome of a file transfer stays, or a problem with the clipboard
#define FILES_NOTICE_MS 10000

// Drawing the text takes time from the stream, and small files change it often
#define FILES_PROGRESS_INTERVAL_MS 500

void Session::startHooks()
{
    Updater::markStreaming(true);
    {
        QReadLocker lock(&m_Computer->lock);
        for (const NvApp& app : std::as_const(m_Computer->appList)) {
            if (app.isMonitor) {
                m_Monitors.append(app);
            }
        }
    }

    QStringList names;
    for (const NvApp& app : std::as_const(m_Monitors)) {
        names.append(app.name);
    }
    m_CanReopen = Reconnect::canReopen(WMUtils::isRunningDesktopEnvironment(),
                                       GlobalCommandLineParser().parse(QCoreApplication::arguments()) ==
                                               GlobalCommandLineParser::NormalStartRequested);
    m_Menu = std::make_unique<StreamMenu>(names, m_App.isMonitor ? m_App.name : QString(),
                                          m_Preferences->bitrateKbps, m_CanReopen);
    {
        QReadLocker lock(&m_Computer->lock);
        m_Menu->setCtrlAltDel(m_Computer->remoteUltraCtrlAltDel);
    }

    m_MicrophoneCutOff = qEnvironmentVariableIsSet(MICROPHONE_VARIABLE);
    qunsetenv(MICROPHONE_VARIABLE); // not for the processes that this one starts
    m_Minimized = qEnvironmentVariableIsSet(MINIMIZED_VARIABLE);
    qunsetenv(MINIMIZED_VARIABLE);
    m_GamepadTold = qEnvironmentVariableIsSet(GAMEPAD_TOLD_VARIABLE);
    qunsetenv(GAMEPAD_TOLD_VARIABLE);
    if (!m_Computer->remoteUltraPlatform.isEmpty()) {
        NvHTTP http(m_Computer.data());
        m_Microphone = std::make_unique<Microphone>(new MicrophoneWorker(
            http.m_BaseUrlHttps, NvHTTP::getSslConfig(http.serverCert()), http.serverCert(),
            QByteArray(m_StreamConfig.remoteInputAesKey, sizeof(m_StreamConfig.remoteInputAesKey)),
            m_Computer->uuid, MicrophoneData::systemSource()));
    }

    // Other hosts have a single window, which needs no coordination
    if (m_App.isMonitor || !m_Monitors.isEmpty()) {
        m_AudioTurn = std::make_unique<AudioTurn>(m_Computer->uuid);
        m_LaunchLock = std::make_unique<HostLock>(m_Computer->uuid, HostLock::Purpose::Launch);
        m_WindowLock = std::make_unique<HostLock>(m_Computer->uuid, HostLock::Purpose::Window, m_App.id);
    }
}

bool Session::acquireLaunchLocks()
{
    bool first = true;
    bool locked = true;
    if (m_WindowLock) {
        QList<int> otherApps;
        {
            QReadLocker lock(&m_Computer->lock);
            for (const NvApp& app : std::as_const(m_Computer->appList)) {
                if (app.id != m_App.id) {
                    otherApps.append(app.id);
                }
            }
        }
        const WindowOpening opening(m_Computer->uuid, *m_WindowLock, otherApps, m_App.isMonitor ? WINDOW_LOCK_TIMEOUT_MS : 0);
        first = opening.first;
        locked = opening.locked;
    }
    if (m_App.isMonitor && !locked) {
        // The user may have reopened the monitor before this attempt to bring it back, which then just ends
        if (!Reconnect::currentAttempt()) {
            emit displayLaunchError(tr("This monitor is already open in another window."));
        }
        return false;
    }
    if (first && !Launcher::isContinuedStream()) {
        // Since the last stream the host may have restarted, or something else may have been copied there
        SentRecord(hostFilePath(m_Computer->uuid, "clipboard")).set({});
    }
    m_AccessChecked = !first; // one window tells it
    m_GamepadTold |= !first;
    if (m_LaunchLock && !m_LaunchLock->tryLock(LAUNCH_LOCK_TIMEOUT_MS)) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "Another launch is taking too long; launching anyway");
    }

    {
        QReadLocker lock(&m_Computer->lock);
        m_Attempt.path = m_Computer->connectionPath.kind;
        m_Attempt.hostNetwork = m_Computer->hostNetwork;
    }
    m_Attempt.time = QDateTime::currentSecsSinceEpoch();
    m_Attempt.continued = Launcher::isContinuedStream();
    m_AttemptTicks = qMax<Uint32>(1, SDL_GetTicks());
    return true;
}

bool Session::shouldPlayAudio()
{
    return m_AudioTurn ? m_AudioTurn->shouldPlay(m_AudioMuted) : !m_AudioMuted;
}

void Session::restoreWindow(int& x, int& y, int& width, int& height, Uint32& windowFlags)
{
    if (windowFlags & SDL_WINDOW_MINIMIZED) {
        windowFlags &= ~SDL_WINDOW_MINIMIZED; // left to minimizeWindow()
        m_Minimized = true;
    }

    // A launched process that shows no monitor continues the window of another process
    if (!m_App.isMonitor && !Launcher::isLaunchedProcess()) {
        return;
    }

    std::optional<WindowState::State> saved = WindowState::load(m_Computer->uuid, m_App.id);

    // Fullscreen against the user's preference means that windowed mode doesn't work here
    bool windowedWorks = WMUtils::isRunningDesktopEnvironment() &&
            !(m_IsFullScreen && m_Preferences->windowMode == StreamingPreferences::WM_WINDOWED);

    // What the window last did yields to a display mode that the user chose since then or asked for now
    static const QRegularExpression displayMode("^--?display-mode(=|$)");
    bool chosenNow = !Launcher::isLaunchedProcess() &&
            QCoreApplication::arguments().indexOf(displayMode) >= 0;
    if (saved && windowedWorks && !chosenNow && saved->windowMode == m_Preferences->windowMode) {
        m_IsFullScreen = saved->fullscreen;
    }

    QList<QRect> screens;
    for (int i = 0; i < SDL_GetNumVideoDisplays(); i++) {
        SDL_Rect bounds;
        if (SDL_GetDisplayBounds(i, &bounds) == 0) {
            screens.append(QRect(bounds.x, bounds.y, bounds.w, bounds.h));
        }
    }

    int index = -1;
    for (int i = 0; i < m_Monitors.size(); i++) {
        if (m_Monitors[i].id == m_App.id) {
            index = i;
        }
    }

    std::optional<QRect> geometry = WindowState::placement(saved, index, screens, QSize(width, height));
    if (geometry) {
        x = geometry->x();
        y = geometry->y();
        width = geometry->width();
        height = geometry->height();
        m_RestoredPosition = geometry->topLeft();
        windowFlags &= ~SDL_WINDOW_MAXIMIZED;
        if (saved && saved->maximized && !m_IsFullScreen) {
            windowFlags |= SDL_WINDOW_MAXIMIZED;
        }
    }
}

// Called once the renderer is ready, for which SDL may have replaced the window. On X11 the new one is higher by the title
// bar and to the left by the border, so that a window would creep up each time it opens. From there Openbox takes the
// right position, which SDL gives for the frame, for the one that the window already has: hence the step beside it.
// shortcut: a stream that starts maximized or fullscreen is not corrected, so its window may be that much too high once
// restored; correct it on SDL_WINDOWEVENT_RESTORED if users notice.
void Session::windowRecreated()
{
    const Uint32 placed = SDL_WINDOW_MAXIMIZED | SDL_WINDOW_MINIMIZED | m_FullScreenFlag;
    if (m_RestoredPosition && !(SDL_GetWindowFlags(m_Window) & placed) && strcmp(SDL_GetCurrentVideoDriver(), "x11") == 0) {
        SDL_SetWindowPosition(m_Window, m_RestoredPosition->x(), m_RestoredPosition->y() + 1);
        SDL_SetWindowPosition(m_Window, m_RestoredPosition->x(), m_RestoredPosition->y());
    }
    m_RestoredPosition.reset();
}

// Minimizes a window that should open minimized. Called each time it gets a decoder, not before the first: on Windows a
// minimized window gets none, and then nothing takes the frames that arrive.
void Session::minimizeWindow()
{
    if (m_Minimized && !m_WindowState) { // with a state it was already open, and the user may be restoring it
        SDL_MinimizeWindow(m_Window);
        m_AudioMuted = m_Preferences->muteOnFocusLoss; // it may never have had the focus to lose
    }
}

// Called on each event of the window: once minimized, SDL no longer knows that it was maximized
void Session::rememberWindow()
{
    if (m_VideoDecoder == nullptr) {
        return; // before minimizeWindow()
    }

    const Uint32 flags = SDL_GetWindowFlags(m_Window);
    m_Minimized = (flags & SDL_WINDOW_MINIMIZED) != 0;
    if (m_Minimized) {
        return;
    }

    int x, y, width, height;
    SDL_GetWindowPosition(m_Window, &x, &y);
    SDL_GetWindowSize(m_Window, &width, &height);
    m_WindowState = WindowState::State { QRect(x, y, width, height), (flags & m_FullScreenFlag) != 0,
                                         (flags & SDL_WINDOW_MAXIMIZED) != 0, m_Preferences->windowMode, QRect() };
}

void Session::saveWindow()
{
    rememberWindow();
    if (m_WindowState && (m_App.isMonitor || !m_RelaunchArguments.isEmpty())) {
        WindowState::save(m_Computer->uuid, m_App.id, *m_WindowState);
    }
}

// What a stream leaves for the process that continues it in the window of this app
static QString pendingFilesPath(const QString& hostUuid, int appId)
{
    return hostFilePath(hostUuid, QString("files-%1").arg(appId));
}

void Session::startFiles()
{
    m_Files = std::make_unique<FileTransfer>(m_Computer.data(), m_StreamConfig.remoteInputAesKey);

    QFile record(pendingFilesPath(m_Computer->uuid, m_App.id));
    if (record.open(QIODevice::ReadOnly)) {
        const QStringList pending = QJsonDocument::fromJson(record.readAll()).toVariant().toStringList();
        record.remove();
        if (Launcher::isContinuedStream()) {
            m_Files->resume(pending);
        }
    }
}

// Before the connection ends: the transfer measures it. Not on the main thread: a slow disk can hold it.
void Session::stopFiles()
{
    if (!m_Files) {
        return; // the stream never started: what an earlier one left stays for the next try
    }
    if (!m_RelaunchArguments.isEmpty()) {
        QFile record(pendingFilesPath(m_Computer->uuid, m_RelaunchAppId));
        if (record.open(QIODevice::WriteOnly)) { // even if empty, over what a failed launch may have left
            record.write(QJsonDocument(QJsonArray::fromStringList(m_Files->finish())).toJson(QJsonDocument::Compact));
        }
    }
    m_Files.reset();
}

// Called on each pass of the event loop
void Session::showFilesStatus()
{
    const FileTransfer::Status status = m_Files->status();
    const Uint32 now = SDL_GetTicks();
    if (status.changes != m_FilesChanges) {
        if (status.busy && !m_FilesText.isEmpty() && now - m_FilesChangeTicks < FILES_PROGRESS_INTERVAL_MS) {
            return;
        }
        m_FilesChanges = status.changes;
        m_FilesChangeTicks = now;
        m_FilesText = status.text.toUtf8();
    }
    else if (!m_FilesText.isEmpty() && !status.busy && now - m_FilesChangeTicks >= FILES_NOTICE_MS) {
        m_FilesText.clear();
    }
    else {
        return;
    }

    if (!m_MenuOpen) {
        refreshStatusOverlay();
    }
}

// What the status overlay can show of this text, which it would cut off at the window's edge
static QByteArray fitted(SDL_Window* window, const QString& text)
{
    // OverlayManager: each letter of its font, at the size of the status overlay, takes 22 pixels, the outline 8 more,
    // and beyond 1024 pixels it wraps lines itself and leaves out the outline
    int width, height;
    SDL_GetWindowSize(window, &width, &height);
    return StreamMenu::wrapped(text, (qMin(width, 1024) - 8) / 22).toUtf8();
}

bool Session::handleMenuEvent(const SDL_Event& event)
{
    if (event.type == SDL_DROPFILE) {
        m_Files->send({ QString::fromUtf8(event.drop.file) });
        SDL_free(event.drop.file);
        return true;
    }

    if (event.type == SDL_WINDOWEVENT) {
        rememberWindow();
        if (event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED && !m_MenuOpen) {
            refreshStatusOverlay(); // its lines may break elsewhere now
        }
    }

    const FileTransfer::Status files = m_Files->status();
    m_Menu->setFiles(files.available, files.busy);

    // The event only makes an open menu show the new state, and wakes updateMicrophone()
    const bool microphoneEvent = event.type == SDL_USEREVENT && event.user.code == SDL_CODE_MICROPHONE;
    StreamMenu::Result result = m_Menu->handleEvent(event);
    if (m_Microphone) {
        // After the event, which was a choice between the items last drawn
        m_Menu->setMicrophone(m_Microphone->state());
    }
    bool open = m_Menu->isOpen();

    if (open) {
        if (!m_MenuOpen || m_MenuNotice) {
            m_InputHandler->raiseAllKeys();
        }
        m_MenuOpen = true;
        m_MenuNotice = false;

        QByteArray text = fitted(m_Window, m_Menu->text() + microphoneLine());
        bool changed = text != m_OverlayManager.getOverlayText(Overlay::OverlayStatusUpdate);
        if (changed) {
            m_OverlayManager.updateOverlayText(Overlay::OverlayStatusUpdate, text.constData());
        }
        m_OverlayManager.setOverlayState(Overlay::OverlayStatusUpdate, true);
        if (changed) {
            redrawOverlay();
        }
    }
    else if (m_MenuOpen && (!m_MenuNotice || microphoneEvent || event.type == SDL_MOUSEBUTTONDOWN ||
                            (event.type == SDL_KEYDOWN && !event.key.repeat))) {
        m_MenuOpen = false;
        m_MenuNotice = false;
        refreshStatusOverlay();
    }

    switch (result.action) {
    case StreamMenu::Action::None:
        break;
    case StreamMenu::Action::SwitchMonitor:
        for (const NvApp& app : std::as_const(m_Monitors)) {
            if (app.name == result.monitor) {
                // Another try at the quality that the user chose, if the network made us lower it
                relaunch(app, fullBitrateKbps() > 0 ? fullBitrateKbps() : m_Preferences->bitrateKbps);
                break;
            }
        }
        break;
    case StreamMenu::Action::SetBitrate:
        relaunch(m_App, result.bitrateKbps);
        break;
    case StreamMenu::Action::SetMicrophone:
        m_Microphone->setWanted(result.microphoneOn);
        break;
    case StreamMenu::Action::SendFiles:
        m_Files->sendCopied();
        break;
    case StreamMenu::Action::SaveFiles:
        m_Files->save();
        break;
    case StreamMenu::Action::CancelFiles:
        m_Files->cancel();
        break;
    case StreamMenu::Action::CtrlAltDel: {
        NvHTTP http(m_Computer.data());
        // The answer may come after the end of this session
        CtrlAltDel::send(http.m_BaseUrlHttps, NvHTTP::getSslConfig(http.serverCert()), http.serverCert(),
                         QByteArray(m_StreamConfig.remoteInputAesKey, sizeof(m_StreamConfig.remoteInputAesKey)),
                         [failed = m_CtrlAltDelFailed]() { *failed = true; });
        break;
    }
    case StreamMenu::Action::Quit:
        pushQuitEvent();
        break;
    }

    return result.consumed || microphoneEvent;
}

// Added to what covers the indicator
QString Session::microphoneLine() const
{
    return m_Microphone && m_Microphone->state() == MicrophoneData::State::On ? "\n" + StreamText::tr("Microphone on") : QString();
}

// What names an app on the command line: the title of a monitor changes, its id doesn't
static QString appArgument(const NvApp& app)
{
    return app.isMonitor ? QString::number(app.id) : app.name;
}

void Session::relaunch(const NvApp& app, int bitrateKbps)
{
    if (app.id != m_App.id && !HostLock(m_Computer->uuid, HostLock::Purpose::Window, app.id).tryLock()) {
        // Stays until the next key or click.
        // shortcut: a resize meanwhile does not break its lines again; keep its text if notices ever stay longer.
        m_MenuOpen = true;
        m_MenuNotice = true;
        m_OverlayManager.updateOverlayText(Overlay::OverlayStatusUpdate,
                                           fitted(m_Window, StreamText::tr("This monitor is already open in another window") + microphoneLine()).constData());
        m_OverlayManager.setOverlayState(Overlay::OverlayStatusUpdate, true);
        return;
    }

    // A window that showed something else lacks the options of a monitor window
    QStringList newOptions;
    if (app.isMonitor && !m_App.isMonitor) {
        newOptions = Launcher::monitorOptions(m_Preferences->windowMode == StreamingPreferences::WM_FULLSCREEN);
    }
    m_RelaunchArguments = StreamMenu::relaunchArguments(QCoreApplication::arguments().mid(1), m_Computer->uuid,
                                                        appArgument(app), bitrateKbps, newOptions);
    m_RelaunchAppId = app.id;
    if (m_NoVideo) {
        // Keeps trying as after a loss, and doesn't wake a host that was put to sleep
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        m_ReconnectAttempt = Reconnect::Attempt { now + Reconnect::WINDOW_MS, now }.encode();
    }
    pushQuitEvent();
}

void Session::pushQuitEvent()
{
    SDL_Event event;
    event.type = SDL_QUIT;
    event.quit.timestamp = SDL_GetTicks();
    SDL_PushEvent(&event);
}

void Session::finishHooks()
{
    Updater::markStreaming(Launcher::isLaunchedProcess());
    m_AudioTurn.reset();
    m_LaunchLock.reset();
    m_WindowLock.reset();

    if (m_AttemptTicks != 0) {
        const Uint32 firstFrame = m_FirstFrameTicks;
        if (firstFrame != 0) {
            m_Attempt.firstFrameMs = firstFrame - m_AttemptTicks;
        }
        // An interruption shows only once the request in progress returns, so its duration tells nothing.
        // shortcut: closing the app while it connects records nothing, as exec() never runs; upgrade by recording at quit.
        const auto attempt = NetworkReport::finished(m_Attempt, m_Interrupted ? 0 : SDL_GetTicks() - m_AttemptTicks);
        if (attempt && !NetworkReport::add(NetworkReport::filePath(), *attempt)) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Unable to write the network report");
        }
    }

    if (!m_RelaunchArguments.isEmpty()) {
        // After releasing the locks, which the new process needs. Queued to the main thread because it
        // stops running events once the user closes the app, and then nothing may open.
        QMetaObject::invokeMethod(this, [this]() {
            if (m_MicrophoneCutOff) {
                qputenv(MICROPHONE_VARIABLE, "1");
            }
            if (m_Minimized) {
                qputenv(MINIMIZED_VARIABLE, "1");
            }
            if (m_GamepadTold) {
                qputenv(GAMEPAD_TOLD_VARIABLE, "1");
            }
            if (!m_Interrupted && !Launcher::start(m_RelaunchArguments, m_ReconnectAttempt, true)) {
                emit displayLaunchError(tr("Unable to reopen the stream."));
            }
            qunsetenv(MICROPHONE_VARIABLE);
            qunsetenv(MINIMIZED_VARIABLE);
            qunsetenv(GAMEPAD_TOLD_VARIABLE);
            emit sessionFinished(m_PortTestResults);
        }, Qt::QueuedConnection);
    }
}

// Called on the decoder's thread
void Session::notifyFrameReceived()
{
    const Uint32 now = qMax<Uint32>(1, SDL_GetTicks());
    if (m_FirstFrameTicks == 0) {
        m_FirstFrameTicks = now;
    }
    m_LastFrameTicks = now;
}

// Called in a non-main thread, after startConnectionAsync()
void Session::launchFinished()
{
    m_LaunchLock.reset();

    if (m_AsyncConnectionSuccess) {
        m_ConnectedTicks = SDL_GetTicks();

        // Connecting a UDP socket only selects the route
        QUdpSocket socket;
        socket.setProxy(QNetworkProxy::NoProxy);
        socket.connectToHost(m_Computer->activeAddress.address(), m_Computer->activeAddress.port());
        if (socket.waitForConnected(1000)) {
            m_LocalAddress = socket.localAddress();
            m_HostAddress = socket.peerAddress();
        }
    }
}

int Session::launchTimeLimit() const
{
    const auto& attempt = Reconnect::currentAttempt();
    return attempt ? attempt->timeLeft(QDateTime::currentMSecsSinceEpoch()) : INT_MAX;
}

// Called in the thread of startConnectionAsync() and later, once that ended, in the main one
void Session::attemptFailed(const QString& stage, int error)
{
    // The user's request to stop also ends in an error
    if (!m_Interrupted && m_FirstFrameTicks == 0) {
        m_Attempt.fail(stage, error);
    }
}

// Called in the thread of startConnectionAsync(). True if the user needs no message about the failure.
bool Session::retryLaunch()
{
    if (m_Interrupted) {
        return false;
    }

    const auto retry = Reconnect::afterFailedLaunch(Reconnect::currentAttempt(), QDateTime::currentMSecsSinceEpoch());
    if (retry) {
        reconnect(*retry);
    }
    return retry.has_value();
}

// lostTicks: when it was lost, which the event loop may see much later. It only records the loss:
// checkConnection(), which runs next, knows whether the user quit first.
bool Session::connectionLost(int errorCode, Uint32 lostTicks)
{
    attemptFailed("waiting for video", errorCode);

    // Read before the current time, or the difference could wrap
    const QList<quint32> signsOfLife { m_LastFrameTicks, m_LastAudioTicks, m_ConnectedTicks };
    const quint32 now = SDL_GetTicks();
    const quint32 silentMs = Reconnect::silentMs(signsOfLife, now);
    const quint32 delayMs = now - lostTicks;
    // To the port of the control stream, the one whose failure ends a stream
    // To a tunnel it always can, so what counts is how that one ended
    const NvAddress& address = m_Computer->activeAddress;
    const bool canSend = TunnelPath::owns(address.address(), address.port()) ? !TunnelPath::lost(address.address(), address.port()) :
                         m_HostAddress.isNull() || Reconnect::canSend(m_HostAddress, address.port() + 10);
    if (Reconnect::endedByHost(errorCode, silentMs - qMin(silentMs, delayMs), canSend)) {
        return false;
    }

    const auto retry = planReconnect(errorCode);
    if (retry) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Connection lost: %d", errorCode);
        m_TerminationRetry = *retry;
        m_Terminated = true;
    }
    return retry.has_value();
}

std::optional<Reconnect::Retry> Session::planReconnect(int errorCode) const
{
    if (!m_CanReopen) {
        return std::nullopt;
    }

    std::optional<qint64> streamedMs;
    if (m_FirstFrameTicks != 0) {
        streamedMs = m_LastFrameTicks - m_FirstFrameTicks;
    }
    return Reconnect::afterTermination(Reconnect::currentAttempt(), errorCode, streamedMs,
                                       m_Preferences->bitrateKbps, QDateTime::currentMSecsSinceEpoch());
}

// Called on each pass of the event loop. True if the stream must end now, to be opened again.
bool Session::checkConnection()
{
    updateMicrophone();
    showFilesStatus();

    const Uint32 lastFrame = m_LastFrameTicks; // read before the current time, or the difference could wrap
    const Uint32 now = SDL_GetTicks();
    const bool noVideo = m_Terminated || (lastFrame != 0 && now - lastFrame >= Reconnect::NO_VIDEO_AFTER_MS);
    const bool loweredNotice = fullBitrateKbps() > 0 && lastFrame != 0 && now - m_FirstFrameTicks < LOWERED_NOTICE_MS;
    const bool poorNotice = m_PoorConnection;

    if (!m_ClipboardNotice.isEmpty() && now - m_ClipboardNoticeTicks >= FILES_NOTICE_MS) {
        showClipboardNotice(QString());
    }
    if (m_CtrlAltDelFailed->exchange(false)) {
        showClipboardNotice(StreamText::tr("The host did not press Ctrl+Alt+Del"));
    }
    if (!m_AccessChecked && lastFrame != 0) {
        m_AccessChecked = true;
        // Whoever continues a stream was told when it began. Read only now: the app polls the host until its window hides.
        if (!Launcher::isContinuedStream()) {
            QReadLocker lock(&m_Computer->lock);
            m_AccessNotice = StreamMenu::accessNotice(m_Computer->remoteUltraAccess);
        }
        if (!m_AccessNotice.isEmpty() && !m_MenuOpen) {
            refreshStatusOverlay();
        }
    }
    else if (!m_AccessNotice.isEmpty() && now - m_FirstFrameTicks >= ACCESS_NOTICE_MS) {
        m_AccessNotice.clear();
        if (!m_MenuOpen) {
            refreshStatusOverlay();
        }
    }
    if (m_GamepadAdded && lastFrame != 0) {
        m_GamepadAdded = false;
        if (!m_GamepadTold) {
            {
                // shortcut: from before the stream, so wrong if the driver was installed since. Ask the host again if that bothers people.
                QReadLocker lock(&m_Computer->lock);
                m_GamepadNotice = StreamMenu::gamepadNotice(m_Computer->remoteUltraGamepads, m_Computer->remoteUltraAccess);
            }
            if (!m_GamepadNotice.isEmpty()) {
                m_GamepadTold = true;
                m_GamepadNoticeTicks = now;
                if (!m_MenuOpen) {
                    refreshStatusOverlay();
                }
            }
        }
    }
    else if (!m_GamepadNotice.isEmpty() && now - m_GamepadNoticeTicks >= ACCESS_NOTICE_MS) {
        m_GamepadNotice.clear();
        if (!m_MenuOpen) {
            refreshStatusOverlay();
        }
    }
    if (noVideo != m_NoVideo || loweredNotice != m_LoweredNotice || poorNotice != m_PoorNotice) {
        m_NoVideo = noVideo;
        m_PoorNotice = poorNotice;
        m_LoweredNotice = loweredNotice;
        if (loweredNotice) {
            const QString suffix = " " + tr("(quality lowered: slow network)");
            const QString title = QString::fromUtf8(SDL_GetWindowTitle(m_Window));
            if (!title.endsWith(suffix)) {
                SDL_SetWindowTitle(m_Window, (title + suffix).toUtf8().constData());
            }
        }
        if (!m_MenuOpen) {
            refreshStatusOverlay();
        }
    }
    if (!noVideo) {
        return false;
    }

    std::optional<Reconnect::Retry> retry;
    if (m_Terminated) {
        retry = m_TerminationRetry;
    }
    else if (!m_LocalAddress.isNull() && now - m_LastAddressCheckTicks >= ADDRESS_CHECK_INTERVAL_MS) {
        // Don't wait for the timeout
        m_LastAddressCheckTicks = now;
        if (Reconnect::isAddressGone(m_LocalAddress, QNetworkInterface::allAddresses())) {
            retry = planReconnect(-1);
        }
    }
    // The user's request to quit wins
    if (!retry || Reconnect::isUserInputPending()) {
        return false;
    }

    reconnect(*retry);
    return true;
}

void Session::reconnect(const Reconnect::Retry& retry)
{
    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "Reopening the stream");
    m_RelaunchArguments = StreamMenu::relaunchArguments(QCoreApplication::arguments().mid(1), m_Computer->uuid,
                                                        appArgument(m_App), retry.bitrateKbps);
    m_RelaunchAppId = m_App.id;
    m_ReconnectAttempt = retry.attempt.encode();
}

// The bitrate that the user chose, if reconnecting lowered it. Otherwise 0.
int Session::fullBitrateKbps() const
{
    const auto& attempt = Reconnect::currentAttempt();
    return attempt ? attempt->fullBitrateKbps : 0;
}

void Session::showClipboardNotice(const QString& text)
{
    m_ClipboardNotice = text;
    m_ClipboardNoticeTicks = SDL_GetTicks();
    if (!m_MenuOpen) {
        refreshStatusOverlay();
    }
}

// Called on each pass of the event loop: keeps what the overlay says about the microphone up to date
void Session::updateMicrophone()
{
    if (!m_Microphone) {
        return;
    }

    if (m_MicrophoneCutOff && m_FirstFrameTicks != 0) {
        m_MicrophoneCutOff = false;
        m_Microphone->setNotice(StreamText::tr("The microphone was turned off: the stream opened again"));
    }

    const QString text = m_Microphone->overlayText(SDL_GetTicks());
    if (text != m_MicrophoneText) {
        m_MicrophoneText = text;
        if (!m_MenuOpen) {
            refreshStatusOverlay();
        }
    }
}

void Session::stopMicrophone()
{
    // A host that restarted may have refused it before the loss of the stream was noticed
    if (m_Microphone && (m_Microphone->state() != MicrophoneData::State::Off || (m_NoVideo && !m_MicrophoneText.isEmpty()))) {
        m_MicrophoneCutOff = true;
    }
    m_Microphone.reset();
}

// Makes a change of the overlay or the window visible while no frame does it.
// shortcut: nothing to draw after the decoder was recreated, as a fullscreen toggle does on Windows and
// macOS. Hand the last frame to the new decoder if the blank window bothers people.
void Session::redrawOverlay()
{
    if (m_NoVideo && m_VideoDecoder != nullptr) {
        m_VideoDecoder->redrawLastFrame();
    }
}

// Shows what belongs in the status overlay while the menu is closed
void Session::refreshStatusOverlay()
{
    QStringList lines;
    if (m_NoVideo) {
        // Not "connection lost": a host whose display is off or restarting sends no video either
        lines << StreamText::tr("No video from the host");
    }
    else if (m_LoweredNotice) {
        lines << StreamText::tr("Slow network: quality lowered");
    }
    else if (m_PoorNotice) {
        lines << (m_StreamConfig.bitrate > 5000 ? StreamText::tr("Slow connection to PC\nReduce your bitrate") : StreamText::tr("Poor connection to PC"));
    }
    if (!m_AccessNotice.isEmpty()) {
        lines << m_AccessNotice;
    }
    if (!m_GamepadNotice.isEmpty()) {
        lines << m_GamepadNotice;
    }
    if (!m_MicrophoneText.isEmpty()) {
        lines << m_MicrophoneText;
    }
    if (!m_FilesText.isEmpty()) {
        lines << QString::fromUtf8(m_FilesText);
    }
    if (!m_ClipboardNotice.isEmpty()) {
        lines << m_ClipboardNotice;
    }
    if (m_MouseEmulationRefCount > 0) {
        lines << StreamText::tr("Gamepad mouse mode active\nLong press Start to deactivate");
    }
    if (!lines.isEmpty()) {
        m_OverlayManager.updateOverlayText(Overlay::OverlayStatusUpdate, fitted(m_Window, lines.join('\n')).constData());
        m_OverlayManager.setOverlayState(Overlay::OverlayStatusUpdate, true);
        redrawOverlay();
        return;
    }

    m_OverlayManager.setOverlayState(Overlay::OverlayStatusUpdate, false);
}
