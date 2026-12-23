#include "runner.h"

#include "remote_ultra/clipboardwindow.h"

#include <QBuffer>
#include <QColorSpace>
#include <QSemaphore>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QThread>
#include <QtEndian>

#include <algorithm>
#include <functional>
#include <memory>

#define WINDOWS_FORMAT(name) "application/x-qt-windows-mime;value=\"" name "\""

// Answers each request with what onRequest returns; an empty answer holds it.
class FakeHost : public QTcpServer
{
public:
    struct Request
    {
        QByteArray line; // "GET /path"
        QByteArray head;
        QByteArray body;
    };

    std::function<QByteArray(const Request&)> onRequest;
    QList<Request> requests;

    FakeHost()
    {
        listen(QHostAddress::LocalHost);
        connect(this, &QTcpServer::newConnection, this, [this]() {
            QTcpSocket* socket = nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, this, [this, socket]() { read(socket); });
        });
    }

    QUrl url() const
    {
        return QUrl("http://127.0.0.1:" + QString::number(serverPort()));
    }

    static QByteArray answer(const QByteArray& status, const QByteArray& headers, const QByteArray& body = {})
    {
        return "HTTP/1.1 " + status + "\r\n" + headers + "Connection: close\r\nContent-Length: " +
               QByteArray::number(body.size()) + "\r\n\r\n" + body;
    }

private:
    void read(QTcpSocket* socket)
    {
        const QByteArray data = socket->peek(socket->bytesAvailable());
        const auto end = data.indexOf("\r\n\r\n");
        if (end < 0) {
            return;
        }

        qint64 length = 0;
        for (const QByteArray& header : data.left(end).split('\n')) {
            if (header.toLower().startsWith("content-length:")) {
                length = header.mid(15).trimmed().toLongLong();
            }
        }
        if (data.size() < end + 4 + length) {
            return;
        }
        socket->readAll();

        const Request request { data.left(data.indexOf(" HTTP/")), data.left(end), data.mid(end + 4, length) };
        requests.append(request);
        const QByteArray reply = onRequest(request);
        if (!reply.isEmpty()) {
            socket->write(reply);
            socket->disconnectFromHost();
        }
    }
};

// The clipboard and the record that every window of one user shares
struct Desktop
{
    QTemporaryDir directory;
    std::unique_ptr<QMimeData> mime = std::make_unique<QMimeData>();
    qint64 changes = 1;
    bool identifiesContent = false; // as on Linux, instead of the change count
    int changesOnRead = 0; // how many of the next reads make an app render its content

    QString record() const { return directory.filePath("sent"); }
    QString text() const { return mime->text(); }
    QByteArray identity() const { return identifiesContent ? mime->text().toUtf8() : QByteArray::number(changes); }

    void copy(const QString& text)
    {
        mime = std::make_unique<QMimeData>();
        mime->setText(text);
        changes++;
    }
};

// One stream window, as if in a process of its own
struct Window
{
    QStringList sent;
    QList<quint64> fetched;
    bool reachesHost = true;
    ClipboardWindow window;

    explicit Window(Desktop& desktop) :
        window({ [&desktop]() { return desktop.changes; },
                 [&desktop]() -> std::optional<ClipboardItem> {
                     if (desktop.changesOnRead > 0) {
                         desktop.changesOnRead--;
                         desktop.changes++;
                     }
                     return ClipboardData::fromMime(*desktop.mime);
                 },
                 [&desktop](const ClipboardItem& item) {
                     desktop.mime.reset(ClipboardData::toMime(item));
                     desktop.changes++;
                 },
                 [&desktop]() { return desktop.identity(); } },
               SentRecord(desktop.record()),
               [this, &desktop](const ClipboardItem& item, const QByteArray& identity) {
                   sent.append(item.text);
                   if (reachesHost) {
                       SentRecord(desktop.record()).set(identity);
                   }
               },
               [this](quint64 seq) { fetched.append(seq); })
    {
    }

    void receive(quint64 seq, const QString& text)
    {
        window.arriving(seq);
        window.received(seq, { text, {} });
    }
};

class TestClipboard : public QObject
{
    Q_OBJECT

    static QByteArray png(int width, int height)
    {
        QImage image(width, height, QImage::Format_RGB32);
        image.fill(Qt::red);
        QByteArray bytes;
        QBuffer buffer(&bytes);
        image.save(&buffer, "PNG");
        return bytes;
    }

