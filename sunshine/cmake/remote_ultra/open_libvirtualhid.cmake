# Builds libvirtualhid without the parts that are not under an open license. CI checks what the compiler really read.
if(WIN32)
    set(_lvh_broker_client windows/windows_broker_client)
    set(_lvh_removed ${_lvh_broker_client} windows/windows_license)
else()
    set(_lvh_broker_client macos/macos_broker_client)
    set(_lvh_removed ${_lvh_broker_client})
endif()
get_target_property(_lvh_sources libvirtualhid SOURCES)
foreach(_lvh_name IN LISTS _lvh_removed)
    set(_lvh_kept ${_lvh_sources})
    list(FILTER _lvh_kept EXCLUDE REGEX "/platform/${_lvh_name}\\.cpp$")
    if(_lvh_kept STREQUAL _lvh_sources)
        message(FATAL_ERROR "libvirtualhid no longer has ${_lvh_name}.cpp: check the license of what replaced it")
    endif()
    set(_lvh_sources ${_lvh_kept})
endforeach()
get_filename_component(_lvh_stand_in ${_lvh_broker_client} NAME)
set_property(TARGET libvirtualhid PROPERTY SOURCES
        ${_lvh_sources}
        "${libvirtualhid_SOURCE_DIR}/src/platform/license_unavailable.cpp"
        "${CMAKE_MODULE_PATH}/remote_ultra/libvirtualhid/${_lvh_stand_in}.cpp")
target_include_directories(libvirtualhid BEFORE PRIVATE "${CMAKE_MODULE_PATH}/remote_ultra/libvirtualhid")
