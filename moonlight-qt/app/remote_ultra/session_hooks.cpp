// The parts of Session that serve monitor windows, the stream menu and reconnection.
#include "streaming/session.h"
#include "launcher.h"
#include "utils.h"
#include "windowstate.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QNetworkInterface>
#include <QNetworkProxy>
#include <QReadLocker>
#include <QUdpSocket>

#include <algorithm>

// Longer than a launch takes, so that a stuck process doesn't block the others forever
#define LAUNCH_LOCK_TIMEOUT_MS 60000

// Time for a window of the same monitor that was just closed to end its connection
#define WINDOW_LOCK_TIMEOUT_MS 3000

#define ADDRESS_CHECK_INTERVAL_MS 500

void Session::startHooks()
{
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
    m_Menu = std::make_unique<StreamMenu>(names, m_App.isMonitor ? m_App.name : QString(), m_Preferences->bitrateKbps);

    // Other hosts have a single window, which needs no coordination
    if (m_App.isMonitor || !m_Monitors.isEmpty()) {
        m_AudioTurn = std::make_unique<AudioTurn>(m_Computer->uuid);
        m_LaunchLock = std::make_unique<HostLock>(m_Computer->uuid, HostLock::Purpose::Launch);
    }
    if (m_App.isMonitor) {
        m_WindowLock = std::make_unique<HostLock>(m_Computer->uuid, HostLock::Purpose::Window, m_App.id);
    }
}

bool Session::acquireLaunchLocks()
{
    if (m_WindowLock && !m_WindowLock->tryLock(WINDOW_LOCK_TIMEOUT_MS)) {
        emit displayLaunchError(tr("This monitor is already open in another window."));
        return false;
    }
    if (m_LaunchLock && !m_LaunchLock->tryLock(LAUNCH_LOCK_TIMEOUT_MS)) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "Another launch is taking too long; launching anyway");
    }
    return true;
}

bool Session::shouldPlayAudio()
{
    return m_AudioTurn ? m_AudioTurn->shouldPlay(m_AudioMuted) : !m_AudioMuted;
}

void Session::restoreWindow(int& x, int& y, int& width, int& height, Uint32& windowFlags)
{
    if (!m_App.isMonitor) {
        return;
    }

    std::optional<WindowState::State> saved = WindowState::load(m_Computer->uuid, m_App.id);

    // Fullscreen against the user's preference means that windowed mode doesn't work here
    bool windowedWorks = WMUtils::isRunningDesktopEnvironment() &&
            !(m_IsFullScreen && m_Preferences->windowMode == StreamingPreferences::WM_WINDOWED);
    if (saved && windowedWorks) {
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
        windowFlags &= ~SDL_WINDOW_MAXIMIZED;
    }
}

void Session::saveWindow()
{
    Uint32 flags = SDL_GetWindowFlags(m_Window);
    if (!m_App.isMonitor || (flags & SDL_WINDOW_MINIMIZED)) {
        return;
    }

    int x, y, width, height;
    SDL_GetWindowPosition(m_Window, &x, &y);
    SDL_GetWindowSize(m_Window, &width, &height);
    WindowState::save(m_Computer->uuid, m_App.id,
                      { QRect(x, y, width, height), (flags & m_FullScreenFlag) != 0 });
}

bool Session::handleMenuEvent(const SDL_Event& event)
{
    StreamMenu::Result result = m_Menu->handleEvent(event);
    bool open = m_Menu->isOpen();

    if (open) {
        if (!m_MenuOpen) {
            m_InputHandler->raiseAllKeys();
        }
        m_MenuOpen = true;

        QByteArray text = m_Menu->text().toUtf8();
        bool changed = text != m_OverlayManager.getOverlayText(Overlay::OverlayStatusUpdate);
        if (changed) {
            m_OverlayManager.updateOverlayText(Overlay::OverlayStatusUpdate, text.constData());
        }
        m_OverlayManager.setOverlayState(Overlay::OverlayStatusUpdate, true);
        if (changed && m_ConnectionLost && m_VideoDecoder != nullptr) {
            m_VideoDecoder->redrawLastFrame();
        }
    }
    else if (m_MenuOpen) {
        m_MenuOpen = false;
        refreshStatusOverlay();
    }

    switch (result.action) {
    case StreamMenu::Action::None:
        break;
    case StreamMenu::Action::SwitchMonitor:
        relaunch(result.monitor, m_Preferences->bitrateKbps);
        break;
    case StreamMenu::Action::SetBitrate:
        relaunch(m_App.name, result.bitrateKbps);
        break;
    case StreamMenu::Action::Quit:
        pushQuitEvent();
        break;
    }

    // What was pressed before the menu opened must still be released on the host
    return result.consumed &&
            event.type != SDL_MOUSEBUTTONUP &&
            event.type != SDL_CONTROLLERBUTTONUP &&
            event.type != SDL_FINGERUP;
}

