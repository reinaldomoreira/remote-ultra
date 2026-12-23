#pragma once

#include <QString>

struct Update;

// macOS only: puts the app of an update in the place of the installed one
class MacUpdate
{
public:
    explicit MacUpdate(const QString& installedApp, int startTimeoutMs = 120000);
    ~MacUpdate();

    // The app this program runs in, empty if it is not the one with host and client that build-dmg.sh makes
    static QString runningApp();

    // Whether another process of the installed app runs, such as a stream window
    static bool isRunningElsewhere();

    // Whether it is signed with a certificate. macOS then keeps the permissions of the host inside through an update signed
    // with the same one; without a certificate, every build is another program to it
    static bool hasCertificate(const QString& app);

    // Not in the .dmg, in the temporary place where macOS runs a download that was not moved, or where only others may write
    bool canReplace() const;

    // Copies the app out of the update's .dmg next to the installed one and checks it. Takes seconds
    bool stage(const QString& image, const Update& update, bool hostIsOn);

    // Exchanges the two in one step, so that there is a whole app at any moment. Once the process has ended, the new one
    // starts and the old one is deleted
    bool install(qint64 process);

    // What the user can do about the last failure, if anything
    QString problem() const { return m_Problem; }

private:
    Q_DISABLE_COPY(MacUpdate)
    void discard();

    const QString m_App;
    const int m_StartTimeoutMs;
    QString m_Problem;
    QString m_Folder; // of the new app, on the volume of the installed one
};
