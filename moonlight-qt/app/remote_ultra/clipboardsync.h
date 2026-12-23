#pragma once

#include "clipboardsdl3.h"
#include "clipboardworker.h"

#include <QMutex>
#include <QThread>

#include <atomic>
#include <memory>

class NvComputer;

// SDL user event that asks the stream's event loop to call handleEvent()
#define SDL_CODE_CLIPBOARD 120

// Shares the clipboard with the host while a stream runs. Used on the main thread only: Qt's event loop is
// suspended there during a stream, so what the worker brings arrives as an SDL event.
class ClipboardSync
{
public:
    // Does nothing if not enabled, or where Sdl3Clipboard::isSupported() is false.
    ClipboardSync(NvComputer* computer, const char* rikey, bool enabled);
    ~ClipboardSync();
    Q_DISABLE_COPY(ClipboardSync)

    void onFocusGained();
    void handleEvent();

private:
    qint64 changeCount() const;
    std::optional<ClipboardItem> read();
    void write(const ClipboardItem& item);

#if !defined(Q_OS_WIN32) && !defined(Q_OS_MACOS)
    std::unique_ptr<Sdl3Clipboard> m_Sdl3;
#endif
    QThread m_Thread;
    ClipboardWorker* m_Worker = nullptr;
    std::atomic<bool> m_Ready { false };

    QMutex m_ReceivedLock;
    std::optional<ClipboardItem> m_Received;

    // Held until the stream has focus: the host must not replace what is pasted into other apps. Dropped if
    // something is copied here meanwhile.
    std::optional<ClipboardItem> m_Pending;
    qint64 m_PendingChange = 0;

    qint64 m_SeenChange = -1; // what was copied before the stream started counts as new
};
