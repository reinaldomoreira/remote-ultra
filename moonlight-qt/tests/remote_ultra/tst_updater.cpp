#include "runner.h"
#include "remote_ultra/brand.h"
#include "remote_ultra/macupdate.h"
#include "remote_ultra/updater.h"
#include "settings/streamingpreferences.h"

#include <QCryptographicHash>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>

#include <openssl/evp.h>

#ifdef Q_OS_WIN32
#include <qt_windows.h>
#include <msi.h>
#endif

// A key that lives as long as the test
class Key
{
public:
    Key()
    {
        EVP_PKEY_CTX* context = EVP_PKEY_CTX_new_id(EVP_PKEY_ED25519, nullptr);
        EVP_PKEY_keygen_init(context);
        EVP_PKEY_keygen(context, &m_Key);
        EVP_PKEY_CTX_free(context);
    }

    ~Key()
    {
        EVP_PKEY_free(m_Key);
    }

    QByteArray publicKey() const
    {
        QByteArray key(32, 0);
        size_t size = size_t(key.size());
        EVP_PKEY_get_raw_public_key(m_Key, reinterpret_cast<unsigned char*>(key.data()), &size);
        return key;
    }

    QByteArray sign(const QByteArray& data) const
    {
        QByteArray signature(64, 0);
        size_t size = size_t(signature.size());
        EVP_MD_CTX* context = EVP_MD_CTX_new();
        EVP_DigestSignInit(context, nullptr, nullptr, nullptr, m_Key);
        EVP_DigestSign(context, reinterpret_cast<unsigned char*>(signature.data()), &size,
                       reinterpret_cast<const unsigned char*>(data.constData()), size_t(data.size()));
        EVP_MD_CTX_free(context);
        return signature;
    }

private:
    Q_DISABLE_COPY(Key)
    EVP_PKEY* m_Key = nullptr;
};

// Feed, installer and host in one
class Server : public QTcpServer
{
public:
    QHash<QString, QByteArray> files;
    QHash<QString, QByteArray> redirects;
    QStringList requests;
    std::function<void(const QString& path)> beforeAnswer = [](const QString&) {};

    Server()
    {
        listen(QHostAddress::LocalHost);
        connect(this, &QTcpServer::newConnection, this, [this] {
            QTcpSocket* socket = nextPendingConnection();
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            connect(socket, &QTcpSocket::readyRead, this, [this, socket] {
                if (!socket->peek(64 * 1024).contains("\r\n\r\n")) {
                    return;
                }
                const QString path = QString::fromLatin1(socket->readAll().split(' ').value(1));
                requests.append(path);
                beforeAnswer(path);
                if (redirects.contains(path)) {
                    socket->write("HTTP/1.1 302 Found\r\nLocation: " + redirects[path] + "\r\nContent-Length: 0\r\n\r\n");
                    socket->disconnectFromHost();
                    return;
                }
                const QByteArray body = files.value(path);
                socket->write(files.contains(path) ? "HTTP/1.1 200 OK\r\n" : "HTTP/1.1 404 Not Found\r\n");
                socket->write("Content-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
                socket->disconnectFromHost();
            });
        });
    }

    QString address() const
    {
        return "http://127.0.0.1:" + QString::number(serverPort());
    }
};

class TestUpdater : public QObject
{
    Q_OBJECT

    const QString HOMEPAGE = "https://example.com/ours";
    const QByteArray INSTALLER = QByteArray("installer ").repeated(20000);

    QTemporaryDir m_Dir;
    QString m_Name;
    Key m_Key;

    static QJsonObject feed(const QString& homepage, const QByteArray& installer)
    {
        return {
            { "format", 1 },
            { "product", Brand::value("id") },
            { "system", UpdateFeed::SYSTEM },
            { "version", "2.0.0" },
            { "url", homepage + "/new.msi" },
            { "size", installer.size() },
            { "sha256", QString::fromLatin1(QCryptographicHash::hash(installer, QCryptographicHash::Sha256).toHex()) },
        };
    }

    std::optional<Update> read(const QJsonObject& feed, const QString& currentVersion = "1.0.0") const
    {
        const QByteArray data = QJsonDocument(feed).toJson();
        return UpdateFeed::read(data, m_Key.sign(data), { m_Key.publicKey() }, HOMEPAGE, currentVersion);
    }

