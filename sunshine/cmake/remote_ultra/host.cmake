# remote-ultra host code: sources are globbed, so adding one never edits a build file.

if(WIN32)
    set(_remote_ultra_os windows)
elseif(APPLE)
    set(_remote_ultra_os macos)
else()
    set(_remote_ultra_os linux)
endif()

set(_remote_ultra_globs
        "${CMAKE_SOURCE_DIR}/../tunnel/*.cpp"
        "${CMAKE_SOURCE_DIR}/src/remote_ultra/*.cpp"
        "${CMAKE_SOURCE_DIR}/src/remote_ultra/${_remote_ultra_os}/*.cpp")
if(APPLE)
    list(APPEND _remote_ultra_globs
            "${CMAKE_SOURCE_DIR}/src/remote_ultra/*.mm"
            "${CMAKE_SOURCE_DIR}/src/remote_ultra/macos/*.mm")
    include(${CMAKE_MODULE_PATH}/remote_ultra/macos.cmake)
endif()
file(GLOB _remote_ultra_sources CONFIGURE_DEPENDS ${_remote_ultra_globs})
list(APPEND SUNSHINE_TARGET_FILES ${_remote_ultra_sources})

include(${CMAKE_MODULE_PATH}/remote_ultra/identity.cmake)
if(WIN32 OR APPLE)
    include(${CMAKE_MODULE_PATH}/remote_ultra/open_libvirtualhid.cmake)
endif()
if(WIN32)
    include(${CMAKE_MODULE_PATH}/remote_ultra/vigemclient.cmake)
endif()

# The authorities of the system, for the connection to the mailbox
if(WIN32)
    list(APPEND SUNSHINE_EXTERNAL_LIBRARIES crypt32)
elseif(APPLE)
    list(APPEND SUNSHINE_EXTERNAL_LIBRARIES "-framework Security")
endif()

# Qt comes with the tray, so code that uses it goes under `#if SUNSHINE_TRAY`.
# AUTOMOC is off: no Q_OBJECT, connect to lambdas instead.
if(SUNSHINE_ENABLE_TRAY)
    set(_remote_ultra_qt "Qt${SUNSHINE_TRAY_QT_VERSION}")
    # The static build already imported Qt in this scope, with search settings it has since restored.
    if(NOT TARGET ${_remote_ultra_qt}::Widgets)
        # Qt appends to CMAKE_MODULE_PATH, which the root file uses as a single directory.
        set(_remote_ultra_module_path "${CMAKE_MODULE_PATH}")
        find_package(${_remote_ultra_qt} REQUIRED COMPONENTS Widgets)
        set(CMAKE_MODULE_PATH "${_remote_ultra_module_path}")
    endif()
    list(APPEND SUNSHINE_EXTERNAL_LIBRARIES ${_remote_ultra_qt}::Widgets)
    # Qt would define UNICODE for every host file, and upstream calls the ANSI Win32 names.
    # Deferred: the targets are created after this file runs.
    if(WIN32)
        cmake_language(DEFER CALL set_property TARGET sunshine PROPERTY QT_NO_UNICODE_DEFINES TRUE)
        if(BUILD_TESTS)
            cmake_language(DEFER CALL set_property TARGET test_sunshine PROPERTY QT_NO_UNICODE_DEFINES TRUE)
        endif()
    endif()
endif()

# The address of the mailbox, for the only file that uses it. Deferred as below.
set(_remote_ultra_dirs "${CMAKE_SOURCE_DIR}")
if(BUILD_TESTS)
    list(APPEND _remote_ultra_dirs "${CMAKE_SOURCE_DIR}/tests")
endif()
cmake_language(DEFER CALL set_source_files_properties "${CMAKE_SOURCE_DIR}/src/remote_ultra/mailbox_client.cpp"
        DIRECTORY ${_remote_ultra_dirs}
        PROPERTIES COMPILE_DEFINITIONS "REMOTE_ULTRA_MAILBOX=\"${_brand_mailbox}\"")
# The server that tells a tunnel its public address, likewise.
cmake_language(DEFER CALL set_source_files_properties "${CMAKE_SOURCE_DIR}/src/remote_ultra/tunnel_host.cpp"
        DIRECTORY ${_remote_ultra_dirs}
        PROPERTIES COMPILE_DEFINITIONS "REMOTE_ULTRA_STUN=\"${_brand_stun}\"")
# The page that invitation links open, likewise.
cmake_language(DEFER CALL set_source_files_properties "${CMAKE_SOURCE_DIR}/src/remote_ultra/invite.cpp"
        DIRECTORY ${_remote_ultra_dirs}
        PROPERTIES COMPILE_DEFINITIONS "REMOTE_ULTRA_INVITE_PAGE=\"${_brand_invitePage}\"")

# The version carries the commit: defined for every file, it would make the compiler cache miss on each new one.
list(FILTER SUNSHINE_DEFINITIONS EXCLUDE REGEX "^PROJECT_VERSION(_COMMIT)?=")
# Deferred: the tests directory is added after this file runs.
cmake_language(DEFER CALL set_source_files_properties
        "${CMAKE_SOURCE_DIR}/src/main.cpp" "${CMAKE_SOURCE_DIR}/src/confighttp.cpp" "${CMAKE_SOURCE_DIR}/src/updates.cpp"
        DIRECTORY ${_remote_ultra_dirs}
        PROPERTIES COMPILE_DEFINITIONS
        "PROJECT_VERSION=\"${PROJECT_VERSION}\";PROJECT_VERSION_COMMIT=\"${GITHUB_COMMIT}\"")
