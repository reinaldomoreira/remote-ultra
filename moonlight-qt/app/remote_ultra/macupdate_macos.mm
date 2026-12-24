#include "macupdate.h"
#include "brand.h"
#include "updatefeed.h"

#include <QCoreApplication>
#include <QDir>
#include <QOperatingSystemVersion>
#include <QProcess>
#include <QScopeGuard>
#include <QVersionNumber>
#include <QtDebug>

#import <AppKit/AppKit.h>
#import <Security/Security.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <unistd.h>

#define COMMAND_TIMEOUT_MS 120000

static bool run(const QString& program, const QStringList& arguments, int timeoutMs = COMMAND_TIMEOUT_MS)
{
    QProcess process;
    process.setProcessChannelMode(QProcess::ForwardedChannels);
    process.setStandardInputFile(QProcess::nullDevice());
    process.start(program, arguments);
    if (process.waitForFinished(timeoutMs) && process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0) {
        return true;
    }
    qWarning() << "Update:" << program << "failed:" << process.errorString() << process.exitCode();
    return false;
}

// Everything in the app, for all processors, and the host inside
static bool isIntact(const QString& app)
{
    SecStaticCodeRef code = nullptr;
    if (SecStaticCodeCreateWithPath((__bridge CFURLRef)[NSURL fileURLWithPath:app.toNSString()], kSecCSDefaultFlags, &code) != errSecSuccess) {
        return false;
    }
    const auto release = qScopeGuard([code] { CFRelease(code); });
    return SecStaticCodeCheckValidity(code, kSecCSStrictValidate | kSecCSCheckNestedCode | kSecCSCheckAllArchitectures, nullptr) == errSecSuccess;
}

static QString infoOf(const QString& app, NSString* key)
{
    NSDictionary* info = [NSDictionary dictionaryWithContentsOfFile:(app + "/Contents/Info.plist").toNSString()];
    return QString::fromNSString([info[key] description]);
}

static bool runsHere(const QString& app)
{
    return QOperatingSystemVersion::current().version() >= QVersionNumber::fromString(infoOf(app, @"LSMinimumSystemVersion"));
}

MacUpdate::MacUpdate(const QString& installedApp, int startTimeoutMs)
    : m_App(installedApp),
      m_StartTimeoutMs(startTimeoutMs)
{
}

MacUpdate::~MacUpdate()
{
    discard();
}

void MacUpdate::discard()
{
    if (!m_Folder.isEmpty()) {
        QDir(m_Folder).removeRecursively();
        m_Folder.clear();
    }
}

QString MacUpdate::runningApp()
{
    @autoreleasepool {
        NSBundle* bundle = NSBundle.mainBundle;
        return QString::fromNSString(bundle.bundleIdentifier) == Brand::value("id") ? QString::fromNSString(bundle.bundlePath) : QString();
    }
}

// shortcut: not for another user who is logged in too; look through the paths of all processes if Macs are shared that way
bool MacUpdate::isRunningElsewhere()
{
    @autoreleasepool {
        for (NSRunningApplication* app in [NSRunningApplication runningApplicationsWithBundleIdentifier:Brand::value("id").toNSString()]) {
            if (app.processIdentifier != getpid()) {
                return true;
            }
        }
        return false;
    }
}

bool MacUpdate::hasCertificate(const QString& app)
{
    @autoreleasepool {
        SecStaticCodeRef code = nullptr;
        CFDictionaryRef information = nullptr;
        bool found = false;
        if (SecStaticCodeCreateWithPath((__bridge CFURLRef)[NSURL fileURLWithPath:app.toNSString()], kSecCSDefaultFlags, &code) == errSecSuccess) {
            if (SecCodeCopySigningInformation(code, kSecCSSigningInformation, &information) == errSecSuccess) {
                found = [((__bridge NSDictionary*)information)[(__bridge NSString*)kSecCodeInfoCertificates] count] > 0;
                CFRelease(information);
            }
            CFRelease(code);
        }
        return found;
    }
}

bool MacUpdate::canReplace() const
{
    @autoreleasepool {
        NSNumber* swaps = nil;
        [[NSURL fileURLWithPath:m_App.toNSString()] getResourceValue:&swaps forKey:NSURLVolumeSupportsSwapRenamingKey error:nil];
        return swaps.boolValue && access(QFile::encodeName(m_App).constData(), W_OK) == 0 &&
                access(QFile::encodeName(QFileInfo(m_App).path()).constData(), W_OK) == 0;
    }
}

