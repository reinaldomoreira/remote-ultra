#include "runner.h"
#include "remote_ultra/brand.h"
#include "remote_ultra/product.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>

class TestProduct : public QObject
{
    Q_OBJECT

    QTemporaryDir m_Dir;

    QString addFile(const QString& name)
    {
        const QString path = QDir(m_Dir.path()).filePath(name);
        QDir().mkpath(QFileInfo(path).path());
        QFile file(path);
        (void)file.open(QIODevice::WriteOnly);
        file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
        return path;
    }

private slots:
    void initTestCase()
    {
        QVERIFY(m_Dir.isValid());
    }

    void windowsHostIsBesideItsService()
    {
        const QString host = addFile("Program Files/Ours/sunshine.exe");
        const QString programFiles = QDir::toNativeSeparators(m_Dir.filePath("Program Files"));
        const QString service = '"' + QDir::toNativeSeparators(m_Dir.filePath("Program Files/Ours/tools/sunshinesvc.exe")) + '"';

        QCOMPARE(Product::findWindowsHost(service, programFiles) + "/sunshine.exe", QDir::cleanPath(host));
    }

    void windowsHostOutsideTheProgramFolderIsRefused_data()
    {
        QTest::addColumn<QString>("service");

        QTest::newRow("no service") << "";
        QTest::newRow("elsewhere") << "Users/sunshine/tools/sunshinesvc.exe";
        QTest::newRow("similar name") << "Program Files 2/tools/sunshinesvc.exe";
        QTest::newRow("way out") << "Program Files/../Users/sunshine/tools/sunshinesvc.exe";
        QTest::newRow("other program") << "Program Files/Ours/tools/other.exe";
        QTest::newRow("no host") << "Program Files/Empty/tools/sunshinesvc.exe";
    }

    void windowsHostOutsideTheProgramFolderIsRefused()
    {
        QFETCH(QString, service);
        addFile("Program Files/Ours/sunshine.exe");
        addFile("Program Files 2/sunshine.exe");
        addFile("Users/sunshine/sunshine.exe");

        const QString path = service.isEmpty() ? service : m_Dir.filePath(service);
        QCOMPARE(Product::findWindowsHost(path, m_Dir.filePath("Program Files")), QString());
        QCOMPARE(Product::findWindowsHost(path, QString()), QString());
    }

    void linuxHostNeedsOurPackage()
    {
        const QString host = addFile("sunshine.exe"); // the ending makes it a program on Windows too
        const QString installed = "/opt/" + Brand::value("slug") + "/usr/bin";

        const QString unit = "/usr/lib/systemd/user/host.service";

        QVERIFY(Product::isLinuxHost(installed, host, unit));
        QVERIFY(!Product::isLinuxHost(installed, m_Dir.filePath("missing"), unit));
        QVERIFY(!Product::isLinuxHost("/tmp/.mount_client/usr/bin", host, unit));
        QVERIFY(!Product::isLinuxHost(installed, host, "/home/me/.config/systemd/user/host.service"));
        QVERIFY(!Product::isLinuxHost(installed, host, QString()));
    }
};

REGISTER_TEST(TestProduct)
#include "tst_product.moc"
