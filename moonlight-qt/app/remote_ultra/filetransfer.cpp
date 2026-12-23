#include "filetransfer.h"
#include "clipboardsdl3.h"

#include "backend/nvcomputer.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkProxy>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QStorageInfo>

#include <Limelight.h>

#if defined(Q_OS_WIN32)
#include <windows.h>
#else
#include <stdio.h>
#endif
#if defined(Q_OS_MACOS)
#include <sys/xattr.h>
#endif

#define FILES_HEADER "X-Remote-Ultra-Files"
#define NAME_HEADER "X-Remote-Ultra-File-Name"

#define PART_SUFFIX ".ru-part"
#define PART_DAYS 7

#define REQUEST_TIMEOUT_MS 30000
#define MAX_LIST_BYTES (4 * 1024 * 1024)

#define MIN_BITS_PER_SECOND (2 * 1000 * 1000)
#define MAX_BITS_PER_SECOND (1000 * 1000 * 1000)
#define MAX_RTT_GROWTH_MS 5

std::optional<QString> FileRules::cleanName(const QString& name)
{
    static const QRegularExpression bidi("[\\x{061C}\\x{200E}\\x{200F}\\x{202A}-\\x{202E}\\x{2066}-\\x{2069}]");
    static const QRegularExpression refused("[\\x{00}-\\x{1F}\\x{7F}-\\x{9F}<>:\"|?*]|[. ]$|\\" PART_SUFFIX "$",
                                            QRegularExpression::CaseInsensitiveOption);
    // Windows opens a device for these, whatever the extension
    static const QRegularExpression device("^(CON|PRN|AUX|NUL|CONIN\\$|CONOUT\\$|(COM|LPT)[0-9\\x{B9}\\x{B2}\\x{B3}]) *(\\.|$)",
                                           QRegularExpression::CaseInsensitiveOption);

    QString clean = name;
    clean.remove(bidi);
    clean = clean.mid(qMax(clean.lastIndexOf('/'), clean.lastIndexOf('\\')) + 1);
    if (clean.isEmpty() || clean.toUtf8().size() > 200 || clean.contains(refused) || clean.contains(device)) {
        return std::nullopt;
    }
    return clean;
}

QByteArray FileRules::fileId(const QString& name, qint64 size, qint64 modifiedMs)
{
    const QByteArray key = name.toUtf8() + '\0' + QByteArray::number(size) + '\0' + QByteArray::number(modifiedMs);
    return QCryptographicHash::hash(key, QCryptographicHash::Sha256).toHex();
}

bool FileRules::hasRoom(qint64 availableBytes, qint64 neededBytes)
{
    return availableBytes >= RESERVED_BYTES && neededBytes <= availableBytes - RESERVED_BYTES;
}

QString FileRules::publish(const QString& partPath, const QString& directory, const QString& name)
{
    const QFileInfo info(name);
    const bool hasBase = !info.completeBaseName().isEmpty(); // ".profile" has none
    const QString base = hasBase ? info.completeBaseName() : name;
    const QString extension = hasBase && !info.suffix().isEmpty() ? "." + info.suffix() : QString();

    for (int i = 0; i < 1000; i++) {
        const QString candidate = i == 0 ? name : QString("%1 (%2)%3").arg(base).arg(i).arg(extension);
        const QString path = QDir(directory).filePath(candidate);

        // Reserves the name: fails if anything has it, a link included
        QFile reserved(path);
        if (!reserved.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
            if (QFileInfo::exists(path) || QFileInfo(path).isSymLink()) {
                continue;
            }
            return QString();
        }
        reserved.close();

        // QFile::rename() refuses to replace, even the empty file above
#if defined(Q_OS_WIN32)
        const bool renamed = MoveFileExW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(partPath).utf16()),
                                         reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(path).utf16()),
                                         MOVEFILE_REPLACE_EXISTING);
#else
        const bool renamed = ::rename(QFile::encodeName(partPath).constData(), QFile::encodeName(path).constData()) == 0;
#endif
        if (!renamed) {
            reserved.remove();
            return QString();
        }
        return candidate;
    }
    return QString();
}

QString FileRules::displayName(const QString& name)
{
    QString text = name;
    for (QChar& c : text) {
        if (c < QChar(' ') || c > QChar('~')) {
            c = '?';
        }
    }
    return text.size() <= 32 ? text : text.left(18) + "..." + text.right(11);
}

