#pragma once

#include "hostrequest.h"

#include <QElapsedTimer>
#include <QFile>
#include <QLockFile>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QTimer>
#include <QUrl>

#include <functional>
#include <memory>
#include <optional>

namespace FileRules
{
    constexpr qint64 CHUNK_BYTES = 256 * 1024; // at most, of one request
    constexpr qint64 MIN_CHUNK_BYTES = 16 * 1024; // smaller ones tell nothing about the network's speed
    constexpr qint64 RESERVED_BYTES = 1024 * 1024 * 1024; // left free on the disk

    // The name to use for a file from the host, or nothing if it is refused.
    std::optional<QString> cleanName(const QString& name);

    // Where files from the host go. configured: what the system calls the Downloads folder.
    QString downloads(const QString& configured, const QString& home);

    // Names a file across connections, for resuming it.
    QByteArray fileId(const QString& name, qint64 size, qint64 modifiedMs);

    bool hasRoom(qint64 availableBytes, qint64 neededBytes);

    // Moves a finished part to its name, or to "name (1)" and so on. Never replaces a file.
    // Returns the name it got, empty on failure, or nothing while another program has the part open: worth another try.
    std::optional<QString> publish(const QString& partPath, const QString& directory, const QString& name);

    // What fits the overlay, whose font has the letters of the languages of Western Europe
    QString displayName(const QString& name);
}

// Leaves the connection to the stream: slows down as soon as the round trip grows.
class FilePacing
{
public:
    // Before a file starts, while the network is as quiet as it gets.
    void prepare(quint32 rttMs, bool upload = false);

    // How long to wait before the next chunk. rttMs: 0 if unknown, here and above.
    // burstMs: how long the chunk kept the network busy, 0 if unknown or too short to tell.
    // shortcut: always unknown for uploads, which leave in long bursts; measure them if input suffers.
    int pauseMs(qint64 bytes, qint64 elapsedMs, quint32 rttMs, qint64 burstMs = 0);

    // A chunk leaves as one burst, which must stay short next to the stream.
    qint64 chunkBytes() const;

    qint64 bitsPerSecond() const { return m_Rate; }

private:
    static constexpr qint64 FIRST_CHUNK_BYTES = 64 * 1024; // at most, of a download

    void follow(quint32 rttMs); // the shortest round trip
    qint64 chunkMs() const; // how much of the speed goes in one chunk

    qint64 m_Rate = 20 * 1000 * 1000;
    quint32 m_BaselineMs = 0;
    int m_SlowestSettles = 0; // that changed nothing at the minimum speed, since the round trip was last normal
    qint64 m_SettleMs = 0; // left until the round trip shows the last slowdown
    qint64 m_PauseMs = 0; // the last one
    qint64 m_MaxChunk = FIRST_CHUNK_BYTES; // what the stream can wait for, as far as is known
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
    int m_StartDelayMs = HostRequest::START_DELAY_MS;
    int m_RetryMs = 5000;
    int m_ForbiddenKeptMs = 15000; // a stream that the host ended is noticed here within 10 seconds
    std::function<qint64(const QString& directory)> m_AvailableBytes;
    std::function<int()> m_NamePauseMs = []() { return 50; }; // before another try to name a file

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
    void forbidden();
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
    qint64 m_FirstBytes = 0; // of the answer, that came in one piece at m_FirstNs
    qint64 m_FirstNs = 0;
    qint64 m_AnsweredNs = 0;
    FilePacing m_Pacing;
    bool m_Ready = false;
    bool m_Stopped = false;

    QList<Job> m_Jobs; // the first one is running if m_Running
    bool m_Running = false;
    bool m_ListWanted = false;
    bool m_ListAll = false; // save every file of the next list, not only those of m_ResumeIds
    QList<QByteArray> m_ResumeIds; // of downloads, looked up in the next list
    QElapsedTimer m_ForbiddenTime;
    QStringList m_Forbidden; // what was left when the host refused, in case only the stream was ending
    QFile m_File; // read by an upload, the part of a download
    std::unique_ptr<QLockFile> m_PartLock;
    qint64 m_Offset = -1; // -1: the host has not said where an upload goes on
    bool m_Corrected = false; // the host has just moved the offset
    int m_NameTries = 0; // of a finished download
    bool m_MaybeSent = false; // the answer to the end of the file was lost

    // Since the last time there was nothing to do
    int m_Sent = 0;
    int m_Saved = 0;
    int m_Refused = 0;
    QString m_LastName;
    QString m_LastProblem;
    QString m_LastStatus;
};