    void publish(Server& server) const
    {
        const QByteArray data = QJsonDocument(feed(server.address(), INSTALLER)).toJson();
        server.files = {
            { "/feed.json", data },
            { "/feed.json.sig", m_Key.sign(data) },
            { "/new.msi", INSTALLER },
            { "/serverinfo", "<state>SUNSHINE_SERVER_FREE</state>" },
        };
    }

    Updater::Config config(const Server& server) const
    {
        return {
            server.address(), "/feed.json", { m_Key.publicKey() }, "1.0.0", QUrl(server.address() + "/serverinfo"),
            [](const QString& path, const Update& update) { return update.matches(path); },
        };
    }

    static QStringList leftovers()
    {
        return QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/updates").entryList(QDir::Files);
    }

    // Each check begins with a question to the host, over a manager of its own
    static bool isAsking(const Updater& updater)
    {
        return !updater.findChildren<QNetworkAccessManager*>().isEmpty();
    }

    // Returns once the check has ended, found or not
    static bool finds(Updater& updater, const Server& server, const QString& lastRequest = "/feed.json.sig")
    {
        QSignalSpy found(&updater, &Updater::found);
        updater.check();
        return QTest::qWaitFor([&] { return server.requests.contains(lastRequest); }) &&
                (!found.isEmpty() || found.wait(1000));
    }

private slots:
    void initTestCase()
    {
        QVERIFY(m_Dir.isValid());
        m_Name = QCoreApplication::applicationName();
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName("remote-ultra-tests");
        QCoreApplication::setApplicationName("updater-" + QString::number(QCoreApplication::applicationPid()));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_Dir.path());
    }

    void init()
    {
        QSettings().clear();
        StreamingPreferences::get()->reload();
    }