    static ClipboardWorker* worker(const FakeHost& host)
    {
        return new ClipboardWorker(host.url(), QSslConfiguration(), QSslCertificate(), "token");
    }

    static inline const QByteArray PATH = "/remote-ultra/clipboard";
    static inline const QByteArray SEQ_7 = "X-Remote-Ultra-Clipboard: 7\r\n";

private slots:
    void sessionTokenMatchesTheContractVector()
    {
        QCOMPARE(ClipboardData::sessionToken(QByteArray::fromHex("000102030405060708090a0b0c0d0e0f")),
                 QByteArray("afb541976b50dcdeef3dc361fc06629d485322f3f4fd417fbf63481a0725ad9f"));
    }

    void textWinsOverImage()
    {
        QMimeData mime;
        mime.setImageData(QImage(1, 1, QImage::Format_RGB32));
        mime.setText("text");
        const auto item = ClipboardData::fromMime(mime);
        QVERIFY(item);
        QCOMPARE(item->text, QString("text"));
        QVERIFY(item->image.isNull());
    }

    void offeredFormatsFollowTheSameRules_data()
    {
        QTest::addColumn<QMap<QString, QByteArray>>("offer");
        QTest::addColumn<QString>("text");
        QTest::addColumn<QByteArray>("png");
        QTest::addColumn<QStringList>("fetched");

        using Offer = QMap<QString, QByteArray>;
        const QStringList none;
        QTest::newRow("text wins over image")
            << Offer {{ "UTF8_STRING", "h\xc3\xa9" }, { "image/png", "png" }} << QString::fromUtf8("h\xc3\xa9") << QByteArray() << QStringList { "UTF8_STRING" };
        QTest::newRow("image") << Offer {{ "image/png", "png" }} << QString() << QByteArray("png") << QStringList { "image/png" };
        QTest::newRow("ours") << Offer {{ ClipboardData::MARKER_FORMAT, "1" }, { "text/plain", "text" }} << QString() << QByteArray() << none;
        QTest::newRow("password") << Offer {{ "x-kde-passwordManagerHint", "secret" }, { "text/plain", "text" }}
                                  << QString() << QByteArray() << QStringList { "x-kde-passwordManagerHint" };
        QTest::newRow("unreadable hint") << Offer {{ "x-kde-passwordManagerHint", "" }, { "text/plain", "text" }}
                                         << QString() << QByteArray() << QStringList { "x-kde-passwordManagerHint" };
        QTest::newRow("files") << Offer {{ "text/uri-list", "https://a.b\r\nfile:///tmp/a" }, { "text/plain", "/tmp/a" }}
                               << QString() << QByteArray() << QStringList { "text/uri-list" };
        QTest::newRow("html alone") << Offer {{ "text/html", "<b>text</b>" }} << QString() << QByteArray() << none;
    }

    void offeredFormatsFollowTheSameRules()
    {
        using Offer = QMap<QString, QByteArray>;
        QFETCH(Offer, offer);
        QStringList fetched;
        const auto item = ClipboardData::fromFormats(offer.keys(), [&](const char* format) {
            fetched.append(format);
            return offer.value(format);
        }).value_or(ClipboardItem());
        QTEST(item.text, "text");
        QTEST(item.png, "png");
        QTEST(fetched, "fetched");
    }

    void rawPngIsSentAsIs()
    {
        ClipboardItem item;
        item.png = png(3, 2);
        QCOMPARE(ClipboardData::encode(item).value_or(QByteArray()), item.png);
    }

    void rawImageThatIsNoPngIsNotSent()
    {
        ClipboardItem item;
        item.png = "not a PNG, but long enough for its header";
        QVERIFY(!ClipboardData::encode(item));
    }

    void imageAloneIsShared()
    {
        QMimeData mime;
        mime.setImageData(QImage(3, 2, QImage::Format_RGB32));
        const auto item = ClipboardData::fromMime(mime);
        QVERIFY(item);
        QCOMPARE(item->image.size(), QSize(3, 2));
    }

    void copiedLinkIsSharedAsText()
    {
        QMimeData mime;
        mime.setUrls({ QUrl("https://example.com/") });
        mime.setText("https://example.com/");
        QVERIFY(ClipboardData::fromMime(mime));
    }