int FilePacing::pauseMs(qint64 bytes, qint64 elapsedMs, quint32 rttMs)
{
    if (rttMs != 0 && (m_BaselineMs == 0 || rttMs < m_BaselineMs)) {
        m_BaselineMs = rttMs;
    }

    if (rttMs > m_BaselineMs + MAX_RTT_GROWTH_MS) {
        if (m_Rate == MIN_BITS_PER_SECOND) {
            m_BaselineMs = rttMs; // not because of us: the network itself became slower
        }
        m_Rate = qMax<qint64>(MIN_BITS_PER_SECOND, m_Rate / 2);
    }
    else {
        m_Rate = qMin<qint64>(MAX_BITS_PER_SECOND, m_Rate + m_Rate / 10);
    }
    return int(qMax<qint64>(0, bytes * 8 * 1000 / m_Rate - elapsedMs));
}

static bool isId(const QByteArray& id)
{
    static const QRegularExpression pattern("\\A[0-9a-f]{64}\\z");
    return pattern.match(QString::fromLatin1(id)).hasMatch();
}

// So that the system warns before the file is opened. A disk that can't keep the mark still gets the file.
static void markOrigin(const QString& path)
{
#if defined(Q_OS_WIN32)
    const QString stream = QDir::toNativeSeparators(path) + ":Zone.Identifier";
    const HANDLE file = CreateFileW(reinterpret_cast<LPCWSTR>(stream.utf16()), GENERIC_WRITE, 0, nullptr,
                                    CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        qWarning() << "Failed to mark a file as coming from another computer:" << GetLastError();
        return;
    }
    static const char mark[] = "[ZoneTransfer]\r\nZoneId=3\r\n";
    DWORD written;
    WriteFile(file, mark, sizeof(mark) - 1, &written, nullptr);
    CloseHandle(file);
#elif defined(Q_OS_MACOS)
    const QByteArray mark = "0081;" + QByteArray::number(QDateTime::currentSecsSinceEpoch(), 16) + ";Moonlight;";
    if (setxattr(QFile::encodeName(path).constData(), "com.apple.quarantine", mark.constData(), size_t(mark.size()),
                 0, XATTR_NOFOLLOW) != 0) {
        qWarning() << "Failed to mark a file as coming from another computer";
    }
#else
    Q_UNUSED(path);
#endif
}

static void removeOldParts(const QString& directory)
{
    static const QRegularExpression part("\\A\\.[0-9a-f]{64}\\" PART_SUFFIX "(\\.lock)?\\z");
    const QDateTime limit = QDateTime::currentDateTime().addDays(-PART_DAYS);
    const auto files = QDir(directory).entryInfoList({ "*" PART_SUFFIX "*" }, QDir::Files | QDir::Hidden | QDir::System);
    for (const QFileInfo& file : files) {
        if (part.match(file.fileName()).hasMatch() && file.lastModified() < limit) {
            QFile::remove(file.filePath());
        }
    }
}

FileWorker::FileWorker(const QUrl& hostUrl, const QSslConfiguration& sslConfig, const QSslCertificate& serverCert,
                       const QByteArray& token, const QString& downloads, std::function<quint32()> rttMs) :
    m_AvailableBytes([](const QString& directory) { return QStorageInfo(directory).bytesAvailable(); }),
    m_Url(hostUrl),
    m_SslConfig(sslConfig),
    m_ServerCert(serverCert),
    m_Token(token),
    m_Downloads(downloads),
    m_RttMs(std::move(rttMs))
{
    m_Url.setPath("/remote-ultra/files");
}

void FileWorker::start()
{
    // Created here to belong to the worker thread
    m_Nam = new QNetworkAccessManager(this);
    m_Nam->setProxy(QNetworkProxy::NoProxy);
    m_Timer = new QTimer(this);
    m_Timer->setSingleShot(true);
    connect(m_Timer, &QTimer::timeout, this, [this]() { (this->*m_Step)(); });

    // Same check as ClipboardWorker: only the certificate pinned when pairing is accepted
    connect(m_Nam, &QNetworkAccessManager::sslErrors, this, [this](QNetworkReply* reply, const QList<QSslError>& errors) {
        for (const QSslError& error : errors) {
            if (error.certificate() != m_ServerCert) {
                return;
            }
        }
        reply->ignoreSslErrors(errors);
    });
    // A certificate from a public CA raises no error above. Nothing has been sent yet at this point.
    connect(m_Nam, &QNetworkAccessManager::encrypted, this, [this](QNetworkReply* reply) {
        if (reply->sslConfiguration().peerCertificate() != m_ServerCert) {
            stop();
        }
    });

    probe();
}