    void cleanupTestCase()
    {
        QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).removeRecursively();
        QStandardPaths::setTestModeEnabled(false);
        QCoreApplication::setOrganizationName(QString());
        QCoreApplication::setApplicationName(m_Name);
    }

    void feedOfOursIsRead()
    {
        const auto update = read(feed(HOMEPAGE, INSTALLER));
        QVERIFY(update);
        QCOMPARE(update->version, QString("2.0.0"));
        QCOMPARE(update->url, QUrl(HOMEPAGE + "/new.msi"));
        QCOMPARE(update->size, qint64(INSTALLER.size()));
    }

    void secondKeyIsAcceptedToo()
    {
        const QByteArray data = QJsonDocument(feed(HOMEPAGE, INSTALLER)).toJson();
        QVERIFY(UpdateFeed::read(data, m_Key.sign(data), { Key().publicKey(), m_Key.publicKey() }, HOMEPAGE, "1.0.0"));
    }

    void unsignedFeedIsRefused()
    {
        const QByteArray data = QJsonDocument(feed(HOMEPAGE, INSTALLER)).toJson();
        const QByteArray signature = m_Key.sign(data);
        const QList<QByteArray> keys { m_Key.publicKey() };
        QVERIFY(!UpdateFeed::read(data + ' ', signature, keys, HOMEPAGE, "1.0.0"));
        QVERIFY(!UpdateFeed::read(data, QByteArray(), keys, HOMEPAGE, "1.0.0"));
        QVERIFY(!UpdateFeed::read(data, Key().sign(data), keys, HOMEPAGE, "1.0.0"));
        QVERIFY(!UpdateFeed::read(data, signature, {}, HOMEPAGE, "1.0.0"));
        QVERIFY(!UpdateFeed::read(data, signature, { QByteArray() }, HOMEPAGE, "1.0.0"));
    }

    void signedFeedWithWrongValuesIsRefused_data()
    {
        QTest::addColumn<QString>("name");
        QTest::addColumn<QJsonValue>("value");
        QTest::newRow("format") << "format" << QJsonValue(2);
        QTest::newRow("product") << "product" << QJsonValue("com.example.other");
        QTest::newRow("system") << "system" << QJsonValue("other");
        QTest::newRow("short version") << "version" << QJsonValue("3.0");
        QTest::newRow("version with more") << "version" << QJsonValue("3.0.0\n");
        QTest::newRow("another site") << "url" << QJsonValue("https://example.org/ours/new.msi");
        QTest::newRow("a site that begins alike") << "url" << QJsonValue("https://example.com/ours.org/new.msi");
        QTest::newRow("a neighbour") << "url" << QJsonValue("https://example.com/ours/../theirs/new.msi");
        QTest::newRow("http") << "url" << QJsonValue("http://example.com/ours/new.msi");
        QTest::newRow("a folder in the name") << "url" << QJsonValue("https://example.com/ours/..%2Fnew.msi");
        QTest::newRow("a quote in the name") << "url" << QJsonValue("https://example.com/ours/new%22.msi");
        QTest::newRow("another kind of file") << "url" << QJsonValue("https://example.com/ours/new.exe");
        QTest::newRow("no size") << "size" << QJsonValue(0);
        QTest::newRow("huge") << "size" << QJsonValue(1e12);
        QTest::newRow("hash") << "sha256" << QJsonValue("abcd");
    }

    void signedFeedWithWrongValuesIsRefused()
    {
        QFETCH(QString, name);
        QFETCH(QJsonValue, value);
        QJsonObject values = feed(HOMEPAGE, INSTALLER);
        values[name] = value;
        QVERIFY(!read(values));
    }

    void onlyNewerVersionIsOffered()
    {
        const QJsonObject values = feed(HOMEPAGE, INSTALLER);
        QVERIFY(read(values, "1.10.0"));
        QVERIFY(!read(values, "2.0.0"));
        QVERIFY(!read(values, "2.0.1"));
        QVERIFY(!read(values, "10.0.0"));
    }

    void homePageIsEncrypted()
    {
        QVERIFY(Brand::value("homepage").startsWith("https://"));
    }

    void feedOfTheReleaseScriptIsRead()
    {
#if !defined(Q_OS_UNIX) || defined(Q_OS_DARWIN)
        QSKIP("Releases are signed on Linux");
#endif
        const QString installer = m_Dir.filePath("new.msi");
        const QString key = m_Dir.filePath("key.pem");
        QFile file(installer);
        QVERIFY(file.open(QIODevice::WriteOnly) && file.write(INSTALLER) == INSTALLER.size());
        file.close();
        const auto removeKey = qScopeGuard([&] { QFile::remove(key); });
        QCOMPARE(QProcess::execute("openssl", { "genpkey", "-algorithm", "ed25519", "-out", key }), 0);
        QProcess openssl;
        openssl.start("openssl", { "pkey", "-in", key, "-pubout", "-outform", "DER" });
        QVERIFY(openssl.waitForFinished());
        const QByteArray publicKey = openssl.readAllStandardOutput().right(32);

        QFile keyFile(key), updates(m_Dir.filePath("updates.json"));
        QVERIFY(keyFile.open(QIODevice::ReadOnly) && updates.open(QIODevice::WriteOnly));
        QProcess script;
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        environment.insert("UPDATE_KEY", keyFile.readAll());
        script.setProcessEnvironment(environment);
        script.setProcessChannelMode(QProcess::ForwardedChannels);

        // Not a key that the clients know
        script.start("bash", { PACKAGING_DIR "/sign-update.sh", installer });
        QVERIFY(script.waitForFinished());
        QVERIFY(script.exitCode() != 0);

        updates.write(QJsonDocument(QJsonObject { { "feed", "/latest/feed.json" },
                                                  { "publicKeys", QJsonArray { QString(publicKey.toBase64()) } } }).toJson());
        updates.close();
        script.start("bash", { PACKAGING_DIR "/sign-update.sh", installer, updates.fileName() });
        QVERIFY(script.waitForFinished());
        QCOMPARE(script.exitCode(), 0);

        QFile feed(m_Dir.filePath("feed.json")), signature(m_Dir.filePath("feed.json.sig"));
        QVERIFY(feed.open(QIODevice::ReadOnly) && signature.open(QIODevice::ReadOnly));
        const auto update = UpdateFeed::read(feed.readAll(), signature.readAll(), { publicKey }, Brand::value("homepage"), "0.0.0");
        QVERIFY(update);
        QVERIFY(update->matches(installer));
        QCOMPARE(update->url.toString(), Brand::value("homepage") + "/releases/download/v" + update->version + "/new.msi");

        // macOS has a feed of its own
        QVERIFY(updates.open(QIODevice::ReadWrite));
        const QByteArray values = updates.readAll().replace("feed.json", "feed-SYSTEM.json");
        QVERIFY(updates.resize(0) && updates.seek(0) && updates.write(values) == values.size());
        updates.close();
        QVERIFY(QFile::copy(installer, m_Dir.filePath("new.dmg")));
        script.start("bash", { PACKAGING_DIR "/sign-update.sh", m_Dir.filePath("new.dmg"), updates.fileName() });
        QVERIFY(script.waitForFinished());
        QFile macFeed(m_Dir.filePath("feed-macos.json"));
        QVERIFY(macFeed.open(QIODevice::ReadOnly));
        const QJsonObject mac = QJsonDocument::fromJson(macFeed.readAll()).object();
        QCOMPARE(mac["system"].toString(), QString("macos"));
        QVERIFY(mac["url"].toString().endsWith("/new.dmg"));
    }

    void updateIsFoundAndStarted()
    {
        Server server;
        publish(server);
        Updater updater(config(server));
        QVERIFY(finds(updater, server));
        QCOMPARE(updater.version(), QString("2.0.0"));

        QSignalSpy started(&updater, &Updater::started);
        updater.install();
        QVERIFY(started.wait());
        QCOMPARE(updater.percent(), 100);
        QCOMPARE(leftovers(), QStringList("new.msi")); // for the installer

        Updater next(config(server));
        QVERIFY(leftovers().isEmpty());
    }

    void looksOnceADay()
    {
        Server server;
        publish(server);
        Updater updater(config(server));
        QVERIFY(finds(updater, server));

        QTRY_VERIFY(!isAsking(updater));
        server.requests.clear();
        QSignalSpy found(&updater, &Updater::found);
        updater.check();
        QVERIFY(!isAsking(updater));
        QSettings settings;
        settings.setValue("lastupdatecheck", settings.value("lastupdatecheck").toLongLong() - 24 * 60 * 60);
        settings.sync();
        updater.check();
        QVERIFY(found.wait());
        QCOMPARE(server.requests.count("/feed.json"), 1);
    }

    void nobodyIsContactedWithoutPermission_data()
    {
        QTest::addColumn<bool>("contactInternet");
        QTest::addColumn<bool>("checkForUpdates");
        QTest::addColumn<bool>("hasKey");
        QTest::newRow("internet off") << false << true << true;
        QTest::newRow("updates off") << true << false << true;
        QTest::newRow("no key") << true << true << false;
    }

    void nobodyIsContactedWithoutPermission()
    {
        QFETCH(bool, contactInternet);
        QFETCH(bool, checkForUpdates);
        QFETCH(bool, hasKey);
        Server server;
        publish(server);
        Updater::Config values = config(server);
        if (!hasKey) {
            values.keys.clear();
        }
        StreamingPreferences::get()->contactInternet = contactInternet;
        StreamingPreferences::get()->checkForUpdates = checkForUpdates;

        Updater updater(values);
        updater.check();
        QVERIFY(!isAsking(updater));
        QCOMPARE(updater.available(), hasKey);
        QVERIFY(server.requests.isEmpty());

        // The refused check left nothing running: the next one is the first to ask
        StreamingPreferences::get()->contactInternet = true;
        StreamingPreferences::get()->checkForUpdates = true;
        QCOMPARE(finds(updater, server), hasKey);
        QCOMPARE(server.requests.count("/feed.json"), hasKey ? 1 : 0);
    }

    void hostThatHangsCountsAsControlled()
    {
        QTcpServer silent;
        QVERIFY(silent.listen(QHostAddress::LocalHost));
        Server server;
        publish(server);
        Updater::Config values = config(server);
        values.host = QUrl("http://127.0.0.1:" + QString::number(silent.serverPort()));
        values.hostTimeoutMs = 100;
        Updater updater(values);
        updater.check();
        QVERIFY(isAsking(updater));
        QTRY_VERIFY(!isAsking(updater));
        QVERIFY(!QSettings().contains("lastupdatecheck")); // written before the feed is asked for
    }

    void otherProgramOnTheHostsPortLeadsNowhere()
    {
        Server server;
        publish(server);
        server.redirects["/serverinfo"] = "/elsewhere";
        Updater updater(config(server));
        QVERIFY(finds(updater, server));
        QVERIFY(!server.requests.contains("/elsewhere"));
    }

    void controlledComputerIsLeftAlone_data()
    {
        QTest::addColumn<QByteArray>("answer");
        QTest::newRow("app or desktop") << QByteArray("<state>SUNSHINE_SERVER_BUSY</state>");
        QTest::newRow("monitors alone") << QByteArray("<state>SUNSHINE_SERVER_FREE</state><RuStreaming>1</RuStreaming>");
    }

    void controlledComputerIsLeftAlone()
    {
        QFETCH(QByteArray, answer);
        Server server;
        publish(server);
        server.files["/serverinfo"] = answer;
        Updater updater(config(server));
        QVERIFY(!finds(updater, server, "/serverinfo"));
        QCOMPARE(server.requests, QStringList("/serverinfo"));
    }

    void computerWithoutAHostIsUpdated()
    {
        Server server;
        publish(server);
        Updater::Config values = config(server);
        {
            QTcpServer closed;
            QVERIFY(closed.listen(QHostAddress::LocalHost));
            values.host = QUrl("http://127.0.0.1:" + QString::number(closed.serverPort()));
        }
        Updater updater(values);
        QSignalSpy found(&updater, &Updater::found);
        updater.check();
        QVERIFY(found.wait(10000)); // Windows takes seconds to find out
    }

    void installerWaitsForWhoConnectedDuringTheDownload()
    {
        Server server;
        publish(server);
        Updater updater(config(server));
        QVERIFY(finds(updater, server));
        server.beforeAnswer = [&](const QString& path) {
            if (path == "/new.msi") {
                server.files["/serverinfo"] = "<state>SUNSHINE_SERVER_BUSY</state>";
            }
        };
        QSignalSpy started(&updater, &Updater::started);
        QSignalSpy failed(&updater, &Updater::failed);
        updater.install();
        QVERIFY(failed.wait());
        QCOMPARE(failed.first().first().toBool(), true);
        QVERIFY(started.isEmpty());
        QVERIFY(leftovers().isEmpty());
    }

    void wrongInstallerIsRefused_data()
    {
        QTest::addColumn<QByteArray>("installer");
        QByteArray changed = INSTALLER;
        changed[changed.size() / 2] = 'X';
        QTest::newRow("changed") << changed;
        QTest::newRow("longer") << INSTALLER + "more";
        QTest::newRow("shorter") << INSTALLER.chopped(1);
    }

    void wrongInstallerIsRefused()
    {
        QFETCH(QByteArray, installer);
        Server server;
        publish(server);
        server.files["/new.msi"] = installer;
        Updater updater(config(server));
        QVERIFY(finds(updater, server));
        QSignalSpy started(&updater, &Updater::started);
        QSignalSpy failed(&updater, &Updater::failed);
        updater.install();
        QVERIFY(failed.wait());
        QCOMPARE(failed.first().first().toBool(), false);
        QVERIFY(started.isEmpty());
        QVERIFY(leftovers().isEmpty());
    }

    void canceledDownloadStartsNothing()
    {
        Server server;
        publish(server);
        Updater updater(config(server));
        QVERIFY(finds(updater, server));
        QSignalSpy started(&updater, &Updater::started);
        QSignalSpy failed(&updater, &Updater::failed);
        server.beforeAnswer = [&](const QString& path) {
            if (path == "/new.msi") {
                updater.cancel();
            }
        };
        updater.install();
        QVERIFY(QTest::qWaitFor([&] { return server.requests.contains("/new.msi"); }));
        QVERIFY(leftovers().isEmpty());

        // It can be tried again
        server.beforeAnswer = [](const QString&) {};
        updater.install();
        QVERIFY(started.wait());
        QCOMPARE(started.size(), 1);
        QVERIFY(failed.isEmpty());
    }

    void failedPreparationInstallsNothing()
    {
        Server server;
        publish(server);
        Updater::Config values = config(server);
        QThread* thread = nullptr;
        values.prepare = [&](const QString&, const Update&) {
            thread = QThread::currentThread();
            return false;
        };
        Updater updater(values);
        QVERIFY(finds(updater, server));
        QSignalSpy started(&updater, &Updater::started);
        QSignalSpy failed(&updater, &Updater::failed);
        updater.install();
        QVERIFY(failed.wait());
        QVERIFY(thread && thread != QThread::currentThread());
        QVERIFY(started.isEmpty());
        QVERIFY(leftovers().isEmpty());
    }

    void problemOfAnEarlierTryIsForgotten()
    {
        Server server;
        publish(server);
        Updater::Config values = config(server);
        values.prepare = [](const QString&, const Update&) { return false; };
        values.problem = [] { return QString("old"); };
        Updater updater(values);
        QVERIFY(finds(updater, server));
        QSignalSpy failed(&updater, &Updater::failed);
        updater.install();
        QVERIFY(failed.wait());
        QCOMPARE(updater.problem(), QString("old"));

        server.files.remove("/new.msi");
        updater.install();
        QVERIFY(failed.wait());
        QVERIFY(updater.problem().isEmpty());
    }

    void appThatIsOpenTwiceIsLeftAlone()
    {
        Server server;
        publish(server);
        Updater::Config values = config(server);
        bool isOpen = true;
        values.isOpenElsewhere = [&] { return isOpen; };
        Updater updater(values);
        updater.check();
        QVERIFY(!isAsking(updater));
        isOpen = false;
        QVERIFY(finds(updater, server));
    }

    void updateEndsOnceNobodyStreamsAndTheHostIsReplaced()
    {
        Server server;
        publish(server);
        Updater::Config values = config(server);
        int tries = 0;
        bool works = false, answers = true;
        values.updated = [&](bool hostAnswers) { tries++; answers = hostAnswers; return works; };
        Updater updater(values);
        QVERIFY(finds(updater, server));
        QSignalSpy started(&updater, &Updater::started);
        updater.install();
        QVERIFY(started.wait());
        QCOMPARE(tries, 0);

        Updater next(values);
        server.files["/serverinfo"] = "<state>SUNSHINE_SERVER_BUSY</state>";
        next.check();
        QTRY_VERIFY(!isAsking(next));
        QCOMPARE(tries, 0);

        server.files.remove("/serverinfo"); // it runs on another port, or another program has this one
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("not replaced yet"));
        next.check();
        QTRY_COMPARE(tries, 1);
        QVERIFY(!answers);
        QTRY_VERIFY(!isAsking(next));
        QCOMPARE(leftovers().size(), 1); // to try again

        works = true;
        server.files["/serverinfo"] = "<state>SUNSHINE_SERVER_FREE</state>";
        next.check();
        QTRY_COMPARE(tries, 2);
        QVERIFY(answers);
        QVERIFY(leftovers().isEmpty());
        QTRY_VERIFY(!isAsking(next));
        next.check();
        QTRY_VERIFY(!isAsking(next));
        QCOMPARE(tries, 2);
    }

