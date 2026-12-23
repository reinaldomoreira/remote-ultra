#include "runner.h"

#include <QCoreApplication>
#include <QProcess>
#include <QTemporaryDir>

class TestTlsSettings : public QObject
{
    Q_OBJECT

private slots:
    void settingsFileOnlyCountsWithoutTheBuiltinSettings_data()
    {
        QTest::addColumn<QString>("mode");
        QTest::addColumn<int>("expected");
        QTest::newRow("default") << "default" << 1; // the cipher fails
        QTest::newRow("built-in") << "builtin" << 0;
    }

    void settingsFileOnlyCountsWithoutTheBuiltinSettings()
    {
#if !defined(Q_OS_WIN32) && !defined(Q_OS_DARWIN)
        QSKIP("Linux keeps the settings of its OpenSSL");
#endif
        QFETCH(QString, mode);
        QFETCH(int, expected);
        QTemporaryDir directory;
        QFile file(directory.filePath("openssl.cnf"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("openssl_conf = init\n[init]\nproviders = providers\n[providers]\nmissing = missing\n"
                   "[missing]\nactivate = 1\nmodule = missing\n");
        file.close();

        // OpenSSL reads its settings once per process: see main.cpp
        QProcess process;
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        environment.insert("OPENSSL_CONF", file.fileName());
        process.setProcessEnvironment(environment);
        process.start(QCoreApplication::applicationFilePath(), { "--use-tls", mode });
        QVERIFY(process.waitForFinished(30000));
        QCOMPARE(process.exitStatus(), QProcess::NormalExit);
        const QByteArray output = process.readAllStandardOutput();
        QVERIFY2(process.exitCode() == expected, output.constData());
    }
};

REGISTER_TEST(TestTlsSettings)
#include "tst_tlssettings.moc"
