// The part of SdlInputHandler that keeps clicks and scrolling where the mouse is.
#include "streaming/input/input.h"

#include <Limelight.h>
#include "streaming/streamutils.h"

// Nobody moves the mouse, closes the menu or changes the window, and clicks within this time
#define POSITION_VALID_MS 100

// The host has one pointer for all its streams, and clicks and scrolls where that is. The mouse can be elsewhere without
// having moved since: the open menu keeps its movements from the host, and the host drops a position that comes before its
// capture runs. Not after every movement: the library waits up to 1 ms between two positions.
void SdlInputHandler::sendPositionIfOld(Uint32 now, int x, int y)
{
    if (now - m_LastMotionTime < POSITION_VALID_MS) {
        return;
    }
    m_LastMotionTime = now;

#ifdef Q_OS_DARWIN
    // SDL still has the place in the window as it was before a change to or from full screen
    int windowX, windowY;
    SDL_GetGlobalMouseState(&x, &y);
    SDL_GetWindowPosition(m_Window, &windowX, &windowY);
    x -= windowX;
    y -= windowY;
    if (!isMouseInVideoRegion(x, y)) {
        return;
    }
#endif

    SDL_Rect src = { 0, 0, m_StreamWidth, m_StreamHeight };
    SDL_Rect dst = {};
    SDL_GetWindowSize(m_Window, &dst.w, &dst.h);
    StreamUtils::scaleSourceToDestinationSurface(&src, &dst);
    LiSendMousePositionEvent((short)(x - dst.x), (short)(y - dst.y), dst.w, dst.h);
}
