#include "fakehost.h"
#include "runner.h"

#include "remote_ultra/fileworker.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QUrlQuery>

#include <limits>
#include <memory>

namespace
{
    const QByteArray HEADER = "X-Remote-Ultra-Files: 0\r\n";
    const QByteArray ID(64, 'a');
    const qint64 CHUNK = FilePacing().chunkBytes(); // stays, because the round trip is unknown here

    // The connection ends before the answer does
    const QByteArray LOST = "HTTP/1.1 200 OK\r\n" + HEADER + "Content-Length: 9\r\n\r\n";

    QByteArray header(const FakeHost::Request& request, const QByteArray& name)
    {
        for (const QByteArray& line : request.head.split('\n')) {
            if (line.toLower().startsWith(name.toLower() + ":")) {
                return line.mid(name.size() + 1).trimmed();
            }
        }
        return QByteArray();
    }

    QByteArray stored(const QByteArray& status, qint64 bytes)
    {
        return FakeHost::answer(status, "X-Remote-Ultra-Files: " + QByteArray::number(bytes) + "\r\n");
    }

    void write(const QString& path, const QByteArray& content)
    {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(content), qint64(content.size()));
    }

    QByteArray read(const QString& path)
    {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("(unreadable)");
    }

    // Not a multiple of a chunk, and no two chunks alike
    QByteArray content()
    {
        QByteArray bytes;
        for (int i = 0; bytes.size() < 2 * CHUNK; i++) {
            bytes += QByteArray::number(i) + ' ';
        }
        return bytes + "end";
    }

    // Once the test's reader is gone, a real virus scanner may still have the file for a moment
    [[maybe_unused]] int pauseMs(const QFile& reader)
    {
        return reader.isOpen() ? 0 : 50;
    }

    // A client, and a host that keeps the file it receives and offers others
    struct Transfer
    {
        QTemporaryDir directory;
        FakeHost host;
        QByteArray received;
        int completed = 0;
        int measurements = 0; // of the round trip
        QMap<QString, QByteArray> offered;
        std::function<QByteArray(const FakeHost::Request&)> before; // an answer here comes first
        QList<QPair<QString, bool>> statuses;
        std::unique_ptr<FileWorker> worker;

        Transfer()
        {
            QDir(directory.path()).mkdir("in");
            host.onRequest = [this](const FakeHost::Request& request) {
                const QByteArray answer = before ? before(request) : QByteArray();
                return !answer.isEmpty() ? answer : request.line.startsWith("POST") ? post(request) : get(request);
            };
            startProcess();
        }

        void startProcess()
        {
            worker = std::make_unique<FileWorker>(host.url(), QSslConfiguration(), QSslCertificate(), "token",
                                                  directory.filePath("in"), [this]() { measurements++; return 0; });
            worker->m_StartDelayMs = 0;
            worker->m_RetryMs = 0;
            worker->m_AvailableBytes = [](const QString&) { return 2 * FileRules::RESERVED_BYTES; };
            QObject::connect(worker.get(), &FileWorker::status,
                             [this](const QString& text, bool busy) { statuses.append({ text, busy }); });
        }

        QByteArray post(const FakeHost::Request& request)
        {
            const qint64 size = header(request, "X-Remote-Ultra-File-Size").toLongLong();
            const qint64 offset = header(request, "X-Remote-Ultra-File-Offset").toLongLong();
            if (!request.body.isEmpty() && offset != part.size()) {
                return stored("409 Conflict", part.size());
            }
            part += request.body;
            if (part.size() < size) {
                return stored("200 OK", part.size());
            }
            received = part;
            part.clear();
            completed++;
            return FakeHost::answer("201 Created", HEADER + "X-Remote-Ultra-File-Name: " +
                                    header(request, "X-Remote-Ultra-File-Name") + "\r\n");
        }

        QByteArray get(const FakeHost::Request& request) const
        {
            const QUrlQuery query(QUrl(QString::fromLatin1(request.line.mid(4))));
            if (query.isEmpty()) {
                QByteArrayList files;
                for (auto file = offered.begin(); file != offered.end(); ++file) {
                    files.append("{\"name\":\"" + file.key().toUtf8() + "\",\"id\":\"" + id(file.key()) +
                                 "\",\"size\":" + QByteArray::number(file.value().size()) + "}");
                }
                return FakeHost::answer("200 OK", HEADER, "{\"offer\":\"o\",\"files\":[" + files.join(',') + "]}");
            }
            if (query.queryItemValue("offer") != "o") {
                return FakeHost::answer("410 Gone", HEADER);
            }
            return FakeHost::answer("200 OK", HEADER, offered.values()[query.queryItemValue("index").toInt()]
                                    .mid(query.queryItemValue("offset").toInt(), query.queryItemValue("length").toInt()));
        }

        static QByteArray id(const QString& name)
        {
            return QCryptographicHash::hash(name.toUtf8(), QCryptographicHash::Sha256).toHex();
        }

        // Offers a file of one chunk, whose part another program opens before it is complete
        void readPart(QFile& reader, const QString& name, const QByteArray& bytes)
        {
            offered = {{ name, bytes }};
            reader.setFileName(partPath(name));
            before = [&reader](const FakeHost::Request& request) {
                if (request.line.contains("offer=o") && !reader.isOpen() && !reader.open(QIODevice::ReadOnly)) {
                    qWarning() << "Unable to open the part:" << reader.errorString();
                }
                return QByteArray();
            };
        }

        QString saved(const QString& name) const { return directory.filePath("in/" + name); }

        QString partPath(const QString& name) const
        {
            return saved("." + QCryptographicHash::hash("127.0.0.1" + id(name), QCryptographicHash::Sha256).toHex() + ".ru-part");
        }

        QStringList files() const
        {
            return QDir(directory.filePath("in")).entryList(QDir::Files | QDir::Hidden | QDir::System);
        }

        QString source(const QString& name, const QByteArray& bytes) const
        {
            write(directory.filePath(name), bytes);
            return directory.filePath(name);
        }

        bool ended() const { return !statuses.isEmpty() && !statuses.last().second; }
        QString outcome() const { return ended() ? statuses.last().first : QString(); }

        QByteArray part; // of the file it receives
    };
}

