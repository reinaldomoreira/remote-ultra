#pragma once

#include "accountformat.h"
#include "backend/nvaddress.h"
#include "mailboxclient.h"
#include "turns.h"

#include <QObject>
#include <QSet>
#include <QSslCertificate>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>
#include <QVariant>

#include <functional>
#include <memory>

// The optional account of docs/account-format.md, as a client has it: the list of devices and its changes, joining from
// both sides, and recovery. For QML it is the object `Account`.
//
// The methods return at once. finished() tells how one ended, with an empty code if it worked; `busy` is true until then
// and only one runs at a time. Codes are for the screens, which have the texts. Nothing here is logged but codes.
class Account : public QObject
{
    Q_OBJECT
    // False while this product has no mailbox: then nothing here does anything
    Q_PROPERTY(bool available READ available CONSTANT)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    // "none", "member", "rejoin": this device has to join again before it can change anything, "maybe_removed": a computer
    // that knew this device doesn't any more, and nothing can be changed until one has our list or a newer one with this
    // device, or "damaged": what is saved can't be read, and leave() gives it up
    Q_PROPERTY(QString state READ state NOTIFY changed)
    // { key, kind, name, self, confirmed, code, otherCertificate }. otherCertificate: this computer was paired with another
    // one, which stays until the person deletes it from the list of computers
    Q_PROPERTY(QVariantList devices READ devices NOTIFY changed)
    // Computers that don't have the newest list yet: { key, name, removed, code }. Without those of dismiss()
    Q_PROPERTY(QVariantList unconfirmed READ unconfirmed NOTIFY changed)
    // Whether one that `unconfirmed` leaves out doesn't have the newest list yet either, as far as this device knows
    Q_PROPERTY(bool hiddenUnconfirmed READ hiddenUnconfirmed NOTIFY changed)
    // With "maybe_removed": the name of that computer
    Q_PROPERTY(QString doubtedBy READ doubtedBy NOTIFY changed)
    // Joining. After showCode(): "connecting", "code" (with code), "opening", "compare" (digits, name, kind, replaces),
    // "approved" (name, kind, adding). adding: this computer has not answered as one of the account yet. unreached: no computer answered, so the list may be old. After enterCode(): "looking", "compare" (digits),
    // "waiting", "joined". Both: "failed" (reason). Empty otherwise
    Q_PROPERTY(QVariantMap join READ join NOTIFY changed)
    // A computer has a list that doesn't follow from ours: merge() makes one of both. Until merge() has
    // checked it with the words, it may also be one that the computer made up, and has no questions
    Q_PROPERTY(bool conflict READ conflict NOTIFY changed)
    // The names of the computers with such a list. Not a removed one with a list that
    // it may have made up: nothing would end that
    Q_PROPERTY(QStringList conflictWith READ conflictWith NOTIFY changed)
    // What merge() needs to know: { key, name, kind, added, replaces, stays }. added: only the other list has it; otherwise
    // the other list removed it. replaces: the name of the device that goes if this one stays. stays: undefined without an answer
    Q_PROPERTY(QVariantList questions READ questions NOTIFY changed)
    // The recovery code of the last sheet, until confirmSheet(). Also after a restart, but never the words. Empty otherwise
    Q_PROPERTY(QString unsavedCode READ unsavedCode NOTIFY changed)
    // What the person has to know, also after a restart, until noticed(): { what, name, kind }. "added": another device added
    // this one. "used_code": after this one was added, another device used the same code. "removed", without the others: another device removed this one
    Q_PROPERTY(QVariantList notices READ notices NOTIFY changed)

public:
    struct Config
    {
        QUrl mailbox;
        QByteArray certificate; // DER, the one that hosts know this client by
        QString name;
        std::function<bool()> portuguese; // whether to draw words of that language
        // Adds or updates a computer. False if another certificate is pinned for it. Otherwise done, called once and in this
        // thread, tells whether one of the addresses answered
        std::function<bool(const QSslCertificate& certificate, const QString& name, const QList<NvAddress>& addresses,
                           const std::function<void(bool answered)>& done)> addHost;
        // Whether none of its saved addresses answers. Only then is it asked again by itself
        std::function<bool(const QSslCertificate& certificate)> isOffline;
        // Called when none did, or the computer has none
        std::function<void(const QSslCertificate& certificate)> openTunnel;
        // Called when the account is gone from this device
        std::function<void()> closeTunnels;
        std::function<qint64()> now; // UTC seconds
        std::function<qint64()> steady; // seconds of a clock that nobody sets
        QString setting = "account"; // where it is saved
        QString sheets; // the folder of sheetFile()
    };

