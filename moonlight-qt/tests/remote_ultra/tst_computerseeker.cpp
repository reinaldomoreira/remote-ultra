#include "runner.h"

#include "backend/computerseeker.h"

#include <QSignalSpy>

// In place of the real one, which would search the network. Declares only what ComputerSeeker uses.
class ComputerManager : public QObject
{
    Q_OBJECT

public:
    void startPolling();
    void stopPollingAsync();
    void addNewHostManually(QString address);
    QVector<QSharedPointer<NvComputer>> getComputers();

    QVector<QSharedPointer<NvComputer>> hosts;
    QStringList added;

signals:
    void computerStateChanged(QSharedPointer<NvComputer> computer);
};

void ComputerManager::startPolling() {}
void ComputerManager::stopPollingAsync() {}
void ComputerManager::addNewHostManually(QString address) { added.append(address); }
QVector<QSharedPointer<NvComputer>> ComputerManager::getComputers() { return hosts; }

class TestComputerSeeker : public QObject
{
    Q_OBJECT

private slots:
    void cleanup()
    {
        qunsetenv("REMOTE_ULTRA_LAUNCHED");
    }

    void findsTheHost_data()
    {
        QTest::addColumn<QString>("wanted");
        QTest::addColumn<bool>("launched");
        QTest::addColumn<bool>("found");
        for (const bool launched : { false, true }) {
            const char* who = launched ? "launched process" : "user";
            QTest::addRow("%s, id", who) << "ID-1" << launched << true;
            QTest::addRow("%s, id from the key", who) << "spki-1" << launched << true;
            QTest::addRow("%s, name", who) << "Desk" << launched << !launched;
            QTest::addRow("%s, address", who) << "192.0.2.1" << launched << !launched;
        }
    }

    void findsTheHost()
    {
        QFETCH(QString, wanted);
        QFETCH(bool, launched);
        QFETCH(bool, found);
        if (launched) {
            qputenv("REMOTE_ULTRA_LAUNCHED", "1");
        }

        const auto host = QSharedPointer<NvComputer>::create();
        host->state = NvComputer::CS_ONLINE;
        host->uuid = "id-1";
        host->serverId = "spki-1";
        host->name = "desk";
        host->manualAddress = NvAddress("192.0.2.1", 47989);
        ComputerManager manager;
        manager.hosts = { host };

        ComputerSeeker seeker(&manager, wanted);
        QSignalSpy spy(&seeker, &ComputerSeeker::computerFound);
        seeker.start(60000);
        emit manager.computerStateChanged(host);

        QCOMPARE(spy.count(), found ? 1 : 0);
    }

    void messagesNameTheHost()
    {
        qputenv("REMOTE_ULTRA_LAUNCHED", "1");
        const auto host = QSharedPointer<NvComputer>::create();
        host->uuid = "id-1";
        host->name = "desk";
        ComputerManager manager;
        manager.hosts = { host };

        QCOMPARE(ComputerSeeker(&manager, "id-1").computerName(), "desk");
        QCOMPARE(ComputerSeeker(&manager, "unknown").computerName(), "unknown");
    }

    void onlyWhatTheUserTypedIsLookedUp_data()
    {
        QTest::addColumn<bool>("launched");
        QTest::newRow("user") << false;
        QTest::newRow("launched process") << true;
    }

    void onlyWhatTheUserTypedIsLookedUp()
    {
        QFETCH(bool, launched);
        if (launched) {
            qputenv("REMOTE_ULTRA_LAUNCHED", "1");
        }
        ComputerManager manager;
        ComputerSeeker(&manager, "unknown").start(60000);
        QCOMPARE(manager.added, launched ? QStringList() : QStringList("unknown"));
    }
};

REGISTER_TEST(TestComputerSeeker)
#include "tst_computerseeker.moc"