    void copiedFilesAreNotShared()
    {
        QMimeData mime;
        mime.setUrls({ QUrl::fromLocalFile("/tmp/file.txt") });
        mime.setText("file.txt");
        QVERIFY(!ClipboardData::fromMime(mime));
    }

    void ownContentIsNotShared()
    {
        const std::unique_ptr<QMimeData> mime(ClipboardData::toMime({ "text", {} }));
        QCOMPARE(mime->text(), QString("text"));
        QVERIFY(!ClipboardData::fromMime(*mime));
    }

    void sensitiveContentIsNotShared_data()
    {
        QTest::addColumn<QString>("format");
        QTest::addColumn<QByteArray>("value");
        QTest::addColumn<bool>("shared");

        const QString exclude = WINDOWS_FORMAT("ExcludeClipboardContentFromMonitorProcessing");
        const QString canInclude = WINDOWS_FORMAT("CanIncludeInClipboardHistory");
        QTest::newRow("excluded from monitors") << exclude << QByteArray() << false;
        QTest::newRow("history 0") << canInclude << QByteArray(4, '\0') << false;
        QTest::newRow("history unreadable") << canInclude << QByteArray() << false;
        const QString canUpload = WINDOWS_FORMAT("CanUploadToCloudClipboard");
        QTest::newRow("cloud 0") << canUpload << QByteArray(4, '\0') << false;
        QTest::newRow("cloud 1") << canUpload << QByteArray("\1\0\0\0", 4) << true;
        QTest::newRow("viewer ignore") << WINDOWS_FORMAT("Clipboard Viewer Ignore") << QByteArray() << false;
        QTest::newRow("history 1") << canInclude << QByteArray("\1\0\0\0", 4) << true;
    }

    void sensitiveContentIsNotShared()
    {
        QFETCH(QString, format);
        QFETCH(QByteArray, value);
        QFETCH(bool, shared);

        QMimeData mime;
        mime.setText("secret");
        mime.setData(format, value);
        QCOMPARE(ClipboardData::fromMime(mime).has_value(), shared);
    }

    void encodeRefusesTextOverTheLimit()
    {
        const int limit = int(ClipboardData::MAX_BODY_BYTES);
        QVERIFY(ClipboardData::encode({ QString(limit, 'a'), {} }));
        QVERIFY(!ClipboardData::encode({ QString(limit + 1, 'a'), {} }));
    }

    void imageSurvivesEncodeAndDecode()
    {
        QImage image(3, 2, QImage::Format_RGB32);
        image.fill(Qt::red);
        const auto body = ClipboardData::encode({ {}, image });
        QVERIFY(body);
        const auto item = ClipboardData::decode("image/png", *body);
        QVERIFY(item);
        QCOMPARE(item->image.convertToFormat(QImage::Format_RGB32), image);
    }

    void decodeKeepsOnlyThePixels()
    {
        // A tag that Qt does not know, in a table with room for one more
        QByteArray profile = QColorSpace(QColorSpace::AdobeRgb).iccProfile();
        const quint32 tags = qFromBigEndian<quint32>(profile.constData() + 128);
        const int end = 132 + int(tags) * 12;
        for (quint32 i = 0; i < tags; i++) {
            char* offset = profile.data() + 132 + i * 12 + 4;
            qToBigEndian<quint32>(qFromBigEndian<quint32>(offset) + 12, offset);
        }
        QByteArray entry("evil");
        entry.resize(12);
        qToBigEndian<quint32>(quint32(profile.size()) + 12, entry.data() + 4);
        qToBigEndian<quint32>(16, entry.data() + 8);
        profile.insert(end, entry);
        profile.append("evil bytes here!");
        qToBigEndian<quint32>(tags + 1, profile.data() + 128);
        qToBigEndian<quint32>(quint32(profile.size()), profile.data());

        QImage image(2, 1, QImage::Format_ARGB32);
        image.fill(QColor(10, 200, 30, 128));
        image.setText("Comment", "from the host");
        image.setColorSpace(QColorSpace::fromIccProfile(profile));
        QVERIFY(image.colorSpace().iccProfile().contains("evil bytes here!"));
        QByteArray body;
        QBuffer buffer(&body);
        QVERIFY(image.save(&buffer, "PNG"));
        QVERIFY(QImage::fromData(body, "PNG").colorSpace().iccProfile().contains("evil bytes here!"));

        const auto item = ClipboardData::decode("image/png", body);
        QVERIFY(item);
        const QImage pasted = QImage::fromData(ClipboardData::encode(*item).value_or(QByteArray()), "PNG");
        QCOMPARE(pasted.size(), QSize(2, 1));
        QCOMPARE(pasted.pixelColor(0, 0).alpha(), 128);
        QVERIFY(!pasted.colorSpace().iccProfile().contains("evil"));
        QVERIFY(pasted.textKeys().isEmpty());
    }

