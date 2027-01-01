#include "connectionpath.h"
#include "tunnelpath.h"

#include <QNetworkInterface>
#include <QNetworkProxy>
#include <QRegularExpression>
#include <QUdpSocket>

namespace {

QHostAddress unmapped(const QHostAddress& address)
{
    bool isIPv4 = false;
    const quint32 ipv4 = address.toIPv4Address(&isIPv4);
    return isIPv4 ? QHostAddress(ipv4) : address;
}

bool inSubnet(const QHostAddress& address, const char* subnet, int prefixLength)
{
    return address.isInSubnet(QHostAddress(QString::fromLatin1(subnet)), prefixLength);
}

bool isTailscale(const QHostAddress& address)
{
    return inSubnet(address, "fd7a:115c:a1e0::", 48);
}

bool isPrivate(const QHostAddress& address)
{
    return address.isLoopback() ||
           inSubnet(address, "10.0.0.0", 8) ||
           inSubnet(address, "172.16.0.0", 12) ||
           inSubnet(address, "192.168.0.0", 16) ||
           inSubnet(address, "169.254.0.0", 16) ||
           inSubnet(address, "fc00::", 7) ||
           inSubnet(address, "fe80::", 10);
}

bool isTunnel(const ConnectionPath::Interface& nic, const QHostAddress& peer)
{
    // iftype53 and iftype131 are the Windows interface types of VPN adapters, see NvComputer::getActiveAddressReachability()
    static const QRegularExpression vpnName("^((tun|tap|wg|utun|ipsec)\\d|iftype(53|131)_)");

    if (nic.isVirtual || vpnName.match(nic.name).hasMatch() ||
            nic.label.contains("VPN", Qt::CaseInsensitive) ||
            nic.hardwareAddress.startsWith("00:FF", Qt::CaseInsensitive)) { // OpenVPN TAP on Windows
        return true;
    }

    // PPPoE and mobile modems are point-to-point too, but they lead to public addresses
    return (nic.isPpp || nic.isPointToPoint) && (isPrivate(peer) || inSubnet(peer, "100.64.0.0", 10));
}

QString knownVpn(const ConnectionPath::Interface& nic, const QHostAddress& peer)
{
    bool tailscale = isTailscale(peer) || nic.name.startsWith("tailscale") || nic.label.startsWith("Tailscale");
    for (const auto& address : nic.addresses) {
        tailscale = tailscale || isTailscale(address.first); // its macOS interface is just utunN
    }
    if (tailscale) {
        return QStringLiteral("Tailscale");
    }

    // ZeroTier names its interface zt... on Linux and feth... on macOS
    static const QRegularExpression zeroTierName("^(zt[a-z0-9]{8}|feth\\d)");
    if (nic.label.startsWith("ZeroTier") || zeroTierName.match(nic.name).hasMatch()) {
        return QStringLiteral("ZeroTier");
    }

    static const QRegularExpression wireGuardName("^wg\\d");
    if (nic.label.contains("WireGuard", Qt::CaseInsensitive) || wireGuardName.match(nic.name).hasMatch()) {
        return QStringLiteral("WireGuard");
    }
    return {};
}

// RuNetwork: 1;v4=mapped|manual|cgnat|unmapped|off;v6=pinholed|unverified|none
QString networkField(const QString& hostNetwork, const QString& key)
{
    const QStringList fields = hostNetwork.split(';');
    if (fields.first() != "1") {
        return {};
    }
    for (const QString& field : fields) {
        if (field.startsWith(key + '=')) {
            return field.mid(key.size() + 1);
        }
    }
    return {};
}

}

ConnectionPath ConnectionPath::classify(const QHostAddress& peerAddress, const Interface& nic)
{
    const QHostAddress peer = unmapped(peerAddress);
    if (peer.isNull()) {
        return {};
    }

    const QString vpn = knownVpn(nic, peer);
    if (!vpn.isEmpty() || isTunnel(nic, peer)) {
        return {Kind::Vpn, vpn};
    }

    if (isPrivate(peer)) {
        return {Kind::LocalNetwork, {}};
    }
    // Hosts on the same network may talk over their global IPv6 addresses. Every address of the interface is
    // compared because the temporary one in use can have a /128 prefix.
    for (const auto& address : nic.addresses) {
        if (address.second > 0 && peer.isInSubnet(address.first, address.second)) {
            return {Kind::LocalNetwork, {}};
        }
    }

    return {peer.protocol() == QAbstractSocket::IPv6Protocol ? Kind::InternetIPv6 : Kind::InternetIPv4, {}};
}