// Asks for a file that no offer has: any answer with our header tells that the host exchanges files
void FileWorker::probe()
{
    run(m_Nam->get(request("offer=0&index=0&offset=0")), FileRules::CHUNK_BYTES, [this](int status, QNetworkReply*) {
        if (status == 0) {
            later(m_RetryMs, &FileWorker::probe);
            return;
        }
        m_Ready = true;
        emit ready();
        next();
    });
}

void FileWorker::send(const QStringList& paths)
{
    if (m_Stopped) {
        return;
    }

    for (const QString& path : paths) {
        const QFileInfo info(path);
        const auto name = FileRules::cleanName(info.fileName());
        if (info.isDir()) {
            refuse(info.fileName(), "folders can't be sent");
        }
        else if (!info.isFile()) { // a device or a pipe could block forever
            refuse(info.fileName(), "can't be read");
        }
        else if (!name) {
            refuse(info.fileName(), "this name is not allowed");
        }
        else {
            Job job { true, path, *name };
            job.size = info.size();
            job.modifiedMs = info.lastModified().toMSecsSinceEpoch();
            job.id = FileRules::fileId(job.name, job.size, job.modifiedMs);
            m_Jobs.append(job);
        }
    }
    next();
}

void FileWorker::save()
{
    if (!m_Stopped) {
        m_ListWanted = true;
        next();
    }
}

void FileWorker::cancel()
{
    if (m_Jobs.isEmpty() && !m_ListWanted) {
        return;
    }

    const bool saving = m_Running && !m_Jobs.first().upload;
    const QString part = m_File.fileName();
    reset();
    if (saving && !part.isEmpty()) {
        QFile::remove(part);
    }
    emit status("File transfer cancelled", false);
    if (!m_Ready) {
        probe();
    }
}

QStringList FileWorker::pending() const
{
    QStringList pending;
    for (const Job& job : m_Jobs) {
        pending.append(job.upload ? "send:" + job.path : "save:" + QString::fromLatin1(job.id));
    }
    for (const QByteArray& id : m_ResumeIds) {
        pending.append("save:" + QString::fromLatin1(id));
    }
    return pending;
}

void FileWorker::resume(const QStringList& pending)
{
    QStringList paths;
    for (const QString& item : pending) {
        if (item.startsWith("send:")) {
            paths.append(item.mid(5));
        }
        else if (item.startsWith("save:")) {
            m_ResumeIds.append(item.mid(5).toLatin1());
            m_ListWanted = true;
        }
    }
    send(paths);
}

void FileWorker::list()
{
    run(m_Nam->get(request()), MAX_LIST_BYTES, [this](int status, QNetworkReply* reply) {
        if (status == 0 || status == 403) {
            retry(&FileWorker::list);
            return;
        }
        m_Running = false;
        m_ListWanted = false;
        if (status == 200) {
            listed(reply->readAll());
        }
        else {
            refuse(QString(), status == 501 ? "This host can't offer copied files" : "The host can't read its copied files");
        }
        m_ResumeIds.clear();
        next();
    });
}

void FileWorker::listed(const QByteArray& body)
{
    const QJsonObject list = QJsonDocument::fromJson(body).object();
    const QString offer = list["offer"].toString();
    const QJsonArray files = list["files"].toArray();
    const bool resuming = !m_ResumeIds.isEmpty();

    for (int i = 0; i < files.size(); i++) {
        const QJsonObject file = files[i].toObject();
        const QString name = file["name"].toString();
        const auto clean = FileRules::cleanName(name);
        const double size = file["size"].toDouble(-1);

        Job job { false, QString(), clean.value_or(QString()) };
        job.id = file["id"].toString().toLatin1();
        job.offer = offer;
        job.index = i;
        if (resuming && !m_ResumeIds.contains(job.id)) {
            continue;
        }
        if (!clean) {
            refuse(name, "this name is not allowed");
        }
        else if (!isId(job.id) || !(size >= 0 && size <= 9007199254740992.0)) { // what a double counts exactly
            refuse(name, "the host answered wrongly");
        }
        else {
            job.size = qint64(size);
            m_Jobs.append(job);
        }
    }

    if (resuming) {
        if (m_Jobs.isEmpty()) {
            refuse(QString(), "The files are no longer copied on the host");
        }
        return;
    }
    if (list["folders"].toInt() > 0) {
        refuse(QString(), "Folders can't be saved, only files");
    }
    else if (files.isEmpty()) {
        refuse(QString(), "No files are copied on the host");
    }
}

