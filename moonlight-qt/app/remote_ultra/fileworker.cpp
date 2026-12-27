#include "fileworker.h"
#include "brand.h"
#include "streamtext.h"
#include "backend/nvhttp.h"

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
#include <QStorageInfo>
#include <QTemporaryFile>

#include <cmath>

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
#define IDLE_CONNECTION_S 3 // longer than any pause between two chunks; the host closes after 5
#define MAX_LIST_BYTES (4 * 1024 * 1024)
#define MAX_LISTED_FILES 1000
#define NAME_TRIES 20

#define MIN_BITS_PER_SECOND (2 * 1000 * 1000)
#define MAX_BITS_PER_SECOND (1000 * 1000 * 1000)
#define MAX_RTT_GROWTH_MS 5
#define CHUNK_MS 25 // of the speed, in one chunk
#define SLOWEST_SETTLES 3 // at the minimum speed, until a longer round trip is taken for the network's own
#define SETTLE_MS 1000 // the round trip is an average, which takes about this long to follow a change
#define STREAM_WAIT_MS 2 // that chunks may add to a packet of the stream, on average: well below MAX_RTT_GROWTH_MS

std::optional<QString> FileRules::cleanName(const QString& name)
{
    static const QRegularExpression bidi("[\\x{061C}\\x{200E}\\x{200F}\\x{202A}-\\x{202E}\\x{2066}-\\x{2069}]");
    static const QRegularExpression refused("[\\x{00}-\\x{1F}\\x{7F}-\\x{9F}<>:\"|?*]|[. ]$|\\" PART_SUFFIX "$",
                                            QRegularExpression::CaseInsensitiveOption);
    // Windows opens a device for these, whatever the extension
    static const QRegularExpression device("^(CON|PRN|AUX|NUL|CONIN\\$|CONOUT\\$|(COM|LPT)[0-9\\x{B9}\\x{B2}\\x{B3}]) *(\\.|$)",
                                           QRegularExpression::CaseInsensitiveOption);

    // A regular expression matches nothing in invalid UTF-16, so it would let everything through
    if (QString::fromUtf8(name.toUtf8()) != name) {
        return std::nullopt;
    }

    QString clean = name;
    clean.remove(bidi);
    clean = clean.mid(qMax(clean.lastIndexOf('/'), clean.lastIndexOf('\\')) + 1);
    if (clean.isEmpty() || clean.toUtf8().size() > 200 || clean.contains(refused) || clean.contains(device)) {
        return std::nullopt;
    }
    return clean;
}

