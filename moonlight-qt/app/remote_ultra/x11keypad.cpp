#include "x11keypad.h"

#ifdef HAS_X11

#include "SDL_compat.h"

#include <SDL_syswm.h>

#include <string.h>

// KEY_KPCOMMA of Linux, plus the 8 that X11 adds to each code
#define KEYPAD_DOT 129

int X11Keypad::filter(void*, SDL_Event* event)
{
    static unsigned int lastKeyCode = 0; // of the X11 event that SDL makes the next events from

    if (event->type == SDL_SYSWMEVENT) {
        const XEvent& source = event->syswm.msg->msg.x11.event;
        lastKeyCode = source.type == KeyPress || source.type == KeyRelease ? source.xkey.keycode : 0;
        return 0; // nothing else here reads these
    }
    if ((event->type == SDL_KEYDOWN || event->type == SDL_KEYUP) &&
            event->key.keysym.scancode == SDL_SCANCODE_KP_PERIOD && lastKeyCode == KEYPAD_DOT) {
        // In place of this event, because sdl2-compat ignores what a filter changes in it
        SDL_Event dot = *event;
        dot.key.keysym.scancode = SDL_SCANCODE_KP_COMMA;
        SDL_PushEvent(&dot);
        return 0;
    }
    return 1;
}

void X11Keypad::watch()
{
    const char* driver = SDL_GetCurrentVideoDriver();
    if (driver != nullptr && strcmp(driver, "x11") == 0) {
        SDL_SetEventFilter(filter, nullptr);
        SDL_EventState(SDL_SYSWMEVENT, SDL_ENABLE);
    }
}

#else

void X11Keypad::watch()
{
}

#endif
