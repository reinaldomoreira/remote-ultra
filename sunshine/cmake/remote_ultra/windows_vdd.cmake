include(${CMAKE_MODULE_PATH}/remote_ultra/windows_identity.cmake)
include(${CMAKE_MODULE_PATH}/remote_ultra/windows_host_tool.cmake)

# Virtual Display Driver (MIT): the driver files, their licence and the tool that installs them.
# x64 only: ARM64 Windows rejects the driver's signature.
if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "AMD64")
    return()
endif()

CPMAddPackage(
        NAME virtual_display_driver
        VERSION 26.12.3
        URL https://github.com/VirtualDrivers/Virtual-Display-Driver/releases/download/26.12.3/VirtualDisplayDriver-x64.Driver.Only.zip
        URL_HASH SHA256=9238068c6288e05445381e7bfb111d71e1a554d44f5f9293d5156d181c83c066
        DOWNLOAD_ONLY YES
)

add_executable(remote_ultra_vdd "${CMAKE_SOURCE_DIR}/tools/remote_ultra_vdd.cpp")
target_link_libraries(remote_ultra_vdd
        cfgmgr32
        newdev
        ole32
        setupapi
        ${PLATFORM_LIBRARIES})
target_include_directories(remote_ultra_vdd PRIVATE "${CMAKE_SOURCE_DIR}")
target_compile_options(remote_ultra_vdd PRIVATE ${SUNSHINE_COMPILE_OPTIONS})
set_target_properties(remote_ultra_vdd PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tools")

# The tool looks for the driver in ../drivers/virtual-display, relative to itself.
install(TARGETS remote_ultra_vdd RUNTIME DESTINATION "tools" COMPONENT virtualdisplay)
install(FILES
        "${virtual_display_driver_SOURCE_DIR}/MttVDD.cat"
        "${virtual_display_driver_SOURCE_DIR}/MttVDD.dll"
        "${virtual_display_driver_SOURCE_DIR}/MttVDD.inf"
        "${SUNSHINE_SOURCE_ASSETS_DIR}/windows/remote_ultra/virtual-display-driver/LICENSE"
        DESTINATION "drivers/virtual-display"
        COMPONENT virtualdisplay)

set(CPACK_COMPONENT_VIRTUALDISPLAY_DISPLAY_NAME "Virtual Display Driver")
set(CPACK_COMPONENT_VIRTUALDISPLAY_DESCRIPTION
        "Lets the host create virtual monitors. Windows asks you to trust the publisher, SignPath Foundation.")
set(CPACK_COMPONENT_VIRTUALDISPLAY_GROUP "Core")
