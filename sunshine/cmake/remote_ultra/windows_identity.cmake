# Upstream's Windows scripts and installer under our own names, so that stock Sunshine can be installed next to them.
# They are rewritten at configure time rather than edited, to keep upstream's files as they are.
set(_identity_dir "${CMAKE_BINARY_DIR}/remote_ultra")

# rebrand_file: args = `input`, `output`, `extra` (commands to start a script with)
function(rebrand_file input output extra)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${input}")
    file(READ "${input}" text)
    string(REPLACE "\r" "" text "${text}")
    # Services of old stock versions are not ours to remove.
    string(REGEX REPLACE "(net stop|sc delete) sunshinesvc\n" "" text "${text}")
    string(REPLACE "RULE_NAME=Sunshine\n" "RULE_NAME=\"${_brand_name}\"\n" text "${text}")
    string(REPLACE "SunshineService" "${_brand_windowsService}" text "${text}")
    string(REPLACE "LizardByte\\Sunshine" "${_brand_name}" text "${text}")
    string(REGEX REPLACE "https://(app|docs)\\.lizardbyte\\.dev[^\"]*" "${_brand_homepage}" text "${text}")
    string(REPLACE "LizardByte" "${_brand_name}" text "${text}")
    string(REPLACE "\"Sunshine" "\"${_brand_name}" text "${text}")
    if(text MATCHES "SunshineService|LizardByte|RULE_NAME=Sunshine| sunshinesvc\n")
        message(FATAL_ERROR "${input} still has a stock name after an upstream change: ${CMAKE_MATCH_0}")
    endif()
    string(REPLACE "@echo off\n" "@echo off\n${extra}" text "${text}")
    file(WRITE "${output}" "${text}")
endfunction()

set(_misc "${SUNSHINE_SOURCE_ASSETS_DIR}/windows/misc")
set(_import "rem Copy the settings of a stock Sunshine if there are none yet\n\
powershell -NoProfile -ExecutionPolicy Bypass -File \"%~dp0import-stock-config.ps1\"\n\
rem Only administrators may read the hash of the web password. The host keeps the permissions of a file that exists\n\
if not exist \"%~dp0..\\config\\\" mkdir \"%~dp0..\\config\"\n\
if not exist \"%~dp0..\\config\\sunshine_state.json\" echo {}> \"%~dp0..\\config\\sunshine_state.json\"\n\
icacls \"%~dp0..\\config\\sunshine_state.json\" /inheritance:r /grant:r *S-1-5-32-544:F *S-1-5-18:F\n")
rebrand_file("${_misc}/service/install-service.bat" "${_identity_dir}/service/install-service.bat" "")
rebrand_file("${_misc}/service/uninstall-service.bat" "${_identity_dir}/service/uninstall-service.bat" "")
rebrand_file("${_misc}/migration/migrate-config.bat" "${_identity_dir}/service/migrate-config.bat" "${_import}")
rebrand_file("${_misc}/autostart/autostart-service.bat" "${_identity_dir}/autostart/autostart-service.bat" "")
rebrand_file("${_misc}/firewall/add-firewall-rule.bat" "${_identity_dir}/firewall/add-firewall-rule.bat" "")
rebrand_file("${_misc}/firewall/delete-firewall-rule.bat" "${_identity_dir}/firewall/delete-firewall-rule.bat" "")

# After upstream's rules for the same files, so these are the ones that stay.
install(DIRECTORY "${_identity_dir}/service/" DESTINATION "scripts" COMPONENT assets)
install(DIRECTORY "${_identity_dir}/autostart/" DESTINATION "scripts" COMPONENT autostart)
install(DIRECTORY "${_identity_dir}/firewall/" DESTINATION "scripts" COMPONENT firewall)
install(FILES "${SUNSHINE_SOURCE_ASSETS_DIR}/windows/remote_ultra/import-stock-config.ps1"
        DESTINATION "scripts" COMPONENT assets)

rebrand_file("${CMAKE_MODULE_PATH}/packaging/wix_resources/sunshine-installer.wxs" "${_identity_dir}/installer.wxs" "")
# CPack reads this last, over the values that upstream's files set.
set(CPACK_PROJECT_CONFIG_FILE "${_identity_dir}/cpack.cmake")
file(CONFIGURE OUTPUT "${CPACK_PROJECT_CONFIG_FILE}" @ONLY CONTENT [[
set(CPACK_PACKAGE_NAME "@_brand_name@")
# Without the commit, which Windows Installer can't read: it would take this version for newer than any other.
set(CPACK_PACKAGE_VERSION "@PROJECT_VERSION_MAJOR@.@PROJECT_VERSION_MINOR@.@PROJECT_VERSION_PATCH@")
set(CPACK_PACKAGE_VENDOR "@_brand_publisher@")
set(CPACK_PACKAGE_INSTALL_DIRECTORY "@_brand_name@")
set(CPACK_COMPONENT_APPLICATION_DISPLAY_NAME "@_brand_name@")
set(CPACK_WIX_UPGRADE_GUID "@_brand_windowsUpgradeCode@")
set(CPACK_WIX_PROGRAM_MENU_FOLDER "@_brand_name@")
set(CPACK_WIX_PRODUCT_URL "@_brand_homepage@")
set(CPACK_WIX_HELP_LINK "@_brand_homepage@")
set(CPACK_WIX_EXTRA_SOURCES "@_identity_dir@/installer.wxs")
]])
# Upstream's .exe bundle would replace stock Sunshine's: it needs ids of its own before anybody builds it.
# Deferred, because upstream writes this file after us.
cmake_language(DEFER CALL file WRITE "${CMAKE_BINARY_DIR}/wix_packaging/sunshine-bundle.wxs"
        "<Wix><?error This bundle still has the upgrade code of stock Sunshine?></Wix>")
