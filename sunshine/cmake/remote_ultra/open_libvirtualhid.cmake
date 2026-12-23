# Builds libvirtualhid without the parts that are not under an open license. CI checks what the compiler really read.
get_target_property(_lvh_sources libvirtualhid SOURCES)
foreach(_lvh_name IN ITEMS windows_broker_client windows_license)
    set(_lvh_kept ${_lvh_sources})
    list(FILTER _lvh_kept EXCLUDE REGEX "/platform/windows/${_lvh_name}\\.cpp$")
    if(_lvh_kept STREQUAL _lvh_sources)
        message(FATAL_ERROR "libvirtualhid no longer has ${_lvh_name}.cpp: check the license of what replaced it")
    endif()
    set(_lvh_sources ${_lvh_kept})
endforeach()
set_property(TARGET libvirtualhid PROPERTY SOURCES
        ${_lvh_sources}
        "${libvirtualhid_SOURCE_DIR}/src/platform/license_unavailable.cpp"
        "${CMAKE_MODULE_PATH}/remote_ultra/libvirtualhid/windows_broker_client.cpp")
target_include_directories(libvirtualhid BEFORE PRIVATE "${CMAKE_MODULE_PATH}/remote_ultra/libvirtualhid")