#ifdef Q_OS_DARWIN
private:
    // Made once: it takes seconds
    QString apps()
    {
        const QString folder = m_Dir.filePath("apps");
        if (!QFile::exists(folder)) {
            QProcess::execute("bash", { TESTS_DIR "/updater-apps.sh", folder });
        }
        return folder;
    }

    QString installNew(const QString& name)
    {
        const QString folder = m_Dir.filePath(name);
        QProcess::execute("/usr/bin/ditto", { apps() + "/installed", folder });
        return folder + '/' + Brand::value("name") + ".app";
    }

    // The folders for new apps, which hold the mount too: it would keep them from being deleted
    static QStringList stagingFolders()
    {
        return QDir(QDir::tempPath() + "/TemporaryItems").entryList({ "NSIRD_*" }, QDir::Dirs);
    }

    // What it answers itself, so that it also has to run
    static QString versionOf(const QString& app)
    {
        QProcess process;
        process.start(app + "/Contents/MacOS/app", { "--version" });
        process.waitForFinished();
        return QString::fromLatin1(process.readAll()).trimmed();
    }

    Update updateWith(const QString& image)
    {
        QFile file(image);
        (void)file.open(QIODevice::ReadOnly);
        const QByteArray data = file.readAll();
        return { "2.0.0", QUrl(), data.size(), QCryptographicHash::hash(data, QCryptographicHash::Sha256) };
    }

