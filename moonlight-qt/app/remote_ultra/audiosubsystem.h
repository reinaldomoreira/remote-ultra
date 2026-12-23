#pragma once

#include "SDL_compat.h"

#include <QMutex>

// SDL counts who uses its audio without a lock. The microphone starts and stops on a thread of its own, so a missed
// count would close the audio device of the stream under it.
namespace AudioSubsystem
{
    inline QMutex lock;

    inline int init()
    {
        QMutexLocker locker(&lock);
        return SDL_InitSubSystem(SDL_INIT_AUDIO);
    }

    inline void quit()
    {
        QMutexLocker locker(&lock);
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    }
}