QString FileRules::downloads(const QString& configured, const QString& home)
{
    // Linux answers with the home folder when there is no other, where a new file such as .profile would be run
    return configured.isEmpty() || QDir(configured) == QDir(home) ? QDir(home).filePath("Downloads") : configured;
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

std::optional<QString> FileRules::publish(const QString& partPath, const QString& directory, const QString& name)
{
    const QFileInfo info(name);
    const bool hasBase = !info.completeBaseName().isEmpty(); // ".profile" has none
    const QString base = hasBase ? info.completeBaseName() : name;
    const QString extension = hasBase && !info.suffix().isEmpty() ? "." + info.suffix() : QString();

    for (int i = 0; i < 1000; i++) {
        const QString candidate = i == 0 ? name : QString("%1 (%2)%3").arg(base).arg(i).arg(extension);
        const QString path = QDir(directory).filePath(candidate);

#if defined(Q_OS_WIN32)
        // Fails if anything has the name, a link included
        const QString from = QDir::toNativeSeparators(partPath);
        const QString to = QDir::toNativeSeparators(path);
        if (MoveFileExW(reinterpret_cast<LPCWSTR>(from.utf16()), reinterpret_cast<LPCWSTR>(to.utf16()), 0)) {
            return candidate;
        }
        switch (GetLastError()) {
        case ERROR_ALREADY_EXISTS:
        case ERROR_FILE_EXISTS:
            continue;
        case ERROR_SHARING_VIOLATION: // a virus scanner or an indexer reads the part
        case ERROR_LOCK_VIOLATION:
        case ERROR_ACCESS_DENIED:
            return std::nullopt;
        default:
            return QString();
        }
#else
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
        if (::rename(QFile::encodeName(partPath).constData(), QFile::encodeName(path).constData()) != 0) {
            reserved.remove();
            return QString();
        }
        return candidate;
#endif
    }
    return QString();
}

QString FileRules::displayName(const QString& name)
{
    QString text = name.normalized(QString::NormalizationForm_C); // macOS keeps accents apart from their letters
    for (QChar& c : text) {
        const bool latin = c > QChar(0xA0) && c <= QChar(0xFF) && c != QChar::SoftHyphen;
        if ((c < QChar(' ') || c > QChar('~')) && !latin) {
            c = '?';
        }
    }
    return text.size() <= 32 ? text : text.left(18) + "..." + text.right(11);
}

void FilePacing::prepare(quint32 rttMs, bool upload)
{
    follow(rttMs);
    // Small files let it grow without a measurement. An upload never has one, so nothing would tell when to stop growing it.
    m_MaxChunk = upload ? FileRules::CHUNK_BYTES : qMin(m_MaxChunk, FIRST_CHUNK_BYTES);
}

void FilePacing::follow(quint32 rttMs)
{
    if (rttMs != 0 && (m_BaselineMs == 0 || rttMs < m_BaselineMs)) {
        m_BaselineMs = rttMs;
    }
}

int FilePacing::pauseMs(qint64 bytes, qint64 elapsedMs, quint32 rttMs, qint64 burstMs)
{
    follow(rttMs);
    m_SettleMs -= elapsedMs + m_PauseMs;

    if (rttMs > m_BaselineMs + MAX_RTT_GROWTH_MS) {
        // Only once until the round trip can show the effect, or one growth would take the speed down to the minimum
        if (m_SettleMs <= 0) {
            // What remains when the file hardly sends anything is not its doing: another route, or a worse Wi-Fi.
            // Unless even that takes long to pass: then the file still fills the network.
            // shortcut: a host that needs longer than that for a chunk stays slow; measure its share if one does.
            const bool passesQuickly = elapsedMs - rttMs <= chunkMs() / 2;
            if (m_Rate == MIN_BITS_PER_SECOND && passesQuickly && ++m_SlowestSettles == SLOWEST_SETTLES) {
                m_BaselineMs = rttMs;
                m_SlowestSettles = 0;
            }
            if (bytes >= FileRules::MIN_CHUNK_BYTES) {
                m_Rate = qMin(m_Rate, bytes * 8 * 1000 / qMax<qint64>(1, elapsedMs)); // what it reached, not what was allowed
            }
            m_Rate = qMax<qint64>(MIN_BITS_PER_SECOND, m_Rate / 2);
            m_SettleMs = SETTLE_MS;
        }
    }
    else if (rttMs != 0) {
        // A long round trip has fewer chunks to grow with
        m_Rate = qMin<qint64>(MAX_BITS_PER_SECOND, m_Rate + m_Rate / 10 * chunkMs() / CHUNK_MS);
        m_SlowestSettles = 0;
    }
    m_PauseMs = qMax<qint64>(0, bytes * 8 * 1000 / m_Rate - elapsedMs);

    if (rttMs != 0 && bytes >= FileRules::MIN_CHUNK_BYTES) {
        // A packet that comes during a burst waits for half of it: on average burst^2 / (2 * time from chunk to chunk)
        const qint64 fitting = burstMs > 0 ? qint64(bytes * std::sqrt(2.0 * STREAM_WAIT_MS * (elapsedMs + m_PauseMs)) / burstMs) :
                                             m_MaxChunk + m_MaxChunk / 10;
        m_MaxChunk = qMax(FileRules::MIN_CHUNK_BYTES, (3 * m_MaxChunk + qMin(fitting, FileRules::CHUNK_BYTES) + 3) / 4);
    }
    return int(m_PauseMs);
}

// Each chunk waits for the answer to the one before, so a long round trip needs larger ones for the same speed
qint64 FilePacing::chunkMs() const
{
    return qMax<qint64>(CHUNK_MS, m_BaselineMs);
}

qint64 FilePacing::chunkBytes() const
{
    return qMin(m_MaxChunk, m_Rate / 8 * chunkMs() / 1000);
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
    const QByteArray mark = "0081;" + QByteArray::number(QDateTime::currentSecsSinceEpoch(), 16) + ";" + Brand::value("name").toUtf8() + ";";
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
        if (!part.match(file.fileName()).hasMatch() || file.lastModified() >= limit) {
            continue;
        }
        if (file.fileName().endsWith(".lock")) {
            FileLock(file.filePath(), true).tryLock(); // deletes it, unless a window holds it
        }
        else {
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

    later(m_StartDelayMs, &FileWorker::probe);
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
        if (!paths.isEmpty()) {
            emit status(StreamText::tr("This host can't receive files"), false);
        }
        return;
    }
    m_Forbidden.clear();

    for (const QString& path : paths) {
        const QFileInfo info(path);
        const auto name = FileRules::cleanName(info.fileName());
        if (info.isDir()) {
            refuse(info.fileName(), StreamText::tr("folders can't be sent"));
        }
        else if (!info.isFile()) { // a device or a pipe could block forever
            refuse(info.fileName(), StreamText::tr("can't be read"));
        }
        else if (!name) {
            refuse(info.fileName(), StreamText::tr("this name is not allowed"));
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
        m_ListAll = true;
        m_Forbidden.clear();
        next();
    }
}

void FileWorker::cancel()
{
    if (m_Jobs.isEmpty() && !m_ListWanted) {
        return;
    }

    // With the lock the file is a part, closed while it waits for its name. Otherwise it is one of the user's own.
    // The lock is held until the part is gone, or another window could start to save the same file meanwhile.
    auto lock = std::move(m_PartLock);
    const QString part = lock ? m_File.fileName() : QString();
    reset();
    if (!part.isEmpty()) {
        // shortcut: Windows keeps a part that another program has open, until removeOldParts(); try again if that is too long
        QFile::remove(part);
    }
    lock.reset();
    emit status(StreamText::tr("File transfer cancelled"), false);
    if (!m_Ready) {
        probe();
    }
}

// shortcut: m_MaybeSent isn't passed on, so a file whose last answer was lost with the stream arrives twice
QStringList FileWorker::pending() const
{
    QStringList pending;
    if (m_ForbiddenTime.isValid() && m_ForbiddenTime.elapsed() < m_ForbiddenKeptMs) {
        pending = m_Forbidden;
    }
    if (m_ListAll) {
        pending.append("list");
    }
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
        else if (item == "list") {
            m_ListWanted = m_ListAll = true;
        }
        else if (item.startsWith("save:") && !m_ResumeIds.contains(item.mid(5).toLatin1())) {
            m_ResumeIds.append(item.mid(5).toLatin1());
            m_ListWanted = true;
        }
    }
    send(paths);
}

void FileWorker::list()
{
    report();
    run(m_Nam->get(request()), MAX_LIST_BYTES, [this](int status, QNetworkReply* reply) {
        if (status == 0) {
            retry(&FileWorker::list);
            return;
        }
        if (status == 403) {
            forbidden();
            return;
        }
        m_Running = false;
        m_ListWanted = false;
        if (status == 200) {
            listed(reply->readAll());
        }
        else {
            refuse(QString(), status == 501 ? StreamText::tr("This host can't offer copied files") :
                              status == 413 ? StreamText::tr("Too many files are copied on the host") : StreamText::tr("The host can't read its copied files"));
        }
        m_ListAll = false;
        m_ResumeIds.clear();
        next();
    });
}

void FileWorker::listed(const QByteArray& body)
{
    const QJsonObject list = QJsonDocument::fromJson(body).object();
    const QString offer = list["offer"].toString();
    const QJsonArray files = list["files"].toArray();
    QDir().mkpath(m_Downloads);
    removeOldParts(m_Downloads);

    QList<QByteArray> missing = m_ResumeIds;
    if (files.size() > MAX_LISTED_FILES) {
        refuse(QString(), StreamText::tr("Too many files are copied on the host"));
        return;
    }

    for (int i = 0; i < files.size(); i++) {
        const QJsonObject file = files[i].toObject();
        const QString name = file["name"].toString();
        const auto clean = FileRules::cleanName(name);
        const double size = file["size"].toDouble(-1);

        Job job { false, QString(), clean.value_or(QString()) };
        job.id = file["id"].toString().toLatin1();
        job.offer = offer;
        job.index = i;
        if (!m_ListAll && !m_ResumeIds.contains(job.id)) {
            continue;
        }
        missing.removeOne(job.id);
        if (!clean) {
            refuse(name, StreamText::tr("this name is not allowed"));
        }
        else if (!isId(job.id) || !(size >= 0 && size <= 9007199254740992.0)) { // what a double counts exactly
            refuse(name, StreamText::tr("the host answered wrongly"));
        }
        else {
            job.size = qint64(size);
            m_Jobs.append(job);
        }
    }

    if (!missing.isEmpty()) {
        refuse(QString(), StreamText::tr("Some files are no longer copied on the host"));
    }
    else if (!m_ListAll) {
        return;
    }
    else if (list["folders"].toInt() > 0) {
        refuse(QString(), StreamText::tr("Folders can't be saved, only files"));
    }
    else if (files.isEmpty()) {
        refuse(QString(), StreamText::tr("No files are copied on the host"));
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
        m_Pacing.prepare(m_RttMs(), m_Jobs.first().upload);
        m_Jobs.first().upload ? openUpload() : openDownload();
        return;
    }

    // Nothing left: tell how it ended
    const int moved = m_Sent + m_Saved;
    QString text;
    if (moved == 1) {
        text = m_Sent ? StreamText::tr("Sent to the host: %1").arg(m_LastName) : StreamText::tr("Saved in Downloads: %1").arg(m_LastName);
    }
    else if (moved > 1) {
        text = (m_Saved == 0 ? StreamText::tr("%1 files sent to the host") :
                m_Sent == 0 ? StreamText::tr("%1 files saved in Downloads") : StreamText::tr("%1 files transferred")).arg(moved);
    }
    if (m_Refused > 0) {
        if (!text.isEmpty()) {
            text += "\n";
        }
        if (m_Refused > 1) {
            text += StreamText::tr("%1 problems, the last one:").arg(m_Refused) + "\n";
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
        fail(StreamText::tr("can't be read"));
        return;
    }
    m_Offset = -1;
    m_Corrected = false;
    m_MaybeSent = false;
    upload();
}

void FileWorker::upload()
{
    const Job& job = m_Jobs.first();
    report();

    // Parts of two versions must not end up in one file
    const QFileInfo info(job.path);
    if (info.size() != job.size || info.lastModified().toMSecsSinceEpoch() != job.modifiedMs) {
        fail(StreamText::tr("changed while it was being sent"));
        return;
    }

    QByteArray chunk;
    if (m_Offset >= 0) {
        const qint64 wanted = qMin(m_Pacing.chunkBytes(), job.size - m_Offset);
        chunk = m_File.seek(m_Offset) ? m_File.read(wanted) : QByteArray();
        if (chunk.size() != wanted) {
            fail(StreamText::tr("can't be read"));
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
    // The host can have the whole file although we never saw the 201: the answer got lost, or Qt sent the request
    // again by itself. Not for a file of one chunk: whether it arrived can't be told, and sending it twice loses nothing.
    if (status == 0 || status == 409) {
        m_MaybeSent = m_MaybeSent || (m_Offset > 0 && m_Offset + sent == m_Jobs.first().size);
    }

    switch (status) {
    case 0:
        m_Offset = -1; // the host may have stored it all the same
        retry(&FileWorker::upload);
        return;
    case 403:
        forbidden();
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
            fail(StreamText::tr("the host answered wrongly"));
            return;
        }
        if (m_MaybeSent && stored == 0) {
            done(m_Jobs.first().name); // the host had a part, which only the end of the file takes away
            return;
        }
        m_MaybeSent = false;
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
        fail(StreamText::tr("the host doesn't allow this name"));
        return;
    case 501:
        fail(StreamText::tr("nobody is signed in on the host"));
        return;
    case 507:
        fail(StreamText::tr("the host's disk is full"));
        return;
    default:
        fail(StreamText::tr("the host can't save it"));
        return;
    }
}

void FileWorker::openDownload()
{
    const Job& job = m_Jobs.first();
    // Named by us, so the host can't choose which file it continues. One with a certificate from a CA has none pinned
    // and is known by its name.
    const QByteArray host = m_ServerCert.isNull() ? m_Url.host().toUtf8() : m_ServerCert.toDer();
    const QByteArray part = QCryptographicHash::hash(host + job.id, QCryptographicHash::Sha256).toHex();
    const QString path = QDir(m_Downloads).filePath("." + QString::fromLatin1(part) + PART_SUFFIX);

    // Another window may be saving the same file
    m_PartLock = std::make_unique<FileLock>(path + ".lock", true);
    if (!m_PartLock->tryLock()) {
        const bool writable = QTemporaryFile(QDir(m_Downloads).filePath(".ru-test")).open();
        fail(writable ? StreamText::tr("another window is saving it") : StreamText::tr("can't write in Downloads"));
        return;
    }

    if (QFileInfo(path).isSymLink() || QFileInfo(path).size() > job.size) {
        QFile::remove(path);
    }
    m_File.setFileName(path);
    if (!m_File.open(QIODevice::WriteOnly | QIODevice::Append)) {
        fail(StreamText::tr("can't write in Downloads"));
        return;
    }
    markOrigin(path);
    m_Offset = m_File.size();
    m_NameTries = 0;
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
        fail(StreamText::tr("not enough disk space"));
        return;
    }

    const qint64 length = m_Pacing.chunkBytes();
    const QString query = QString("offer=%1&index=%2&offset=%3&length=%4")
            .arg(QString::fromLatin1(QUrl::toPercentEncoding(job.offer))).arg(job.index).arg(m_Offset).arg(length);
    run(m_Nam->get(request(query)), length, [this](int status, QNetworkReply* reply) {
        downloaded(status, reply->readAll());
    });
}

void FileWorker::downloaded(int status, const QByteArray& body)
{
    if (status == 0) {
        retry(&FileWorker::download);
        return;
    }
    if (status == 403) {
        forbidden();
        return;
    }
    if (status != 200) {
        fail(status == 410 ? StreamText::tr("it changed or is no longer copied") : StreamText::tr("the host can't read it"));
        return;
    }
    if (body.isEmpty() || body.size() > m_Jobs.first().size - m_Offset) {
        fail(StreamText::tr("the host answered wrongly"));
        return;
    }
    if (m_File.write(body) != body.size() || !m_File.flush()) {
        m_File.resize(m_Offset);
        fail(StreamText::tr("can't write in Downloads"));
        return;
    }
    m_Offset += body.size();

    // How long the network was busy with the body, from the speed of what followed its first piece, if that is enough to tell
    const qint64 rest = body.size() - m_FirstBytes;
    const qint64 burstMs = rest * 4 >= body.size() ? (m_AnsweredNs - m_FirstNs) * body.size() / rest / 1000000 : 0;
    later(m_Pacing.pauseMs(body.size(), m_RequestTime.elapsed(), m_RttMs(), burstMs), &FileWorker::download);
}

void FileWorker::finishDownload()
{
    m_File.close();
    const auto name = FileRules::publish(m_File.fileName(), m_Downloads, m_Jobs.first().name);
    if (!name && ++m_NameTries < NAME_TRIES) {
        later(m_NamePauseMs(), &FileWorker::finishDownload);
        return;
    }
    if (!name || name->isEmpty()) {
        fail(StreamText::tr("can't write in Downloads")); // the part stays, and saving it again goes on from there
        return;
    }
    done(*name);
}

void FileWorker::done(const QString& name)
{
    (m_Jobs.first().upload ? m_Sent : m_Saved)++;
    m_LastName = FileRules::displayName(name);
    closeJob();
    m_Jobs.removeFirst();
    later(0, &FileWorker::next); // not a call: thousands of files would nest
}

void FileWorker::fail(const QString& reason)
{
    refuse(m_Jobs.first().name, reason);
    closeJob();
    m_Jobs.removeFirst();
    later(0, &FileWorker::next); // not a call: thousands of files would nest
}

// name: empty if the reason is not about one file
void FileWorker::refuse(const QString& name, const QString& reason)
{
    m_Refused++;
    m_LastProblem = name.isEmpty() ? reason : FileRules::displayName(name) + ":\n" + reason;
}

// The user's access was lowered, or the stream is ending and the next one may go on
void FileWorker::forbidden()
{
    const QStringList left = pending();
    reset();
    m_Forbidden = left;
    m_ForbiddenTime.start();
    emit status(StreamText::tr("The host no longer allows file transfer"), false);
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
    QString text = StreamText::tr("Looking for files on the host");
    if (m_File.isOpen()) {
        const Job& job = m_Jobs.first();
        text = (job.upload ? StreamText::tr("Sending %1") : StreamText::tr("Saving %1")).arg(FileRules::displayName(job.name));
        if (m_Jobs.size() > 1) {
            text += " " + StreamText::tr("(%1 more)").arg(m_Jobs.size() - 1);
        }
        if (!waiting) {
            text += QString("\n%1%").arg(job.size > 0 ? int(qMax<qint64>(0, m_Offset) * 100.0 / job.size) : 0);
        }
    }
    if (waiting) {
        text += "\n" + StreamText::tr("Waiting for the host");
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
    m_Forbidden.clear();
    m_ListWanted = m_ListAll = false;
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
    const bool refused = !m_Ready && !m_Jobs.isEmpty();
    reset();
    emit stopped();
    if (refused) {
        emit status(StreamText::tr("This host can't receive files"), false);
    }
    else if (busy) {
        emit status(StreamText::tr("The host stopped exchanging files"), false);
    }
}

QNetworkRequest FileWorker::request(const QString& query) const
{
    QUrl url(m_Url);
    url.setQuery(query);

    return HostRequest::create(url, m_SslConfig, m_Token, REQUEST_TIMEOUT_MS, IDLE_CONNECTION_S);
}

// finished: gets the HTTP status, 0 if there was no complete answer, or 413 if it was too large. Not called after reset() or stop().
void FileWorker::run(QNetworkReply* reply, qint64 maxBytes, std::function<void(int, QNetworkReply*)> finished)
{
    m_Reply = reply;
    m_RequestTime.start();
    m_FirstBytes = m_FirstNs = 0;
    NvHTTP::pinServerCert(reply, m_ServerCert, [this]() { stop(); });
    connect(reply, &QNetworkReply::downloadProgress, this, [this, reply, maxBytes](qint64 received, qint64 total) {
        if (qMax(received, total) > maxBytes && reply == m_Reply) {
            reply->setProperty("tooLarge", true);
            reply->abort();
        }
    });
    connect(reply, &QNetworkReply::readyRead, this, [this, reply]() {
        if (reply == m_Reply && m_FirstBytes == 0) {
            m_FirstBytes = reply->bytesAvailable();
            m_FirstNs = m_RequestTime.nsecsElapsed();
        }
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, finished = std::move(finished)]() {
        reply->deleteLater();
        if (reply != m_Reply) {
            return;
        }
        m_Reply = nullptr;
        m_AnsweredNs = m_RequestTime.nsecsElapsed();

        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status != 0 && !reply->hasRawHeader(FILES_HEADER)) {
            stop(); // a stock host
            return;
        }
        if (reply->property("tooLarge").toBool()) {
            finished(413, reply);
            return;
        }
        finished(status == 200 && reply->error() != QNetworkReply::NoError ? 0 : status, reply);
    });
}
