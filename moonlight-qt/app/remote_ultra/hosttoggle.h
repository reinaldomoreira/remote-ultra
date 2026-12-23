#pragma once

// macOS only: lets this computer be controlled, by registering the host inside this app as a login item.
// No Qt here: packaging/macos/test-host-toggle.sh builds it alone.
namespace HostToggle
{
    enum class State
    {
        Unavailable, // no host inside, one this Mac can't run, or the app still runs from the .dmg
        Off,
        On,
        NeedsApproval, // turned off in System Settings, where only the user can turn it on again
    };

    // Asks a system service each time
    State state();

    // Whether the host inside this app runs, however it was started
    bool isRunning();

    // The same for any host of ours, also one from an app since replaced
    bool isAnyRunning();

    // Starts it now and at every login. Also when it is on already but was quit, or still runs from an app since replaced
    bool turnOn();

    // After an update: starts the host inside this app in place of the old one that still runs, unless the user started that
    // one by hand. False if it should have and couldn't
    bool replaceOld();

    // Stops it now and for good
    bool turnOff();

    // System Settings, for NeedsApproval
    void openSettings();
}
