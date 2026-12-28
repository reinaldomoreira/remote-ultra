#include "runner.h"
#include "remote_ultra/networkreport.h"

#include <QDir>
#include <QFile>
#include <QSet>
#include <QSettings>
#include <QTemporaryDir>
#include <QThread>

#include <atomic>
#include <memory>
#include <vector>

using Attempt = NetworkReport::Attempt;
using Kind = ConnectionPath::Kind;

static Attempt attempt(Kind path, std::optional<int> firstFrameMs, const QString& stage = {}, int error = 0)
{
    Attempt result;
    result.time = 1700000000;
    result.path = path;
    result.firstFrameMs = firstFrameMs;
    result.stage = stage;
    result.error = error;
    return result;
}

class TestNetworkReport : public QObject
{
    Q_OBJECT

private slots:
    void init()
    {
        m_Dir = std::make_unique<QTemporaryDir>();
        QVERIFY(m_Dir->isValid());
        m_Path = m_Dir->filePath("new/report.jsonl");
    }

    void videoWithinTheLimitIsASuccess()
    {
        QVERIFY(attempt(Kind::LocalNetwork, NetworkReport::SUCCESS_MS).succeeded());
        QVERIFY(!attempt(Kind::LocalNetwork, NetworkReport::SUCCESS_MS + 1).succeeded());
        QVERIFY(!attempt(Kind::LocalNetwork, std::nullopt).succeeded());
    }

    void theFirstFailureStays()
    {
        Attempt failed;
        failed.fail("RTSP handshake", 5);
        failed.fail("waiting for video", -100);
        QCOMPARE(failed.stage, QString("RTSP handshake"));
        QCOMPARE(failed.error, 5);
    }

    void closingEarlyLeavesNothing()
    {
        QVERIFY(!NetworkReport::finished(attempt(Kind::Vpn, std::nullopt), NetworkReport::SUCCESS_MS - 1));
    }

    void givingUpAfterTheLimitIsAFailure()
    {
        const auto result = NetworkReport::finished(attempt(Kind::Vpn, std::nullopt), NetworkReport::SUCCESS_MS);
        QVERIFY(result);
        QCOMPARE(result->stage, QString("no video in time"));
    }

    void lateVideoIsAFailureWithItsTime()
    {
        const auto result = NetworkReport::finished(attempt(Kind::Vpn, 20000), 60000);
        QVERIFY(result);
        QCOMPARE(result->stage, QString("no video in time"));
        QCOMPARE(result->firstFrameMs, std::optional<int>(20000));
    }

    void readsWhatItWrote()
    {
        Attempt written = attempt(Kind::InternetIPv6, std::nullopt, "launch request", 503);
        written.hostNetwork = "1;v4=cgnat;v6=pinholed";
        written.continued = true;
        QVERIFY(NetworkReport::add(m_Path, written));
        QVERIFY(NetworkReport::add(m_Path, attempt(Kind::LocalNetwork, 900)));

        const auto attempts = NetworkReport::read(m_Path);
        QCOMPARE(attempts.size(), 2);
        QCOMPARE(attempts[0].time, written.time);
        QCOMPARE(attempts[0].path, written.path);
        QCOMPARE(attempts[0].hostNetwork, written.hostNetwork);
        QVERIFY(attempts[0].continued);
        QCOMPARE(attempts[0].stage, written.stage);
        QCOMPARE(attempts[0].error, written.error);
        QVERIFY(!attempts[0].firstFrameMs);
        QCOMPARE(attempts[1].firstFrameMs, std::optional<int>(900));
    }

    void tunnelIsItsOwnKindOfPath()
    {
        QVERIFY(NetworkReport::add(m_Path, attempt(Kind::Tunnel, std::nullopt, "opening a direct path", 1)));

        QFile file(m_Path);
        QVERIFY(file.open(QIODevice::ReadOnly) && file.readAll().contains("\"path\":\"tunnel\""));
        QCOMPARE(NetworkReport::read(m_Path).value(0).path, Kind::Tunnel);
    }

    void keepsNoOtherTextOfTheHost_data()
    {
        QTest::addColumn<QString>("text");
        QTest::newRow("address") << "1;v4=203.0.113.7;v6=none";
        QTest::newRow("after the fields") << "1;v4=mapped;v6=none;name=Office";
        QTest::newRow("another line") << "1;v4=mapped;v6=none\n";
    }

    void keepsNoOtherTextOfTheHost()
    {
        QFETCH(QString, text);
        Attempt written = attempt(Kind::InternetIPv4, 900);
        written.hostNetwork = text;
        QVERIFY(NetworkReport::add(m_Path, written));
        QCOMPARE(NetworkReport::read(m_Path).value(0).hostNetwork, QString());
    }

