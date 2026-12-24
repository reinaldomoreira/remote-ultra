#pragma once

#include "accountformat.h"
#include "backend/nvaddress.h"
#include "mailboxclient.h"

#include <QObject>
#include <QSslCertificate>
#include <QUrl>

#include <functional>

// The friend's side of an invitation link, docs/account-format.md, section 10. For QML it is the object `Invite`.
// Nothing is sent before ask(). Codes are for the dialog, which has the texts. Nothing here is logged.
class Invite : public QObject
{
    Q_OBJECT
    // False while this product has no page or no mailbox: then nothing here does anything
    Q_PROPERTY(bool available READ available CONSTANT)
    // "none", "ready": there is an invitation, "asking", "connecting": approved and in the list, and its addresses are tried,
    // "connected", "unreachable": none answered (reason), "no_address": it sent none to try, so it is not in the list (reason).
    // Or why there is no access: "bad_code", "unknown_version", "internet_off", "no_mailbox", "offline", "refused", "busy", "gave_up",
    // "ended": an answer that is not to be trusted, "other_certificate": the list has this computer with another one, which stays
    Q_PROPERTY(QString state READ state NOTIFY changed)
    // With "asking": the four digits for the owner, empty until the computer has answered
    Q_PROPERTY(QString number READ number NOTIFY changed)
    // With "asking": nothing has answered for a while, not even the mailbox
    Q_PROPERTY(bool silent READ silent NOTIFY changed)
    // Once approved: what the computer calls itself, and why it may be out of reach
    Q_PROPERTY(QString name READ name NOTIFY changed)
    Q_PROPERTY(QString reason READ reason NOTIFY changed)

public:
    struct Config
    {
        bool hasPage = false;
        QUrl mailbox;
        QByteArray certificate; // DER, the one that hosts know this client by
        QString name;
        // Adds a computer to the list. False if another certificate is pinned for it, else calls done later, with whether it answered
        std::function<bool(const QSslCertificate& certificate, const QString& name, const QList<NvAddress>& addresses,
                           const std::function<void(bool reached)>& done)> addHost;
        // Empty for the real ones
        std::function<void(const QString& topic, const QByteArray& envelope, std::function<void(int status, const QByteArray& answer)> done)> post;
        std::function<void(int ms, std::function<void()> then)> wait;
    };

    // For QML, with the computers of its ComputerManager
    static void registerType();

    explicit Invite(const Config& config, QObject* parent = nullptr);

    bool available() const;
    QString state() const { return m_State; }
    QString number() const { return m_Number; }
    bool silent() const { return m_Silent; }
    QString name() const { return m_Name; }
    QString reason() const { return m_Reason; }

    // Takes the text of a link in place of the invitation before it. False if it is none, not even a damaged one
    Q_INVOKABLE bool take(const QString& text);
    // Also after an end that allows it, as a new request
    Q_INVOKABLE void ask();
    // Forgets the invitation, and stops asking
    Q_INVOKABLE void leave();

signals:
    void changed();

private:
    template<typename Function> auto guarded(Function function);
    void send(bool first);
    void receive(const QByteArray& envelope);
    void connectTo(const AccountFormat::InviteStep& approved);
    void end(const QString& state);
    void setState(const QString& state);

    Config m_Config;
    MailboxClient m_Mailbox;
    AccountFormat::InviteAsked m_Session; // without a code there is nothing to ask
    bool m_Answered = false; // the mailbox, to this request
    bool m_Silent = false;
    int m_Generation = 0; // answers to a request that is over are dropped
    QString m_State = "none";
    QString m_Number;
    QString m_Name;
    QString m_Reason;
};