    // For QML, with the computers of its ComputerManager
    static void registerType();

    explicit Account(const Config& config, QObject* parent = nullptr);
    ~Account() override;

    bool available() const;
    bool busy() const { return m_Busy; }
    QString state() const;
    QVariantList devices() const;
    QVariantList unconfirmed() const;
    bool hiddenUnconfirmed() const;
    QVariantMap join() const { return m_Join; }
    bool conflict() const { return !conflictWith().isEmpty(); }
    QStringList conflictWith() const;
    QString doubtedBy() const;
    QVariantList questions() const;
    QString unsavedCode() const;
    QVariantList notices() const { return m_State.notices.toVariantList(); }

    // Call it when the list of computers opens. Asks the computers where they are, once a minute at most
    Q_INVOKABLE void refresh();
    // A computer didn't answer at any address that is known. It is asked where it is, once a minute at most: before that it waits.
    // A question that can't have reached it is repeated sooner
    void hostUnreachable(const QSslCertificate& certificate);
    // Asks those whose time has come. A timer calls it
    void retry();

    Q_INVOKABLE void create();
    Q_INVOKABLE void showCode();
    Q_INVOKABLE void approve(const QString& words);
    Q_INVOKABLE void enterCode(const QString& code);
    Q_INVOKABLE void confirmDigits();
    // Ends showCode() or enterCode(), and forgets how the last one went
    Q_INVOKABLE void cancelJoin();
    Q_INVOKABLE void recover(const QString& code, const QString& words);
    Q_INVOKABLE void remove(const QString& key, const QString& words);
    Q_INVOKABLE void changeWords(const QString& words);
    // After sheetMade() with new words that nothing uses yet, `busy` stays true until this: whether the person wrote them down
    Q_INVOKABLE void confirmWords(bool kept);
    // The person has the last sheet
    Q_INVOKABLE void confirmSheet();
    // The person has read this one of `notices`
    Q_INVOKABLE void noticed(const QVariantMap& notice);
    // Writes a sheet to a file that only its owner can read, where the drive has permissions, in place of one with that name, and returns its path.
    // Empty if that failed
    Q_INVOKABLE QString saveSheet(const QUrl& file, const QString& text) const;
    // A name for it that no file has yet
    Q_INVOKABLE QUrl sheetFile() const;
    // A removed computer that is not worth a notice any more. It is still told when it answers
    Q_INVOKABLE void dismiss(const QString& key);
    // Forgets the account on this device only
    Q_INVOKABLE void leave();
    Q_INVOKABLE void answer(const QString& key, bool stays);
    // Ends with "undecided" while a question has no answer. theirWords: those of the other list, if the words were changed on
    // one side
    Q_INVOKABLE void merge(const QString& words, const QString& theirWords = QString());

signals:
    void changed();
    void finished(const QString& code);
    // For paper, once: nothing keeps the words, and the code can be had again only until confirmSheet(). words: empty if
    // those that the person typed are still right. Before new words replace others it waits for confirmWords(), as losing them would lock the account
    void sheetMade(const QString& words, const QString& recoveryCode);
    // Another device removed this one: the account is gone from here. `notices` has it until the person has read it
    void removed();

private:
    using Secret = AccountFormat::Secret;
    enum class KeyChange { None, NewSeed, NewWords };

    struct State
    {
        Secret device; // the X25519 key of this device
        Secret seed; // empty if the list has none that opens
        QByteArray list; // exactly as signed
        QByteArray signature;
        QMap<QString, int> confirmed; // the version that each host has
        QJsonArray leaving; // removed hosts that don't know it yet, with `dismissed` if the person doesn't want to hear of one
        bool sheetUnsaved = false; // the person has not confirmed the sheet of this seed
        QStringList merged; // SHA-256 of lists that are part of ours: who still has one is only behind
        QJsonArray notices;
    };
    struct Watch
    {
        qint64 steady, wall;
    };
    struct Showing
    {
        AccountFormat::JoinShown session;
        AccountFormat::JoinKeys keys;
        std::unique_ptr<MailboxListener, void (*)(MailboxListener*)> listener;
        std::optional<Watch> since;
        QJsonObject device;
        QByteArray joined;
        bool unreached = false;
    };
    struct Typing
    {
        AccountFormat::JoinTyped session;
        AccountFormat::JoinKeys keys;
        Watch since;
        int misses = 0;
        bool confirmed = false;
        AccountFormat::Signed list {};
    };
    struct Other
    {
        AccountFormat::Signed list;
        bool trusted; // somebody with the words of this account made it
        QString name; // of the host, which may be in no list of ours any more
        bool related; // its key follows from one that ours had too, which no host can make up
    };
    // What scrypt gives for an edit or a merge
    struct Keys
    {
        QString error;
        Secret words, theirWords, nextWords, nextSeed;
        Secret mine, theirs, next;
        QString host; // of the first list that the words fit, which theirs signed
        QByteArray theirList; // that list: the host may have sent another one since
        QByteArray before; // the list that all this is for
    };

