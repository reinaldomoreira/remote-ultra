#include "runner.h"
#include "remote_ultra/internet.h"
#include "settings/mappingfetcher.h"
#include "settings/streamingpreferences.h"

#include <Limelight.h>

#include <QNetworkProxy>
#include <QNetworkReply>
#include <QSettings>
#include <QTemporaryDir>

// In place of the real ones, which would use the network
static int s_Contacts = 0;

int LiFindExternalAddressIP4(const char*, unsigned short, unsigned int*)
{
    s_Contacts++;
    return 0;
}

unsigned int LiTestClientConnectivity(const char*, unsigned short, unsigned int)
{
    s_Contacts++;
    return 0;
}

class TestInternet : public QObject
{
    Q_OBJECT

    QTemporaryDir m_Dir;
    QString m_Name;

    // As the Windows installer, for all users
    static void setMachineValue(const QVariant& value)
    {
        QSettings machine(QSettings::IniFormat, QSettings::SystemScope, QCoreApplication::organizationName(), QCoreApplication::applicationName());
        value.isValid() ? machine.setValue("contactinternet", value) : machine.remove("contactinternet");
        machine.sync();
        QCOMPARE(machine.status(), QSettings::NoError);
    }

    static void addStates()
    {
        QTest::addColumn<bool>("allowed");
        QTest::newRow("on") << true;
        QTest::newRow("off") << false;
    }

private slots:
    void initTestCase()
    {
        QVERIFY(m_Dir.isValid());
        m_Name = QCoreApplication::applicationName();
        QCoreApplication::setOrganizationName("remote-ultra-tests");
        QCoreApplication::setApplicationName("internet");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_Dir.path());
        QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, m_Dir.filePath("machine"));
        StreamingPreferences::get()->reload();

        // Downloads fail on this computer, before they reach the network
        QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::HttpProxy, "127.0.0.1", 1));
    }

    void cleanupTestCase()
    {
        QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::DefaultProxy));
        StreamingPreferences::get()->contactInternet = true;
        QCoreApplication::setOrganizationName(QString());
        QCoreApplication::setApplicationName(m_Name);
    }

    void init()
    {
        setMachineValue(QVariant());
        QSettings().clear();
        StreamingPreferences::get()->reload();
    }

    void allowedByDefault()
    {
        QVERIFY(Internet::allowed());
    }

    void machineValueCountsWithoutAChoice()
    {
        setMachineValue(0);

        StreamingPreferences::get()->reload();

        QVERIFY(!Internet::allowed());
    }

    void savingWithoutAChoiceKeepsFollowingTheMachine()
    {
        StreamingPreferences* prefs = StreamingPreferences::get();
        prefs->save();
        setMachineValue(0);

        prefs->reload();

        QVERIFY(!Internet::allowed());
    }

    void machineValueChangedWhileOpenIsNotOverwritten()
    {
        StreamingPreferences* prefs = StreamingPreferences::get();
        setMachineValue(0);
        prefs->save();

        prefs->reload();

        QVERIFY(!Internet::allowed());
    }

    void changingBackIsAChoiceToo()
    {
        StreamingPreferences* prefs = StreamingPreferences::get();
        prefs->contactInternet = false;
        prefs->save();
        prefs->contactInternet = true;
        prefs->save();
        setMachineValue(0);

        prefs->reload();

        QVERIFY(Internet::allowed());
    }

    void choiceWinsOverTheMachine_data() { addStates(); }
    void choiceWinsOverTheMachine()
    {
        QFETCH(bool, allowed);
        StreamingPreferences* prefs = StreamingPreferences::get();
        setMachineValue(allowed ? 0 : 1);
        prefs->reload();
        prefs->contactInternet = allowed;
        prefs->save();

        prefs->reload();

        QCOMPARE(Internet::allowed(), allowed);
    }

    void choiceIsSaved()
    {
        StreamingPreferences* prefs = StreamingPreferences::get();
        prefs->contactInternet = false;
        prefs->save();
        prefs->contactInternet = true;

        prefs->reload();

        QVERIFY(!Internet::allowed());
    }

    void externalAddressIsLookedUpOnlyIfAllowed_data() { addStates(); }
    void externalAddressIsLookedUpOnlyIfAllowed()
    {
        QFETCH(bool, allowed);
        StreamingPreferences::get()->contactInternet = allowed;
        s_Contacts = 0;

        unsigned int address = 0;
        const int error = Internet::findExternalAddressIP4("stun.invalid", 3478, &address);

        QCOMPARE(s_Contacts, allowed ? 1 : 0);
        QCOMPARE(error == 0, allowed);
    }

    void connectionIsTestedOnlyIfAllowed_data() { addStates(); }
    void connectionIsTestedOnlyIfAllowed()
    {
        QFETCH(bool, allowed);
        StreamingPreferences::get()->contactInternet = allowed;
        s_Contacts = 0;

        const unsigned int result = Internet::testClientConnectivity("conntest.invalid", 443, ML_PORT_FLAG_ALL);

        QCOMPARE(s_Contacts, allowed ? 1 : 0);
        QCOMPARE(result, allowed ? 0u : ML_TEST_RESULT_INCONCLUSIVE); // never "nothing is blocked" without a test
    }

    void gamepadMappingsAreDownloadedOnlyIfAllowed_data() { addStates(); }
    void gamepadMappingsAreDownloadedOnlyIfAllowed()
    {
        QFETCH(bool, allowed);
        StreamingPreferences::get()->contactInternet = allowed;

        MappingFetcher fetcher;
        fetcher.start();

        QCOMPARE(fetcher.findChildren<QNetworkReply*>().size(), allowed ? 1 : 0);
    }
};

REGISTER_TEST(TestInternet)
#include "tst_internet.moc"