// Goes on with the next thing to do, if nothing is running
void FileWorker::next()
{
    if (!m_Ready || m_Stopped || m_Running) {
        return;
    }

    if (m_ListWanted) {
        m_Running = true;
        list();
        return;
    }
    if (!m_Jobs.isEmpty()) {
        m_Running = true;
        m_Jobs.first().upload ? openUpload() : openDownload();
        return;
    }

    // Nothing left: tell how it ended
    const int moved = m_Sent + m_Saved;
    QString text;
    if (moved == 1) {
        text = m_Sent ? "Sent to the host: " + m_LastName : "Saved in Downloads: " + m_LastName;
    }
    else if (moved > 1) {
        text = QString::number(moved) + (m_Saved == 0 ? " files sent to the host" :
                                         m_Sent == 0 ? " files saved in Downloads" : " files transferred");
    }
    if (m_Refused > 0) {
        if (!text.isEmpty()) {
            text += "\n";
        }
        if (m_Refused > 1) {
            text += QString::number(m_Refused) + " problems, the last one:\n";
        }
        text += m_LastProblem;
    }
    m_Sent = m_Saved = m_Refused = 0;
    m_LastStatus.clear();
    if (!text.isEmpty()) {
        emit status(text, false);
    }
}

void FileWorker::openUpload()
{
    m_File.setFileName(m_Jobs.first().path);
    if (!m_File.open(QIODevice::ReadOnly)) {
        fail("can't be read");
        return;
    }
    m_Offset = -1;
    m_Corrected = false;
    upload();
}

void FileWorker::upload()
{
    const Job& job = m_Jobs.first();
    report();

    // Parts of two versions must not end up in one file
    const QFileInfo info(job.path);
    if (info.size() != job.size || info.lastModified().toMSecsSinceEpoch() != job.modifiedMs) {
        fail("changed while it was being sent");
        return;
    }

    QByteArray chunk;
    if (m_Offset >= 0) {
        const qint64 wanted = qMin(FileRules::CHUNK_BYTES, job.size - m_Offset);
        chunk = m_File.seek(m_Offset) ? m_File.read(wanted) : QByteArray();
        if (chunk.size() != wanted) {
            fail("can't be read");
            return;
        }
    }

    QNetworkRequest post = request();
    post.setHeader(QNetworkRequest::ContentTypeHeader, "application/octet-stream");
    post.setRawHeader("X-Remote-Ultra-File-Id", job.id);
    post.setRawHeader(NAME_HEADER, QUrl::toPercentEncoding(job.name));
    post.setRawHeader("X-Remote-Ultra-File-Size", QByteArray::number(job.size));
    post.setRawHeader("X-Remote-Ultra-File-Offset", QByteArray::number(qMax<qint64>(0, m_Offset)));
    run(m_Nam->post(post, chunk), FileRules::CHUNK_BYTES, [this, sent = qint64(chunk.size())](int status, QNetworkReply* reply) {
        uploaded(status, reply, sent);
    });
}

void FileWorker::uploaded(int status, QNetworkReply* reply, qint64 sent)
{
    switch (status) {
    case 0:
    case 403:
        m_Offset = -1; // the host may have stored it all the same
        retry(&FileWorker::upload);
        return;
    case 201: {
        const QString name = QUrl::fromPercentEncoding(reply->rawHeader(NAME_HEADER));
        done(name.isEmpty() ? m_Jobs.first().name : name);
        return;
    }
    case 200:
    case 409: {
        const qint64 stored = reply->rawHeader(FILES_HEADER).toLongLong();
        if (stored < 0 || stored > m_Jobs.first().size) {
            fail("the host answered wrongly");
            return;
        }
        const bool expected = status == 200 && (m_Offset < 0 || (sent > 0 && stored == m_Offset + sent));
        m_Offset = stored;
        if (!expected && m_Corrected) {
            retry(&FileWorker::upload); // not at full speed, whatever the two disagree about
            return;
        }
        m_Corrected = !expected;
        later(m_Pacing.pauseMs(sent, m_RequestTime.elapsed(), m_RttMs()), &FileWorker::upload);
        return;
    }
    case 400:
        fail("the host doesn't allow this name");
        return;
    case 501:
        fail("nobody is signed in on the host");
        return;
    case 507:
        fail("the host's disk is full");
        return;
    default:
        fail("the host can't save it");
        return;
    }
}