struct SimulatedLink
{
    double mbps; // that the file reached
    double rttMs; // on average, as the pacing saw it
};

// A link that only the file and the stream's measurement use, without a clock: one chunk after another, and an average of
// the round trip like ENet's, from a packet every 97 ms, not 100, so that it doesn't keep step with the chunks.
static SimulatedLink transfer(double mbps, const std::function<int(qint64 ms)>& rttAt, int seconds, bool upload)
{
    FilePacing pacing;
    int average = rttAt(0);
    pacing.prepare(average, upload);

    qint64 sent = 0, now = 0, nextPacket = 0, rttSum = 0, chunks = 0;
    while (now < seconds * 1000) {
        const qint64 chunk = pacing.chunkBytes();
        const qint64 burst = qint64(chunk * 8 / (mbps * 1000));
        const qint64 arrives = now + rttAt(now) / 2; // at the slowest part of the link
        const qint64 answered = now + rttAt(now) + burst + 5;
        const auto measure = [&](qint64 until) {
            for (; nextPacket <= until; nextPacket += 97) {
                const bool waits = nextPacket >= arrives && nextPacket < arrives + burst;
                const int rtt = rttAt(nextPacket) + int(waits ? arrives + burst - nextPacket : 0);
                average += rtt >= average ? (rtt - average + 7) / 8 : -((average - rtt + 7) / 8);
            }
        };
        measure(answered);
        const int pause = pacing.pauseMs(chunk, answered - now, quint32(average), upload ? 0 : burst);
        sent += chunk;
        now = answered + pause;
        measure(now);
        rttSum += average;
        chunks++;
    }
    return { sent * 8 / 1000.0 / now, double(rttSum) / chunks };
}

class TestFiles : public QObject
{
    Q_OBJECT

private slots:
    void cleanName_data()
    {
        QTest::addColumn<QString>("name");
        QTest::addColumn<QString>("clean"); // empty: refused

        for (const char* name : { "a.txt", ".profile", "com.txt", "COM10", "console.log", "a (1).tar.gz", "100% & more;.txt" }) {
            QTest::newRow(name) << QString(name) << QString(name);
        }
        QTest::newRow("accents") << QString::fromUtf8("caf\xc3\xa9.txt") << QString::fromUtf8("caf\xc3\xa9.txt");
        QTest::newRow("path") << "/etc/passwd" << "passwd";
        QTest::newRow("Windows path") << "..\\..\\a.exe" << "a.exe";
        QTest::newRow("bidi override") << QString("a") + QChar(0x202E) + "txt.exe" << "atxt.exe";
        QTest::newRow("bidi override hides a trailing dot") << QString("a.") + QChar(0x202E) << QString();
        QTest::newRow("200 bytes") << QString(200, 'a') << QString(200, 'a');
        QTest::newRow("201 bytes") << QString(201, 'a') << QString();
        QTest::newRow("202 bytes in 101 letters") << QString(101, QChar(0xE9)) << QString();
        QTest::newRow("lone surrogate hides a colon") << QString("a") + QChar(0xD800) + ":b" << QString();
        QTest::newRow("null character") << QString("a") + QChar(0) + "b" << QString();
        QTest::newRow("superscript device") << QString("COM") + QChar(0xB9) << QString();
        for (const char* name : { "", ".", "..", "a/", "a.", "a ", "a:b", "a|b", "a?", "a*", "a<b", "a>b", "a\"b", "a\nb", "a\n",
                                  "a\x7f", "CON", "nul.txt", "Com1.tar.gz", "LPT9", "AUX .txt", "conin$", "x.ru-part", "x.RU-PART" }) {
            QTest::newRow(("refused: " + QUrl::toPercentEncoding(name)).constData()) << QString(name) << QString();
        }
    }

    void cleanName()
    {
        QFETCH(QString, name);
        QTEST(FileRules::cleanName(name).value_or(QString()), "clean");
    }

    void fileIdHashesNameSizeAndTime()
    {
        QCOMPARE(FileRules::fileId("a", 1, 2),
                 QCryptographicHash::hash(QByteArray::fromHex("6100310032"), QCryptographicHash::Sha256).toHex());
    }

    void hasRoom_data()
    {
        QTest::addColumn<qint64>("available");
        QTest::addColumn<qint64>("needed");
        QTest::addColumn<bool>("enough");
        QTest::newRow("exactly") << FileRules::RESERVED_BYTES + 5 << qint64(5) << true;
        QTest::newRow("one byte short") << FileRules::RESERVED_BYTES + 4 << qint64(5) << false;
        QTest::newRow("unknown disk") << qint64(-1) << qint64(0) << false;
        QTest::newRow("huge file") << FileRules::RESERVED_BYTES + 0 << std::numeric_limits<qint64>::max() << false;
    }