    template<typename Function> auto guarded(Function function);
    template<typename Work, typename Then> void inBackground(Work work, Then then);

    bool begin(bool member, bool contacts);
    void finish(const QString& code = QString());
    void load();
    bool save(const State& state);
    void erase(const QString& code);

    QJsonObject list() const;
    QString key() const;
    // The entry of this device; empty if there is none
    QJsonObject ownEntryIn(const QJsonObject& list) const;
    // This client as a new device
    QJsonObject selfAs(const Secret& device) const;
    Watch startWatch() const;
    qint64 elapsed(const Watch& since) const;

    void ask(const QJsonObject& host, const QJsonObject& request, std::function<void(const QJsonObject&)> done);
    void ring(const QJsonObject& host);
    void sendList(const QJsonObject& host);
    void heard(const QString& host, const QString& code);
    void unconfirm(const QString& host);
    bool conflicts(const QString& host) const;
    void takeAnswer(const QJsonObject& host, const QJsonObject& answer);
    void consider(const QJsonObject& host, const AccountFormat::Signed& theirs);
    void takeOver(const AccountFormat::Signed& theirs);
    void confirm(const QString& host, int version, bool leaves = false);
    void gather(std::function<void()> done, int round = 0);
    // By host; empty if there is none
    QString trustedOther() const;
    QString obstacle() const;
    void notKnownBy(const QString& host);

    using Change = std::function<QString(QJsonObject& list)>;
    void makeKeys(const Secret& words, const Secret& theirWords, const Secret& nextWords, const Secret& nextSeed, std::function<void(const Keys&)> then);
    void apply(const Keys& keys, KeyChange keyChange, const Change& change, const std::function<void()>& done);
    void applyMerge(const Keys& keys, bool shown);
    void edit(const QString& words, KeyChange keyChange, bool gathered, Change change, std::function<void()> done = [] {});
    QString commit(State next, const QJsonObject& list, const Secret& key, const AccountFormat::Signed& alsoAfter = {});
    void sendToAll();
    Secret newWords() const;

    QByteArray answerJoin(const QByteArray& envelope);
    void endShowing(const QString& reason);
    void sendJoin();
    void receiveJoin(const QByteArray& envelope);
    void endTyping(const QString& reason);
    void useJoined();
    void setJoin(const QVariantMap& values);
    void tick();

    void askRecovery(const QString& topic, const Secret& recoveryKey, const Secret& accountKey, const Secret& device,
                     std::function<void(const AccountFormat::JoinStep&)> done);

    const Config m_Config;
    MailboxClient m_Mailbox;
    QThreadPool m_Pool; // one scrypt at a time
    State m_State;
    Secret m_Saved; // m_State as it was last read or written
    int m_Generation = 0; // answers for an account that is gone are dropped
    bool m_Busy = false;
    bool m_Damaged = false;
    std::function<void()> m_Pending; // the change that waits for confirmWords()

    QHash<QString, QString> m_Codes; // the last answer of each host
    QHash<QString, int> m_Sent; // the version sent to each host since the last refresh
    QHash<QString, qint64> m_Rung;
    Turns m_Turns;
    QTimer m_Retry;
    QSet<QString> m_Located;
    QSet<QString> m_OtherCertificate;
    QSet<QString> m_UpToDate; // hosts that answered with our list since the last refresh
    QString m_DoubtedBy; // the key of the host that makes it "maybe_removed"
    QHash<QString, Watch> m_Joining; // hosts that were just told they joined, until they answer a ring
    bool m_Unreached = false; // there are hosts, and none answered the last gather()
    qint64 m_Floor = 0; // the highest version of a list that is ours, from any host
    std::optional<qint64> m_RefreshedAt;

    QMap<QString, Other> m_Others; // by host
    QMap<QString, bool> m_Answers;
    QByteArray m_Answered; // the list that the answers are about

    QVariantMap m_Join;
    std::unique_ptr<Showing> m_Showing;
    std::unique_ptr<Typing> m_Typing;
    QTimer m_Tick;
};
