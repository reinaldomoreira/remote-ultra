#pragma once

#include "hostlock.h"

#include <QObject>
#include <QThread>
#include <QTimer>

#include <optional>

// Brings the code of an invitation link into the main window, which `code` shows to QML: at the start, and at codeChanged.
// The code has the right letters and length, nothing more is checked, and any website can send one: ask the user first.
// Keep a copy and call clear() when showing it, as the next link replaces it.
class InviteOpener : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool available READ available CONSTANT) // false hides all about invitations
    Q_PROPERTY(QString code READ code NOTIFY codeChanged)

public:
    // The address that is followed by #<code>, empty if this build has none
    static QString page();
    static QString page(const QString& ours, const QString& forTests);

    // Takes `invite <link or code>` out of the arguments, before anything else reads them. False: refused, end the program
    static bool takeArguments(int& argc, char** argv, const QString& page, QString& code);

    // The code of a link to the page, of a remote-ultra: link, or of itself. Empty for anything else
    static QString parse(const QString& text, const QString& page);

    // code: from takeArguments()
    explicit InviteOpener(const QString& page, const QString& code = QString(), QObject* parent = nullptr);
    ~InviteOpener() override;

    void registerType();

    // Call it once, before anything reads the list of computers. mainWindow: this process opens the app, not a stream.
    // False if another process has the main window and was given the code, or doesn't answer: end this one.
    bool start(bool mainWindow, int timeoutMs = 5000);

    bool available() const;
    QString code() const;

    // For a link that the user pastes
    Q_INVOKABLE QString parse(const QString& text) const;
    Q_INVOKABLE void clear();

signals:
    void codeChanged();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    bool becomeReceiver();
    bool listen();
    bool handOver() const;
    void open(const QString& code);

    const QString m_Page;
    QString m_Code;
    const QString m_Settings; // tells apart the apps with settings of their own
    HostLock m_Lock;          // held by the process that receives the codes
    QThread m_Thread;         // the main one is busy while it streams
    QTimer m_Retry;
};
