// The other tests of this program put a stand-in in place of the library, so the real one gets another name here
#define tunnel real_tunnel
#include "../../../tunnel/packets.cpp"
#include "../../../tunnel/tunnel.cpp"
#include "../../../tunnel/tests/cases.h"

#include "accountvectors.h"
#include "runner.h"

class TestTunnel : public QObject
{
    Q_OBJECT

private slots:
    void cases_data()
    {
        QTest::addColumn<QString>("name");
        for (const auto& entry : tunnel_cases::all()) {
            QTest::newRow(entry.first.c_str()) << QString::fromStdString(entry.first);
        }
    }

    void cases()
    {
        QFETCH(QString, name);
        QCOMPARE(QString::fromStdString(tunnel_cases::all().at(name.toStdString())()), QString());
    }

    void sharedPackets()
    {
        const QJsonObject file = vectors("tunnel");
        const QByteArray raw = bytes(file["keys"].toObject(), "from_client");
        tunnel::Key key {};
        QCOMPARE(raw.size(), int(key.size()));
        std::copy(raw.begin(), raw.end(), key.begin());
        tunnel::Opener opener(key);
        QVERIFY(!file["packets"].toArray().isEmpty() && !file["bad"].toArray().isEmpty());
        for (const auto& value : file["packets"].toArray()) {
            const QJsonObject row = value.toObject();
            tunnel::Sealer sealer(key, quint64(row["counter"].toDouble()));
            const std::string text = bytes(row, "payload").toStdString();
            const auto packet = tunnel_cases::sealed(sealer, text, std::uint8_t(row["lane"].toInt()), std::uint8_t(row["flow"].toInt()));
            QCOMPARE(QByteArray(reinterpret_cast<const char*>(packet.data()), int(packet.size())), bytes(row, "packet"));
            QCOMPARE(tunnel_cases::opened(opener, packet), text);
        }
        for (const auto& value : file["bad"].toArray()) {
            const QByteArray packet = bytes(value.toObject(), "packet");
            QCOMPARE(tunnel_cases::opened(opener, tunnel_cases::Bytes(packet.begin(), packet.end())), std::string("refused"));
        }
    }

    void sharedAddresses_data() { rows("tunnel", "addresses"); }

    void sharedAddresses()
    {
        QFETCH(QJsonObject, row);
        QCOMPARE(tunnel::usable({ row["ip"].toString().toStdString(), quint16(row["port"].toInt()) }, false), row["usable"].toBool());
    }
};

REGISTER_TEST(TestTunnel)
#include "tst_tunnel.moc"