    void decodeRefusesBadBodies_data()
    {
        QTest::addColumn<QByteArray>("type");
        QTest::addColumn<QByteArray>("body");

        QByteArray huge = png(1, 1);
        qToBigEndian<quint32>(0xFFFFFFFF, huge.data() + 16);
        qToBigEndian<quint32>(0xFFFFFFFF, huge.data() + 20);
        QTest::newRow("too many pixels") << QByteArray("image/png") << huge;
        QTest::newRow("truncated header") << QByteArray("image/png") << png(1, 1).left(20);
        QTest::newRow("not a PNG") << QByteArray("image/png") << QByteArray(64, 'x');
        QTest::newRow("other type") << QByteArray("text/html") << QByteArray("<b>");
        QTest::newRow("empty") << QByteArray("text/plain") << QByteArray();
    }

    void decodeRefusesBadBodies()
    {
        QFETCH(QByteArray, type);
        QFETCH(QByteArray, body);
        QVERIFY(!ClipboardData::decode(type, body));
    }

    void stopsWhenTheHostDoesNotShare_data()
    {
        QTest::addColumn<QByteArray>("answer");
        QTest::newRow("stock host") << FakeHost::answer("200 OK", {}, "<root status_code=\"404\"/>");
        QTest::newRow("no desktop") << FakeHost::answer("501 Not Implemented", SEQ_7);
    }

    void stopsWhenTheHostDoesNotShare()
    {
        QFETCH(QByteArray, answer);
        FakeHost host;
        host.onRequest = [&](const FakeHost::Request&) { return answer; };
        const std::unique_ptr<ClipboardWorker> client(worker(host));
        QSignalSpy ready(client.get(), &ClipboardWorker::ready);
        QSignalSpy stopped(client.get(), &ClipboardWorker::stopped);

        client->start();
        QVERIFY(stopped.wait());
        QCOMPARE(ready.count(), 0);
        QCOMPARE(host.requests.size(), 1);
    }

    void probesAgainWhileTheSessionIsNotRunning()
    {
        FakeHost host;
        host.onRequest = [&](const FakeHost::Request&) {
            return host.requests.size() == 1 ? FakeHost::answer("403 Forbidden", SEQ_7)
                                             : FakeHost::answer("204 No Content", SEQ_7);
        };
        const std::unique_ptr<ClipboardWorker> client(worker(host));
        client->m_RetryMs = 0;
        QSignalSpy ready(client.get(), &ClipboardWorker::ready);

        client->start();
        QVERIFY(ready.wait());
        QCOMPARE(host.requests[1].line, QByteArray("GET " + PATH));
    }

    void receivesItemsNewerThanTheProbe()
    {
        FakeHost host;
        host.onRequest = [](const FakeHost::Request& request) {
            if (request.line == "GET " + PATH) {
                return FakeHost::answer("204 No Content", SEQ_7);
            }
            if (request.line == "GET " + PATH + "?after=7") {
                return FakeHost::answer("200 OK", "X-Remote-Ultra-Clipboard: 9\r\n"
                                                  "Content-Type: text/plain; charset=utf-8\r\n", "ol\xc3\xa1");
            }
            return QByteArray();
        };
        const std::unique_ptr<ClipboardWorker> client(worker(host));
        QString text;
        connect(client.get(), &ClipboardWorker::received, this, [&](quint64, const ClipboardItem& item) { text = item.text; });

        client->start();
        QTRY_COMPARE(host.requests.size(), 3);
        QCOMPARE(text, QString::fromUtf8("ol\xc3\xa1"));
        QCOMPARE(host.requests[2].line, QByteArray("GET " + PATH + "?after=9"));
        QVERIFY(host.requests[2].head.toLower().contains("x-remote-ultra-session: token"));
    }