    void hasRoom()
    {
        QFETCH(qint64, available);
        QFETCH(qint64, needed);
        QTEST(FileRules::hasRoom(available, needed), "enough");
    }

    void displayNameFitsTheOverlay()
    {
        QCOMPARE(FileRules::displayName(QString::fromUtf8("cafe\xcc\x81 \xd0\xb4.txt")), QString::fromUtf8("caf\xc3\xa9 ?.txt"));
        QCOMPARE(int(FileRules::displayName(QString(40, 'a') + ".jpeg").size()), 32);
    }

    void pacingHalvesWhenTheRoundTripGrows()
    {
        FilePacing pacing;
        pacing.prepare(10);
        pacing.pauseMs(0, 0, 15);
        QCOMPARE(pacing.bitsPerSecond(), qint64(22000000));
        pacing.pauseMs(0, 0, 16);
        QCOMPARE(pacing.bitsPerSecond(), qint64(11000000));
    }

    void pacingKeepsItsSpeedWithoutAMeasurement()
    {
        FilePacing pacing;
        pacing.pauseMs(0, 0, 0);
        QCOMPARE(pacing.bitsPerSecond(), qint64(20000000));
    }

    void pacingWaitsOnlyForWhatIsLeft()
    {
        QCOMPARE(FilePacing().pauseMs(250000, 40, 0), 60); // 100 ms at 20 Mbit/s
        QCOMPARE(FilePacing().pauseMs(250000, 5000, 0), 0);
    }

    void chunksFollowTheSpeed()
    {
        FilePacing pacing;
        QCOMPARE(pacing.chunkBytes(), qint64(62500)); // 25 ms at 20 Mbit/s
        for (int i = 0; i < 100; i++) {
            pacing.pauseMs(pacing.chunkBytes(), 0, 10);
        }
        QCOMPARE(pacing.chunkBytes(), FileRules::CHUNK_BYTES);
    }

    void eachFileStartsWithSmallChunks()
    {
        FilePacing pacing;
        for (int i = 0; i < 100; i++) {
            pacing.pauseMs(pacing.chunkBytes(), 0, 10);
        }
        pacing.prepare(10);
        QCOMPARE(pacing.chunkBytes(), qint64(64 * 1024));
    }

    void chunksGrowWithTheRoundTrip()
    {
        FilePacing pacing;
        pacing.prepare(26);
        QCOMPARE(pacing.chunkBytes(), qint64(65000));
    }

    void tinyFilesTellNothingAboutTheNetwork()
    {
        FilePacing pacing;
        for (int i = 0; i < 100; i++) {
            pacing.pauseMs(1000, 5, 10);
        }
        QCOMPARE(pacing.chunkBytes(), qint64(64 * 1024));
    }

    void downloads()
    {
        const QString home = QDir::tempPath();
        QCOMPARE(FileRules::downloads(home + "/Other", home), home + "/Other");
        QCOMPARE(FileRules::downloads(QString(), home), home + "/Downloads");
        QCOMPARE(FileRules::downloads(home + "/", home), home + "/Downloads");
    }

    void pacingStaysSlowWhileTheNetworkDoes()
    {
        FilePacing pacing;
        pacing.prepare(10);
        for (int i = 0; i < 20; i++) {
            pacing.pauseMs(0, 1000, 50);
        }
        QCOMPARE(pacing.bitsPerSecond(), qint64(2000000));
    }

    void pacingRecoversWhenTheRoundTripStaysLonger()
    {
        // From 20 to 50 ms after 10 seconds
        const SimulatedLink link = transfer(100, [](qint64 ms) { return ms < 10000 ? 20 : 50; }, 60, false);
        QVERIFY2(link.mbps > 15, qPrintable(QString::number(link.mbps)));
    }

    // Links that the minimum speed fills
    void pacingNeverTakesItsOwnQueueForTheNetwork_data()
    {
        QTest::addColumn<double>("mbps");
        QTest::addColumn<int>("rtt");
        QTest::addColumn<double>("atMost");
        QTest::newRow("2.5 Mbit/s, 2 ms") << 2.5 << 2 << 11.0;
        QTest::newRow("1 Mbit/s, 50 ms") << 1.0 << 50 << 90.0;
    }

    void pacingNeverTakesItsOwnQueueForTheNetwork()
    {
        QFETCH(double, mbps);
        QFETCH(int, rtt);
        QFETCH(double, atMost);
        const SimulatedLink link = transfer(mbps, [rtt](qint64) { return rtt; }, 120, true);
        QVERIFY2(link.rttMs < atMost, qPrintable(QString::number(link.rttMs)));
    }

    // atLeast: what the first version of the pacing, with chunks of 50 ms and up to 256 KB, reached on the same link
    void uploadsStartFastOverALongRoundTrip_data()
    {
        QTest::addColumn<int>("rtt");
        QTest::addColumn<double>("atLeast");
        QTest::newRow("50 ms") << 50 << 27.2;
        QTest::newRow("100 ms") << 100 << 15.9;
        QTest::newRow("200 ms") << 200 << 8.4;
    }

    void uploadsStartFastOverALongRoundTrip()
    {
        QFETCH(int, rtt);
        QFETCH(double, atLeast);
        const SimulatedLink link = transfer(100, [rtt](qint64) { return rtt; }, 5, true);
        QVERIFY2(link.mbps >= atLeast, qPrintable(QString::number(link.mbps)));
    }