void Session::relaunch(const QString& appName, int bitrateKbps)
{
    if (appName != m_App.name) {
        for (const NvApp& app : std::as_const(m_Monitors)) {
            if (app.name == appName &&
                    !HostLock(m_Computer->uuid, HostLock::Purpose::Window, app.id).tryLock()) {
                SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                            "Not switching to a monitor that is open in another window");
                return;
            }
        }
    }

    // A window that showed something else lacks the options of a monitor window
    const QStringList current = appName != m_App.name && !m_App.isMonitor ?
                Launcher::arguments(m_Computer->uuid, appName, m_Preferences->windowMode == StreamingPreferences::WM_FULLSCREEN) :
                QCoreApplication::arguments().mid(1);
    m_RelaunchArguments = StreamMenu::relaunchArguments(current, m_Computer->uuid, appName, bitrateKbps);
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
    m_AudioTurn.reset();
    m_LaunchLock.reset();
    m_WindowLock.reset();

    if (!m_RelaunchArguments.isEmpty()) {
        // After releasing the locks, which the new process needs. Queued to the main thread because it
        // stops running events once the user closes the app, and then nothing may open.
        QMetaObject::invokeMethod(this, [this]() {
            if (!m_Interrupted && !Launcher::start(m_RelaunchArguments, m_ReconnectAttempt)) {
                emit displayLaunchError(tr("Unable to reopen the stream."));
            }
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
        // Connecting a UDP socket only selects the route
        QUdpSocket socket;
        socket.setProxy(QNetworkProxy::NoProxy);
        socket.connectToHost(m_Computer->activeAddress.address(), m_Computer->activeAddress.port());
        if (socket.waitForConnected(1000)) {
            m_LocalAddress = socket.localAddress();
        }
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

// Called in a thread of common-c. It only records the loss: the event loop, which sees it within a second,
// knows whether the user quit first.
bool Session::connectionLost(int errorCode)
{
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
    const Uint32 lastFrame = m_LastFrameTicks; // read before the current time, or the difference could wrap
    const Uint32 now = SDL_GetTicks();
    const bool lost = m_Terminated || (lastFrame != 0 && now - lastFrame >= Reconnect::LOST_AFTER_MS);

    if (lost != m_ConnectionLost) {
        m_ConnectionLost = lost;
        if (!m_MenuOpen) {
            refreshStatusOverlay();
        }
    }
    if (!lost) {
        return false;
    }

    std::optional<Reconnect::Retry> retry;
    if (m_Terminated) {
        retry = m_TerminationRetry;
    }
    else if (!m_LocalAddress.isNull() && now - m_LastAddressCheckTicks >= ADDRESS_CHECK_INTERVAL_MS) {
        // Without its local address this connection can't recover, so don't wait for the timeout
        m_LastAddressCheckTicks = now;
        const QList<QHostAddress> addresses = QNetworkInterface::allAddresses();
        if (std::none_of(addresses.begin(), addresses.end(), [this](const QHostAddress& address) {
                return address.isEqual(m_LocalAddress);
            })) {
            retry = planReconnect(-1);
        }
    }
    if (!retry) {
        return false;
    }

    // What is still queued may be the user's request to quit, which wins
    SDL_PumpEvents();
    if (SDL_HasEvent(SDL_QUIT) || SDL_HasEvent(SDL_KEYDOWN) || SDL_HasEvent(SDL_CONTROLLERBUTTONDOWN)) {
        return false;
    }

    reconnect(*retry);
    return true;
}

void Session::reconnect(const Reconnect::Retry& retry)
{
    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "Reopening the stream");
    m_RelaunchArguments = StreamMenu::relaunchArguments(QCoreApplication::arguments().mid(1), m_Computer->uuid,
                                                        m_App.name, retry.bitrateKbps);
    m_ReconnectAttempt = retry.attempt.encode();
}

// Shows what belongs in the status overlay while the menu is closed
void Session::refreshStatusOverlay()
{
    if (m_ConnectionLost) {
        m_OverlayManager.updateOverlayText(Overlay::OverlayStatusUpdate, "Connection lost, reconnecting");
        m_OverlayManager.setOverlayState(Overlay::OverlayStatusUpdate, true);
        if (m_VideoDecoder != nullptr) {
            m_VideoDecoder->redrawLastFrame();
        }
        return;
    }

    m_OverlayManager.setOverlayState(Overlay::OverlayStatusUpdate, false);
    if (m_MouseEmulationRefCount > 0) {
        // Show again the message that was replaced
        m_MouseEmulationRefCount--;
        notifyMouseEmulationMode(true);
    }
}
