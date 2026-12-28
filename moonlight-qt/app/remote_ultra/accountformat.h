#pragma once

#include <QByteArray>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QString>

#include <optional>

// The bytes of docs/account-format.md, which says why. No network, file or clock here. tooling/account-format.mjs is
// the reference, with the same names, and tooling/account-vectors has the cases that both must pass.
// Keys are 32 raw bytes in a QByteArray and lowercase hex in a QString.
namespace AccountFormat
{
    constexpr int MAX_ENVELOPE = 196608;
    constexpr int MAX_INVITE_ENVELOPE = 8192;
    constexpr int MAX_LIST = 131072;
    constexpr int MAX_CERTIFICATE = 2048;
    constexpr int MAX_NAME = 64;
    constexpr int MAX_DEVICES = 32;
    constexpr int MAX_REMOVED = 64;
    constexpr int MAX_LINKS = 32;
    constexpr int MAX_ADDRESSES = 16;
    constexpr int MAX_VERSION = 2147483647;
    constexpr int MAX_VERSION_STEP = 1 << 20; // of a list to merge above ours, so that nobody uses the versions up
    constexpr int JOIN_SECONDS = 600;
    constexpr int APPROVED_SECONDS = 120;

    // Thrown for what the format refuses, with the code that the document gives it
    struct Refusal
    {
        const char* code;
    };

    // Erased when its last copy goes. Don't store it in a plain QByteArray: that would keep the bytes alive.
    class Secret : public QByteArray
    {
    public:
        Secret() = default;
        Secret(const QByteArray& bytes) : QByteArray(bytes) {}
        Secret(QByteArray&& bytes) noexcept : QByteArray(std::move(bytes)) {}
        Secret(const Secret&) = default;
        Secret(Secret&&) noexcept = default;
        Secret& operator=(Secret other) noexcept
        {
            swap(other); // the old bytes are erased with it
            return *this;
        }
        ~Secret();
    };

    enum class KeyType { Sign, Agree }; // Ed25519, X25519

    QByteArray randomBytes(int bytes);
    QByteArray raw(const QString& hex);
    QString hex(const QByteArray& bytes);
    QByteArray sha256(const QByteArray& bytes);
    QByteArray publicOf(KeyType type, const QByteArray& privateKey);
    // The SHA-256 of a certificate in base64, as hex
    QString fingerprint(const QString& certificate);

    // Words and codes
    Secret drawWords(bool portuguese);
    Secret normalizeWords(const QString& typed);
    // Takes 128 MiB and up to seconds. words: normalized
    Secret accountKey(const Secret& words, const Secret& seed);
    Secret newJoinCode();
    Secret normalizeCode(const QString& typed, int length);
    // In groups of four
    QString printed(const Secret& code);
    QString recoveryCode(const Secret& seed);
    Secret readRecoveryCode(const QString& typed);

    // Mailbox addresses, and the keys behind a join code and a recovery key
    QString topicOf(const QByteArray& secret);
    struct JoinKeys
    {
        Secret listen, request, answer;
    };
    JoinKeys joinKeys(const Secret& code);
    Secret recoveryKey(const Secret& seed);
    QString recoveryCheck(const Secret& recoveryKey);
    struct RecoveryKeys
    {
        Secret listen, request;
    };
    RecoveryKeys recoveryKeys(const Secret& recoveryKey);

    // Envelopes
    struct Opened
    {
        QString sender;
        Secret text;
    };
    QByteArray sealDevice(const Secret& from, const QByteArray& to, const QByteArray& text, const QByteArray& nonce = randomBytes(12));
    Opened openDevice(const Secret& mine, const QByteArray& envelope);
    enum Kind : char { JOIN = 2, RECOVERY = 3, INVITE = 4 };
    QByteArray sealShared(Kind kind, const Secret& key, const QByteArray& text, const QByteArray& nonce = randomBytes(12));
    QByteArray openShared(Kind kind, const Secret& key, const QByteArray& envelope);
    // A secret in the list: the seed for a client ("seed"), the recovery key for a host ("host-recovery")
    QByteArray sealSecret(const char* name, const Secret& secret, const QByteArray& to, const Secret& ephemeral = randomBytes(32));
    Secret openSecret(const char* name, const Secret& mine, const QByteArray& sealed);

    // Section 11. mine: the private half of the caller's key of the tunnel, theirs: the other public one
    struct TunnelKeys
    {
        Secret client, host; // for what each of them sends
    };
    TunnelKeys tunnelKeys(const Secret& mine, const QByteArray& theirs, const QByteArray& client, const QByteArray& host,
                          const QByteArray& clientDevice, const QByteArray& hostDevice);