    void pacingSlowsDownOnceUntilTheRoundTripShowsIt()
    {
        FilePacing pacing;
        pacing.prepare(10);
        for (int i = 0; i < 10; i++) {
            pacing.pauseMs(0, 100, 50);
        }
        QCOMPARE(pacing.bitsPerSecond(), qint64(10000000));
        pacing.pauseMs(0, 100, 50);
        QCOMPARE(pacing.bitsPerSecond(), qint64(5000000));
    }

    void pacingSlowsDownFromTheSpeedItReached()
    {
        FilePacing pacing;
        pacing.prepare(10);
        pacing.pauseMs(100000, 100, 50); // 8 Mbit/s, of the 20 allowed
        QCOMPARE(pacing.bitsPerSecond(), qint64(4000000));
    }

    void chunksFitWhatTheStreamCanWaitFor()
    {
        FilePacing pacing;
        // A network of 100 Mbit/s that takes 10 ms more for each request
        for (int i = 0; i < 100; i++) {
            const qint64 burst = pacing.chunkBytes() / 12500;
            pacing.pauseMs(pacing.chunkBytes(), burst + 10, 10, burst);
        }
        const double burst = pacing.chunkBytes() / 12500.0;
        const double wait = burst * burst / (2 * (burst + 10));
        QVERIFY2(wait > 1.5 && wait < 2.5, qPrintable(QString::number(wait)));
    }

    void chunksGrowBackOnAFastNetwork()
    {
        FilePacing pacing;
        for (int i = 0; i < 100; i++) {
            pacing.pauseMs(250000, 30, 10, 20);
        }
        QVERIFY(pacing.chunkBytes() < FileRules::CHUNK_BYTES);
        for (int i = 0; i < 100; i++) {
            pacing.pauseMs(250000, 5, 10); // too fast to tell how long the network was busy
        }
        QCOMPARE(pacing.chunkBytes(), FileRules::CHUNK_BYTES);
    }

    void stockHostRefusesFilesThatWereDropped_data()
    {
        QTest::addColumn<bool>("early");
        QTest::newRow("before its first answer") << true;
        QTest::newRow("later") << false;
    }

    void stockHostRefusesFilesThatWereDropped()
    {
        QFETCH(bool, early);
        Transfer t;
        t.before = [](const FakeHost::Request&) { return FakeHost::answer("404 Not Found", {}); };
        QSignalSpy stopped(t.worker.get(), &FileWorker::stopped);
        const QString path = t.source("a.txt", "a");
        if (early) {
            t.worker->send({ path });
        }
        t.worker->start();
        QTRY_COMPARE(stopped.count(), 1);
        if (!early) {
            QVERIFY(t.statuses.isEmpty());
            t.worker->send({ path });
        }
        QCOMPARE(t.outcome(), QString("This host can't receive files"));
    }

    void stockHostStopsQuietly()
    {
        Transfer t;
        t.before = [](const FakeHost::Request&) { return FakeHost::answer("404 Not Found", {}); };
        QSignalSpy stopped(t.worker.get(), &FileWorker::stopped);
        t.worker->start();
        QTRY_COMPARE(stopped.count(), 1);
        t.worker->save();
        QVERIFY(t.worker->pending().isEmpty());
        QVERIFY(t.statuses.isEmpty());
    }

    void leavesTheStartOfTheStreamToTheVideo()
    {
        FakeHost host;
        FileWorker worker(host.url(), QSslConfiguration(), QSslCertificate(), "token", QString(), []() { return 0; });
        worker.start();
        QVERIFY(worker.findChildren<QNetworkReply*>().isEmpty());
        QVERIFY(worker.m_StartDelayMs > 0);
    }

    void probeNeverReadsTheClipboard()
    {
        Transfer t;
        QSignalSpy ready(t.worker.get(), &FileWorker::ready);
        t.worker->start();
        QTRY_COMPARE(ready.count(), 1);
        QCOMPARE(t.host.requests.first().line, QByteArray("GET /remote-ultra/files?offer=0&index=0&offset=0"));
        QCOMPARE(header(t.host.requests.first(), "X-Remote-Ultra-Session"), QByteArray("token"));
    }

    void sendsInChunks()
    {
        Transfer t;
        const QString path = t.source("a b.txt", content());
        t.worker->send({ path });
        t.worker->start();
        QTRY_COMPARE(t.outcome(), QString("Sent to the host: a b.txt"));
        QCOMPARE(t.received, content());
        QCOMPARE(int(t.host.requests.size()), 1 + 1 + 3); // probe, where to resume, chunks
        QCOMPARE(header(t.host.requests.last(), "X-Remote-Ultra-File-Name"), QByteArray("a%20b.txt"));
        QCOMPARE(header(t.host.requests.last(), "X-Remote-Ultra-File-Id"),
                 FileRules::fileId("a b.txt", content().size(), QFileInfo(path).lastModified().toMSecsSinceEpoch()));
        QCOMPARE(t.measurements, 1 + 3); // before the file, and to pace each answer but the last
    }

    void sendsAnEmptyFile()
    {
        Transfer t;
        t.worker->send({ t.source("a.txt", {}) });
        t.worker->start();
        QTRY_COMPARE(t.outcome(), QString("Sent to the host: a.txt"));
        QCOMPARE(t.completed, 1);
    }