    void repeatsAPollThatTimedOut()
    {
        FakeHost host;
        host.onRequest = [](const FakeHost::Request& request) {
            return request.line.contains("after") ? QByteArray() : FakeHost::answer("204 No Content", SEQ_7);
        };
        const std::unique_ptr<ClipboardWorker> client(worker(host));
        client->m_RetryMs = 60 * 60 * 1000; // repeated at once, not as after a failure
        connect(client.get(), &ClipboardWorker::ready, this, [&]() { client->m_IdleTimeoutMs = 50; });

        client->start();
        QTRY_VERIFY(host.requests.size() >= 3);
        QCOMPARE(host.requests[2].line, QByteArray("GET " + PATH + "?after=7"));
    }

    void stopsOnABodyOverTheLimit()
    {
        FakeHost host;
        host.onRequest = [](const FakeHost::Request& request) {
            return request.line.contains("after")
                       ? QByteArray("HTTP/1.1 200 OK\r\n" + SEQ_7 + "Content-Length: 16777217\r\n\r\nx")
                       : FakeHost::answer("204 No Content", SEQ_7);
        };
        const std::unique_ptr<ClipboardWorker> client(worker(host));
        QSignalSpy stopped(client.get(), &ClipboardWorker::stopped);

        client->start();
        QVERIFY(stopped.wait());
    }

    void sendReportsTheChangeOnceTheHostHasIt()
    {
        FakeHost host;
        host.onRequest = [](const FakeHost::Request& request) {
            return request.line.contains("after") ? QByteArray() : FakeHost::answer("204 No Content", SEQ_7);
        };
        const std::unique_ptr<ClipboardWorker> client(worker(host));
        QSignalSpy sent(client.get(), &ClipboardWorker::sent);
        connect(client.get(), &ClipboardWorker::ready, this, [&]() { client->send({ "text", {} }, "id"); });

        client->start();
        QVERIFY(sent.wait());
        QCOMPARE(sent[0][0].toByteArray(), QByteArray("id"));
        const auto post = std::find_if(host.requests.cbegin(), host.requests.cend(), [](const FakeHost::Request& request) {
            return request.line == "POST " + PATH;
        });
        QVERIFY(post != host.requests.cend());
        QCOMPARE(post->body, QByteArray("text"));
        QVERIFY(post->head.toLower().contains("content-type: text/plain; charset=utf-8"));
    }

    void refusedSendIsNotReportedAsSent()
    {
        FakeHost host;
        bool refused = false;
        host.onRequest = [&](const FakeHost::Request& request) {
            if (request.line.startsWith("POST")) {
                refused = true;
                return FakeHost::answer("403 Forbidden", SEQ_7);
            }
            return refused ? FakeHost::answer("501 Not Implemented", SEQ_7) : FakeHost::answer("204 No Content", SEQ_7);
        };
        const std::unique_ptr<ClipboardWorker> client(worker(host));
        client->m_RetryMs = 0;
        QSignalSpy sent(client.get(), &ClipboardWorker::sent);
        QSignalSpy stopped(client.get(), &ClipboardWorker::stopped);
        connect(client.get(), &ClipboardWorker::ready, this, [&]() { client->send({ "text", {} }, "id"); });

        client->start();
        QVERIFY(stopped.wait());
        QCOMPARE(sent.count(), 0);
    }

    // The host has item 9, larger than what a window in the background downloads
    static QByteArray largeItem(const FakeHost::Request& request)
    {
        if (request.line == "GET " + PATH) {
            return FakeHost::answer("204 No Content", SEQ_7);
        }
        if (request.line.endsWith("after=7") || request.line.endsWith("after=8")) {
            return FakeHost::answer("200 OK", "X-Remote-Ultra-Clipboard: 9\r\nContent-Type: text/plain\r\n",
                                    QByteArray(int(ClipboardData::MAX_BACKGROUND_BYTES) + 1, 'a'));
        }
        return QByteArray();
    }

    void largeItemWaitsForTheFocus()
    {
        FakeHost host;
        host.onRequest = largeItem;
        const std::unique_ptr<ClipboardWorker> client(worker(host));
        QSignalSpy arriving(client.get(), &ClipboardWorker::arriving);
        QSignalSpy received(client.get(), &ClipboardWorker::received);

        client->start();
        QTRY_COMPARE(host.requests.size(), 3);
        QCOMPARE(host.requests[2].line, QByteArray("GET " + PATH + "?after=9"));
        QCOMPARE(arriving.count(), 1);
        QCOMPARE(received.count(), 0);

        client->setFocused(true);
        client->fetch(9);
        QVERIFY(received.wait());
        QCOMPARE(received[0][0].toULongLong(), 9);
        QCOMPARE(host.requests[3].line, QByteArray("GET " + PATH + "?after=8"));
    }

