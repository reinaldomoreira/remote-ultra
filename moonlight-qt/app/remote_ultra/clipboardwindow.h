#pragma once

#include "clipboardworker.h"

#include <functional>

// The system clipboard, replaced by the tests
struct LocalClipboard
{
    std::function<qint64()> changeCount;
    std::function<const QMimeData*()> read; // null if there is nothing that may be read
    std::function<void(QMimeData*)> write;  // takes ownership
};

// Which local content the host already has, as a change count: known to every window that streams from it, open
// now or later. Change counts restart when the user logs in, hence loginSession. Used from any thread.
class SentRecord
{
public:
    SentRecord(const QString& path, const QByteArray& loginSession);

    bool contains(qint64 change) const;
    void set(qint64 change) const;

private:
    QByteArray entry(qint64 change) const;

    QString m_Path;
    QByteArray m_LoginSession;
};

// Decides what one stream window does with the clipboard. Every window hears of the host's items, and the one
// with focus writes and sends. Main thread only.
class ClipboardWindow
{
public:
    ClipboardWindow(LocalClipboard clipboard, SentRecord sent,
                    std::function<void(const ClipboardItem&, qint64 change)> send,
                    std::function<void(quint64 seq)> fetch);

    // See the signals of ClipboardWorker
    void arriving(quint64 seq);
    void received(quint64 seq, const ClipboardItem& item);

    // Call it when the window gains focus, and after the above if it has it.
    // canSend: whether the host is known to share its clipboard.
    void focused(bool canSend);

private:
    // Held until the window has focus: the host must not replace what is pasted into other apps. Dropped if the
    // clipboard has changed since it was announced, by another app or by another window that wrote the item.
    // shortcut: that window may have written the item before this one, which then waits for its focus; tell them
    // apart by a sequence number in the marker if quick copies followed by a change of window get lost.
    struct Pending
    {
        quint64 seq;
        qint64 change;
        std::optional<ClipboardItem> item; // empty until received
    };

    LocalClipboard m_Clipboard;
    SentRecord m_Sent;
    std::function<void(const ClipboardItem&, qint64)> m_Send;
    std::function<void(quint64)> m_Fetch;

    std::optional<Pending> m_Pending;
    quint64 m_LastSeq = 0;
    qint64 m_SeenChange = -1; // what was copied before the stream started counts as new
};