    // Fields
    QJsonObject parse(const QByteArray& bytes);
    QByteArray write(const QJsonObject& object);
    bool isHex(const QJsonValue& value, int bytes);
    std::optional<QByteArray> readBase64(const QJsonValue& value, int max);
    // Whether it parses and has the only encoding that counts. One in a list may be invalid: it pairs nobody
    bool isCertificate(const QString& certificate);
    // Makes a name that a list may hold
    QString fitName(const QString& name);
    struct Address
    {
        QHostAddress ip;
        quint16 port;
    };
    QList<Address> usableAddresses(const QJsonValue& addresses);

    // The list. One that was read has no device that it also removes.
    QJsonObject readList(const QByteArray& bytes);
    QList<QJsonObject> devicesOf(const QJsonObject& list, const char* kind = nullptr);
    // Empty if there is none
    QJsonObject deviceOf(const QJsonObject& list, const QString& key);
    struct Signed
    {
        QByteArray list, signature;
    };
    // What an answer carries, unchecked
    std::optional<Signed> readSigned(const QJsonObject& answer);
    // Refuses what a reader would
    Signed signList(QJsonObject content, const Secret& key);
    QJsonObject signLink(const Secret& from, const QByteArray& to);
    bool leadsTo(const QJsonArray& links, const QString& from, const QString& to);
    // key: the account key that a member trusts. list: the one it has, empty right after joining
    QString judgeList(const QString& key, const QByteArray& list, const QByteArray& bytes, const QByteArray& signature);

    // The private key of a list that an editor may merge; empty if it may not. key: the one the editor trusts, whose private
    // half is accountKey. words: those of the other list
    Secret mergeKey(const QString& key, const Secret& accountKey, const Secret& device, const Secret& words, const Signed& theirs);
    struct MergeAsks
    {
        QStringList added, removed;
        bool nothing; // the other list is only behind, so ours is sent as it is
    };
    MergeAsks mergeAsks(const QJsonObject& mine, const QJsonObject& theirs);
    struct Merged
    {
        QJsonObject list; // ours with the changes; the caller seals and signs it
        QString signer; // whose key signs: "mine", "theirs" or "new"
    };
    Merged mergeLists(const QJsonObject& mine, const QJsonObject& theirs, const QMap<QString, bool>& stays);

    // The code of an answer. host: the key that was asked
    QJsonObject readAnswer(const Secret& mine, const QString& host, const QString& id, const QByteArray& envelope);

    // Joining
    QString joinCommit(const QByteArray& nonce);
    QString joinCheck(const QByteArray& join, const QByteArray& waiting, const QByteArray& nonce);
    struct JoinStep
    {
        QString code;
        QString check; // the six digits
        Signed list;
    };
    // The side that shows the code. The caller sets waiting after the first join, before anything else comes.
    struct JoinShown
    {
        Secret code;
        QByteArray waiting;
        QByteArray join;
        bool over = false;
        std::optional<qint64> approvedAt; // seconds since the code was shown

        bool ended(qint64 now) const;
        JoinStep receive(qint64 now, const QByteArray& envelope);
    };
    // The new device
    struct JoinTyped
    {
        Secret code;
        QByteArray join;
        Secret nonce;
        Secret device;
        QByteArray waiting;
        bool over = false;

        // What "accepted" brings counts only once the person said that both numbers are equal
        JoinStep receive(const QByteArray& envelope);
    };

    // The recovery key that the entry of a device holds
    Secret recoveryOf(const QJsonObject& entry, const Secret& device);

    // Recovery
    QJsonObject recoveryRequest(const Secret& accountKey, const QByteArray& device);
    JoinStep recoveryAnswer(const Secret& mine, const QString& key, const QString& id, const QByteArray& envelope);

    // Invitations. code: the 33 bytes of a link
    Secret readInvite(const QString& code);
    struct InviteKeys
    {
        QString topic;
        Secret request, answer;
    };
    InviteKeys inviteKeys(const Secret& code);
    QByteArray openInvite(const Secret& key, const QByteArray& envelope);
    QString inviteCommit(const QByteArray& nonce);
    // certificate: DER
    QString inviteHost(const QByteArray& salt, const QByteArray& certificate);
    QString inviteCheck(const QByteArray& ask, const QByteArray& waiting, const QByteArray& nonce);
    struct InviteStep
    {
        QString code;
        QString check {}; // the four digits
        QString name {}, certificate {}, network {}; // of the computer that approved
        QList<Address> addresses {};
    };
    // The friend who opened the link
    struct InviteAsked
    {
        Secret code;
        QByteArray ask;
        Secret nonce;
        QByteArray waiting;
        bool over = false;

        InviteStep receive(const QByteArray& envelope);
    };

    bool verify(const QByteArray& key, const QByteArray& signature, const char* name, const QByteArray& bytes);
}