    void focusedWindowReceivesALargeItemAtOnce()
    {
        FakeHost host;
        host.onRequest = largeItem;
        const std::unique_ptr<ClipboardWorker> client(worker(host));
        QSignalSpy received(client.get(), &ClipboardWorker::received);

        client->setFocused(true);
        client->start();
        QVERIFY(received.wait());
        QCOMPARE(host.requests[1].line, QByteArray("GET " + PATH + "?after=7"));
    }

    void endOfTheStreamDoesNotWaitForAnImageBeingEncoded()
    {
        static QSemaphore encoding, release;
        FakeHost host;
        host.onRequest = [](const FakeHost::Request& request) {
            return request.line.contains("after") ? QByteArray() : FakeHost::answer("204 No Content", SEQ_7);
        };
        ClipboardWorker* client = worker(host);
        client->m_Encode = [](const ClipboardItem&) -> std::optional<QByteArray> {
            encoding.release();
            release.acquire();
            return std::nullopt;
        };
        QThread thread;
        client->moveToThread(&thread);
        connect(&thread, &QThread::started, client, &ClipboardWorker::start);
        connect(&thread, &QThread::finished, client, &QObject::deleteLater);
        connect(client, &ClipboardWorker::ready, client, [client]() { client->send({ "image", {} }, "id"); });

        thread.start();
        QTRY_COMPARE(encoding.available(), 1);
        thread.quit();
        const bool ended = thread.wait(5000); // only a failure takes this long
        release.release();
        thread.wait();
        QVERIFY(ended);
    }

    void focusedWindowWritesAndTheOthersDropTheItem()
    {
        Desktop desktop;
        Window first(desktop), second(desktop);
        first.receive(1, "host");
        second.receive(1, "host");

        second.window.focused(true);
        QCOMPARE(desktop.text(), QString("host"));
        desktop.copy("mine");
        first.window.focused(true);
        QCOMPARE(desktop.text(), QString("mine"));
        QCOMPARE(first.sent, QStringList("mine"));
    }

    void itemStillDownloadingNeverReplacesALaterLocalCopy()
    {
        Desktop desktop;
        Window window(desktop);
        window.window.arriving(1);
        desktop.copy("mine");
        window.receive(1, "host");
        window.window.focused(true);
        QCOMPARE(desktop.text(), QString("mine"));
        QCOMPARE(window.sent, QStringList("mine"));
    }

    void droppedItemStaysDroppedWhenAnnouncedAgain()
    {
        Desktop desktop;
        Window window(desktop);
        window.window.arriving(1);
        window.window.focused(true);
        QCOMPARE(window.fetched, QList<quint64>({ 1 }));
        desktop.copy("mine");
        window.window.focused(true);
        window.receive(1, "host");
        window.window.focused(true);
        QCOMPARE(desktop.text(), QString("mine"));
    }

    void skippedItemIsFetchedAndWrittenWithFocus()
    {
        Desktop desktop;
        Window window(desktop);
        desktop.copy("older");
        window.window.arriving(1);
        window.window.focused(true);
        QCOMPARE(window.fetched, QList<quint64>({ 1 }));
        QVERIFY(window.sent.isEmpty());

        window.receive(1, "host");
        window.window.focused(true);
        QCOMPARE(desktop.text(), QString("host"));
    }

    void contentTheHostHasIsNotSentByOtherWindowsOrLaterOnes()
    {
        Desktop desktop;
        Window first(desktop), second(desktop);
        desktop.copy("mine");
        first.window.focused(true);
        QCOMPARE(first.sent, QStringList("mine"));

        second.window.focused(true);
        Window relaunched(desktop);
        relaunched.window.focused(true);
        QVERIFY(second.sent.isEmpty());
        QVERIFY(relaunched.sent.isEmpty());

        desktop.copy("mine"); // on purpose: the host may have something else by now
        second.window.focused(true);
        QCOMPARE(second.sent, QStringList("mine"));
    }

