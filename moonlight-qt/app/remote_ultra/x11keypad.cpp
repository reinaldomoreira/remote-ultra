#include "x11keypad.h"

#ifdef HAS_X11

#include "SDL_compat.h"

#include <SDL_syswm.h>
#include <X11/extensions/XInput2.h>

#include <string.h>

// KEY_KPCOMMA of Linux, plus the 8 that X11 adds to each code
#define KEYPAD_DOT 129

// Longer than a window manager ever hangs: a press beyond this would pass without its release. Limited at all because
// X11's clock starts again after 49 days.
#define MAX_REPEAT_DELAY_MS 3600000

// SDL3 reads each click from the mouse itself and once more from X11's common pointer, and knows the second by the button
// that is already down. While a window manager decides whether a click changes the focus, X11 keeps back only the common
// pointer: a click that is over by then comes whole from the mouse, and then whole again. Both have the same time.
static bool isRepeatedClick(bool fromMouseItself, Uint32 time)
{
    static Uint32 lastTime = 0; // of what the mouse itself sent and SDL passed on

    if (fromMouseItself) {
        lastTime = time;
        return false;
    }
    return lastTime - time < MAX_REPEAT_DELAY_MS;
}

int X11Keypad::filter(void*, SDL_Event* event)
{
    static unsigned int lastKeyCode = 0; // of the X11 event that SDL makes the next events from
    static bool dotHeld = false; // to SDL both keys are one, so what follows a press belongs to it, whatever its key
    static bool fromClick = false; // that X11 event is a mouse button's
    static bool fromMouseItself = false;
    static Uint32 clickTime = 0;

    if (event->type == SDL_SYSWMEVENT) {
        const XEvent& source = event->syswm.msg->msg.x11.event;
        lastKeyCode = source.type == KeyPress || source.type == KeyRelease ? source.xkey.keycode : 0;
        // SDL asks only XInput2 for events of this kind
        const XGenericEventCookie& cookie = source.xcookie;
        fromClick = source.type == GenericEvent && cookie.data != nullptr &&
                (cookie.evtype == XI_ButtonPress || cookie.evtype == XI_ButtonRelease);
        if (fromClick) {
            const XIDeviceEvent* click = static_cast<const XIDeviceEvent*>(cookie.data);
            fromMouseItself = click->deviceid == click->sourceid;
            clickTime = Uint32(click->time);
        }
        return 0; // nothing else here reads these
    }
    if (event->type == SDL_MOUSEBUTTONDOWN || event->type == SDL_MOUSEBUTTONUP) {
        return fromClick && isRepeatedClick(fromMouseItself, clickTime) ? 0 : 1;
    }
    if ((event->type == SDL_KEYDOWN || event->type == SDL_KEYUP) && event->key.keysym.scancode == SDL_SCANCODE_KP_PERIOD) {
        if (event->type == SDL_KEYDOWN && !event->key.repeat) {
            dotHeld = lastKeyCode == KEYPAD_DOT;
        }
        if (!dotHeld) {
            return 1;
        }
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
