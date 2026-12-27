#include "runner.h"
#include "remote_ultra/reconnect.h"

#ifdef Q_OS_WIN32
#include <winsock2.h>
#else
#include <errno.h>
#endif

#include <Limelight.h>

#include "SDL_compat.h"

#include <QCoreApplication>
#include <QProcess>
#include <QUdpSocket>

using Reconnect::Attempt;

static constexpr qint64 NOW = 1000000000;
static constexpr int BITRATE = 20000;
#ifdef Q_OS_WIN32
static constexpr int REFUSED = WSAECONNRESET;
static constexpr int UNREACHABLE = WSAENETUNREACH;
#else
static constexpr int REFUSED = ECONNREFUSED;
static constexpr int UNREACHABLE = ENETUNREACH;
#endif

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
        QTest::newRow("socket error while streaming") << UNREACHABLE << true << false << true;
        QTest::newRow("lost before the first frame") << -1 << false << false << false;
        QTest::newRow("socket error before the first frame") << UNREACHABLE << false << false << false;
        QTest::newRow("lost again before the first frame") << -1 << false << true << true;
        QTest::newRow("no video on a first launch") << ML_ERROR_NO_VIDEO_TRAFFIC << false << false << false;
        QTest::newRow("no video when reconnecting") << ML_ERROR_NO_VIDEO_TRAFFIC << false << true << true;
        QTest::newRow("no whole frame on a first launch") << ML_ERROR_NO_VIDEO_FRAME << false << false << true;
        QTest::newRow("ended by the host") << ML_ERROR_GRACEFUL_TERMINATION << true << true << false;
        QTest::newRow("early termination") << ML_ERROR_UNEXPECTED_EARLY_TERMINATION << false << true << false;
        QTest::newRow("protected content") << ML_ERROR_PROTECTED_CONTENT << true << true << false;
        QTest::newRow("frame conversion") << ML_ERROR_FRAME_CONVERSION << true << true << false;
        QTest::newRow("host asks to reopen") << Reconnect::HOST_ASKS_TO_REOPEN << true << false << true;
        QTest::newRow("signed out on the host") << Reconnect::HOST_SIGNED_OUT << true << false << true;
        QTest::newRow("signed out before the first frame") << Reconnect::HOST_SIGNED_OUT << false << false << true;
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

    void tellsAnEndFromAnOutage_data()
    {
        QTest::addColumn<int>("errorCode");
        QTest::addColumn<quint32>("silentMs");
        QTest::addColumn<bool>("canSend");
        QTest::addColumn<bool>("ended");

        QTest::newRow("disconnected while video flowed") << -1 << 50u << true << true;
        QTest::newRow("disconnected, noticed late") << -1 << 2500u << true << true;
        QTest::newRow("timed out") << -1 << 10000u << true << false;
        QTest::newRow("refused while video flowed") << REFUSED << 1200u << true << true;
        QTest::newRow("refused after an outage") << REFUSED << 10000u << true << false;
        QTest::newRow("reason from an old GFE") << 0x0200 << 50u << true << true;
        QTest::newRow("network down while video flowed") << UNREACHABLE << 50u << true << false;
#ifndef Q_OS_WIN32
        QTest::newRow("firewall, reported as such") << EPERM << 50u << true << false;
#endif
        QTest::newRow("firewall, reported as a disconnect") << -1 << 50u << false << false;
        // Left to afterTermination()
        QTest::newRow("host asks to reopen while audio flows") << Reconnect::HOST_ASKS_TO_REOPEN << 50u << true << false;
        QTest::newRow("signed out while video flows") << Reconnect::HOST_SIGNED_OUT << 50u << true << false;
        QTest::newRow("no whole frame") << ML_ERROR_NO_VIDEO_FRAME << 50u << true << false;
    }

    void tellsAnEndFromAnOutage()
    {
        QFETCH(int, errorCode);
        QFETCH(quint32, silentMs);
        QFETCH(bool, canSend);
        QFETCH(bool, ended);

        QCOMPARE(Reconnect::endedByHost(errorCode, silentMs, canSend), ended);
    }

    void packetThatThisComputerRefusesCantBeSent()
    {
        QUdpSocket host;
        QVERIFY(host.bind(QHostAddress::LocalHost));
        QVERIFY(Reconnect::canSend(QHostAddress::LocalHost, host.localPort()));
#ifndef Q_OS_WIN32 // Windows sends to port 0
        QVERIFY(!Reconnect::canSend(QHostAddress::LocalHost, 0));
#endif
    }

    void newProcessNeedsADisplayToOpenOn()
    {
        QVERIFY(Reconnect::canReopen(true, true));
        QVERIFY(Reconnect::canReopen(true, false));
        QVERIFY(Reconnect::canReopen(false, false));
        QVERIFY(!Reconnect::canReopen(false, true));
    }

    void silenceCountsFromTheLatestSign_data()
    {
        QTest::addColumn<QList<quint32>>("signsOfLife"); // video, audio, connection
        QTest::addColumn<quint32>("now");
        QTest::addColumn<quint32>("silentMs");

        QTest::newRow("audio without video") << QList<quint32> { 5000, 29950, 1000 } << 30000u << 50u;
        QTest::newRow("video without audio") << QList<quint32> { 29950, 5000, 1000 } << 30000u << 50u;
        QTest::newRow("both stopped") << QList<quint32> { 19000, 20000, 1000 } << 30000u << 10000u;
        QTest::newRow("only connected") << QList<quint32> { 0, 0, 1000 } << 4000u << 3000u;
        QTest::newRow("not connected") << QList<quint32> { 0, 0, 0 } << 30000u << 0u;
        QTest::newRow("ticks wrapped") << QList<quint32> { 0xFFFFFF00u, 0xFFFFFFF0u, 1000 } << 16u << 32u;
    }

    void silenceCountsFromTheLatestSign()
    {
        QFETCH(QList<quint32>, signsOfLife);
        QFETCH(quint32, now);
        QFETCH(quint32, silentMs);

        QCOMPARE(Reconnect::silentMs(signsOfLife, now), silentMs);
    }

    void firstLossOpensAWindowAtOnce()
    {
        const auto retry = Reconnect::afterTermination(std::nullopt, -1, 0, BITRATE, NOW);

        QVERIFY(retry);
        QCOMPARE(retry->attempt.deadline, NOW + Reconnect::WINDOW_MS);
        QCOMPARE(retry->attempt.delay(NOW), qint64(0));
        QCOMPARE(retry->bitrateKbps, 0);
    }

    void signOutWaitsForTheHostToStart()
    {
        const auto retry = Reconnect::afterTermination(std::nullopt, Reconnect::HOST_SIGNED_OUT, 5000, BITRATE, NOW);

        QVERIFY(retry);
        QCOMPARE(retry->attempt.deadline, NOW + Reconnect::WINDOW_MS);
        QCOMPARE(retry->attempt.delay(NOW), Reconnect::SIGN_OUT_DELAY_MS);
    }

    void signOutIsRememberedUntilTheStreamIsBack()
    {
        const auto lost = Reconnect::afterTermination(std::nullopt, Reconnect::HOST_SIGNED_OUT, 5000, BITRATE, NOW);
        QVERIFY(lost);
        const auto attempt = Attempt::decode(lost->attempt.encode(), NOW);
        QVERIFY(attempt && attempt->hostSignedOut);

        const auto failed = Reconnect::afterFailedLaunch(attempt, NOW);
        QVERIFY(failed && failed->attempt.hostSignedOut);
        const auto outage = Reconnect::afterTermination(attempt, -1, 5000, BITRATE, NOW);
        QVERIFY(outage && !outage->attempt.hostSignedOut);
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
        QCOMPARE(retry->attempt.fullBitrateKbps, expected < bitrate ? bitrate : 0);
    }

    void loweringAgainRemembersTheFirstBitrate()
    {
        const Attempt lowered { NOW + 60000, NOW, 80000 };
        const auto retry = Reconnect::afterTermination(lowered, ML_ERROR_NO_VIDEO_FRAME, std::nullopt, 40000, NOW);

        QVERIFY(retry);
        QCOMPARE(retry->bitrateKbps, 20000);
        QCOMPARE(retry->attempt.fullBitrateKbps, 80000);
    }

    void shortStreamStaysLowered()
    {
        const Attempt lowered { NOW + 60000, NOW, 80000 };
        const auto retry = Reconnect::afterTermination(lowered, -1, Reconnect::STABLE_MS - 1, 40000, NOW);

        QVERIFY(retry);
        QCOMPARE(retry->bitrateKbps, 0);
        QCOMPARE(retry->attempt.fullBitrateKbps, 80000);
    }

    void stableStreamRestoresTheBitrate()
    {
        const Attempt lowered { NOW + 60000, NOW, 80000 };
        const auto retry = Reconnect::afterTermination(lowered, -1, Reconnect::STABLE_MS, 40000, NOW);

        QVERIFY(retry);
        QCOMPARE(retry->bitrateKbps, 80000);
        QCOMPARE(retry->attempt.fullBitrateKbps, 0);
    }

    void failedLaunchOfTheUserIsNotRetried()
    {
        QVERIFY(!Reconnect::afterFailedLaunch(std::nullopt, NOW));
    }

    void failedAttemptWaitsForTheHost()
    {
        const Attempt current { NOW + 60000, NOW - 5000, 80000 };
        const auto retry = Reconnect::afterFailedLaunch(current, NOW);

        QVERIFY(retry);
        QCOMPARE(retry->attempt.deadline, current.deadline);
        QCOMPARE(retry->attempt.fullBitrateKbps, 80000);
        QCOMPARE(retry->attempt.delay(NOW), qint64(10000));
        QCOMPARE(retry->attempt.seekTimeout(NOW), qint64(50000));
    }

    void failedAttemptGivesUpIfTheWaitPassesTheDeadline()
    {
        const Attempt current { NOW + Reconnect::FAILED_LAUNCH_DELAY_MS, NOW };

        QVERIFY(!Reconnect::afterFailedLaunch(current, NOW));
    }

    void attemptSurvivesEncoding()
    {
        const auto decoded = Attempt::decode(Attempt { NOW + 60000, NOW + 5000, 80000 }.encode(), NOW);

        QVERIFY(decoded);
        QCOMPARE(decoded->deadline, NOW + 60000);
        QCOMPARE(decoded->notBefore, NOW + 5000);
        QCOMPARE(decoded->fullBitrateKbps, 80000);
    }

    void processReadsItsAttemptOnlyOnce_data()
    {
        QTest::addColumn<QString>("value");
        QTest::addColumn<QByteArray>("expected");
        QTest::newRow("reconnecting") << Attempt { NOW, NOW, 80000 }.encode() << QByteArray("80000 cleared");
        QTest::newRow("opened by the user") << QString() << QByteArray("none cleared");
    }

    void processReadsItsAttemptOnlyOnce()
    {
        QFETCH(QString, value);
        QFETCH(QByteArray, expected);
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        if (!value.isEmpty()) {
            environment.insert(Reconnect::ENVIRONMENT_VARIABLE, value);
        }

        QProcess process;
        process.setProcessEnvironment(environment);
        process.start(QCoreApplication::applicationFilePath(), { "--print-attempt" });

        QVERIFY(process.waitForFinished());
        QCOMPARE(process.readAllStandardOutput().simplified(), expected);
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
        for (const char* text : { "", "1", "1,2", "1,2,3", "1,x,0,0", "x,1,0,0", "1,2,x,0", "1,2,3,0,5" }) {
            QVERIFY2(!Attempt::decode(text, NOW), text);
        }
    }

    void lateProcessStillLooksForTheHost()
    {
        const Attempt expired { NOW - 1, NOW - 5000 };

        QCOMPARE(expired.seekTimeout(NOW), qint64(5000));
        QCOMPARE(expired.timeLeft(NOW), 5000);
    }

    void launchGetsOnlyTheTimeLeft()
    {
        QCOMPARE((Attempt { NOW + 60000, NOW }).timeLeft(NOW), 60000);
    }

    void addressIsGoneOnlyIfNoInterfaceHasIt()
    {
        const QHostAddress wifi("192.168.1.20");

        QVERIFY(!Reconnect::isAddressGone(wifi, { QHostAddress("127.0.0.1"), wifi }));
        QVERIFY(!Reconnect::isAddressGone(QHostAddress("::ffff:192.168.1.20"), { wifi }));
        QVERIFY(Reconnect::isAddressGone(wifi, { QHostAddress("127.0.0.1") }));
    }

    void userInputThatMayQuitIsSeen_data()
    {
        QTest::addColumn<quint32>("type");
        QTest::addColumn<bool>("pending");
        QTest::newRow("quit") << quint32(SDL_QUIT) << true;
        QTest::newRow("key") << quint32(SDL_KEYDOWN) << true;
        QTest::newRow("gamepad") << quint32(SDL_CONTROLLERBUTTONDOWN) << true;
        QTest::newRow("mouse movement") << quint32(SDL_MOUSEMOTION) << false;
    }

    void userInputThatMayQuitIsSeen()
    {
        QFETCH(quint32, type);
        QFETCH(bool, pending);
        QCOMPARE(SDL_InitSubSystem(SDL_INIT_EVENTS), 0);
        SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);
        SDL_Event event = {};
        event.type = type;
        SDL_PushEvent(&event);

        const bool result = Reconnect::isUserInputPending();
        SDL_QuitSubSystem(SDL_INIT_EVENTS);

        QCOMPARE(result, pending);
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
