#include "runner.h"
#include "remote_ultra/windowstate.h"

#include <QSettings>
#include <QTemporaryDir>

using WindowState::State;
using WindowState::placement;

static const QRect LEFT(-1920, 0, 1920, 1080);
static const QRect PRIMARY(0, 0, 2560, 1440);
static const QSize SIZE(1280, 720);

class TestWindowState : public QObject
{
    Q_OBJECT

    QTemporaryDir m_Dir;

    // Half a pixel rounds differently between Qt versions
    static bool isCentered(const QRect& rect, const QRect& screen)
    {
        const QPoint offset = rect.center() - screen.center();
        return qAbs(offset.x()) <= 1 && qAbs(offset.y()) <= 1;
    }

private slots:
    void initTestCase()
    {
        QVERIFY(m_Dir.isValid());
        QCoreApplication::setOrganizationName("remote-ultra-tests");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_Dir.path());
    }

    void savedStateIsLoaded()
    {
        WindowState::save("a/b", 7, { QRect(-10, 20, 300, 200), true });

        std::optional<State> state = WindowState::load("a/b", 7);
        QVERIFY(state.has_value());
        QCOMPARE(state->geometry, QRect(-10, 20, 300, 200));
        QVERIFY(state->fullscreen);
    }

    void maximizingKeepsTheWindowedGeometry()
    {
        const QRect windowed(100, 100, 800, 600);
        WindowState::save("max", 7, { windowed });
        WindowState::save("max", 7, { PRIMARY, false, true, 2 });

        std::optional<State> state = WindowState::load("max", 7);
        QVERIFY(state.has_value());
        QVERIFY(state->maximized);
        QCOMPARE(state->windowMode, 2);
        QCOMPARE(placement(state, 0, { LEFT, PRIMARY }, SIZE), windowed);
    }

    void unknownWindowHasNoState()
    {
        WindowState::save("known", 7, { QRect(0, 0, 300, 200), false });

        QVERIFY(!WindowState::load("known", 8));
        QVERIFY(!WindowState::load("other", 7));
    }

    void visiblePositionIsRestored()
    {
        QRect geometry(-1800, 50, 800, 600);
        QCOMPARE(placement(State { geometry, false }, 1, { PRIMARY, LEFT }, SIZE), geometry);
    }

    void positionOffEveryScreenFallsBackToTheMonitorScreen()
    {
        State saved { QRect(-1800, 50, 800, 600), false };
        QCOMPARE(placement(saved, 0, { PRIMARY }, SIZE)->center(), PRIMARY.center());
    }

    void unreachableTitleBarCountsAsOffScreen()
    {
        State saved { QRect(100, -400, 800, 600), false };
        QCOMPARE(placement(saved, 0, { PRIMARY }, SIZE)->center(), PRIMARY.center());
    }

    void fullscreenRestoresOnlyTheScreen()
    {
        QRect geometry = *placement(State { LEFT, true }, 1, { PRIMARY, LEFT }, SIZE);
        QCOMPARE(geometry.size(), SIZE);
        QVERIFY(isCentered(geometry, LEFT));
    }

    void maximizedOnAnotherScreenThanTheWindowedGeometryUsesThatScreen()
    {
        State saved { LEFT, false, true, 2, QRect(100, 100, 800, 600) };
        QCOMPARE(placement(saved, 1, { PRIMARY, LEFT }, SIZE)->center(), LEFT.center());
    }

    void firstRunFollowsTheScreensFromLeftToRight()
    {
        QVERIFY(isCentered(*placement({}, 0, { PRIMARY, LEFT }, SIZE), LEFT));
        QVERIFY(isCentered(*placement({}, 1, { PRIMARY, LEFT }, SIZE), PRIMARY));
    }

    void firstRunShrinksToTheScreenKeepingTheShape()
    {
        QCOMPARE(placement({}, 0, { LEFT }, QSize(3840, 2160))->size(), QSize(1536, 864));
    }

    void moreMonitorsThanScreensKeepsTheDefault()
    {
        QVERIFY(!placement({}, 2, { PRIMARY, LEFT }, SIZE));
        QVERIFY(!placement({}, -1, { PRIMARY, LEFT }, SIZE));
    }
};

REGISTER_TEST(TestWindowState)
#include "tst_windowstate.moc"
