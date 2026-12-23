#include "macupdate.h"
#include "brand.h"
#include "updatefeed.h"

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

static bool run(const QString& program, const QStringList& arguments)
{
    QProcess process;
    process.setProcessChannelMode(QProcess::ForwardedChannels);
    process.setStandardInputFile(QProcess::nullDevice());
    process.start(program, arguments);
    if (process.waitForFinished(COMMAND_TIMEOUT_MS) && process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0) {
        return true;
    }
    qWarning() << "Update:" << program << "failed:" << process.errorString() << process.exitCode();
    return false;
}

// Everything in the app, for all processors, and the host inside
static bool isSignedAs(const QString& app, const QString& id)
{
    SecStaticCodeRef code = nullptr;
    SecRequirementRef requirement = nullptr;
    const auto release = qScopeGuard([&] {
        if (code) {
            CFRelease(code);
        }
        if (requirement) {
            CFRelease(requirement);
        }
    });
    NSString* text = [NSString stringWithFormat:@"identifier \"%@\"", id.toNSString()];
    return SecStaticCodeCreateWithPath((__bridge CFURLRef)[NSURL fileURLWithPath:app.toNSString()], kSecCSDefaultFlags, &code) == errSecSuccess &&
            SecRequirementCreateWithString((__bridge CFStringRef)text, kSecCSDefaultFlags, &requirement) == errSecSuccess &&
            SecStaticCodeCheckValidity(code, kSecCSStrictValidate | kSecCSCheckNestedCode | kSecCSCheckAllArchitectures, requirement) == errSecSuccess;
}

MacUpdate::MacUpdate(const QString& installedApp)
    : m_App(installedApp)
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

bool MacUpdate::canReplace() const
{
    return access(QFile::encodeName(m_App).constData(), W_OK) == 0 &&
            access(QFile::encodeName(QFileInfo(m_App).path()).constData(), W_OK) == 0;
}

bool MacUpdate::stage(const QString& image, const Update& update)
{
    @autoreleasepool {
        discard();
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

        NSDictionary* info = [NSDictionary dictionaryWithContentsOfFile:(app + "/Contents/Info.plist").toNSString()];
        const auto value = [&](NSString* key) { return QString::fromNSString([info[key] description]); };
        if (value(@"CFBundleIdentifier") != Brand::value("id") || value(@"CFBundleShortVersionString") != update.version) {
            qWarning() << "Update: this app is another product or version";
            return false;
        }
        if (!isSignedAs(app, Brand::value("id"))) {
            qWarning() << "Update: the signature of this app is not valid";
            return false;
        }
        if (QOperatingSystemVersion::current().version() < QVersionNumber::fromString(value(@"LSMinimumSystemVersion"))) {
            qWarning() << "Update: the new version needs macOS" << value(@"LSMinimumSystemVersion");
            return false;
        }
        // Whether it starts at all on this Mac
        if (!run(app + "/Contents/MacOS/" + value(@"CFBundleExecutable"), { "--version" })) {
            return false;
        }
        // Or a power cut after the exchange could leave files without their content
        return sync_volume_np(QFile::encodeName(app).constData(), SYNC_VOLUME_FULLSYNC | SYNC_VOLUME_WAIT) == 0;
    }
}

bool MacUpdate::install(qint64 process)
{
    if (renamex_np(QFile::encodeName(m_Folder + "/new.app").constData(), QFile::encodeName(m_App).constData(), RENAME_SWAP) != 0) {
        qWarning() << "Update: unable to replace the app:" << strerror(errno);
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
