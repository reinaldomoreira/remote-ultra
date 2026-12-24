#include "filetransfer.h"
#include "clipboardsdl3.h"
#include "streamtext.h"

#include "backend/nvcomputer.h"
#include "utils.h"

#include <QClipboard>
#include <QDir>
#include <QGuiApplication>
#include <QStandardPaths>

#include <Limelight.h>

static QList<QUrl> copiedUrls()
{
#if defined(Q_OS_WIN32) || defined(Q_OS_MACOS)
    const QMimeData* mime = QGuiApplication::clipboard()->mimeData();
    return mime ? mime->urls() : QList<QUrl>();
#else
    return Sdl3Clipboard::urls();
#endif
}

static quint32 streamRttMs()
{
    uint32_t rtt, variance;
    return LiGetEstimatedRttInfo(&rtt, &variance) ? rtt : 0;
}

FileTransfer::FileTransfer(NvComputer* computer, const char* rikey)
{
    if (computer->isNvidiaServerSoftware) {
        return;
    }

    NvHTTP http(computer);
    m_Worker = new FileWorker(http.m_BaseUrlHttps, NvHTTP::getSslConfig(http.serverCert()), http.serverCert(),
                              ClipboardData::sessionToken(QByteArray(rikey, 16)),
                              FileRules::downloads(QStandardPaths::writableLocation(QStandardPaths::DownloadLocation), QDir::homePath()),
                              streamRttMs);
    m_Worker->moveToThread(&m_Thread);
    QObject::connect(&m_Thread, &QThread::started, m_Worker, &FileWorker::start);
    QObject::connect(&m_Thread, &QThread::finished, m_Worker, &QObject::deleteLater);

    // These run on the worker thread
    QObject::connect(m_Worker, &FileWorker::ready, [this]() {
        QMutexLocker locker(&m_Lock);
        m_Status.available = true;
    });
    QObject::connect(m_Worker, &FileWorker::stopped, [this]() {
        QMutexLocker locker(&m_Lock);
        m_Status.available = m_Status.busy = false;
    });
    QObject::connect(m_Worker, &FileWorker::status, [this](const QString& text, bool busy) { setText(text, busy); });

    m_Thread.start(QThread::LowPriority);
}

FileTransfer::~FileTransfer()
{
    // shortcut: a file on a network share that stopped answering holds the end of the stream until the system
    // gives up on it. Let the thread outlive the stream if that happens to people.
    m_Thread.quit();
    m_Thread.wait();
}

FileTransfer::Status FileTransfer::status() const
{
    QMutexLocker locker(&m_Lock);
    return m_Status;
}

void FileTransfer::setText(const QString& text, bool busy)
{
    QMutexLocker locker(&m_Lock);
    m_Status.text = text;
    m_Status.busy = busy;
    m_Status.changes++;
}

void FileTransfer::send(const QStringList& paths)
{
    if (m_Worker) {
        QMetaObject::invokeMethod(m_Worker, [worker = m_Worker, paths]() { worker->send(paths); }, Qt::QueuedConnection);
    }
    else {
        setText(StreamText::tr("This host can't receive files"), false);
    }
}

void FileTransfer::sendCopied()
{
#if !defined(Q_OS_WIN32) && !defined(Q_OS_MACOS)
    if (!Sdl3Clipboard::isSupported()) {
        setText(WMUtils::isRunningDesktopEnvironment() ? StreamText::tr("Can't read copied files here: drop them on the window")
                                                       : StreamText::tr("Can't read copied files here"), status().busy);
        return;
    }
#endif
    QStringList paths;
    for (const QUrl& url : copiedUrls()) {
        if (url.isLocalFile()) {
            paths.append(url.toLocalFile());
        }
    }
    if (paths.isEmpty()) {
        setText(StreamText::tr("No files are copied on this computer"), status().busy);
        return;
    }
    send(paths);
}

void FileTransfer::save()
{
    if (m_Worker) {
        QMetaObject::invokeMethod(m_Worker, [worker = m_Worker]() { worker->save(); }, Qt::QueuedConnection);
    }
}

void FileTransfer::cancel()
{
    if (m_Worker) {
        QMetaObject::invokeMethod(m_Worker, [worker = m_Worker]() { worker->cancel(); }, Qt::QueuedConnection);
    }
}

void FileTransfer::resume(const QStringList& pending)
{
    if (m_Worker) {
        QMetaObject::invokeMethod(m_Worker, [worker = m_Worker, pending]() { worker->resume(pending); }, Qt::QueuedConnection);
    }
}

QStringList FileTransfer::finish()
{
    QStringList pending;
    if (m_Worker) {
        QMetaObject::invokeMethod(m_Worker, [this, &pending]() {
            pending = m_Worker->pending();
            m_Thread.quit(); // here, so that nothing else starts that would have to be waited for
        },
                                  Qt::BlockingQueuedConnection);
    }
    return pending;
}