    void sendResumesWhereTheHostStopped()
    {
        Transfer t;
        t.part = content().left(100);
        t.worker->send({ t.source("a.txt", content()) });
        t.worker->start();
        QTRY_VERIFY(t.ended());
        QCOMPARE(t.received, content());
        QCOMPARE(header(t.host.requests[2], "X-Remote-Ultra-File-Offset"), QByteArray("100"));
    }

    void sendFollowsTheHostsOffset()
    {
        Transfer t;
        bool cut = false;
        t.before = [&](const FakeHost::Request&) {
            if (!cut && t.part.size() > 100) {
                cut = true;
                t.part.truncate(100);
            }
            return QByteArray();
        };
        t.worker->send({ t.source("a.txt", content()) });
        t.worker->start();
        QTRY_VERIFY(t.ended());
        QVERIFY(cut);
        QCOMPARE(t.received, content());
    }

    void sendGoesOnAfterALostAnswer_data()
    {
        QTest::addColumn<int>("lost");
        QTest::addColumn<bool>("resent"); // by Qt, which some versions do when the connection ends without an answer
        QTest::newRow("to the resume question") << 1 << false;
        QTest::newRow("to a chunk") << 2 << false;
        QTest::newRow("to a chunk, resent") << 2 << true;
        QTest::newRow("to the end of the file") << 4 << false;
        QTest::newRow("to the end of the file, resent") << 4 << true;
    }

    void sendGoesOnAfterALostAnswer()
    {
        QFETCH(int, lost);
        QFETCH(bool, resent);
        Transfer t;
        int posts = 0;
        t.before = [&](const FakeHost::Request& request) {
            if (request.line.startsWith("POST") && ++posts == lost) {
                t.post(request); // stored, but the client never learns it
                return resent ? t.post(request) : LOST;
            }
            return QByteArray();
        };
        t.worker->send({ t.source("a.txt", content()) });
        t.worker->start();
        QTRY_COMPARE(t.outcome(), QString("Sent to the host: a.txt"));
        QCOMPARE(t.received, content());
        QCOMPARE(t.completed, 1);
        QCOMPARE(t.statuses.contains({ "Sending a.txt\nWaiting for the host", true }), !resent);
    }

    void refusedSendTellsWhy_data()
    {
        QTest::addColumn<QByteArray>("status");
        QTest::addColumn<QString>("reason");
        QTest::newRow("name") << QByteArray("400 Bad Request") << "the host doesn't allow this name";
        QTest::newRow("nobody signed in") << QByteArray("501 Not Implemented") << "nobody is signed in on the host";
        QTest::newRow("disk") << QByteArray("507 Insufficient Storage") << "the host's disk is full";
        QTest::newRow("other") << QByteArray("500 Internal Server Error") << "the host can't save it";
    }

    void refusedSendTellsWhy()
    {
        QFETCH(QByteArray, status);
        QFETCH(QString, reason);
        Transfer t;
        t.before = [&](const FakeHost::Request& request) {
            return request.line.startsWith("POST") ? FakeHost::answer(status, HEADER) : QByteArray();
        };
        t.worker->send({ t.source("a.txt", "a") });
        t.worker->start();
        QTRY_COMPARE(t.outcome(), "a.txt:\n" + reason);
    }

    void folderIsRefusedWithoutStoppingTheRest()
    {
        Transfer t;
        t.worker->send({ t.directory.filePath("in"), t.source("a.txt", "a") });
        t.worker->start();
        QTRY_COMPARE(t.outcome(), QString("Sent to the host: a.txt\nin:\nfolders can't be sent"));
    }

    void fileThatChangesWhileSentIsRefused()
    {
        Transfer t;
        const QString path = t.source("a.txt", content());
        t.before = [&](const FakeHost::Request&) {
            if (t.part.size() == CHUNK) {
                write(path, "new");
            }
            return QByteArray();
        };
        t.worker->send({ path });
        t.worker->start();
        QTRY_COMPARE(t.outcome(), QString("a.txt:\nchanged while it was being sent"));
    }

    void savesInChunks()
    {
        Transfer t;
        t.offered = {{ "a.txt", content() }};
        t.worker->save();
        t.worker->start();
        QTRY_COMPARE(t.outcome(), QString("Saved in Downloads: a.txt"));
        QCOMPARE(read(t.saved("a.txt")), content());
        QCOMPARE(t.files(), QStringList("a.txt"));
        QCOMPARE(t.measurements, 1 + 3); // before the file, and to pace each chunk
    }

    void saveGoesOnAfterALostAnswer_data()
    {
        QTest::addColumn<int>("request");
        QTest::addColumn<QString>("waiting");
        QTest::newRow("list") << 2 << "Looking for files on the host\nWaiting for the host";
        QTest::newRow("chunk") << 4 << "Saving a.txt\nWaiting for the host";
    }

    void saveGoesOnAfterALostAnswer()
    {
        QFETCH(int, request);
        QFETCH(QString, waiting);
        Transfer t;
        t.offered = {{ "a.txt", content() }};
        t.before = [&](const FakeHost::Request&) {
            return t.host.requests.size() == request ? LOST : QByteArray();
        };
        t.worker->save();
        t.worker->start();
        QTRY_COMPARE(t.outcome(), QString("Saved in Downloads: a.txt"));
        QCOMPARE(read(t.saved("a.txt")), content());
        QVERIFY(t.statuses.contains({ waiting, true }));
    }