    void contentThatDidNotReachTheHostIsSentByTheNextWindow()
    {
        Desktop desktop;
        Window first(desktop), second(desktop);
        first.reachesHost = false;
        desktop.copy("mine");
        first.window.focused(true);
        second.window.focused(true);
        QCOMPARE(second.sent, QStringList("mine"));
    }

    void contentCopiedAgainAfterAHostItemIsSent()
    {
        Desktop desktop;
        desktop.identifiesContent = true;
        Window first(desktop), second(desktop);
        desktop.copy("mine");
        first.window.focused(true);
        second.window.focused(true);
        QVERIFY(second.sent.isEmpty());

        first.receive(1, "host");
        first.window.focused(true);
        desktop.copy("mine");
        second.window.focused(true);
        QCOMPARE(second.sent, QStringList("mine"));
    }

    void contentCopiedAgainAfterSomethingUnsharedIsSent()
    {
        Desktop desktop;
        desktop.identifiesContent = true;
        Window window(desktop);
        desktop.copy("mine");
        window.window.focused(true);

        window.receive(1, "host");
        desktop.copy("password");
        desktop.mime->setData(WINDOWS_FORMAT("Clipboard Viewer Ignore"), "");
        window.window.focused(true);
        desktop.copy("mine");
        window.window.focused(true);
        QCOMPARE(window.sent, QStringList({ "mine", "mine" }));
    }

    void clearingTheRecordLeavesNoFile()
    {
        Desktop desktop;
        const SentRecord record(desktop.record());
        record.set({});
        QVERIFY(!QFile::exists(desktop.record()));
        record.set("one");
        record.set({});
        QVERIFY(!QFile::exists(desktop.record()));
    }

    void contentIsSentAgainOnceTheRecordIsCleared()
    {
        Desktop desktop;
        desktop.identifiesContent = true;
        desktop.copy("mine");
        Window(desktop).window.focused(true);
        SentRecord(desktop.record()).set({}); // as for a stream that the user opens

        Window opened(desktop);
        opened.window.focused(true);
        QCOMPARE(opened.sent, QStringList("mine"));
    }

    void contentWithoutAnIdentityIsNeverRecorded()
    {
        Desktop desktop;
        const SentRecord record(desktop.record());
        record.set("one");
        QVERIFY(record.contains("one"));
        QVERIFY(!record.contains("two"));
        record.set({});
        QVERIFY(!record.contains("one"));
        QVERIFY(!record.contains({}));
    }

#if !defined(Q_OS_WIN32) && !defined(Q_OS_MACOS)
    void receivedImageIsEncodedAgain()
    {
        FakeHost host;
        const QByteArray body = png(3, 2) + "trailing bytes of the host";
        host.onRequest = [&](const FakeHost::Request& request) {
            if (request.line == "GET " + PATH) {
                return FakeHost::answer("204 No Content", SEQ_7);
            }
            return request.line.endsWith("after=7")
                       ? FakeHost::answer("200 OK", "X-Remote-Ultra-Clipboard: 9\r\nContent-Type: image/png\r\n", body)
                       : QByteArray();
        };
        const std::unique_ptr<ClipboardWorker> client(worker(host));
        std::optional<ClipboardItem> item;
        connect(client.get(), &ClipboardWorker::received, this, [&](quint64, const ClipboardItem& got) { item = got; });

        client->start();
        QTRY_VERIFY(item);
        QCOMPARE(QImage::fromData(item->png, "PNG").size(), QSize(3, 2));
        QVERIFY(!item->png.contains("trailing"));
        QVERIFY(item->image.isNull());
    }
#endif

    void contentRenderedForTheReadIsSentOnce()
    {
        Desktop desktop;
        Window first(desktop), second(desktop);
        desktop.copy("mine");
        desktop.changesOnRead = 1;
        first.window.focused(true);
        second.window.focused(true);
        first.window.focused(true);
        QCOMPARE(first.sent, QStringList("mine"));
        QVERIFY(second.sent.isEmpty());
    }

    void nothingIsSentBeforeTheHostIsReady()
    {
        Desktop desktop;
        Window window(desktop);
        desktop.copy("mine");
        window.window.focused(false);
        QVERIFY(window.sent.isEmpty());
        window.window.focused(true);
        QCOMPARE(window.sent, QStringList("mine"));
    }
};

REGISTER_TEST(TestClipboard)
#include "tst_clipboard.moc"