ConnectionPath ConnectionPath::probe(const QString& host, quint16 port)
{
    if (TunnelPath::owns(host, port)) {
        return {Kind::Tunnel, {}};
    }

    // Connecting a UDP socket only selects the route.
    // shortcut: a name with several addresses may resolve to another one than the poll used; pass the poll's
    // peer address here if that misreports a host.
    QUdpSocket socket;
    socket.setProxy(QNetworkProxy::NoProxy);
    socket.connectToHost(host, port);
    if (!socket.waitForConnected(1000)) {
        return {};
    }

    const QHostAddress local = unmapped(socket.localAddress());
    const auto interfaces = QNetworkInterface::allInterfaces();
    for (const QNetworkInterface& candidate : interfaces) {
        Interface nic;
        bool matches = false;
        const auto entries = candidate.addressEntries();
        for (const QNetworkAddressEntry& entry : entries) {
            nic.addresses.append({entry.ip(), entry.prefixLength()});
            matches = matches || entry.ip().isEqual(local);
        }
        if (!matches) {
            continue;
        }

        nic.name = candidate.name();
        nic.label = candidate.humanReadableName();
        nic.hardwareAddress = candidate.hardwareAddress();
        nic.isVirtual = candidate.type() == QNetworkInterface::Virtual;
        nic.isPpp = candidate.type() == QNetworkInterface::Ppp;
        nic.isPointToPoint = candidate.flags() & QNetworkInterface::IsPointToPoint;
        return classify(socket.peerAddress(), nic);
    }
    return {};
}

QString ConnectionPath::text() const
{
    switch (kind) {
    case Kind::LocalNetwork:
        return tr("Local network");
    case Kind::InternetIPv4:
        return tr("Internet (IPv4)");
    case Kind::InternetIPv6:
        return tr("Internet (IPv6)");
    case Kind::Vpn:
        return vpnName.isEmpty() ? tr("Through a VPN") : tr("Through a VPN (%1)").arg(vpnName);
    case Kind::Tunnel:
        return tr("Direct, with no open ports");
    case Kind::NotReachable:
        return tr("Not reachable");
    case Kind::NotChecked:
        return tr("Not checked");
    }
    return {};
}

QString ConnectionPath::explanation(const QString& hostNetwork) const
{
    switch (kind) {
    case Kind::NotChecked:
    case Kind::Tunnel:
        return {};
    case Kind::LocalNetwork:
    case Kind::InternetIPv4:
    case Kind::InternetIPv6:
        return tr("Only video proves that this path works: a network can answer this check and still block the stream. "
                  "A VPN that runs on the router looks like a direct connection.");
    case Kind::Vpn:
        return tr("A VPN may send the stream through its own relay, which adds delay.");
    case Kind::NotReachable:
        break;
    }

    if (tunnelRefused) { // the computer is on: it answered through the account
        return tr("These two networks let no direct connection through. Another attempt may work; a VPN does.");
    }

    const QString ipv4 = networkField(hostNetwork, "v4");
    const QString ipv6 = networkField(hostNetwork, "v6");
    QString reason;
    if (ipv4 == "mapped" || ipv4 == "manual") {
        reason = tr("its public address may have changed, or this network blocks it. Use dynamic DNS or a VPN.");
    }
    else if (ipv6 == "pinholed") {
        reason = tr("it accepts connections from the internet over IPv6 only, which this network may not have. Use another network or a VPN.");
    }
    else if (ipv4 == "cgnat") {
        reason = tr("its internet provider shares one IPv4 address among customers (CGNAT), so nothing can connect to it. Use a VPN.");
    }
    else if (ipv4 == "unmapped") {
        reason = tr("its router did not open the ports. Forward them on the router or use a VPN.");
    }
    else if (ipv4 == "off") {
        reason = tr("connections from the internet are off on it. Allow them in its network settings or use a VPN.");
    }
    else {
        reason = tr("it needs open ports on its router or a VPN.");
    }
    return tr("No known address answered. The computer may be off or asleep. If you are on another network: %1").arg(reason);
}

QHostAddress ConnectionPath::globalIPv6(const QString& text)
{
    const QHostAddress address(text);
    return inSubnet(address, "2000::", 3) ? address : QHostAddress();
}
