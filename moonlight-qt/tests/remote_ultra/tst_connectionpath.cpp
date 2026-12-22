#include "runner.h"

#include "remote_ultra/connectionpath.h"

using Kind = ConnectionPath::Kind;
using Interface = ConnectionPath::Interface;

Q_DECLARE_METATYPE(ConnectionPath::Kind)
Q_DECLARE_METATYPE(ConnectionPath::Interface)

static Interface nic(const QString& name, const QString& label, const QString& address, int prefixLength)
{
    Interface result;
    result.name = name;
    result.label = label;
    result.addresses.append({QHostAddress(address), prefixLength});
    return result;
}

class TestConnectionPath : public QObject
{
    Q_OBJECT

private slots:
    void classifiesTheRoute_data()
    {
        QTest::addColumn<QString>("peer");
        QTest::addColumn<Interface>("adapter");
        QTest::addColumn<Kind>("kind");
        QTest::addColumn<QString>("vpnName");

        const Interface ethernet = nic("ethernet_32769", "Ethernet", "192.168.1.5", 24);
        QTest::newRow("same network") << "192.168.1.9" << ethernet << Kind::LocalNetwork << "";
        QTest::newRow("IPv4-mapped peer") << "::ffff:192.168.1.9" << ethernet << Kind::LocalNetwork << "";
        QTest::newRow("another private subnet") << "10.0.0.9" << ethernet << Kind::LocalNetwork << "";
        QTest::newRow("public IPv4") << "203.0.113.7" << ethernet << Kind::InternetIPv4 << "";
        QTest::newRow("shared address without a tunnel") << "100.100.1.2" << ethernet << Kind::InternetIPv4 << "";
        QTest::newRow("no address") << "" << ethernet << Kind::NotChecked << "";

        Interface ipv6 = nic("en0", "en0", "2001:db8:1:2::aaaa", 128);
        ipv6.addresses.append({QHostAddress("2001:db8:1:2::1"), 64});
        QTest::newRow("global IPv6 on the same network") << "2001:db8:1:2::9" << ipv6 << Kind::LocalNetwork << "";
        QTest::newRow("global IPv6 elsewhere") << "2001:db8:9::9" << ipv6 << Kind::InternetIPv6 << "";
        QTest::newRow("link-local IPv6") << "fe80::9" << ipv6 << Kind::LocalNetwork << "";

        Interface pppoe = nic("ppp0", "ppp0", "198.51.100.4", 32);
        pppoe.isPpp = pppoe.isPointToPoint = true;
        QTest::newRow("PPPoE to the internet") << "203.0.113.7" << pppoe << Kind::InternetIPv4 << "";
        QTest::newRow("PPP to a private address") << "192.168.1.9" << pppoe << Kind::Vpn << "";

        Interface pointToPoint = nic("office", "office", "10.8.0.2", 32);
        pointToPoint.isPointToPoint = true;
        QTest::newRow("shared address over a tunnel") << "100.100.1.2" << pointToPoint << Kind::Vpn << "";

        Interface virtualNic = nic("gre1", "gre1", "10.8.0.2", 24);
        virtualNic.isVirtual = true;
        QTest::newRow("virtual interface") << "10.8.0.1" << virtualNic << Kind::Vpn << "";

        Interface tap = nic("ethernet_32770", "Ethernet 2", "10.8.0.2", 24);
        tap.hardwareAddress = "00:FF:12:34:56:78";
        QTest::newRow("OpenVPN TAP adapter") << "10.8.0.1" << tap << Kind::Vpn << "";

        QTest::newRow("tun") << "10.8.0.1" << nic("tun0", "tun0", "10.8.0.2", 24) << Kind::Vpn << "";
        QTest::newRow("Windows VPN interface type")
            << "10.8.0.1" << nic("iftype53_32768", "home", "10.8.0.2", 24) << Kind::Vpn << "";
        QTest::newRow("whole traffic through a VPN")
            << "203.0.113.7" << nic("utun3", "utun3", "10.8.0.2", 32) << Kind::Vpn << "";
        QTest::newRow("VPN in the visible name")
            << "10.8.0.1" << nic("ethernet_32771", "Work VPN", "10.8.0.2", 24) << Kind::Vpn << "";

        QTest::newRow("Tailscale on Windows")
            << "100.100.1.2" << nic("iftype53_32769", "Tailscale", "100.90.1.1", 32) << Kind::Vpn << "Tailscale";
        QTest::newRow("Tailscale on Linux")
            << "100.100.1.2" << nic("tailscale0", "tailscale0", "100.90.1.1", 32) << Kind::Vpn << "Tailscale";
        Interface macTailscale = nic("utun4", "utun4", "100.90.1.1", 32);
        macTailscale.addresses.append({QHostAddress("fd7a:115c:a1e0::1"), 48});
        QTest::newRow("Tailscale on macOS") << "100.100.1.2" << macTailscale << Kind::Vpn << "Tailscale";
        QTest::newRow("Tailscale peer") << "fd7a:115c:a1e0::2" << ethernet << Kind::Vpn << "Tailscale";
        QTest::newRow("ZeroTier on Windows")
            << "10.147.1.2" << nic("ethernet_32772", "ZeroTier One [0123456789abcdef]", "10.147.1.1", 24)
            << Kind::Vpn << "ZeroTier";
        QTest::newRow("ZeroTier on Linux")
            << "10.147.1.2" << nic("ztabcdefgh", "ztabcdefgh", "10.147.1.1", 24) << Kind::Vpn << "ZeroTier";
        QTest::newRow("WireGuard") << "10.8.0.1" << nic("wg0", "wg0", "10.8.0.2", 24) << Kind::Vpn << "WireGuard";
    }