// shortcut: a crash in here leaves the image mounted until the next restart, and the folder until macOS empties the
// temporary ones; look for both at the start if that ever fills someone's disk
bool MacUpdate::stage(const QString& image, const Update& update, bool hostIsOn)
{
    @autoreleasepool {
        discard();
        m_Problem.clear();
        NSError* error = nil;
        NSURL* folder = [NSFileManager.defaultManager URLForDirectory:NSItemReplacementDirectory
                                                             inDomain:NSUserDomainMask
                                                    appropriateForURL:[NSURL fileURLWithPath:m_App.toNSString()]
                                                               create:YES
                                                                error:&error];
        if (folder == nil) {
            qWarning() << "Update: no place for the new app:" << error;
            return false;
        }
        m_Folder = QString::fromNSString(folder.path);
        const QString app = m_Folder + "/new.app";

        // Before anything reads it. A program that already runs as this user could still exchange it afterwards, but it
        // could change the installed app as well
        if (!update.matches(image)) {
            qWarning() << "Update: this is not the file of the feed";
            return false;
        }
        {
            const QString mount = m_Folder + "/image";
            if (!QDir().mkdir(mount)) {
                return false;
            }
            // Also when attaching takes too long: it could still end up mounted
            const auto detach = qScopeGuard([&] { run("/usr/bin/hdiutil", { "detach", mount, "-force", "-quiet" }); });
            if (!run("/usr/bin/hdiutil", { "attach", image, "-readonly", "-nobrowse", "-noautoopen", "-quiet", "-mountpoint", mount })) {
                return false;
            }
            if (![NSFileManager.defaultManager copyItemAtPath:(mount + '/' + Brand::value("name") + ".app").toNSString()
                                                       toPath:app.toNSString()
                                                        error:&error]) {
                qWarning() << "Update: unable to copy the new app:" << error;
                return false;
            }
        }

        if (infoOf(app, @"CFBundleIdentifier") != Brand::value("id") || infoOf(app, @"CFBundleShortVersionString") != update.version) {
            qWarning() << "Update: this app is another product or version";
            return false;
        }
        if (!isIntact(app)) {
            qWarning() << "Update: the signature of this app is not valid";
            return false;
        }
        if (!runsHere(app)) {
            const QString needed = infoOf(app, @"LSMinimumSystemVersion");
            qWarning() << "Update: the new version needs macOS" << needed;
            m_Problem = QCoreApplication::translate("Updater", "The new version needs macOS %1 or newer.").arg(needed);
            return false;
        }
        // The host inside often needs a newer one than the app
        const QDir hosts(app + "/Contents/Library/LoginItems");
        for (const QString& name : hosts.entryList({ "*.app" }, QDir::Dirs)) {
            const QString host = hosts.filePath(name);
            if (hostIsOn && !runsHere(host)) {
                const QString needed = infoOf(host, @"LSMinimumSystemVersion");
                qWarning() << "Update: the new host needs macOS" << needed;
                m_Problem = QCoreApplication::translate("Updater", "With the new version, this computer could no longer be controlled: that needs macOS %1 or newer. Update macOS first, or turn off control of this computer.").arg(needed);
                return false;
            }
        }
        // Whether it starts at all on this Mac
        if (!run(app + "/Contents/MacOS/" + infoOf(app, @"CFBundleExecutable"), { "--version" }, m_StartTimeoutMs)) {
            return false;
        }
        // Or a power cut after the exchange could leave files without their content
        if (sync_volume_np(QFile::encodeName(app).constData(), SYNC_VOLUME_FULLSYNC | SYNC_VOLUME_WAIT) != 0) {
            qWarning() << "Update: unable to write the new app to the disk:" << strerror(errno);
            return false;
        }
        return true;
    }
}

bool MacUpdate::install(qint64 process)
{
    if (renamex_np(QFile::encodeName(m_Folder + "/new.app").constData(), QFile::encodeName(m_App).constData(), RENAME_SWAP) != 0) {
        const int error = errno;
        qWarning() << "Update: unable to replace the app:" << strerror(error);
        if (error == EPERM || error == EACCES) {
            m_Problem = QCoreApplication::translate("Updater", "macOS did not let the app replace itself. Allow %1 under App Management, in the Privacy & Security settings, and try again, or click the Help button to download the new version.")
                    .arg(QCoreApplication::applicationName());
        }
        return false;
    }
    // `open`, because macOS would count a child of ours as part of the old app when it asks for permissions
    if (QProcess::startDetached("/bin/sh", { "-c", "while kill -0 \"$1\" 2> /dev/null; do /bin/sleep 0.2; done; "
                                                   "/usr/bin/open \"$2\"; /bin/rm -rf \"${3:?}\"",
                                             "sh", QString::number(process), m_App, m_Folder })) {
        m_Folder.clear();
    }
    return true;
}
