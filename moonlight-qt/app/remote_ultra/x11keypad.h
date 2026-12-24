#pragma once

union SDL_Event;

// SDL's X11 driver gives the dot of the ABNT2 numeric keypad the scancode of the comma beside it, and SDL2's events don't
// have the key code that tells them apart. This gives the dot its own scancode, SDL_SCANCODE_KP_COMMA, as SDL does elsewhere.
// It also takes out the second of the two clicks that SDL3 makes of one that is shorter than the window manager's answer to it.
namespace X11Keypad
{
    // From now on, if SDL uses X11. SDL2 also empties its event queue.
    void watch();

    // SDL's event filter
    int filter(void*, SDL_Event* event);
}