    void classifiesTheRoute()
    {
        QFETCH(QString, peer);
        QFETCH(Interface, adapter);
        QFETCH(Kind, kind);
        QFETCH(QString, vpnName);

        const ConnectionPath path = ConnectionPath::classify(QHostAddress(peer), adapter);
        QCOMPARE(int(path.kind), int(kind));
        QCOMPARE(path.vpnName, vpnName);
    }

    void callsAPathDirectOnlyAfterVideo()
    {
        const ConnectionPath path {Kind::InternetIPv4, {}};
        QCOMPARE(path.text(), QString("Internet (IPv4)"));
        QCOMPARE(path.text(true), QString("Direct: Internet (IPv4)"));
    }

    void neverCallsAVpnDirect()
    {
        const ConnectionPath path {Kind::Vpn, "Tailscale"};
        QCOMPARE(path.text(true), QString("Through a VPN (Tailscale)"));
    }

    void explainsWhyTheHostIsNotReachable_data()
    {
        QTest::addColumn<QString>("hostNetwork");
        QTest::addColumn<QString>("expected");

        QTest::newRow("ports open") << "1;v4=mapped;v6=none" << "dynamic DNS";
        QTest::newRow("forwarded by hand") << "1;v4=manual;v6=none" << "dynamic DNS";
        QTest::newRow("CGNAT") << "1;v4=cgnat;v6=none" << "CGNAT";
        QTest::newRow("CGNAT with IPv6") << "1;v4=cgnat;v6=pinholed" << "IPv6 only";
        QTest::newRow("ports closed") << "1;v4=unmapped;v6=unverified" << "did not open the ports";
        QTest::newRow("turned off") << "1;v4=off;v6=none" << "are off";
        QTest::newRow("stock host") << "" << "needs open ports";
        QTest::newRow("newer version") << "2;v4=cgnat" << "needs open ports";
        QTest::newRow("unknown value") << "1;v4=other" << "needs open ports";
    }

    void explainsWhyTheHostIsNotReachable()
    {
        QFETCH(QString, hostNetwork);
        QFETCH(QString, expected);

        const QString text = ConnectionPath {Kind::NotReachable, {}}.explanation(hostNetwork);
        QVERIFY2(text.contains(expected), qPrintable(text));
    }

    void acceptsOnlyAGlobalIPv6FromTheHost()
    {
        QCOMPARE(ConnectionPath::globalIPv6("2001:db8::1"), QHostAddress("2001:db8::1"));
        for (const char* text : {"", "junk", "192.168.1.1", "fe80::1", "fd00::1", "::1"}) {
            QVERIFY2(ConnectionPath::globalIPv6(text).isNull(), text);
        }
    }
};

REGISTER_TEST(TestConnectionPath)

#include "tst_connectionpath.moc"
