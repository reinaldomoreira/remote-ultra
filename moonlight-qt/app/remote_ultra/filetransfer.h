#pragma once

#include <QElapsedTimer>
#include <QFile>
#include <QLockFile>
#include <QMutex>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QThread>
#include <QTimer>
#include <QUrl>

#include <functional>
#include <memory>
#include <optional>

class NvComputer;

namespace FileRules
{
    constexpr qint64 CHUNK_BYTES = 256 * 1024; // of one request
    constexpr qint64 RESERVED_BYTES = 1024 * 1024 * 1024; // left free on the disk

    // The name to use for a file from the host, or nothing if it is refused.
    std::optional<QString> cleanName(const QString& name);

    // Names a file across connections, for resuming it.
    QByteArray fileId(const QString& name, qint64 size, qint64 modifiedMs);

    bool hasRoom(qint64 availableBytes, qint64 neededBytes);

    // Moves a finished part to its name, or to "name (1)" and so on. Never replaces a file.
    // Returns the name it got, empty on failure.
    QString publish(const QString& partPath, const QString& directory, const QString& name);

    // What fits the font of the overlay, which has no letters beyond ASCII.
    QString displayName(const QString& name);
}

// Leaves the connection to the stream: slows down as soon as the round trip grows.
class FilePacing
{
public:
    // How long to wait before the next chunk. rttMs: 0 if unknown.
    int pauseMs(qint64 bytes, qint64 elapsedMs, quint32 rttMs);

    qint64 bitsPerSecond() const { return m_Rate; }

private:
    qint64 m_Rate = 20 * 1000 * 1000;
    quint32 m_BaselineMs = 0;
};

// Exchanges files with the host over its paired HTTPS server, one request at a time. Lives on its own thread.
class FileWorker : public QObject
{
    Q_OBJECT

public:
    FileWorker(const QUrl& hostUrl, const QSslConfiguration& sslConfig, const QSslCertificate& serverCert,
               const QByteArray& token, const QString& downloads, std::function<quint32()> rttMs);

    void start();
    void send(const QStringList& paths);
    void save(); // the files copied on the host
    void cancel();

    // What is left to do, for resume() in the process that continues the stream.
    QStringList pending() const;
    void resume(const QStringList& pending);

    // Changed only by the tests
    int m_RetryMs = 5000;
    std::function<qint64(const QString& directory)> m_AvailableBytes;

signals:
    void ready(); // the host exchanges files
    void stopped(); // it does not
    void status(const QString& text, bool busy); // not busy: the outcome

private:
    struct Job
    {
        bool upload;
        QString path; // of an upload
        QString name;
        qint64 size = 0;
        qint64 modifiedMs = 0;
        QByteArray id;
        QString offer; // with the index, names a download
        int index = 0;
    };

    void probe();
    void list();
    void listed(const QByteArray& body);
    void next();
    void openUpload();
    void openDownload();
    void upload();
    void uploaded(int status, QNetworkReply* reply, qint64 sent);
    void download();
    void downloaded(int status, const QByteArray& body);
    void finishDownload();
    void done(const QString& name);
    void fail(const QString& reason);
    void refuse(const QString& name, const QString& reason);
    void retry(void (FileWorker::*step)());
    void later(int ms, void (FileWorker::*step)());
    void report(bool waiting = false);
    void closeJob();
    void reset();
    void stop();

    QNetworkRequest request(const QString& query = QString()) const;
    void run(QNetworkReply* reply, qint64 maxBytes, std::function<void(int status, QNetworkReply* reply)> finished);

    QUrl m_Url;
    QSslConfiguration m_SslConfig;
    QSslCertificate m_ServerCert;
    QByteArray m_Token;
    QString m_Downloads;
    std::function<quint32()> m_RttMs;

    QNetworkAccessManager* m_Nam = nullptr;
    QNetworkReply* m_Reply = nullptr; // the one request in flight
    QTimer* m_Timer = nullptr; // for the next step
    void (FileWorker::*m_Step)() = nullptr;
    QElapsedTimer m_RequestTime;
    FilePacing m_Pacing;
    bool m_Ready = false;
    bool m_Stopped = false;

    QList<Job> m_Jobs; // the first one is running if m_Running
    bool m_Running = false;
    bool m_ListWanted = false;
    QList<QByteArray> m_ResumeIds; // of downloads, looked up in the next list
    QFile m_File; // read by an upload, the part of a download
    std::unique_ptr<QLockFile> m_PartLock;
    qint64 m_Offset = -1; // -1: the host has not said where an upload goes on
    bool m_Corrected = false; // the host has just moved the offset

    // Since the last time there was nothing to do
    int m_Sent = 0;
    int m_Saved = 0;
    int m_Refused = 0;
    QString m_LastName;
    QString m_LastProblem;
    QString m_LastStatus;
};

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
    };
    Status status() const;

    void send(const QStringList& paths);
    void sendCopied();
    void save();
    void cancel();
    void resume(const QStringList& pending);
    QStringList pending() const;

private:
    void setText(const QString& text);

    QThread m_Thread;
    FileWorker* m_Worker = nullptr; // null if the host can't have the feature
    mutable QMutex m_Lock;
    Status m_Status;
};
