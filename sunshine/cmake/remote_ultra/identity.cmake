# The product's own name on the host. packaging/brand.json is the only place that holds it.
set(_brand_file "${CMAKE_SOURCE_DIR}/../packaging/brand.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_brand_file}")
file(READ "${_brand_file}" _brand)
foreach(_key IN ITEMS name publisher homepage mailbox stun invitePage windowsService windowsUpgradeCode)
    string(JSON _brand_${_key} GET "${_brand}" ${_key})
endforeach()

list(FILTER SUNSHINE_DEFINITIONS EXCLUDE REGEX "^(PROJECT_NAME|SUNSHINE_PUBLISHER_[A-Z_]+)=")
list(APPEND SUNSHINE_DEFINITIONS
        PROJECT_NAME="${_brand_name}"
        SUNSHINE_PUBLISHER_NAME="${_brand_publisher}"
        SUNSHINE_PUBLISHER_WEBSITE="${_brand_homepage}"
        SUNSHINE_PUBLISHER_ISSUE_URL="${_brand_homepage}/issues")

if(WIN32)
    # The host and sunshinesvc must agree on it; sunshinesvc is defined before this file, so it needs a line of its own.
    add_compile_definitions(REMOTE_ULTRA_SERVICE_NAME="${_brand_windowsService}")
    target_compile_definitions(sunshinesvc PRIVATE REMOTE_ULTRA_SERVICE_NAME="${_brand_windowsService}")

    get_target_property(_rc_definitions sunshine_rc_object COMPILE_DEFINITIONS)
    list(FILTER _rc_definitions EXCLUDE REGEX "^PROJECT_(NAME|VENDOR)=")
    list(APPEND _rc_definitions "PROJECT_NAME=${_brand_name}" "PROJECT_VENDOR=${_brand_publisher}")
    set_target_properties(sunshine_rc_object PROPERTIES COMPILE_DEFINITIONS "${_rc_definitions}")
endif()
