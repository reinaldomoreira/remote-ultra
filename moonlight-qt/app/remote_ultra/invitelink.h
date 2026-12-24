#pragma once

#include "hostlock.h"

#include <QObject>
#include <QThread>
#include <QTimer>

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

    // The code in one of the texts of docs/account-format.md, section 10. Empty for anything else
    Q_INVOKABLE static QString parse(const QString& text);

    // code: from takeArguments()
    explicit InviteOpener(const QString& page, const QString& code = QString(), QObject* parent = nullptr);
    ~InviteOpener() override;

    void registerType();

    // Call it once, before anything reads the list of computers. mainWindow: this process opens the app, not a stream.
    // False if another process has the main window and was given the code, or doesn't answer: end this one.
    // It waits longer than a process that closes may take to end, 30 s for its tasks in main.cpp, so that the link opens after it.
    bool start(bool mainWindow, int timeoutMs = 40000);

    bool available() const;
    QString code() const;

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
