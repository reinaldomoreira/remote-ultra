#include "runner.h"
#include "remote_ultra/reconnect.h"

#include <Limelight.h>

using Reconnect::Attempt;

static constexpr qint64 NOW = 1000000000;
static constexpr int BITRATE = 20000;
static constexpr int SOCKET_FAILURE = 10054;

class TestReconnect : public QObject
{
    Q_OBJECT

private slots:
    void retriesOnlyWhatTheNetworkCaused_data()
    {
        QTest::addColumn<int>("errorCode");
        QTest::addColumn<bool>("streamed");
        QTest::addColumn<bool>("reconnecting");
        QTest::addColumn<bool>("retries");

        QTest::newRow("lost while streaming") << -1 << true << false << true;
        QTest::newRow("socket error while streaming") << SOCKET_FAILURE << true << false << true;
        QTest::newRow("lost before the first frame") << -1 << false << false << false;
        QTest::newRow("socket error before the first frame") << SOCKET_FAILURE << false << false << false;
        QTest::newRow("lost again before the first frame") << -1 << false << true << true;
        QTest::newRow("no video on a first launch") << ML_ERROR_NO_VIDEO_TRAFFIC << false << false << false;
        QTest::newRow("no video when reconnecting") << ML_ERROR_NO_VIDEO_TRAFFIC << false << true << true;
        QTest::newRow("no whole frame on a first launch") << ML_ERROR_NO_VIDEO_FRAME << false << false << true;
        QTest::newRow("ended by the host") << ML_ERROR_GRACEFUL_TERMINATION << true << true << false;
        QTest::newRow("early termination") << ML_ERROR_UNEXPECTED_EARLY_TERMINATION << false << true << false;
        QTest::newRow("protected content") << ML_ERROR_PROTECTED_CONTENT << true << true << false;
        QTest::newRow("frame conversion") << ML_ERROR_FRAME_CONVERSION << true << true << false;
        QTest::newRow("another reason from the host") << (int)0x800e9999 << true << true << false;
    }

    void retriesOnlyWhatTheNetworkCaused()
    {
        QFETCH(int, errorCode);
        QFETCH(bool, streamed);
        QFETCH(bool, reconnecting);
        QFETCH(bool, retries);

        std::optional<Attempt> current;
        if (reconnecting) {
            current = Attempt { NOW + 60000, NOW };
        }
        std::optional<qint64> streamedMs;
        if (streamed) {
            streamedMs = 5000;
        }

        QCOMPARE(Reconnect::afterTermination(current, errorCode, streamedMs, BITRATE, NOW).has_value(), retries);
    }

    void firstLossOpensAWindowAtOnce()
    {
        const auto retry = Reconnect::afterTermination(std::nullopt, -1, 0, BITRATE, NOW);

        QVERIFY(retry);
        QCOMPARE(retry->attempt.deadline, NOW + Reconnect::WINDOW_MS);
        QCOMPARE(retry->attempt.delay(NOW), qint64(0));
        QCOMPARE(retry->bitrateKbps, 0);
    }

    void shortStreamKeepsTheWindow()
    {
        const Attempt current { NOW + 1, NOW - 50000 };
        const auto retry = Reconnect::afterTermination(current, -1, Reconnect::STABLE_MS - 1, BITRATE, NOW);

        QVERIFY(retry);
        QCOMPARE(retry->attempt.deadline, current.deadline);
    }

    void stableStreamOpensANewWindow()
    {
        const Attempt expired { NOW - 1, NOW - 50000 };
        const auto retry = Reconnect::afterTermination(expired, -1, Reconnect::STABLE_MS, BITRATE, NOW);

        QVERIFY(retry);
        QCOMPARE(retry->attempt.deadline, NOW + Reconnect::WINDOW_MS);
    }

    void streamThatAlwaysFailsEndsWithTheWindow()
    {
        qint64 now = NOW;
        auto retry = Reconnect::afterTermination(std::nullopt, -1, 1000, BITRATE, now);
        for (int processes = 0; retry && processes < 1000; processes++) {
            now += 1000;
            const auto current = Attempt::decode(retry->attempt.encode(), now);
            retry = Reconnect::afterTermination(current, -1, 1000, BITRATE, now);
        }

        QVERIFY(!retry);
        QCOMPARE(now, NOW + Reconnect::WINDOW_MS);
    }

    void unusableVideoHalvesTheBitrate_data()
    {
        QTest::addColumn<int>("bitrate");
        QTest::addColumn<int>("expected");
        QTest::newRow("half") << 20000 << 10000;
        QTest::newRow("not below the minimum") << 800 << 500;
        QTest::newRow("never raised") << 300 << 300;
    }

    void unusableVideoHalvesTheBitrate()
    {
        QFETCH(int, bitrate);
        QFETCH(int, expected);
        const auto retry = Reconnect::afterTermination(std::nullopt, ML_ERROR_NO_VIDEO_FRAME, std::nullopt, bitrate, NOW);

        QVERIFY(retry);
        QCOMPARE(retry->bitrateKbps, expected);
    }

    void failedLaunchOfTheUserIsNotRetried()
    {
        QVERIFY(!Reconnect::afterFailedLaunch(std::nullopt, NOW));
    }

    void failedAttemptWaitsForTheHost()
    {
        const Attempt current { NOW + 60000, NOW - 5000 };
        const auto retry = Reconnect::afterFailedLaunch(current, NOW);

        QVERIFY(retry);
        QCOMPARE(retry->attempt.deadline, current.deadline);
        QCOMPARE(retry->attempt.delay(NOW), qint64(10000));
        QCOMPARE(retry->attempt.seekTimeout(NOW), qint64(50000));
    }

    void failedAttemptGivesUpIfTheWaitPassesTheDeadline()
    {
        const Attempt current { NOW + Reconnect::FAILED_LAUNCH_DELAY_MS, NOW };

        QVERIFY(!Reconnect::afterFailedLaunch(current, NOW));
    }

    void attemptSurvivesTheEnvironment()
    {
        const auto decoded = Attempt::decode(Attempt { NOW + 60000, NOW + 5000 }.encode(), NOW);

        QVERIFY(decoded);
        QCOMPARE(decoded->deadline, NOW + 60000);
        QCOMPARE(decoded->notBefore, NOW + 5000);
    }

    void clockSetBackDoesNotExtendTheAttempt()
    {
        const qint64 earlier = NOW - 3600000;
        const auto decoded = Attempt::decode(Attempt { NOW + 60000, NOW + 5000 }.encode(), earlier);

        QVERIFY(decoded);
        QCOMPARE(decoded->deadline, earlier + Reconnect::WINDOW_MS);
        QCOMPARE(decoded->notBefore, earlier + Reconnect::FAILED_LAUNCH_DELAY_MS);
    }

    void otherTextIsNotAnAttempt()
    {
        for (const char* text : { "", "1", "1,x", "x,1", "1,2,3" }) {
            QVERIFY2(!Attempt::decode(text, NOW), text);
        }
    }

    void lateProcessStillLooksForTheHost()
    {
        const Attempt expired { NOW - 1, NOW - 5000 };

        QCOMPARE(expired.seekTimeout(NOW), qint64(5000));
    }

    void onlyADesktopStartsAgain()
    {
        QVERIFY(Reconnect::mayStart("Desktop", false));
        QVERIFY(Reconnect::mayStart("Monitor 1: DELL (primary, 2560x1440)", true));
        QVERIFY(!Reconnect::mayStart("Steam Big Picture", false));
    }
};

REGISTER_TEST(TestReconnect)
#include "tst_reconnect.moc"
