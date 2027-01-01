# The tool that the app starts as administrator to turn the host on and off.
add_executable(remote_ultra_host
        "${CMAKE_SOURCE_DIR}/tools/remote_ultra_host.cpp"
        # The host's version resource: Windows shows its name when it asks for an administrator.
        $<TARGET_OBJECTS:sunshine_rc_object>)
target_link_libraries(remote_ultra_host
        ole32
        ${PLATFORM_LIBRARIES})
target_include_directories(remote_ultra_host PRIVATE "${CMAKE_SOURCE_DIR}")
target_compile_definitions(remote_ultra_host PRIVATE REMOTE_ULTRA_SERVICE_NAME="${_brand_windowsService}")
target_compile_options(remote_ultra_host PRIVATE ${SUNSHINE_COMPILE_OPTIONS})
set_target_properties(remote_ultra_host PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tools")

# It looks for the scripts, the settings and the driver's installer relative to itself.
install(TARGETS remote_ultra_host RUNTIME DESTINATION "tools" COMPONENT application)
