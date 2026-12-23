#pragma once

#include "clipboardwindow.h"

#include <QMutex>
#include <QThread>

#include <atomic>
#include <memory>
#include <vector>

class NvComputer;

// SDL user event that asks the stream's event loop to call handleEvent()
#define SDL_CODE_CLIPBOARD 120

// Shares the clipboard with the host while a stream runs. Used on the main thread only: Qt's event loop is
// suspended there during a stream, so what the worker brings arrives as an SDL event.
class ClipboardSync
{
public:
    // Does nothing if not enabled, or where it is unsupported (Linux).
    ClipboardSync(NvComputer* computer, const char* rikey, bool enabled);
    ~ClipboardSync();
    Q_DISABLE_COPY(ClipboardSync)

    void onFocusGained();
    void onFocusLost();
    void handleEvent();

private:
    QThread m_Thread;
    ClipboardWorker* m_Worker = nullptr;
    std::atomic<bool> m_Ready { false };

    // What the worker brought and handleEvent() has not seen yet
    QMutex m_EventsLock;
    std::vector<std::function<void(ClipboardWindow&)>> m_Events;

    std::unique_ptr<ClipboardWindow> m_Window; // null where it does nothing
};
