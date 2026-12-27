#include "keymap.h"
#include "x11keypad.h"

#ifdef Q_OS_WIN32
#include <windows.h>

namespace {
    // For the characters that Windows makes from the next keys
    void holdAltGr(bool down)
    {
        BYTE keys[256];
        if (GetKeyboardState(keys)) {
            keys[VK_CONTROL] = keys[VK_MENU] = keys[VK_RMENU] = down ? 0x80 : 0;
            SetKeyboardState(keys);
        }
    }
}
#endif

const KeyMap::TabModifier KeyMap::k_CommandTab = {SDL_SCANCODE_LGUI, KMOD_LGUI, SDL_SCANCODE_RCTRL, KMOD_RCTRL,
                                                  SDL_SCANCODE_LALT, KMOD_LALT};
const KeyMap::TabModifier KeyMap::k_AltTab = {SDL_SCANCODE_LALT, KMOD_LALT, SDL_SCANCODE_LALT, KMOD_LALT,
                                              SDL_SCANCODE_LGUI, KMOD_LGUI};
const KeyMap::TabModifier KeyMap::k_CtrlTab = {SDL_SCANCODE_LCTRL, KMOD_LCTRL, SDL_SCANCODE_LGUI, KMOD_LGUI,
                                               SDL_SCANCODE_LCTRL, KMOD_LCTRL};

KeyMap::Os KeyMap::clientOs()
{
#if defined(Q_OS_WIN)
    return Os::Windows;
#elif defined(Q_OS_DARWIN)
    return Os::MacOS;
#else
    return Os::Linux;
#endif
}

KeyMap::Os KeyMap::hostOs(const QString& platform)
{
    if (platform == "windows") {
        return Os::Windows;
    }
    if (platform == "macos") {
        return Os::MacOS;
    }
    if (platform == "linux") {
        return Os::Linux;
    }
    return Os::Unknown;
}

KeyMap::KeyMap(Os client, Os host, bool matchShortcuts, bool characters)
    : m_Client(client),
      m_CommandToCtrl(matchShortcuts && client == Os::MacOS && (host == Os::Windows || host == Os::Linux)),
      m_CtrlToCommand(matchShortcuts && client != Os::MacOS && host == Os::MacOS),
      // A Mac's own shortcuts are Cmd too: without it Cmd+C would type a c on a Mac host. Elsewhere the right one is the Win key.
      m_LocalGui(client == Os::MacOS && host == Os::MacOS ? KMOD_NONE : m_CommandToCtrl ? KMOD_RGUI : KMOD_GUI),
      // Linux hosts type text as Ctrl+Shift+U codes, which many apps ignore
      m_Characters(characters && (host == Os::Windows || host == Os::MacOS))
{
    X11Keypad::watch(); // before the gamepads are looked for: SDL2 drops the events that wait
}

KeyMap::~KeyMap()
{
#ifdef Q_OS_WIN32
    if (m_AltGrHeld) {
        holdAltGr(false); // or the next windows of this thread see Ctrl down
    }
#endif
}

bool KeyMap::sendsCharacters() const
{
    return m_Characters;
}

bool KeyMap::acceptsText() const
{
    return m_AcceptsText;
}

void KeyMap::allKeysRaised()
{
    m_TabModifier = nullptr;
}

const KeyMap::TabModifier* KeyMap::tabModifier(Uint16 mod, bool systemKeysCaptured) const
{
    // With a second modifier it is another shortcut
    switch (mod & (KMOD_CTRL | KMOD_ALT | KMOD_GUI | KMOD_MODE)) {
    case KMOD_LGUI:
        return m_CommandToCtrl && systemKeysCaptured ? &k_CommandTab : nullptr;
    case KMOD_LALT:
        return m_CtrlToCommand && systemKeysCaptured ? &k_AltTab : nullptr;
    case KMOD_LCTRL:
        return m_CtrlToCommand ? &k_CtrlTab : nullptr; // browser tabs, which no system keeps for itself
    default:
        return nullptr;
    }
}

bool KeyMap::keepsTabModifier(SDL_Scancode key) const
{
    switch (key) {
    case SDL_SCANCODE_TAB:
    case SDL_SCANCODE_LSHIFT:
    case SDL_SCANCODE_RSHIFT:
        return true;
    case SDL_SCANCODE_ESCAPE:
    case SDL_SCANCODE_LEFT:
    case SDL_SCANCODE_RIGHT:
    case SDL_SCANCODE_UP:
    case SDL_SCANCODE_DOWN:
        // They cancel the switch of windows and move in its list. Browser tabs have none, and Ctrl+arrow is a Mac's own shortcut
        return m_TabModifier != &k_CtrlTab;
    default:
        return false;
    }
}

