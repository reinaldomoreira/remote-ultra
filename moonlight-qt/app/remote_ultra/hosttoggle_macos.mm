#include "hosttoggle.h"

#import <AppKit/AppKit.h>
#import <Security/Security.h>
#import <ServiceManagement/ServiceManagement.h>

#include <algorithm>
#include <csignal>
#include <sys/mount.h>
#include <sys/sysctl.h>
#include <unistd.h>
#include <vector>

// The host needs up to 10 seconds to end its streams before it gives up by itself
#define STOP_TIMEOUT_MS 11000
#define STOP_INTERVAL_MS 50
// launchd has already told the one that it started, and the host may not like to hear it twice
#define STOP_ASK_AFTER_MS 2000

static NSBundle* findHost()
{
    NSURL* folder = [NSBundle.mainBundle.bundleURL URLByAppendingPathComponent:@"Contents/Library/LoginItems"];
    for (NSURL* item in [NSFileManager.defaultManager contentsOfDirectoryAtURL:folder includingPropertiesForKeys:nil options:0 error:nil]) {
        if ([item.pathExtension isEqualToString:@"app"]) {
            return [NSBundle bundleWithURL:item];
        }
    }
    return nil;
}

static bool canRun(NSBundle* host)
{
    // Not our own architecture: this app may run translated on Apple Silicon
    int isArm = 0;
    size_t size = sizeof(isArm);
    sysctlbyname("hw.optional.arm64", &isArm, &size, nullptr, 0);
    NSNumber* architecture = @(isArm ? NSBundleExecutableArchitectureARM64 : NSBundleExecutableArchitectureX86_64);
    if (![host.executableArchitectures containsObject:architecture]) {
        return false;
    }

    const NSOperatingSystemVersion version = NSProcessInfo.processInfo.operatingSystemVersion;
    NSString* current = [NSString stringWithFormat:@"%ld.%ld.%ld", (long)version.majorVersion, (long)version.minorVersion, (long)version.patchVersion];
    NSString* needed = [host objectForInfoDictionaryKey:@"LSMinimumSystemVersion"];
    return needed == nil || [current compare:needed options:NSNumericSearch] != NSOrderedAscending;
}

// The .dmg, or the temporary place from where macOS runs a download that was not moved: a login item there would
// be gone at the next login
static bool isOnReadOnlyVolume()
{
    struct statfs volume;
    return statfs(NSBundle.mainBundle.bundleURL.fileSystemRepresentation, &volume) != 0 || (volume.f_flags & MNT_RDONLY);
}

static NSArray<NSRunningApplication*>* runningHosts(NSBundle* host)
{
    return [NSRunningApplication runningApplicationsWithBundleIdentifier:host.bundleIdentifier];
}

// Whether it runs the program that is inside this app now, and not one that an update has replaced since
static bool isCurrent(NSRunningApplication* running, NSBundle* host)
{
    SecCodeRef code = nullptr;
    CFURLRef path = nullptr;
    const bool current =
            SecCodeCopyGuestWithAttributes(nullptr, (__bridge CFDictionaryRef)@{ (__bridge NSString*)kSecGuestAttributePid: @(running.processIdentifier) },
                                           kSecCSDefaultFlags, &code) == errSecSuccess &&
            SecCodeCheckValidity(code, kSecCSDefaultFlags, nullptr) == errSecSuccess &&
            SecCodeCopyPath(code, kSecCSDefaultFlags, &path) == errSecSuccess &&
            [((__bridge NSURL*)path).URLByStandardizingPath.path isEqualToString:host.bundleURL.URLByStandardizingPath.path];
    if (path) {
        CFRelease(path);
    }
    if (code) {
        CFRelease(code);
    }
    return current;
}