    void chunksShareAConnection()
    {
        Transfer t;
        t.host.keepsConnections = true;
        t.offered = {{ "a.txt", content() }};
        t.worker->save();
        t.worker->start();
        QTRY_VERIFY(t.ended());
        QCOMPARE(read(t.saved("a.txt")), content());
        QCOMPARE(t.host.connections, 1);
    }

    void savingTwiceAtOnceSavesOnce()
    {
        Transfer t;
        t.offered = {{ "a.txt", "a" }};
        t.worker->save();
        t.worker->save();
        t.worker->start();
        QTRY_COMPARE(t.outcome(), QString("Saved in Downloads: a.txt"));
        QCOMPARE(t.files(), QStringList("a.txt"));
    }

    void onlyOneWindowSavesAFile()
    {
        Transfer t;
        FileLock other(t.partPath("a.txt") + ".lock");
        QVERIFY(other.tryLock());
        t.offered = {{ "a.txt", "a" }};
        t.worker->save();
        t.worker->start();
        QTRY_COMPARE(t.outcome(), QString("a.txt:\nanother window is saving it"));
    }

    void lockThatCannotBeOpenedIsNotTaken()
    {
        Transfer t;
        QVERIFY(QDir().mkdir(t.partPath("a.txt") + ".lock"));
        t.offered = {{ "a.txt", "a" }};
        t.worker->save();
        t.worker->start();
        QTRY_COMPARE(t.outcome(), QString("a.txt:\nanother window is saving it"));
    }

    void unusableDownloadsFolderIsNotTakenForAnotherWindow()
    {
        Transfer t;
        QVERIFY(QDir().rmdir(t.directory.filePath("in")));
        write(t.directory.filePath("in"), "a file");
        t.offered = {{ "a.txt", "a" }};
        t.worker->save();
        t.worker->start();
        QTRY_COMPARE(t.outcome(), QString("a.txt:\ncan't write in Downloads"));
    }

    void savesSeveralFiles()
    {
        Transfer t;
        t.offered = {{ "a.txt", "a" }, { "empty", {} }};
        t.worker->save();
        t.worker->start();
        QTRY_COMPARE(t.outcome(), QString("2 files saved in Downloads"));
        QCOMPARE(read(t.saved("a.txt")), QByteArray("a"));
        QCOMPARE(read(t.saved("empty")), QByteArray());
    }

    void savedFileNeverReplacesAnother()
    {
        Transfer t;
        write(t.saved("a.txt"), "mine");
        write(t.saved("a (1).txt"), "mine too");
        t.offered = {{ "a.txt", "theirs" }};
        t.worker->save();
        t.worker->start();
        QTRY_COMPARE(t.outcome(), QString("Saved in Downloads: a (2).txt"));
        QCOMPARE(read(t.saved("a.txt")), QByteArray("mine"));
        QCOMPARE(read(t.saved("a (2).txt")), QByteArray("theirs"));
    }

#if defined(Q_OS_WIN32)
    void savedFileIsMarkedAsComingFromElsewhere()
    {
        Transfer t;
        t.offered = {{ "a.txt", "theirs" }};
        t.worker->save();
        t.worker->start();
        QTRY_VERIFY(t.ended());
        QVERIFY(read(QDir::toNativeSeparators(t.saved("a.txt")) + ":Zone.Identifier").contains("ZoneId=3"));
    }

    // Others rename a file that is open
    void savedFileThatAnotherProgramReadsForAMomentGetsItsName()
    {
        Transfer t;
        QFile reader;
        t.readPart(reader, "a.txt", "theirs");
        int waits = 0;
        t.worker->m_NamePauseMs = [&]() {
            if (++waits == 2) {
                reader.close();
            }
            return pauseMs(reader);
        };
        t.worker->save();
        t.worker->start();
        QTRY_COMPARE(t.outcome(), QString("Saved in Downloads: a.txt"));
        QVERIFY(waits >= 2);
        QCOMPARE(read(t.saved("a.txt")), QByteArray("theirs"));
        QCOMPARE(t.files(), QStringList("a.txt"));
    }

    void nameTakenDuringTheWaitIsLeftToItsFile()
    {
        Transfer t;
        QFile reader;
        t.readPart(reader, "a.txt", "theirs");
        t.worker->m_NamePauseMs = [&]() {
            write(t.saved("a.txt"), "mine");
            reader.close();
            return pauseMs(reader);
        };
        t.worker->save();
        t.worker->start();
        QTRY_COMPARE(t.outcome(), QString("Saved in Downloads: a (1).txt"));
        QCOMPARE(read(t.saved("a.txt")), QByteArray("mine"));
        QCOMPARE(read(t.saved("a (1).txt")), QByteArray("theirs"));
    }

    void savedFileThatAnotherProgramKeepsOpenCanGoOnLater()
    {
        Transfer t;
        QFile reader;
        t.readPart(reader, "a.txt", "theirs");
        int waits = 0;
        t.worker->m_NamePauseMs = [&]() {
            waits++;
            return pauseMs(reader);
        };
        t.worker->save();
        t.worker->start();
        QTRY_COMPARE(t.outcome(), QString("a.txt:\ncan't write in Downloads"));
        QCOMPARE(waits, 19);
        QVERIFY(!QFile::exists(t.saved("a.txt")));

        reader.close();
        t.before = nullptr;
        t.worker->save();
        QTRY_COMPARE(t.outcome(), QString("Saved in Downloads: a.txt"));
        QCOMPARE(read(t.saved("a.txt")), QByteArray("theirs"));
        QVERIFY(!t.host.requests.last().line.contains("offer=")); // nothing was fetched again
    }