void KeyMap::changeTabModifier(bool withTab, Uint16 shift, QList<ModifierKey>& modifiers) const
{
    const TabModifier& tab = *m_TabModifier;
    const SDL_Scancode from = withTab ? tab.usual : tab.withTab, to = withTab ? tab.withTab : tab.usual;
    const Uint16 fromMod = withTab ? tab.usualMod : tab.withTabMod, toMod = withTab ? tab.withTabMod : tab.usualMod;

    // Ctrl+Shift and Alt+Shift alone, with no key before one of them goes up, change the keyboard layout on Windows. So
    // with Shift the new modifier goes down first: Ctrl, Alt and Shift together do nothing until a key follows.
    // Without Shift the old one goes up first, because Ctrl and Alt together are AltGr on Windows. Either way Ctrl is up
    // before the Tab, or the list of windows would stay open, and Alt never goes up without a key, which would open a menu.
    // On a Mac no modifier does anything alone.
    if (shift && m_TabModifier == &k_CommandTab) {
        modifiers.append({to, true, (Uint16)(shift | fromMod | toMod)});
        modifiers.append({from, false, (Uint16)(shift | toMod)});
    }
    else {
        modifiers.append({from, false, shift});
        modifiers.append({to, true, (Uint16)(shift | toMod)});
    }
}

void KeyMap::mousePressed(Uint16 mod, QList<ModifierKey>& modifiers)
{
    // With Ctrl held a click is a right click on a Mac. In a list of windows the modifier must stay
    if (m_TabModifier == &k_CtrlTab && (mod & k_CtrlTab.physicalMod)) {
        changeTabModifier(false, mod & KMOD_SHIFT, modifiers);
        m_TabModifier = nullptr;
    }
}

void KeyMap::swapModifiers(const SDL_Keysym& key, bool pressed, bool systemKeysCaptured, QList<ModifierKey>& modifiers)
{
    if (!pressed) {
        return;
    }

    const Uint16 shift = key.mod & KMOD_SHIFT;
    const bool tab = key.scancode == SDL_SCANCODE_TAB;
    if (m_TabModifier) {
        // Not held any more, or pressed anew: its release was never seen here
        const bool held = (key.mod & m_TabModifier->physicalMod) && key.scancode != m_TabModifier->physical;
        if (held && keepsTabModifier(key.scancode)) {
            return;
        }
        if (held) {
            changeTabModifier(false, shift, modifiers);
        }
        else {
            modifiers.append({m_TabModifier->withTab, false, shift});
        }
        m_TabModifier = nullptr;
    }
    if (tab && (m_TabModifier = tabModifier(key.mod, systemKeysCaptured))) {
        changeTabModifier(true, shift, modifiers);
    }
}

bool KeyMap::isPrintable(const SDL_Keysym& key) const
{
    switch (key.scancode) {
    case SDL_SCANCODE_KP_DIVIDE:
    case SDL_SCANCODE_KP_MULTIPLY:
    case SDL_SCANCODE_KP_MINUS:
    case SDL_SCANCODE_KP_PLUS:
    case SDL_SCANCODE_KP_EQUALS:
    case SDL_SCANCODE_KP_COMMA:
    case SDL_SCANCODE_NONUSBACKSLASH:
    case SDL_SCANCODE_INTERNATIONAL1:
    case SDL_SCANCODE_INTERNATIONAL3:
    case SDL_SCANCODE_INTERNATIONAL6:
        return true;
    default:
        break;
    }

    if (key.scancode >= SDL_SCANCODE_KP_1 && key.scancode <= SDL_SCANCODE_KP_PERIOD) {
        // These are navigation keys when they don't type
        const bool numLock = key.mod & KMOD_NUM;
        const bool shift = key.mod & KMOD_SHIFT;
        switch (m_Client) {
        case Os::MacOS:
            return true;
        case Os::Windows:
            return numLock && !shift;
        default:
            return numLock != shift;
        }
    }

    return (key.scancode >= SDL_SCANCODE_A && key.scancode <= SDL_SCANCODE_0) ||
           (key.scancode >= SDL_SCANCODE_SPACE && key.scancode <= SDL_SCANCODE_SLASH);
}