// Waits until the host is gone: about a second, or 11 for one that does not end
static bool stop(NSBundle* host, SMAppService* service)
{
    std::vector<pid_t> hosts;
    for (NSRunningApplication* running in runningHosts(host)) {
        if (running.processIdentifier > 0) { // -1 would mean every process of the user to kill()
            hosts.push_back(running.processIdentifier);
        }
    }

    NSError* error = nil;
    const bool registered = HostToggle::state() != HostToggle::State::Off;
    if (registered && ![service unregisterAndReturnError:&error]) {
        NSLog(@"Unable to unregister the host: %@", error);
    }

    for (int waited = 0; waited < STOP_TIMEOUT_MS; waited += STOP_INTERVAL_MS) {
        hosts.erase(std::remove_if(hosts.begin(), hosts.end(), [](pid_t pid) { return kill(pid, 0) != 0; }), hosts.end());
        if (hosts.empty()) {
            return true;
        }
        // One that the user opened, or that started itself again
        if (waited == (registered ? STOP_ASK_AFTER_MS : 0)) {
            for (const pid_t pid : hosts) {
                kill(pid, SIGTERM);
            }
        }
        usleep(STOP_INTERVAL_MS * 1000);
    }
    NSLog(@"The host is still running");
    return false;
}

HostToggle::State HostToggle::state()
{
    @autoreleasepool {
        NSBundle* host = findHost();
        if (host == nil || !canRun(host) || isOnReadOnlyVolume()) {
            return State::Unavailable;
        }
        switch ([SMAppService loginItemServiceWithIdentifier:host.bundleIdentifier].status) {
        case SMAppServiceStatusEnabled:
            return State::On;
        case SMAppServiceStatusRequiresApproval:
            return State::NeedsApproval;
        default: // "not found" too: macOS says so until the first time
            return State::Off;
        }
    }
}

bool HostToggle::isRunning()
{
    @autoreleasepool {
        NSBundle* host = findHost();
        for (NSRunningApplication* running in host ? runningHosts(host) : @[]) {
            if (isCurrent(running, host)) {
                return true;
            }
        }
        return false;
    }
}

bool HostToggle::isAnyRunning()
{
    @autoreleasepool {
        NSBundle* host = findHost();
        return host && runningHosts(host).count > 0;
    }
}

bool HostToggle::turnOn()
{
    @autoreleasepool {
        const State before = state();
        if (before == State::Unavailable || before == State::NeedsApproval) {
            return false;
        }

        NSBundle* host = findHost();
        SMAppService* service = [SMAppService loginItemServiceWithIdentifier:host.bundleIdentifier];
        if (before == State::On && isRunning()) {
            return true;
        }
        // Registering starts the host, but not one that is registered already
        const bool wasOpened = before == State::Off && isAnyRunning();
        const bool stopped = stop(host, service);
        NSError* error = nil;
        if (![service registerAndReturnError:&error]) {
            NSLog(@"Unable to register the host: %@", error);
        }
        if (wasOpened && stopped && service.status != SMAppServiceStatusEnabled) { // as it was before
            NSWorkspaceOpenConfiguration* configuration = [NSWorkspaceOpenConfiguration configuration];
            configuration.activates = NO;
            [NSWorkspace.sharedWorkspace openApplicationAtURL:host.bundleURL configuration:configuration completionHandler:^(NSRunningApplication*, NSError* openError) {
                if (openError) {
                    NSLog(@"Unable to open the host again: %@", openError);
                }
            }];
        }
        return stopped && service.status == SMAppServiceStatusEnabled;
    }
}

// Stored when it ended the old host and couldn't start the new one: neither its state nor a running host tells that any more
static NSString* const REPLACEMENT_FAILED = @"hostreplacementfailed";

bool HostToggle::replaceOld()
{
    @autoreleasepool {
        NSUserDefaults* defaults = NSUserDefaults.standardUserDefaults;
        const bool failed = ([defaults boolForKey:REPLACEMENT_FAILED] || (isAnyRunning() && state() == State::On)) && !turnOn();
        [defaults setBool:failed forKey:REPLACEMENT_FAILED];
        return !failed;
    }
}

bool HostToggle::turnOff()
{
    @autoreleasepool {
        [NSUserDefaults.standardUserDefaults removeObjectForKey:REPLACEMENT_FAILED];
        if (state() == State::Unavailable) {
            return false;
        }
        NSBundle* host = findHost();
        SMAppService* service = [SMAppService loginItemServiceWithIdentifier:host.bundleIdentifier];
        return stop(host, service) && service.status != SMAppServiceStatusEnabled;
    }
}

void HostToggle::openSettings()
{
    [SMAppService openSystemSettingsLoginItems];
}
