#include "menu.h"
#include "streamtext.h"

#include <iterator>

namespace
{
    struct Quality
    {
        const char* name;
        int bitrateKbps;
    };

    constexpr Quality QUALITIES[] = {
        { QT_TRANSLATE_NOOP("StreamText", "Low (10 Mbps)"), 10000 },
        { QT_TRANSLATE_NOOP("StreamText", "Medium (30 Mbps)"), 30000 },
        { QT_TRANSLATE_NOOP("StreamText", "High (80 Mbps)"), 80000 },
    };

    // The options of `stream` (cli/commandlineparser.cpp) that take their value from the next argument
    const QStringList VALUE_OPTIONS {
        "resolution", "fps", "bitrate", "packet-size", "display-mode", "audio-config",
        "capture-system-keys", "video-codec", "video-decoder",
    };

    QString mainItem(StreamMenu::Action action, bool microphoneOff)
    {
        switch (action) {
        case StreamMenu::Action::SwitchMonitor:
            return StreamText::tr("Monitor");
        case StreamMenu::Action::SetBitrate:
            return StreamText::tr("Quality");
        case StreamMenu::Action::SetMicrophone:
            return microphoneOff ? StreamText::tr("Turn microphone on") : StreamText::tr("Turn microphone off");
        case StreamMenu::Action::SendFiles:
            return StreamText::tr("Send copied files");
        case StreamMenu::Action::SaveFiles:
            return StreamText::tr("Save copied files");
        case StreamMenu::Action::CancelFiles:
            return StreamText::tr("Cancel file transfer");
        case StreamMenu::Action::CtrlAltDel:
            return StreamText::tr("Send Ctrl+Alt+Del");
        case StreamMenu::Action::Quit:
            return StreamText::tr("Quit");
        case StreamMenu::Action::None:
            break;
        }
        return QString();
    }

    bool isMenuCombo(const SDL_Keysym& key)
    {
        return (key.mod & KMOD_CTRL) && (key.mod & KMOD_ALT) && (key.mod & KMOD_SHIFT) &&
                (key.sym == SDLK_o || key.scancode == SDL_SCANCODE_O);
    }
}

StreamMenu::StreamMenu(const QStringList& monitors, const QString& currentMonitor, int bitrateKbps,
                       bool canReopen)
    : m_Monitors(monitors),
      m_CurrentMonitor(currentMonitor),
      m_BitrateKbps(bitrateKbps),
      m_CanReopen(canReopen)
{
}

void StreamMenu::setMicrophone(std::optional<MicrophoneData::State> state)
{
    m_Microphone = state;
}

void StreamMenu::setFiles(bool available, bool busy)
{
    if (!isOpen()) {
        m_FilesAvailable = available;
        m_FilesBusy = busy;
    }
}

void StreamMenu::setCtrlAltDel(bool available)
{
    m_CtrlAltDel = available;
}

StreamMenu::Result StreamMenu::handleEvent(const SDL_Event& event)
{
    Result result;

    if (event.type == SDL_KEYDOWN && isMenuCombo(event.key.keysym)) {
        if (!event.key.repeat) {
            open(isOpen() ? Page::Closed : Page::Main);
        }
        result.consumed = true;
        return result;
    }

    // The host and the gamepad code never saw this press, even if the menu closed meanwhile
    if (event.type == SDL_CONTROLLERBUTTONUP &&
            m_SwallowedButtons.remove({ (int)event.cbutton.which, (int)event.cbutton.button })) {
        result.consumed = true;
        return result;
    }

    if (!isOpen()) {
        return result;
    }

    switch (event.type) {
    case SDL_KEYDOWN:
        break;
    case SDL_CONTROLLERBUTTONDOWN:
        m_SwallowedButtons.insert({ (int)event.cbutton.which, (int)event.cbutton.button });
        result.consumed = true;
        return result;
    case SDL_KEYUP:
    case SDL_TEXTEDITING:
    case SDL_TEXTINPUT:
    case SDL_MOUSEMOTION:
    case SDL_MOUSEBUTTONDOWN:
    case SDL_MOUSEWHEEL:
    case SDL_FINGERDOWN:
    case SDL_FINGERMOTION:
        result.consumed = true;
        return result;
    default:
        // Button releases and stick movements must get through: what was held when the menu opened would
        // stay held on the host. Keys are different: the session releases them all when the menu opens.
        return result;
    }

    const int count = items().count();
    switch (event.key.keysym.sym) {
    case SDLK_UP:
        m_Selected = (m_Selected + count - 1) % count;
        break;
    case SDLK_DOWN:
        m_Selected = (m_Selected + 1) % count;
        break;
    case SDLK_RETURN:
    case SDLK_KP_ENTER:
        if (!event.key.repeat) {
            result = choose();
        }
        break;
    case SDLK_ESCAPE:
        if (!event.key.repeat) {
            open(m_Page == Page::Main ? Page::Closed : Page::Main);
        }
        break;
    default:
        break;
    }

    result.consumed = true;
    return result;
}

bool StreamMenu::isOpen() const
{
    return m_Page != Page::Closed;
}

