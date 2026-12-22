// The parts of Session that serve monitor windows and the stream menu.
#include "streaming/session.h"
#include "launcher.h"
#include "utils.h"
#include "windowstate.h"

#include <QCoreApplication>
#include <QReadLocker>

// Longer than a launch takes, so that a stuck process doesn't block the others forever
#define LAUNCH_LOCK_TIMEOUT_MS 60000

// Time for a window of the same monitor that was just closed to end its connection
#define WINDOW_LOCK_TIMEOUT_MS 3000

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
        if (text != m_OverlayManager.getOverlayText(Overlay::OverlayStatusUpdate)) {
            m_OverlayManager.updateOverlayText(Overlay::OverlayStatusUpdate, text.constData());
        }
        m_OverlayManager.setOverlayState(Overlay::OverlayStatusUpdate, true);
    }
    else if (m_MenuOpen) {
        m_MenuOpen = false;
        m_OverlayManager.setOverlayState(Overlay::OverlayStatusUpdate, false);
        if (m_MouseEmulationRefCount > 0) {
            // Show again the message that the menu replaced
            m_MouseEmulationRefCount--;
            notifyMouseEmulationMode(true);
        }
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
        if (!Launcher::start(m_RelaunchArguments)) {
            emit displayLaunchError(tr("Unable to reopen the stream."));
        }
        emit sessionFinished(m_PortTestResults);
    }
}