private slots:
    void macAppIsReplacedAndOpenedAgain()
    {
        const QString app = installNew("replaced");
        const QStringList before = stagingFolders();
        QFile image(apps() + "/new.dmg");
        QVERIFY(image.open(QIODevice::ReadOnly));
        const QByteArray data = image.readAll();
        Server server;
        publish(server);
        const QByteArray values = QJsonDocument(feed(server.address(), data)).toJson();
        server.files["/feed.json"] = values;
        server.files["/feed.json.sig"] = m_Key.sign(values);
        server.files["/new.msi"] = data;

        QProcess old; // in place of this process, which can't end yet
        old.start("/bin/sleep", { "600" });
        QVERIFY(old.waitForStarted());
        const auto update = std::make_shared<MacUpdate>(app);
        QVERIFY(update->canReplace());
        Updater::Config configuration = config(server);
        configuration.prepare = [&](const QString& path, const Update& values) { return update->stage(path, values, true); };
        configuration.start = [&](const QString&, const Update&) { return update->install(old.processId()); };
        Updater updater(configuration);
        QVERIFY(finds(updater, server));
        QSignalSpy started(&updater, &Updater::started);
        updater.install();
        QVERIFY(started.wait(60000));
        QCOMPARE(versionOf(app), QString("2.0.0"));

        QFile note(app + ".started");
        QVERIFY(!note.exists()); // while the old one still runs
        old.kill();
        old.waitForFinished();
        QTRY_VERIFY_WITH_TIMEOUT(note.size() > 0, 60000);
        QVERIFY(note.open(QIODevice::ReadOnly));
        QCOMPARE(note.readAll(), QByteArray("2.0.0"));
        QTRY_VERIFY_WITH_TIMEOUT(MacUpdate::isRunningElsewhere(), 60000); // macOS lists it a moment after it started
        QVERIFY(note.remove()); // ends it
        QTRY_COMPARE(stagingFolders(), before);
    }

    void wrongMacAppIsRefused_data()
    {
        QTest::addColumn<QString>("image");
        QTest::addColumn<QString>("reason");
        QTest::newRow("older version") << "old" << "product or version";
        QTest::newRow("another product") << "other" << "product or version";
        QTest::newRow("for a newer macOS") << "too-new" << "needs macOS";
        QTest::newRow("does not start") << "does-not-start" << "MacOS/app.*failed";
        QTest::newRow("hangs") << "hangs" << "MacOS/app.*failed";
        QTest::newRow("host for a newer macOS") << "host-too-new" << "new host needs macOS";
        QTest::newRow("damaged") << "damaged" << "signature";
        QTest::newRow("no app") << "empty" << "unable to copy";
    }

    void wrongMacAppIsRefused()
    {
        QFETCH(QString, image);
        QFETCH(QString, reason);
        const QString app = installNew("refused");
        const QString path = apps() + '/' + image + ".dmg";
        QVERIFY(QFile::exists(path));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(reason));
        const QStringList before = stagingFolders();
        {
            MacUpdate update(app, image == "hangs" ? 1000 : 60000);
            QVERIFY(!update.stage(path, updateWith(path), true));
            QVERIFY(stagingFolders().size() > before.size()); // or the check below would prove nothing
            QCOMPARE(update.problem().isEmpty(), !image.contains("too-new"));
        }
        QCOMPARE(stagingFolders(), before);
        QCOMPARE(versionOf(app), QString("1.0.0"));
    }

    void hostForANewerMacDoesNotMatterWhileItIsOff()
    {
        const QString image = apps() + "/host-too-new.dmg";
        MacUpdate update(installNew("without-host"));
        QVERIFY(update.stage(image, updateWith(image), false));
    }

    void certificateIsNoticed()
    {
        QVERIFY(!MacUpdate::hasCertificate(installNew("adhoc")));
        QVERIFY(MacUpdate::hasCertificate("/System/Applications/Calculator.app"));
    }

    void otherImageThanThatOfTheFeedIsNotOpened()
    {
        MacUpdate update(installNew("changed"));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("not the file of the feed"));
        QVERIFY(!update.stage(apps() + "/new.dmg", updateWith(apps() + "/old.dmg"), true));
    }

    void macAppStaysWhenItCantBeReplaced()
    {
        const QString app = installNew("locked");
        const QString image = apps() + "/new.dmg";
        MacUpdate update(app);
        QVERIFY(!update.install(0)); // nothing is ready
        QVERIFY(update.stage(image, updateWith(image), true));

        const QString folder = QFileInfo(app).path();
        const auto permissions = QFile::permissions(folder);
        QVERIFY(QFile::setPermissions(folder, QFile::ReadOwner | QFile::ExeOwner));
        const auto unlock = qScopeGuard([&] { QFile::setPermissions(folder, permissions); });
        QVERIFY(!update.canReplace());
        QVERIFY(!update.install(0));
        QVERIFY(update.problem().contains("App Management"));
        QCOMPARE(versionOf(app), QString("1.0.0"));
    }
