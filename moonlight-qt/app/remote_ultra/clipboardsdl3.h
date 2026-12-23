#pragma once

#include "clipboardworker.h"

#include <atomic>

union SDL_Event;

// The local clipboard on Linux, through the SDL3 under SDL2: Qt's event loop is suspended during a stream, and
// SDL2 itself has neither images nor the marker and the password hint. Used on the main thread only.
class Sdl3Clipboard
{
public:
    // Whether this session can share its clipboard. Logs why not.
    static bool isSupported();

    // The copied files, among other links. Empty where isSupported() is false.
    static QList<QUrl> urls();

    // onChange: called on any thread when changeCount() may have grown
    explicit Sdl3Clipboard(std::function<void()> onChange);
    ~Sdl3Clipboard();
    Q_DISABLE_COPY(Sdl3Clipboard)

    // Grows when the content changes. Wayland announces the same content again at every focus change.
    qint64 changeCount();

    // What changed last, once. Empty if it must stay here.
    std::optional<ClipboardItem> takeItem();

    // Names the content behind the latest changeCount() for every process of this login: an HMAC, whose key goes
    // away with the login, so that what is kept of it on disk says nothing about the content.
    QByteArray identity() const;

    // Images need their PNG. False if the clipboard keeps its old content.
    bool write(const ClipboardItem& item);

private:
    static int onEvent(void* self, SDL_Event* event);

    std::function<void()> m_OnChange;
    std::atomic<bool> m_Dirty { true }; // what was copied before the stream started counts as new
    qint64 m_ChangeCount = 0;
    QByteArray m_Hash;
    std::optional<ClipboardItem> m_Item;
};
