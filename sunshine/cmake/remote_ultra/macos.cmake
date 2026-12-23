# remote-ultra dependencies that only the macOS host needs.

# libvirtualdisplay (MIT): CGVirtualDisplay, and the rules for removing a monitor while the Mac is locked.
set(LIBVIRTUALDISPLAY_COMMIT f3f8781433229d666a32178b364832b1f301a35b)
CPMAddPackage(
        NAME libvirtualdisplay
        GIT_REPOSITORY https://github.com/LizardByte/libvirtualdisplay.git
        GIT_TAG ${LIBVIRTUALDISPLAY_COMMIT}
        GIT_CONFIG "submodule.active=:(exclude)third-party"
        EXCLUDE_FROM_ALL YES
        SYSTEM YES
)
list(APPEND SUNSHINE_EXTERNAL_LIBRARIES libvirtualdisplay::driver "-framework QuartzCore")
