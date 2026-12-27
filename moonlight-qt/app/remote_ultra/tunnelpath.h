#pragma once

#include "accountformat.h"
#include "backend/nvaddress.h"
#include "mailboxclient.h"
#include "turns.h"

#include "../../../tunnel/tunnel.h"

#include <QHash>
#include <QObject>
#include <QSet>
#include <QSslCertificate>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>

#include <functional>
#include <memory>
#include <optional>
#include <vector>

class ComputerManager;
class NvComputer;

// Reaches computers of the account when no router opens a port: docs/account-format.md, section 11. The computer then has
// an address of this one, which works as long as this object does. Needs the account's mailbox and a STUN server.
// The static functions may be called from any thread, except of() and openComputers().
class TunnelPath : public QObject
{
    Q_OBJECT

public:
    // Carries openComputers() to a new process
    static constexpr const char* ENVIRONMENT_VARIABLE = "REMOTE_ULTRA_TUNNEL";

    struct Config
    {
        QUrl mailbox;
        QString stun; // name:port. Not asked if the mailbox is one for tests
        QString setting = "account"; // where the account is saved
        std::function<qint64()> now; // UTC seconds
        std::function<qint64()> steady; // seconds of a clock that nobody sets
        // False if another certificate is pinned for it
        std::function<bool(const QSslCertificate& certificate, const QString& name, const QList<NvAddress>& addresses)> addHost;
        // Nothing while its addresses are still being tried
        std::function<std::optional<bool>(const QSslCertificate& certificate)> isOnline;
        // Whether this is the last address that the computer answered at
        std::function<bool(const QSslCertificate& certificate, const NvAddress& address)> isAt;
    };

    explicit TunnelPath(const Config& config, QObject* parent = nullptr);
    ~TunnelPath() override;

    // In accounthosts.cpp. The one of the program; the first call makes it
    static TunnelPath* of(ComputerManager* manager);
    // For a computer that was only ever reached through a tunnel, whose address is not saved. Others stay as they are
    static void giveAddress(NvComputer& computer);
    // Once the saved computers are loaded. Opens the tunnels that the variable names, if it is set
    static void openInherited(ComputerManager* manager);

    // Call it when none of the addresses that the computer gave answered. At most once a minute for each computer: before that
    // it waits. An attempt that can't have reached the computer is repeated sooner
    void open(const QSslCertificate& certificate);
    // None of the saved addresses answers either
    void wentOffline(const QSslCertificate& certificate);
    // Ends all, also those on their way, and forgets their keys. For an account that is gone
    void closeAll();
    // Call it when the user changed whether servers on the internet may be contacted
    void internetChanged();
    // computers: what openComputers() gave
    void openAgain(const QByteArray& computers);

    // The first public address of each family
    static std::vector<tunnel::Address> stunServers(const QList<QHostAddress>& found, quint16 port);
    // Starts what waits for its time. A timer calls it
    void retry();

    static bool owns(const QString& address, quint16 port);
    // Whether it is of a tunnel that ended, and not because the host closed it
    static bool lost(const QString& address, quint16 port);
    // Where to send what the host wants at audioPort
    static quint16 port(const QUrl& host, quint16 audioPort);
    // Whether the last attempt found no way through both networks
    static bool refused(const QSslCertificate& certificate);
    // In accounthosts.cpp. What to add to the message that a stream's computer was not found: empty unless refused(). id: its uuid
    static QString explanation(ComputerManager* manager, const QString& id);
    // The computers on a tunnel now: SHA-256 of their certificates in hex, with commas. In the main thread
    static QByteArray openComputers();

signals:
    void failed(const QSslCertificate& certificate, int end); // tunnel::End

private:
    struct Attempt;
    using Addresses = std::vector<tunnel::Address>;

    void begin(const AccountFormat::Secret& device, const QJsonObject& list, const QJsonObject& host);
    void resolve(std::function<void(const Addresses&)> done);
    void prepare(const std::shared_ptr<Attempt>& attempt, const Addresses& stun);
    void ask(const std::shared_ptr<Attempt>& attempt, const Addresses& candidates);
    void take(const std::shared_ptr<Attempt>& attempt, const QJsonObject& answer);
    void changed(const std::shared_ptr<Attempt>& attempt, tunnel::State state, tunnel::End end);
    void drop(const std::shared_ptr<Attempt>& attempt);
    void miss(const std::shared_ptr<Attempt>& attempt);
    void want(const QString& key);
    void repeatOnce(const QString& key);
    void fail(const std::shared_ptr<Attempt>& attempt, tunnel::End end);
    void release(std::shared_ptr<tunnel::Tunnel> tunnel);
    bool isTest() const;
    bool isCurrent(const std::shared_ptr<Attempt>& attempt) const;

    const Config m_Config;
    std::unique_ptr<MailboxClient> m_Mailbox; // its requests hold keys
    QThreadPool m_Pool; // for what blocks
    // By the host's key
    QHash<QString, std::shared_ptr<Attempt>> m_Attempts; // until they open or fail
    QHash<QString, std::shared_ptr<Attempt>> m_Open;
    Turns m_Turns;
    QSet<QString> m_Repeated; // no more attempts until open()
    QSet<QString> m_Inherited; // of openAgain(): tried as long as this process looks for its computer
    QTimer m_Retry;
    QSet<QSslCertificate> m_Waiting; // for wentOffline()
};