    void cancelledWhileItWaitsForItsNameLeavesNothing()
    {
        Transfer t;
        QFile reader;
        t.readPart(reader, "a.txt", "theirs");
        t.worker->m_NamePauseMs = [&]() {
            reader.close();
            QMetaObject::invokeMethod(t.worker.get(), [&]() { t.worker->cancel(); }, Qt::QueuedConnection);
            return 60000;
        };
        t.worker->save();
        t.worker->start();
        QTRY_COMPARE(t.outcome(), QString("File transfer cancelled"));
        QCOMPARE(t.files(), QStringList());
    }
#else
    void savedFileNeverFollowsALink()
    {
        Transfer t;
        QVERIFY(QFile::link(t.directory.filePath("target"), t.saved("a.txt")));
        t.offered = {{ "a.txt", "theirs" }};
        t.worker->save();
        t.worker->start();
        QTRY_COMPARE(t.outcome(), QString("Saved in Downloads: a (1).txt"));
        QVERIFY(!QFile::exists(t.directory.filePath("target")));
    }
#endif

    void saveResumesFromThePart()
    {
        Transfer t;
        write(t.partPath("a.txt"), content().left(100));
        t.offered = {{ "a.txt", content() }};
        t.worker->save();
        t.worker->start();
        QTRY_VERIFY(t.ended());
        QCOMPARE(read(t.saved("a.txt")), content());
        QVERIFY(t.host.requests[2].line.contains("offset=100&"));
    }

    void saveResumesAfterACrash()
    {
        Transfer t;
        write(t.partPath("a.txt"), content().left(100));
        // Names a process that runs, as when another one has the id of the crashed one by now
        write(t.partPath("a.txt") + ".lock", lockFileOfThisProcess(t.directory.filePath("lock")));
        t.offered = {{ "a.txt", content() }};
        t.worker->save();
        t.worker->start();
        QTRY_COMPARE(t.outcome(), QString("Saved in Downloads: a.txt"));
        QVERIFY(t.host.requests[2].line.contains("offset=100&"));
        QCOMPARE(t.files(), QStringList("a.txt"));
    }