void FileWorker::openDownload()
{
    const Job& job = m_Jobs.first();
    QDir().mkpath(m_Downloads);
    removeOldParts(m_Downloads);

    // Named by us, so the host can't choose which file it continues
    const QByteArray part = QCryptographicHash::hash(m_ServerCert.toDer() + job.id, QCryptographicHash::Sha256).toHex();
    const QString path = QDir(m_Downloads).filePath("." + QString::fromLatin1(part) + PART_SUFFIX);

    // Another window may be saving the same file
    m_PartLock = std::make_unique<QLockFile>(path + ".lock");
    m_PartLock->setStaleLockTime(0);
    if (!m_PartLock->tryLock(0)) {
        fail(m_PartLock->error() == QLockFile::LockFailedError ? "another window is saving it" :
                                                                 "can't write in Downloads");
        return;
    }

    if (QFileInfo(path).isSymLink() || QFileInfo(path).size() > job.size) {
        QFile::remove(path);
    }
    m_File.setFileName(path);
    if (!m_File.open(QIODevice::WriteOnly | QIODevice::Append)) {
        fail("can't write in Downloads");
        return;
    }
    markOrigin(path);
    m_Offset = m_File.size();
    download();
}

void FileWorker::download()
{
    const Job& job = m_Jobs.first();
    report();
    if (m_Offset == job.size) {
        finishDownload();
        return;
    }
    if (!FileRules::hasRoom(m_AvailableBytes(m_Downloads), job.size - m_Offset)) {
        fail("not enough disk space");
        return;
    }

    const QString query = QString("offer=%1&index=%2&offset=%3")
            .arg(QString::fromLatin1(QUrl::toPercentEncoding(job.offer))).arg(job.index).arg(m_Offset);
    run(m_Nam->get(request(query)), FileRules::CHUNK_BYTES, [this](int status, QNetworkReply* reply) {
        downloaded(status, reply->readAll());
    });
}

void FileWorker::downloaded(int status, const QByteArray& body)
{
    if (status == 0 || status == 403) {
        retry(&FileWorker::download);
        return;
    }
    if (status != 200) {
        fail(status == 410 ? "it changed or is no longer copied" : "the host can't read it");
        return;
    }
    if (body.isEmpty() || body.size() > m_Jobs.first().size - m_Offset) {
        fail("the host answered wrongly");
        return;
    }
    if (m_File.write(body) != body.size() || !m_File.flush()) {
        m_File.resize(m_Offset);
        fail("can't write in Downloads");
        return;
    }
    m_Offset += body.size();
    later(m_Pacing.pauseMs(body.size(), m_RequestTime.elapsed(), m_RttMs()), &FileWorker::download);
}

void FileWorker::finishDownload()
{
    m_File.close();
    const QString name = FileRules::publish(m_File.fileName(), m_Downloads, m_Jobs.first().name);
    if (name.isEmpty()) {
        fail("can't write in Downloads");
        return;
    }
    done(name);
}

void FileWorker::done(const QString& name)
{
    (m_Jobs.first().upload ? m_Sent : m_Saved)++;
    m_LastName = FileRules::displayName(name);
    closeJob();
    m_Jobs.removeFirst();
    next();
}

void FileWorker::fail(const QString& reason)
{
    refuse(m_Jobs.first().name, reason);
    closeJob();
    m_Jobs.removeFirst();
    next();
}

// name: empty if the reason is not about one file
void FileWorker::refuse(const QString& name, const QString& reason)
{
    m_Refused++;
    m_LastProblem = name.isEmpty() ? reason : FileRules::displayName(name) + ":\n" + reason;
}

void FileWorker::retry(void (FileWorker::*step)())
{
    report(true);
    later(m_RetryMs, step);
}

void FileWorker::later(int ms, void (FileWorker::*step)())
{
    m_Step = step;
    m_Timer->start(ms);
}

void FileWorker::report(bool waiting)
{
    QString text = "Copied files";
    if (!m_Jobs.isEmpty()) {
        const Job& job = m_Jobs.first();
        text = (job.upload ? "Sending " : "Saving ") + FileRules::displayName(job.name);
        if (m_Jobs.size() > 1) {
            text += QString(" (%1 more)").arg(m_Jobs.size() - 1);
        }
        if (!waiting) {
            text += QString("\n%1%").arg(job.size > 0 ? int(qMax<qint64>(0, m_Offset) * 100.0 / job.size) : 0);
        }
    }
    if (waiting) {
        text += "\nWaiting for the host";
    }
    if (text != m_LastStatus) {
        m_LastStatus = text;
        emit status(text, true);
    }
}

