#include "runner.h"

#include "backend/nvhttp.h"

#include <QTemporaryDir>

class TestAppList : public QObject
{
    Q_OBJECT

private slots:
    void appWithMonitorElementIsAMonitor()
    {
        const auto apps = NvHTTP::parseAppList(
            "<root status_code=\"200\">"
            "<App><IsHdrSupported>1</IsHdrSupported><AppTitle>Desktop</AppTitle><ID>1</ID></App>"
            "<App><AppTitle>Monitor 1: DELL (primary, 2560x1440)</AppTitle><ID>2</ID>"
            "<RemoteUltraMonitor>1</RemoteUltraMonitor></App>"
            "</root>");

        QCOMPARE(apps.count(), 2);
        QVERIFY(!apps[0].isMonitor);
        QVERIFY(apps[1].isMonitor);
        QCOMPARE(apps[1].id, 2);
        QCOMPARE(apps[1].name, QString("Monitor 1: DELL (primary, 2560x1440)"));
    }

    void virtualMonitorEntryIsAMonitorOfItsOwnKind()
    {
        const auto apps = NvHTTP::parseAppList(
            "<root status_code=\"200\">"
            "<App><AppTitle>Monitor 1</AppTitle><ID>1</ID><RemoteUltraMonitor>1</RemoteUltraMonitor></App>"
            "<App><AppTitle>Virtual monitor</AppTitle><ID>2</ID><RemoteUltraMonitor>2</RemoteUltraMonitor></App>"
            "</root>");

        QCOMPARE(apps.count(), 2);
        QVERIFY(!apps[0].isVirtualMonitor);
        QVERIFY(apps[1].isMonitor);
        QVERIFY(apps[1].isVirtualMonitor);
    }

    void stockAppListHasNoMonitors()
    {
        const auto apps = NvHTTP::parseAppList(
            "<root status_code=\"200\">"
            "<App><AppTitle>Desktop</AppTitle><ID>1</ID></App>"
            "<App><AppTitle>Monitor 1</AppTitle><ID>2</ID></App>"
            "</root>");

        QCOMPARE(apps.count(), 2);
        QVERIFY(!apps[0].isMonitor);
        QVERIFY(!apps[1].isMonitor);
    }

    void onlyAMonitorIsFoundByItsId()
    {
        NvApp app;
        app.id = 42;
        app.name = "Monitor 1";
        QVERIFY(!app.isMonitorWithId("42"));

        app.isMonitor = true;
        QVERIFY(app.isMonitorWithId("42"));
        QVERIFY(!app.isMonitorWithId("4"));
        QVERIFY(!app.isMonitorWithId("Monitor 1"));
    }

    void savedAppIsReadBackUnchanged_data()
    {
        QTest::addColumn<bool>("isMonitor");
        QTest::addColumn<bool>("isVirtualMonitor");
        QTest::newRow("monitor") << true << false;
        QTest::newRow("virtual monitor") << true << true;
        QTest::newRow("app") << false << false;
    }

    void savedAppIsReadBackUnchanged()
    {
        QFETCH(bool, isMonitor);
        QFETCH(bool, isVirtualMonitor);
        QTemporaryDir dir;
        QSettings settings(dir.filePath("apps.ini"), QSettings::IniFormat);
        NvApp app;
        app.id = 7;
        app.name = "Monitor 1";
        app.isMonitor = isMonitor;
        app.isVirtualMonitor = isVirtualMonitor;

        app.serialize(settings);

        QCOMPARE(NvApp(settings).isMonitor, isMonitor);
        QCOMPARE(NvApp(settings).isVirtualMonitor, isVirtualMonitor);
        QVERIFY(NvApp(settings) == app);
    }

    void appSavedBeforeMonitorsExistedIsNotAMonitor()
    {
        QTemporaryDir dir;
        QSettings settings(dir.filePath("apps.ini"), QSettings::IniFormat);
        settings.setValue("name", "Desktop");
        settings.setValue("id", 1);

        QVERIFY(!NvApp(settings).isMonitor);
    }
};

REGISTER_TEST(TestAppList)
#include "tst_applist.moc"
