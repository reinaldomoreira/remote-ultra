#pragma once

#include <QHash>
#include <QList>
#include <QSet>
#include <QString>

#include "SDL_compat.h"

// Adapts the keys of this computer to those of the host: which modifier makes the shortcuts, and whether
// printable keys travel as positions or as the characters they type here.
class KeyMap
{
public:
    enum class Os {
        Unknown, // a stock host: its keys are left alone
        Windows,
        MacOS,
        Linux,
    };

    struct ModifierKey
    {
        SDL_Scancode scancode;
        bool pressed;
        Uint16 mod;
    };

    static Os clientOs();
    // platform: the RemoteUltraPlatform element of the host's serverinfo
    static Os hostOs(const QString& platform);

    KeyMap(Os client, Os host, bool matchShortcuts, bool characters);
    ~KeyMap();

    // Rewrites the key to the one the host must get. Returns false when nothing must be sent.
    // nonNormalized: set when the key is the printed letter instead of a position.
    // modifiers: what the host must get before the key, also when this returns false.
    // Must see every key event in order, because a release repeats what its press sent.
    bool translate(SDL_Keysym& key, bool pressed, bool systemKeysCaptured, bool& nonNormalized,
                   QList<ModifierKey>& modifiers);

    // A mouse button goes down. mod: the modifiers held here; modifiers: what the host must get before the button.
    void mousePressed(Uint16 mod, QList<ModifierKey>& modifiers);

    // The host was told that every key is up.
    void allKeysRaised();

    // Whether printable keys travel as text, so SDL text input must be on.
    bool sendsCharacters() const;
    // Whether text that arrives now was typed, rather than being a side effect of a shortcut.
    bool acceptsText() const;

private:
    struct SentKey
    {
        SDL_Scancode scancode; // SDL_SCANCODE_UNKNOWN: nothing was sent
        bool nonNormalized;
    };

    // A modifier that is another one with Tab than with the other keys
    struct TabModifier
    {
        SDL_Scancode physical;
        Uint16 physicalMod;
        SDL_Scancode usual; // on the host
        Uint16 usualMod;
        SDL_Scancode withTab; // on the host
        Uint16 withTabMod;
    };
    static const TabModifier k_CommandTab, k_AltTab, k_CtrlTab;

    bool keepsTabModifier(SDL_Scancode key) const;
    const TabModifier* tabModifier(Uint16 mod, bool systemKeysCaptured) const;
    void changeTabModifier(bool withTab, Uint16 shift, QList<ModifierKey>& modifiers) const;
    void swapModifiers(const SDL_Keysym& key, bool pressed, bool systemKeysCaptured, QList<ModifierKey>& modifiers);
    bool isPrintable(const SDL_Keysym& key) const;

    Os m_Client;
    bool m_CommandToCtrl;
    bool m_CtrlToCommand;
    int m_LocalGui; // the GUI keys that need the capture of system keys to reach the host
    bool m_Characters;
    bool m_AcceptsText = false;
    bool m_AltGrHeld = false; // in the keyboard state of this thread, on Windows
    QHash<int, SentKey> m_HeldPrintable;
    QSet<int> m_HeldGui; // sent to the host
    const TabModifier* m_TabModifier = nullptr; // while the host holds its withTab
};