void FileWorker::closeJob()
{
    m_File.close();
    m_PartLock.reset();
    m_Running = false;
}

// Forgets everything there is to do
void FileWorker::reset()
{
    if (m_Timer) {
        m_Timer->stop();
    }
    if (m_Reply) {
        QNetworkReply* reply = m_Reply;
        m_Reply = nullptr; // its answer no longer matters
        reply->abort();
    }
    closeJob();
    m_Jobs.clear();
    m_ResumeIds.clear();
    m_ListWanted = false;
    m_Sent = m_Saved = m_Refused = 0;
    m_LastStatus.clear();
}

void FileWorker::stop()
{
    if (m_Stopped) {
        return;
    }
    m_Stopped = true;
    qInfo() << "Host does not exchange files";
    const bool busy = m_Running;
    reset();
    emit stopped();
    if (busy) {
        emit status("The host stopped exchanging files", false);
    }
}

QNetworkRequest FileWorker::request(const QString& query) const
{
    QUrl url(m_Url);
    url.setQuery(query);

    QNetworkRequest request(url);
    request.setSslConfiguration(m_SslConfig);
    request.setRawHeader("X-Remote-Ultra-Session", m_Token);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
    request.setTransferTimeout(REQUEST_TIMEOUT_MS); // restarts while bytes flow
#endif
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
#endif

    // No idle connections, as in ClipboardWorker
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
    request.setAttribute(QNetworkRequest::ConnectionCacheExpiryTimeoutSecondsAttribute, -1);
#elif QT_VERSION >= QT_VERSION_CHECK(6, 3, 0)
    request.setAttribute(QNetworkRequest::ConnectionCacheExpiryTimeoutSecondsAttribute, 0);
#endif
    return request;
}

// finished: gets the HTTP status, or 0 if there was no complete answer. Not called after reset() or stop().
void FileWorker::run(QNetworkReply* reply, qint64 maxBytes, std::function<void(int, QNetworkReply*)> finished)
{
    m_Reply = reply;
    m_RequestTime.start();
    connect(reply, &QNetworkReply::downloadProgress, this, [this, maxBytes](qint64 received, qint64 total) {
        if (qMax(received, total) > maxBytes) {
            stop();
        }
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, finished = std::move(finished)]() {
        reply->deleteLater();
        if (reply != m_Reply) {
            return;
        }
        m_Reply = nullptr;

        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status != 0 && !reply->hasRawHeader(FILES_HEADER)) {
            stop(); // a stock host
            return;
        }
        finished(status == 200 && reply->error() != QNetworkReply::NoError ? 0 : status, reply);
    });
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
    m_Worker = new FileWorker(http.m_BaseUrlHttps, IdentityManager::get()->getSslConfig(), http.serverCert(),
                              ClipboardData::sessionToken(QByteArray(rikey, 16)),
                              QStandardPaths::writableLocation(QStandardPaths::DownloadLocation), streamRttMs);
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
        m_Status = Status();
    });
    QObject::connect(m_Worker, &FileWorker::status, [this](const QString& text, bool busy) {
        QMutexLocker locker(&m_Lock);
        m_Status.text = text;
        m_Status.busy = busy;
    });

    m_Thread.start(QThread::LowPriority);
}

FileTransfer::~FileTransfer()
{
    m_Thread.quit();
    m_Thread.wait();
}

FileTransfer::Status FileTransfer::status() const
{
    QMutexLocker locker(&m_Lock);
    return m_Status;
}

void FileTransfer::send(const QStringList& paths)
{
    if (m_Worker) {
        QMetaObject::invokeMethod(m_Worker, [worker = m_Worker, paths]() { worker->send(paths); }, Qt::QueuedConnection);
    }
}

void FileTransfer::sendCopied()
{
    QStringList paths;
    for (const QUrl& url : copiedUrls()) {
        if (url.isLocalFile()) {
            paths.append(url.toLocalFile());
        }
    }
    if (paths.isEmpty()) {
        QMutexLocker locker(&m_Lock);
        if (!m_Status.busy) {
            m_Status.text = "No files are copied on this computer";
        }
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

QStringList FileTransfer::pending() const
{
    QStringList pending;
    if (m_Worker) {
        QMetaObject::invokeMethod(m_Worker, [worker = m_Worker, &pending]() { pending = worker->pending(); },
                                  Qt::BlockingQueuedConnection);
    }
    return pending;
}