QString StreamMenu::text() const
{
    QStringList lines = items();
    for (int i = 0; i < lines.count(); i++) {
        lines[i] = (i == m_Selected ? "> " : "  ") + lines[i] + (i == currentItem() ? " *" : "");
    }
    return lines.join('\n');
}

QString StreamMenu::wrapped(const QString& text, int columns)
{
    const QString indent = "  ";
    columns = qMax(columns, 8); // a window can be narrower than any word
    QStringList lines;
    for (QString line : text.split('\n')) {
        while (line.size() > columns) {
            const int space = line.lastIndexOf(' ', columns);
            // Not one of the spaces that the line begins with, or nothing would be left of it here
            const bool atSpace = space > indent.size();
            lines << line.left(atSpace ? space : columns);
            line = indent + line.mid(atSpace ? space + 1 : columns);
        }
        lines << line;
    }
    return lines.join('\n');
}

QString StreamMenu::accessNotice(const QString& access)
{
    if (access == "view") {
        return StreamText::tr("View only: your mouse, keyboard and controllers do nothing here.");
    }
    if (access == "gamepad") {
        return StreamText::tr("Controllers only: your mouse and keyboard do nothing here.");
    }
    return QString();
}

QString StreamMenu::gamepadNotice(const QString& gamepads, const QString& access)
{
    if (access == "view") {
        return QString(); // accessNotice() names the controllers too
    }
    if (gamepads == "no-driver") {
        return StreamText::tr("This computer has no gamepad driver. Its owner can install it from the settings page of the host.");
    }
    if (gamepads == "unsupported") {
        return StreamText::tr("Gamepads don't work with a Mac host yet.");
    }
    return QString();
}

QStringList StreamMenu::relaunchArguments(const QStringList& current, const QString& hostUuid,
                                          const QString& app, int bitrateKbps,
                                          const QStringList& newOptions)
{
    QStringList arguments { "stream" };

    // Keep the options and drop the positional arguments: the ones below replace them
    for (int i = 0; i < current.count() && current[i] != "--"; i++) {
        if (!current[i].startsWith('-')) {
            continue;
        }
        arguments << current[i];
        const QString option = current[i].mid(current[i].startsWith("--") ? 2 : 1);
        if (VALUE_OPTIONS.contains(option) && i + 1 < current.count()) {
            arguments << current[++i];
        }
    }

    // The last value of a repeated option wins
    arguments << newOptions;
    if (bitrateKbps > 0) {
        arguments << "--bitrate" << QString::number(bitrateKbps);
    }

    // The host chooses the name, which may look like an option
    return arguments << "--" << hostUuid << app;
}

void StreamMenu::open(Page page)
{
    m_Page = page;
    m_Selected = qMax(0, currentItem());
}

QList<StreamMenu::Action> StreamMenu::mainActions() const
{
    QList<Action> actions;
    if (m_CanReopen && !m_Monitors.isEmpty()) {
        actions << Action::SwitchMonitor;
    }
    if (m_CanReopen) {
        actions << Action::SetBitrate;
    }
    if (m_Microphone) {
        actions << Action::SetMicrophone;
    }
    if (m_FilesAvailable) {
        actions << Action::SendFiles << Action::SaveFiles;
        if (m_FilesBusy) {
            actions << Action::CancelFiles;
        }
    }
    if (m_CtrlAltDel) {
        actions << Action::CtrlAltDel;
    }
    return actions << Action::Quit;
}

QStringList StreamMenu::items() const
{
    QStringList items;

    switch (m_Page) {
    case Page::Closed:
        break;
    case Page::Main:
        for (Action action : mainActions()) {
            items << mainItem(action, m_Microphone == MicrophoneData::State::Off);
        }
        break;
    case Page::Monitor:
        items = m_Monitors;
        break;
    case Page::Quality:
        for (const Quality& quality : QUALITIES) {
            items << StreamText::tr(quality.name);
        }
        break;
    }
    return items;
}

// Index of what the stream uses now, -1 if it is not on the page
int StreamMenu::currentItem() const
{
    if (m_Page == Page::Monitor) {
        return m_Monitors.indexOf(m_CurrentMonitor);
    }
    if (m_Page == Page::Quality) {
        for (int i = 0; i < (int)std::size(QUALITIES); i++) {
            if (QUALITIES[i].bitrateKbps == m_BitrateKbps) {
                return i;
            }
        }
    }
    return -1;
}

StreamMenu::Result StreamMenu::choose()
{
    Result result;

    if (m_Page == Page::Main) {
        const Action action = mainActions()[m_Selected];
        switch (action) {
        case Action::SwitchMonitor:
            open(Page::Monitor);
            return result;
        case Action::SetBitrate:
            open(Page::Quality);
            return result;
        default:
            result.action = action;
            result.microphoneOn = m_Microphone == MicrophoneData::State::Off;
            break;
        }
    }
    else if (m_Selected != currentItem()) { // reconnecting to the same thing would only interrupt the stream
        if (m_Page == Page::Monitor) {
            result.action = Action::SwitchMonitor;
            result.monitor = m_Monitors[m_Selected];
        }
        else {
            result.action = Action::SetBitrate;
            result.bitrateKbps = QUALITIES[m_Selected].bitrateKbps;
        }
    }

    open(Page::Closed);
    return result;
}
