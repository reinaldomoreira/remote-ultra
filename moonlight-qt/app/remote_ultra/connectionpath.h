#pragma once

#include <QCoreApplication>
#include <QHostAddress>
#include <QList>
#include <QPair>
#include <QString>

// How this client reaches a host: directly, through a VPN, or not at all.
struct ConnectionPath
{
    enum class Kind {
        NotChecked,
        LocalNetwork,
        InternetIPv4,
        InternetIPv6,
        Vpn,
        Tunnel, // see TunnelPath
        NotReachable, // every known address failed
    };

    Kind kind = Kind::NotChecked;
    QString vpnName; // empty if unknown
    bool tunnelRefused = false; // if not reachable: TunnelPath::refused()

    bool operator==(const ConnectionPath& other) const { return kind == other.kind && vpnName == other.vpnName && tunnelRefused == other.tunnelRefused; }
    bool operator!=(const ConnectionPath& other) const { return !(*this == other); }

    // The facts of the local interface that carries the traffic
    struct Interface
    {
        QString name;  // the system's: tun0, iftype53_32768
        QString label; // the one people see: Ethernet, Tailscale
        QString hardwareAddress;
        bool isVirtual = false;
        bool isPpp = false;
        bool isPointToPoint = false;
        QList<QPair<QHostAddress, int>> addresses; // with prefix length
    };

    static ConnectionPath classify(const QHostAddress& peer, const Interface& nic);

    // Classifies the route to a host that just answered. Sends it nothing, but may block on a name lookup.
    static ConnectionPath probe(const QString& host, quint16 port);

    QString text() const;

    // What the state does not prove or, if not reachable, the likely reason and the next step.
    // hostNetwork: the last RuNetwork the host sent, empty on a stock host.
    QString explanation(const QString& hostNetwork) const;

    // The host's RuIPv6 field. Null unless it is a global address.
    static QHostAddress globalIPv6(const QString& text);

    Q_DECLARE_TR_FUNCTIONS(ConnectionPath)
};