#endif

    void updateThatWasNotInstalledIsToldOnce()
    {
        Server server;
        publish(server);
        qputenv("REMOTE_ULTRA_UPDATE_FAILED", "1");
        Updater updater(config(server));
        QSignalSpy failed(&updater, &Updater::failed);
        updater.check();
        QCOMPARE(failed.size(), 1);
        QCOMPARE(failed[0][0].toBool(), false);
        QVERIFY(finds(updater, server));
        QCOMPARE(failed.size(), 1);
    }

#ifdef Q_OS_WIN32
    void openStreamWindowIsLeftAlone()
    {
        Server server;
        publish(server);
        Updater updater(config(server));
        Updater::markStreaming(true);
        updater.check();
        QVERIFY(!isAsking(updater));
        Updater::markStreaming(false);
        QVERIFY(finds(updater, server));
    }

    // Installs a program: updater-installers.ps1 makes the files, on throwaway machines only
    void windowsInstallsOnlyTheRightInstaller()
    {
        const QString folder = qEnvironmentVariable("REMOTE_ULTRA_TEST_INSTALLERS");
        if (folder.isEmpty()) {
            QSKIP("Only on a throwaway machine");
        }
        const QString code = "5B0E3C0E-6C5E-4E0B-9C57-1D0B4C0B7A11";
        const auto update = [&](const QString& name) {
            QFile file(folder + '/' + name);
            (void)file.open(QIODevice::ReadOnly);
            const QByteArray data = file.readAll();
            return Update { "2.0.0", QUrl(), data.size(), QCryptographicHash::hash(data, QCryptographicHash::Sha256) };
        };
        // Instead of the client: writes down what it would know
        const QString client = m_Dir.filePath("client.cmd");
        const QString opened = m_Dir.filePath("opened.txt");
        {
            QFile file(client);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("@>\"%~dp0opened.tmp\" echo failed=%REMOTE_ULTRA_UPDATE_FAILED%\r\n@ren \"%~dp0opened.tmp\" opened.txt\r\n");
        }
        wchar_t product[39];
        const auto isInstalled = [&] {
            return MsiEnumRelatedProductsW(reinterpret_cast<const wchar_t*>(QString('{' + code + '}').utf16()), 0, 0, product) == ERROR_SUCCESS;
        };

        QVERIFY(!Updater::startInstaller(folder + "/missing.msi", update("new.msi"), code, client));
        QVERIFY(!Updater::startInstaller(folder + "/new.msi", update("other.msi"), code, client)); // the hash of another file
        QVERIFY(!Updater::startInstaller(folder + "/old.msi", update("old.msi"), code, client));
        QVERIFY(!Updater::startInstaller(folder + "/other.msi", update("other.msi"), code, client));
        QVERIFY(!Updater::startInstaller(folder + "/test.wxs", update("test.wxs"), code, client));
        QVERIFY(!isInstalled());

        // Nothing is installed: the client opens again
        QVERIFY(Updater::startInstaller(folder + "/fails.msi", update("fails.msi"), code, client));
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(opened), 120000);
        QVERIFY(!isInstalled());
        QFile answer(opened);
        QVERIFY(answer.open(QIODevice::ReadOnly));
        QCOMPARE(answer.readAll().trimmed(), QByteArray("failed=1"));
        QVERIFY(answer.remove());

        const QString path = folder + "/new.msi";
        QVERIFY(Updater::startInstaller(path, update("new.msi"), code, client));
        QVERIFY(!QFile(path).open(QIODevice::ReadWrite)); // the installer holds it
        QVERIFY(!QFile::remove(path));
        QTRY_VERIFY_WITH_TIMEOUT(isInstalled(), 120000);
    }
#endif
};

REGISTER_TEST(TestUpdater)
#include "tst_updater.moc"
