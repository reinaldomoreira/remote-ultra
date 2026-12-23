# Compiles a copy of ViGEmClient.cpp that skips reports about gamepads of other programs.
set(_vigem_source "${vigemclient_SOURCE_DIR}/src/ViGEmClient.cpp")
set(_vigem_copy "${CMAKE_BINARY_DIR}/remote_ultra/ViGEmClient.cpp")
set(_vigem_line "pTarget = pClient->pTargetsList[await.SerialNo];")
file(READ "${_vigem_source}" _vigem_text)
string(FIND "${_vigem_text}" "${_vigem_line}" _vigem_first)
string(FIND "${_vigem_text}" "${_vigem_line}" _vigem_last REVERSE)
if(_vigem_first EQUAL -1 OR NOT _vigem_first EQUAL _vigem_last)
    message(FATAL_ERROR "ViGEmClient.cpp changed: update cmake/remote_ultra/vigemclient.cmake")
endif()
string(REPLACE "${_vigem_line}"
        "pTarget = await.SerialNo < VIGEM_TARGETS_MAX ? pClient->pTargetsList[await.SerialNo] : nullptr;"
        _vigem_text "${_vigem_text}")
# Unlike file(WRITE), leaves an unchanged file alone, so it isn't compiled again.
file(CONFIGURE OUTPUT "${_vigem_copy}" CONTENT "${_vigem_text}" @ONLY)
list(REMOVE_ITEM SUNSHINE_TARGET_FILES "${_vigem_source}")
list(APPEND SUNSHINE_TARGET_FILES "${_vigem_copy}")

# Gives the copy the flags that targets/common.cmake sets on the original, and the library's own headers.
function(_remote_ultra_vigem_properties)
    set(_dirs "${CMAKE_SOURCE_DIR}")
    if(BUILD_TESTS)
        list(APPEND _dirs "${CMAKE_SOURCE_DIR}/tests")
    endif()
    get_source_file_property(_definitions "${_vigem_source}" COMPILE_DEFINITIONS)
    get_source_file_property(_flags "${_vigem_source}" COMPILE_FLAGS)
    set_source_files_properties("${_vigem_copy}"
            DIRECTORY ${_dirs}
            PROPERTIES
            COMPILE_DEFINITIONS "${_definitions}"
            COMPILE_FLAGS "${_flags}"
            INCLUDE_DIRECTORIES "${vigemclient_SOURCE_DIR}/src")
endfunction()
# Deferred: targets/common.cmake and the tests directory come after this file.
cmake_language(DEFER CALL _remote_ultra_vigem_properties)