bool KeyMap::translate(SDL_Keysym& key, bool pressed, bool systemKeysCaptured, bool& nonNormalized,
                       QList<ModifierKey>& modifiers)
{
    const SDL_Keysym physical = key;
    swapModifiers(physical, pressed, systemKeysCaptured, modifiers);

    // On a Mac both Option keys compose characters, elsewhere only AltGr does
    const bool shortcut = (physical.mod & (KMOD_CTRL | KMOD_GUI)) ||
                          (m_Client != Os::MacOS && (physical.mod & KMOD_LALT));
    if (pressed) {
        // Not on a release: the rest of a shortcut may still be held, and an Alt code types after Alt is up
        m_AcceptsText = m_Characters && !shortcut;
    }

    const bool gui = key.scancode == SDL_SCANCODE_LGUI || key.scancode == SDL_SCANCODE_RGUI;
    // Capture may end while the host holds the key down. A new press means that the last release was never seen here.
    const bool wasSent = gui && m_HeldGui.remove(key.scancode) && !pressed;

    // Without capture, this computer handles the GUI keys itself
    if (!systemKeysCaptured) {
        if (gui && !wasSent && (m_LocalGui & (key.scancode == SDL_SCANCODE_LGUI ? KMOD_LGUI : KMOD_RGUI))) {
            return false;
        }
        key.mod &= ~m_LocalGui;
    }
    if (gui && pressed) {
        m_HeldGui.insert(key.scancode);
    }

    const Uint16 mod = key.mod;
    if (m_CommandToCtrl) {
        // Right Ctrl, so that it doesn't collide with the Mac's own (left) Ctrl
        if (key.scancode == SDL_SCANCODE_LGUI) {
            key.scancode = SDL_SCANCODE_RCTRL;
        }
        if (mod & KMOD_LGUI) {
            key.mod = (mod & ~KMOD_LGUI) | KMOD_RCTRL;
        }
    }
    else if (m_CtrlToCommand) {
        // Right Ctrl stays, so that terminals keep Ctrl+C
        if (key.scancode == SDL_SCANCODE_LCTRL) {
            key.scancode = SDL_SCANCODE_LGUI;
        }
        else if (key.scancode == SDL_SCANCODE_LGUI || key.scancode == SDL_SCANCODE_RGUI) {
            key.scancode = SDL_SCANCODE_LCTRL;
        }
        key.mod = mod & ~(KMOD_LCTRL | KMOD_GUI);
        if (mod & KMOD_LCTRL) {
            key.mod |= KMOD_LGUI;
        }
        if (mod & KMOD_GUI) {
            key.mod |= KMOD_LCTRL;
        }
    }

    if (m_TabModifier) {
        if (physical.scancode == m_TabModifier->physical) { // a release, or swapModifiers() had ended this
            key.scancode = m_TabModifier->withTab;
            m_TabModifier = nullptr;
        }
        else {
            key.mod = (key.mod & ~m_TabModifier->usualMod) | m_TabModifier->withTabMod;
        }
    }

    if (!m_Characters) {
        return true;
    }

    // Held back, because it already took part in the character. With a key that types nothing, the host gets
    // it as MODIFIER_ALT.
    if (physical.scancode == SDL_SCANCODE_RALT ||
            (m_Client == Os::MacOS && physical.scancode == SDL_SCANCODE_LALT)) {
#ifdef Q_OS_WIN32
        // SDL takes the captured keys away from Windows, which then makes characters without AltGr: 'q' instead of '/'
        if (pressed ? systemKeysCaptured : m_AltGrHeld) {
            m_AltGrHeld = pressed;
            holdAltGr(pressed);
        }
#endif
        return false;
    }
    if (physical.mod & KMOD_MODE) {
        // What Linux reports for AltGr
        key.mod |= KMOD_RALT;
    }

    if (pressed) {
        m_HeldPrintable.remove(physical.scancode);
        if (isPrintable(physical)) {
            SentKey sent = {SDL_SCANCODE_UNKNOWN, false};
            if (shortcut) {
                sent.scancode = physical.scancode;
                if (physical.sym >= SDLK_a && physical.sym <= SDLK_z) {
                    sent.scancode = (SDL_Scancode)(SDL_SCANCODE_A + (physical.sym - SDLK_a));
                    sent.nonNormalized = true;
                }
            }
            m_HeldPrintable.insert(physical.scancode, sent);
        }
    }

    const auto held = m_HeldPrintable.constFind(physical.scancode);
    if (held == m_HeldPrintable.constEnd()) {
        return true;
    }

    const SentKey sent = *held;
    if (!pressed) {
        m_HeldPrintable.erase(held);
    }
    key.scancode = sent.scancode;
    nonNormalized = sent.nonNormalized;
    return sent.scancode != SDL_SCANCODE_UNKNOWN;
}