    void damagedLinesAreSkipped()
    {
        QVERIFY(NetworkReport::add(m_Path, attempt(Kind::LocalNetwork, 900)));
        QFile file(m_Path);
        QVERIFY(file.open(QIODevice::Append));
        file.write("{\"time\":\"20");
        file.close();
        QVERIFY(NetworkReport::add(m_Path, attempt(Kind::Vpn, 900)));
        QCOMPARE(NetworkReport::read(m_Path).size(), 2);
    }

    void aFileItCannotReadStays()
    {
        QVERIFY(QDir().mkpath(m_Path)); // a folder: no system lets it be read as a file
        QVERIFY(!NetworkReport::add(m_Path, attempt(Kind::Vpn, 900)));
        QVERIFY(QFileInfo(m_Path).isDir());
    }

    void theOldestAttemptsAreDropped()
    {
        QVERIFY(NetworkReport::add(m_Path, attempt(Kind::LocalNetwork, 0)));
        QFile file(m_Path);
        QVERIFY(file.open(QIODevice::ReadWrite));
        file.write(file.readAll().repeated(NetworkReport::MAX_ATTEMPTS - 1)); // now full
        file.close();
        QCOMPARE(NetworkReport::read(m_Path).size(), NetworkReport::MAX_ATTEMPTS);

        QVERIFY(NetworkReport::add(m_Path, attempt(Kind::Vpn, 900)));
        const auto attempts = NetworkReport::read(m_Path);
        QCOMPARE(attempts.size(), NetworkReport::MAX_ATTEMPTS);
        QCOMPARE(attempts.last().path, Kind::Vpn);
    }

    void writersAtTheSameTimeLoseNothing()
    {
        // Each window writes once, when its stream ends
        constexpr int WRITERS = 8;
        std::atomic<int> refused{0};
        std::vector<std::unique_ptr<QThread>> writers;
        for (int writer = 0; writer < WRITERS; writer++) {
            writers.emplace_back(QThread::create([this, writer, &refused] {
                if (!NetworkReport::add(m_Path, attempt(Kind::Vpn, writer))) {
                    refused++;
                }
            }));
            writers.back()->start();
        }
        for (auto& writer : writers) {
            QVERIFY(writer->wait(60000));
        }
        QCOMPARE(refused.load(), 0);

        QSet<int> times;
        for (const Attempt& read : NetworkReport::read(m_Path)) {
            times.insert(read.firstFrameMs.value_or(-1));
        }
        QCOMPARE(times.size(), WRITERS);
    }

    void summarizesEachPath()
    {
        QList<Attempt> attempts {
            attempt(Kind::LocalNetwork, 800),
            attempt(Kind::InternetIPv4, 3000),
            attempt(Kind::InternetIPv4, 1000),
            attempt(Kind::InternetIPv4, 2000),
            attempt(Kind::InternetIPv4, std::nullopt, "launch request", 5),
            attempt(Kind::InternetIPv4, std::nullopt, "RTSP handshake", 5),
            attempt(Kind::InternetIPv4, std::nullopt, "RTSP handshake", 6),
        };
        attempts.append(attempt(Kind::InternetIPv4, std::nullopt, "name resolution", 1));
        attempts.last().continued = true;

        const QStringList lines = NetworkReport::summary(attempts).split('\n');
        QCOMPARE(lines.size(), 4);
        QCOMPARE(lines[1], QString("Local network: 1 of 1 attempts worked; typical time to the first video: 0.8 s"));
        QCOMPARE(lines[2], QString("Internet (IPv4): 3 of 6 attempts worked; typical time to the first video: 2.0 s; "
                                   "most common failure: RTSP handshake (2)"));
        QCOMPARE(lines[3], QString("Streams opened again, after a loss or a change: 0 of 1 attempts worked; "
                                   "most common failure: name resolution (1)"));
    }

    void aPortableCopyKeepsItInItsFolder()
    {
        const QSettings::Format format = QSettings::defaultFormat();
        QSettings::setDefaultFormat(QSettings::IniFormat);
        const QString path = NetworkReport::filePath();
        QSettings::setDefaultFormat(format);
        QCOMPARE(path, QDir::currentPath() + "/network-report.jsonl");
    }

    void saysThatNothingWasRecorded()
    {
        QCOMPARE(NetworkReport::summary(NetworkReport::read(m_Path)), QString("No stream has been recorded yet."));
    }

private:
    std::unique_ptr<QTemporaryDir> m_Dir;
    QString m_Path;
};

REGISTER_TEST(TestNetworkReport)
#include "tst_networkreport.moc"
