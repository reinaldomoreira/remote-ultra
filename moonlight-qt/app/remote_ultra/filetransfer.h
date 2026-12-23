#pragma once

#include "fileworker.h"

#include <QMutex>
#include <QThread>

class NvComputer;

// File transfer of one stream, used on the main thread. Qt's event loop is suspended there during a stream,
// so the session asks for what changed.
class FileTransfer
{
public:
    FileTransfer(NvComputer* computer, const char* rikey);
    ~FileTransfer();
    Q_DISABLE_COPY(FileTransfer)

    struct Status
    {
        bool available = false; // the host exchanges files
        bool busy = false;
        QString text;
        int changes = 0; // of the text, which can repeat
    };
    Status status() const;

    void send(const QStringList& paths);
    void sendCopied();
    void save();
    void cancel();
    void resume(const QStringList& pending);

    // Ends the thread. Returns what is left to do.
    QStringList finish();

private:
    void setText(const QString& text, bool busy);

    QThread m_Thread;
    FileWorker* m_Worker = nullptr; // null if the host can't have the feature
    mutable QMutex m_Lock;
    Status m_Status;
};