    void onlyOldPartsAreRemoved()
    {
        Transfer t;
        write(t.partPath("old"), "old");
        write(t.partPath("recent"), "recent");
        write(t.partPath("old") + ".lock", {});
        write(t.partPath("recent") + ".lock", {});
        for (const QString& path : { t.partPath("old"), t.partPath("old") + ".lock", t.partPath("recent") + ".lock" }) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::ReadWrite));
            QVERIFY(file.setFileTime(QDateTime::currentDateTime().addDays(-8), QFileDevice::FileModificationTime));
        }
        FileLock held(t.partPath("recent") + ".lock"); // by a window that went on with a part of long ago
        QVERIFY(held.tryLock());
        t.offered = {{ "a.txt", "a" }};
        t.worker->save();
        t.worker->start();
        QTRY_VERIFY(t.ended());
        QVERIFY(!QFile::exists(t.partPath("old")));
        QVERIFY(!QFile::exists(t.partPath("old") + ".lock"));
        QVERIFY(QFile::exists(t.partPath("recent")));
        QVERIFY(QFile::exists(t.partPath("recent") + ".lock"));
    }

    void saveKeepsDiskSpaceFree()
    {
        Transfer t;
        t.worker->m_AvailableBytes = [](const QString&) { return FileRules::RESERVED_BYTES; };
        t.offered = {{ "a.txt", "a" }};
        t.worker->save();
        t.worker->start();
        QTRY_COMPARE(t.outcome(), QString("a.txt:\nnot enough disk space"));
    }

    void refusedListTellsWhy_data()
    {
        QTest::addColumn<QByteArray>("answer");
        QTest::addColumn<QString>("outcome");
        const auto list = [](const QByteArray& files, const QByteArray& offer = "o") {
            return FakeHost::answer("200 OK", HEADER, "{\"offer\":\"" + offer + "\"," + files + "}");
        };
        QTest::newRow("nothing copied") << list("\"files\":[]") << "No files are copied on the host";
        QTest::newRow("folder") << list("\"files\":[],\"folders\":1") << "Folders can't be saved, only files";
        QByteArrayList many;
        for (int i = 0; i < 1001; i++) {
            many.append("{}");
        }
        QTest::newRow("too many files") << list("\"files\":[" + many.join(',') + "]") << "Too many files are copied on the host";
        QTest::newRow("too long") << list("\"files\":[],\"x\":\"" + QByteArray(4 * 1024 * 1024, 'x') + "\"")
                                  << "Too many files are copied on the host";
        QTest::newRow("no desktop") << FakeHost::answer("501 Not Implemented", HEADER) << "This host can't offer copied files";
        QTest::newRow("bad name") << list("\"files\":[{\"id\":\"" + ID + "\",\"name\":\"a:b\",\"size\":1}]")
                                  << "a:b:\nthis name is not allowed";
        QTest::newRow("bad id") << list("\"files\":[{\"id\":\"../a\",\"name\":\"a\",\"size\":1}]")
                                << "a:\nthe host answered wrongly";
        QTest::newRow("bad size") << list("\"files\":[{\"id\":\"" + ID + "\",\"name\":\"a\",\"size\":-1}]")
                                  << "a:\nthe host answered wrongly";
        QTest::newRow("changed file") << list("\"files\":[{\"id\":\"" + ID + "\",\"name\":\"a\",\"size\":1}]", "gone")
                                      << "a:\nit changed or is no longer copied";
    }

    void refusedListTellsWhy()
    {
        QFETCH(QByteArray, answer);
        Transfer t;
        t.before = [&](const FakeHost::Request& request) { return request.line.contains('?') ? QByteArray() : answer; };
        t.worker->save();
        t.worker->start();
        QTRY_VERIFY(t.ended());
        QTEST(t.outcome(), "outcome");
    }

    void moreThanTheFilesSizeIsRefused()
    {
        Transfer t;
        t.offered = {{ "a.txt", "a" }};
        t.before = [](const FakeHost::Request& request) {
            return request.line.contains("offer=o") ? FakeHost::answer("200 OK", HEADER, "ab") : QByteArray();
        };
        t.worker->save();
        t.worker->start();
        QTRY_COMPARE(t.outcome(), QString("a.txt:\nthe host answered wrongly"));
        QVERIFY(!QFile::exists(t.saved("a.txt")));
    }

    void cancelledSaveLeavesNothing()
    {
        Transfer t;
        t.offered = {{ "a.txt", content() }};
        t.before = [&](const FakeHost::Request& request) {
            if (request.line.contains("offset=" + QByteArray::number(CHUNK) + "&")) {
                t.worker->cancel();
            }
            return QByteArray();
        };
        t.worker->save();
        t.worker->start();
        QTRY_COMPARE(t.outcome(), QString("File transfer cancelled"));
        QCOMPARE(t.files(), QStringList());
        QVERIFY(t.worker->pending().isEmpty());
    }

    void cancelledSendKeepsTheUsersFile()
    {
        Transfer t;
        const QString path = t.source("a.txt", content());
        t.before = [&](const FakeHost::Request&) {
            if (!t.part.isEmpty()) {
                t.worker->cancel();
            }
            return QByteArray();
        };
        t.worker->send({ path });
        t.worker->start();
        QTRY_COMPARE(t.outcome(), QString("File transfer cancelled"));
        QCOMPARE(read(path), content());
    }

    void nextProcessGoesOn_data()
    {
        QTest::addColumn<bool>("sending");
        QTest::newRow("sending") << true;
        QTest::newRow("saving") << false;
    }

    void nextProcessGoesOn()
    {
        QFETCH(bool, sending);
        Transfer t;
        t.offered = {{ "other.txt", "other" }, { "saved.txt", content() }};
        const QString pending = sending ? "send:" + t.source("sent.txt", content()) : "save:" + Transfer::id("saved.txt");
        bool ended = false;
        t.before = [&](const FakeHost::Request& request) {
            ended = ended || t.part.size() == CHUNK || request.line.contains("offset=" + QByteArray::number(CHUNK) + "&");
            return ended ? FakeHost::answer("403 Forbidden", HEADER) : QByteArray();
        };
        t.worker->resume({ pending });
        t.worker->start();
        QTRY_COMPARE(t.outcome(), QString("The host no longer allows file transfer"));
        QVERIFY(ended);
        QCOMPARE(t.worker->pending(), QStringList(pending));

        t.before = nullptr;
        t.host.requests.clear();
        t.startProcess();
        t.worker->resume({ pending });
        t.worker->start();

        QTRY_COMPARE(t.outcome(), QString(sending ? "Sent to the host: sent.txt" : "Saved in Downloads: saved.txt"));
        QCOMPARE(sending ? t.received : read(t.saved("saved.txt")), content());
        QCOMPARE(int(t.host.requests.size()), 1 + 1 + 2); // probe, where to resume or the list, the chunks left
        QVERIFY(!QFile::exists(t.saved("other.txt")));
    }

    void refusedWorkIsForgottenWithTime()
    {
        Transfer t;
        t.worker->m_ForbiddenKeptMs = 0;
        t.before = [&](const FakeHost::Request&) { return FakeHost::answer("403 Forbidden", HEADER); };
        t.worker->resume({ "send:" + t.source("sent.txt", content()) });
        t.worker->start();
        QTRY_COMPARE(t.outcome(), QString("The host no longer allows file transfer"));
        QCOMPARE(t.worker->pending(), QStringList());
    }

    void nextProcessListsWhatThisOneDidNot()
    {
        Transfer t;
        t.offered = {{ "a.txt", "a" }};
        t.worker->save();
        const QStringList pending = t.worker->pending();
        t.startProcess();
        t.worker->resume(pending);
        t.worker->start();
        QTRY_COMPARE(t.outcome(), QString("Saved in Downloads: a.txt"));
    }

    void nextProcessMissesAFileOfAnEarlierSave()
    {
        Transfer t;
        t.offered = {{ "new.txt", "new" }};
        t.worker->resume({ "list", "save:" + Transfer::id("old.txt") });
        t.worker->start();
        QTRY_COMPARE(t.outcome(), QString("Saved in Downloads: new.txt\nSome files are no longer copied on the host"));
    }

    void resumedFileThatIsNoLongerCopiedIsReported()
    {
        Transfer t;
        t.offered = {{ "other.txt", "other" }};
        t.worker->resume({ "save:" + Transfer::id("saved.txt") });
        t.worker->start();
        QTRY_COMPARE(t.outcome(), QString("Some files are no longer copied on the host"));
        QCOMPARE(t.files(), QStringList());
    }
};

REGISTER_TEST(TestFiles)
#include "tst_files.moc"
