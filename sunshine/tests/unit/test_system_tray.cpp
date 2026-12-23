/**
 * @file tests/unit/test_system_tray.cpp
 * @brief Tests for Sunshine's system tray integration.
 */

// test includes
#include "../tests_common.h"
#if defined(SUNSHINE_TRAY) && SUNSHINE_TRAY >= 1
  #if defined(__linux__) || defined(__APPLE__) || defined(_WIN32)
    #include "notification_utils.h"
    #include "screenshot_utils.h"
  #endif
#endif

// standard includes
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <future>
#include <optional>
#include <string>
#include <thread>
#include <tuple>

// Only test the system tray if it is enabled.
#if defined(SUNSHINE_TRAY) && SUNSHINE_TRAY >= 1

  // lib includes
  #include <tray.h>
  #if defined(_WIN32) || defined(__APPLE__)
    #include <libvirtualhid/license.hpp>
  #endif
  #if defined(__linux__) || defined(__APPLE__) || defined(_WIN32)
    #include <lizardbyte/common/env.h>
  #endif

  // local includes
  #include <src/config.h>
  #include <src/system_tray.h>
  #include <src/thread_safe.h>
  #include <src/updates.h>

namespace {
  using namespace std::chrono_literals;

  #ifndef _WIN32
  /**
   * @brief Process pending Qt tray events without blocking.
   *
   * @param iterations Maximum number of event iterations to process.
   * @param delay Delay between event iterations.
   */
  void pump_tray_events(const int iterations = 100, const std::chrono::milliseconds delay = 5ms) {
    for (int i = 0; i < iterations; ++i) {
      if (tray_loop(0) != 0) {
        return;
      }
      std::this_thread::sleep_for(delay);
    }
  }
  #else

  /**
   * @brief Wait for the threaded tray worker to finish initialization.
   *
   * @param timeout Maximum time to wait.
   * @return true if the tray initialized before the timeout; otherwise, false.
   */
  bool wait_for_tray_initialization(const std::chrono::milliseconds timeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
      if (system_tray::tray_initialized_for_testing()) {
        return true;
      }
      std::this_thread::sleep_for(10ms);
    }
    return false;
  }
  #endif

  /**
   * @brief Verify the persistent menu exposed by Sunshine.
   */
  void verify_menu() {
    const auto &tray_data = system_tray::tray_data_for_testing();
    ASSERT_NE(tray_data.menu, nullptr);

    EXPECT_STREQ(tray_data.menu[0].text, "Open Sunshine");
    EXPECT_NE(tray_data.menu[0].cb, nullptr);
    EXPECT_STREQ(tray_data.menu[1].text, "Pair a Device");
    EXPECT_NE(tray_data.menu[1].cb, nullptr);
    EXPECT_STREQ(tray_data.menu[2].text, "-");
    EXPECT_EQ(tray_data.menu[2].cb, nullptr);

  #ifdef __APPLE__
    EXPECT_STREQ(tray_data.menu[3].text, "Virtual HID Broker");
    ASSERT_NE(tray_data.menu[3].submenu, nullptr);
    EXPECT_STREQ(tray_data.menu[3].submenu[0].text, "Status: Checking");
    EXPECT_EQ(tray_data.menu[3].submenu[0].disabled, 1);
    EXPECT_STREQ(tray_data.menu[3].submenu[1].text, "-");
    EXPECT_STREQ(tray_data.menu[3].submenu[2].text, "Get/Manage License");
    EXPECT_NE(tray_data.menu[3].submenu[2].cb, nullptr);
    EXPECT_STREQ(tray_data.menu[3].submenu[3].text, "Download Virtual HID Broker");
    EXPECT_NE(tray_data.menu[3].submenu[3].cb, nullptr);
    EXPECT_EQ(tray_data.menu[3].submenu[4].text, nullptr);
    EXPECT_STREQ(tray_data.menu[4].text, "-");
    EXPECT_STREQ(tray_data.menu[5].text, "Donate");
    ASSERT_NE(tray_data.menu[5].submenu, nullptr);
    EXPECT_STREQ(tray_data.menu[5].submenu[0].text, "GitHub Sponsors");
    EXPECT_STREQ(tray_data.menu[5].submenu[1].text, "Patreon");
    EXPECT_STREQ(tray_data.menu[5].submenu[2].text, "PayPal");
    EXPECT_EQ(tray_data.menu[5].submenu[3].text, nullptr);
    EXPECT_STREQ(tray_data.menu[6].text, "-");
    EXPECT_STREQ(tray_data.menu[7].text, "Restart");
    EXPECT_NE(tray_data.menu[7].cb, nullptr);
    EXPECT_STREQ(tray_data.menu[8].text, "Quit");
    EXPECT_NE(tray_data.menu[8].cb, nullptr);
    EXPECT_EQ(tray_data.menu[9].text, nullptr);
  #else
    EXPECT_STREQ(tray_data.menu[3].text, "Donate");
    ASSERT_NE(tray_data.menu[3].submenu, nullptr);
    EXPECT_STREQ(tray_data.menu[3].submenu[0].text, "GitHub Sponsors");
    EXPECT_STREQ(tray_data.menu[3].submenu[1].text, "Patreon");
    EXPECT_STREQ(tray_data.menu[3].submenu[2].text, "PayPal");
    EXPECT_EQ(tray_data.menu[3].submenu[3].text, nullptr);
    EXPECT_STREQ(tray_data.menu[4].text, "-");
    #ifdef _WIN32
    EXPECT_STREQ(tray_data.menu[5].text, "Reset Display Device Config");
    EXPECT_NE(tray_data.menu[5].cb, nullptr);
    EXPECT_STREQ(tray_data.menu[6].text, "Restart");
    EXPECT_NE(tray_data.menu[6].cb, nullptr);
    EXPECT_STREQ(tray_data.menu[7].text, "Quit");
    EXPECT_NE(tray_data.menu[7].cb, nullptr);
    EXPECT_EQ(tray_data.menu[8].text, nullptr);
    #else
    EXPECT_STREQ(tray_data.menu[5].text, "Restart");
    EXPECT_NE(tray_data.menu[5].cb, nullptr);
    EXPECT_STREQ(tray_data.menu[6].text, "Quit");
    EXPECT_NE(tray_data.menu[6].cb, nullptr);
    EXPECT_EQ(tray_data.menu[7].text, nullptr);
    #endif
  #endif
  }

  /**
   * @brief Verify the current user-visible tray state.
   *
   * @param icon_index Index of the expected tray icon.
   * @param tooltip Expected tray tooltip.
   * @param notification_title Expected notification title, or nullptr when none is expected.
   * @param notification_text Expected notification text, or nullptr when none is expected.
   * @param notification_icon_index Index of the expected notification icon, or no value when none is expected.
   * @param expects_notification_callback Whether a notification callback is expected.
   */
  void verify_state(
    const std::size_t icon_index,
    const char *tooltip,
    const char *notification_title,
    const char *notification_text,
    const std::optional<std::size_t> notification_icon_index,
    const bool expects_notification_callback
  ) {
    const auto &tray_data = system_tray::tray_data_for_testing();
    ASSERT_GE(tray_data.iconPathCount, 4);

    EXPECT_STREQ(tray_data.icon, tray_data.allIconPaths[icon_index]);
    EXPECT_STREQ(tray_data.tooltip, tooltip);
    EXPECT_STREQ(tray_data.notification_title, notification_title);
    EXPECT_STREQ(tray_data.notification_text, notification_text);
  #ifdef __APPLE__
    EXPECT_EQ(tray_icon_is_template(), 1);
  #endif
    if (notification_icon_index.has_value()) {
  #ifdef __APPLE__
      constexpr std::array colored_icon_names {
        "logo-sunshine.svg",
        "sunshine-locked.svg",
        "sunshine-playing.svg",
        "sunshine-pausing.svg",
      };
      ASSERT_NE(tray_data.notification_icon, nullptr);
      const std::filesystem::path notification_icon {tray_data.notification_icon};
      EXPECT_EQ(notification_icon.filename(), colored_icon_names[*notification_icon_index]);
      EXPECT_TRUE(std::filesystem::is_regular_file(notification_icon));
  #else
      EXPECT_STREQ(tray_data.notification_icon, tray_data.allIconPaths[*notification_icon_index]);
  #endif
    } else {
      EXPECT_EQ(tray_data.notification_icon, nullptr);
    }
    if (expects_notification_callback) {
      EXPECT_NE(tray_data.notification_cb, nullptr);
    } else {
      EXPECT_EQ(tray_data.notification_cb, nullptr);
    }
  }

  /**
   * @brief Verify every user-visible tray state transition.
   */
  #ifndef _WIN32
  void verify_state_transitions() {
    verify_state(0, PROJECT_NAME, nullptr, nullptr, std::nullopt, false);

    system_tray::update_tray_playing("Moonlight");
    verify_state(2, "Streaming started for Moonlight", "Stream Started", "Streaming started for Moonlight", 2, false);

    system_tray::show_update_result({updates::status_e::available, "v2026.101.10"});
    verify_state(2, "Streaming started for Moonlight", "Sunshine Updates", "Sunshine v2026.101.10 is available. Click to view release notes.", 0, true);
    system_tray::show_update_result({updates::status_e::current, {}, "v2026.101.11"});
    verify_state(2, "Streaming started for Moonlight", "Sunshine Updates", "Sunshine v2026.101.11 is on GitHub. Not yet available from your package source.", 0, true);
    system_tray::show_update_result({updates::status_e::failed, {}, "v2026.101.11"});
    verify_state(2, "Streaming started for Moonlight", "Sunshine Updates", "Sunshine v2026.101.11 is on GitHub. Could not verify your package source.", 0, true);
    system_tray::show_update_result({updates::status_e::available, "v2026.101.10", "v2026.101.11"});
    verify_state(2, "Streaming started for Moonlight", "Sunshine Updates", "Sunshine v2026.101.11 is on GitHub. Your package source has v2026.101.10 so far.", 0, true);
    system_tray::show_update_result({updates::status_e::current, {}});
    verify_state(2, "Streaming started for Moonlight", "Sunshine Updates", "Sunshine is up to date.", 0, false);
    system_tray::show_update_result({updates::status_e::failed, {}});
    verify_state(2, "Streaming started for Moonlight", "Sunshine Updates", "Could not check for updates. Try again later.", 0, false);

    system_tray::update_tray_pausing("Moonlight");
    verify_state(3, "Streaming paused for Moonlight", "Stream Paused", "Streaming paused for Moonlight", 3, false);

    system_tray::update_tray_stopped("Moonlight");
    verify_state(0, PROJECT_NAME, "Application Stopped", "Application Moonlight successfully stopped", 0, false);

    // A later stream names its own app.
    system_tray::update_tray_playing("Steam");
    verify_state(2, "Streaming started for Steam", "Stream Started", "Streaming started for Steam", 2, false);

    system_tray::update_tray_pausing("Steam");
    verify_state(3, "Streaming paused for Steam", "Stream Paused", "Streaming paused for Steam", 3, false);

    system_tray::update_tray_stopped("Steam");
    verify_state(0, PROJECT_NAME, "Application Stopped", "Application Steam successfully stopped", 0, false);

    system_tray::update_tray_require_pin();
    verify_state(0, PROJECT_NAME, "Incoming Pairing Request", "Click here to complete the pairing process", 1, true);
  }
  #endif
}  // namespace

/**
 * @brief Fixture that resets the process-wide tray state between tests.
 */
class SystemTrayTest: public testing::Test {
protected:
  /**
   * @brief Reset any tray state left by an earlier test.
   */
  void SetUp() override {
  #if defined(_WIN32) || defined(__APPLE__)
    original_controller_ = config::input.controller;
    original_gamepad_driver_ = config::input.gamepad_driver;
    config::input.controller = true;
    #ifdef _WIN32
    config::input.gamepad_driver = config::GAMEPAD_DRIVER_ALL;
    #else
    config::input.gamepad_driver = config::GAMEPAD_DRIVER_VIRTUALHID;
    #endif
  #endif
    EXPECT_EQ(system_tray::end_tray(), 0);
  #ifndef _WIN32
    std::ignore = tray_loop(0);
    std::ignore = tray_restore_mouse_position();
  #endif
    system_tray::reset_tray_data_for_testing();
  }

  /**
   * @brief Shut down and reset the tray after a test.
   */
  void TearDown() override {
  #if defined(__linux__) || defined(__APPLE__) || defined(_WIN32)
    dismissNativeNotifications();
  #endif
    EXPECT_EQ(system_tray::end_tray(), 0);
  #ifdef _WIN32
    std::this_thread::sleep_for(250ms);
  #endif
  #ifndef _WIN32
    std::ignore = tray_loop(0);
    std::ignore = tray_restore_mouse_position();
  #endif
    system_tray::reset_tray_data_for_testing();
  #if defined(_WIN32) || defined(__APPLE__)
    config::input.controller = original_controller_;
    config::input.gamepad_driver = std::move(original_gamepad_driver_);
  #endif
  }

  /**
   * @brief Initialize the tray on the platform's production execution path.
   *
   * @return Zero when initialization succeeds, or a nonzero error code.
   */
  int initialize_tray() const {
  #ifdef _WIN32
    if (const int result = system_tray::init_tray_threaded(); result != 0) {
      return result;
    }
    return wait_for_tray_initialization(10s) ? 0 : 1;
  #else
    const int result = system_tray::init_tray();
    if (result == 0) {
      pump_tray_events();
    }
    return result;
  #endif
  }

private:
  #if defined(_WIN32) || defined(__APPLE__)
  bool original_controller_ = false;  ///< Original gamepad input setting restored after each test.
  std::string original_gamepad_driver_;  ///< Original gamepad backend setting restored after each test.
  #endif
};

/**
 * @brief Deliver the latest early release once even though the next check suppresses duplicates.
 */
TEST_F(SystemTrayTest, DeliversPendingReleaseAfterInitialization) {
  updates::monitor_t monitor;
  constexpr auto release = R"({"tag_name":"v2026.101.10"})";
  const auto first = monitor.evaluate("2026.101.9", release);
  ASSERT_EQ(first.status, updates::status_e::available);
  EXPECT_EQ(monitor.take_action(first, "upgrade", false), "upgrade");
  system_tray::show_update_result({updates::status_e::failed, {}});
  system_tray::show_update_result(first);
  EXPECT_EQ(system_tray::tray_data_for_testing().notification_text, nullptr);

  const auto check_notice = [this]() {
    const int result = initialize_tray();
    if (result == 0) {
      verify_state(0, PROJECT_NAME, "Sunshine Updates", "Sunshine v2026.101.10 is available. Click to view release notes.", 0, true);
    }
    return result;
  };
  #ifdef _WIN32
  // Qt retains the application on its original thread. Give the later screenshot test a fresh process state.
  bool unavailable = false;
  ASSERT_EXIT(
    {
      const int result = check_notice();
      EXPECT_EQ(system_tray::end_tray(), 0);
      if (HasFailure()) {
        std::_Exit(1);
      }
      std::_Exit(result == 0 ? 0 : 77);
    },
    [&unavailable](int code) {
      unavailable = code == 77;
      return code == 0 || unavailable;
    },
    ""
  );
  if (unavailable) {
    GTEST_SKIP() << "System tray is unavailable in this environment";
  }
  #else
  if (const int result = check_notice(); result != 0) {
    GTEST_SKIP() << "System tray is unavailable in this environment (code " << result << ")";
  }
  #endif

  const auto repeat = monitor.evaluate("2026.101.9", release);
  EXPECT_EQ(repeat.status, updates::status_e::reported);
  EXPECT_TRUE(monitor.take_action(repeat, "upgrade", false).empty());
}

TEST_F(SystemTrayTest, StreamUpdatesAreIgnoredBeforeInitialization) {
  EXPECT_FALSE(system_tray::tray_initialized_for_testing());
  EXPECT_EQ(system_tray::process_tray_events(), 1);

  system_tray::update_tray_playing("Moonlight");
  system_tray::update_tray_pausing("Moonlight");
  system_tray::update_tray_stopped("Moonlight");
  system_tray::update_tray_require_pin();

  const auto &tray_data = system_tray::tray_data_for_testing();
  EXPECT_STREQ(tray_data.icon, tray_data.allIconPaths[0]);
  EXPECT_STREQ(tray_data.tooltip, PROJECT_NAME);
  EXPECT_EQ(tray_data.notification_title, nullptr);
  EXPECT_EQ(tray_data.notification_text, nullptr);
  EXPECT_EQ(tray_data.notification_icon, nullptr);
  EXPECT_EQ(tray_data.notification_cb, nullptr);
  EXPECT_EQ(system_tray::end_tray(), 0);
}

  #ifdef __APPLE__
TEST_F(SystemTrayTest, LeftClickUsesNativeMacOSMenu) {
  const auto &tray_data = system_tray::tray_data_for_testing();
  ASSERT_NE(tray_data.cb, nullptr);
  ASSERT_NE(tray_data.menu, nullptr);

  tray_data.cb(nullptr);

  EXPECT_STREQ(tray_data.menu[0].text, "Open Sunshine");
  EXPECT_FALSE(system_tray::tray_initialized_for_testing());
}

/**
 * @brief Verify macOS menu bar paths and the independently packaged monochrome lock.
 */
TEST_F(SystemTrayTest, UsesMonochromeMacOSMenuBarArtwork) {
  const auto &tray_data = system_tray::tray_data_for_testing();
  ASSERT_EQ(tray_data.iconPathCount, 5);
  EXPECT_EQ(std::filesystem::path {tray_data.allIconPaths[0]}.filename(), "macos-tray-sunshine.svg");
  EXPECT_EQ(std::filesystem::path {tray_data.allIconPaths[1]}.filename(), "sunshine-locked.svg");
  EXPECT_EQ(std::filesystem::path {tray_data.allIconPaths[2]}.filename(), "macos-tray-playing.svg");
  EXPECT_EQ(std::filesystem::path {tray_data.allIconPaths[3]}.filename(), "macos-tray-pausing.svg");
  const auto lock_asset = std::filesystem::path {SUNSHINE_ASSETS_DIR} / "web" / "images" / "macos-tray-locked.svg";
  EXPECT_TRUE(std::filesystem::is_regular_file(lock_asset)) << lock_asset;
}
  #endif

  #ifdef __APPLE__
TEST_F(SystemTrayTest, DisabledControllerSuppressesVirtualHidNotifications) {
  config::input.controller = false;
  lvh::LicenseStatus license;
  license.service_available = true;
  license.state = lvh::LicenseState::unlicensed;
  system_tray::update_tray_virtualhid_license(license, true);

  const auto &tray_data = system_tray::tray_data_for_testing();
  EXPECT_STREQ(tray_data.menu[3].submenu[0].text, "Status: Not Activated");
  EXPECT_EQ(tray_data.notification_title, nullptr);

  system_tray::update_tray_virtualhid_driver(true, "1.0", false, ">= 2.0");
  EXPECT_EQ(tray_data.notification_title, nullptr);
  EXPECT_EQ(tray_data.notification_text, nullptr);
  EXPECT_EQ(tray_data.notification_cb, nullptr);
}
  #endif

  #ifdef _WIN32
TEST_F(SystemTrayTest, ResolvesDevelopmentTrayIconsFromExecutableDirectory) {
  EXPECT_EQ(system_tray::resource_path_for_testing(nullptr), nullptr);
  EXPECT_EQ(system_tray::resource_path_for_testing(""), nullptr);

  const auto *sunshine_icon = system_tray::resource_path_for_testing("test_assets/web/images/logo-sunshine.svg");
  ASSERT_NE(sunshine_icon, nullptr);
  EXPECT_TRUE(std::filesystem::path {sunshine_icon}.is_absolute());
  EXPECT_TRUE(std::filesystem::exists(sunshine_icon));
  EXPECT_EQ(system_tray::resource_path_for_testing("test_assets/web/images/logo-sunshine.svg"), sunshine_icon);
}
  #endif

  #ifdef __APPLE__
TEST_F(SystemTrayTest, NotifiesWhenMacBrokerVersionIsUnsupported) {
  const auto supported_versions = std::format(">= {}", LIBVIRTUALHID_MACOS_MINIMUM_VERSION);
  system_tray::update_tray_virtualhid_driver(true, "2026.829.2338", false, supported_versions);  // NOSONAR(cpp:S1313): not an IP address

  const auto &tray_data = system_tray::tray_data_for_testing();
  const auto expected_notification = std::format(
    "Installed Virtual HID Broker v2026.829.2338 is not supported by this version of Sunshine. Supported versions: {}. Restart Sunshine after updating. Click for instructions.",
    supported_versions
  );
  EXPECT_STREQ(tray_data.notification_title, "Update Virtual HID Broker");
  EXPECT_STREQ(tray_data.notification_text, expected_notification.c_str());
  EXPECT_STREQ(tray_data.notification_icon, tray_data.allIconPaths[4]);
  EXPECT_NE(tray_data.notification_cb, nullptr);
}

TEST_F(SystemTrayTest, MacBrokerVersionNotificationRespectsDisabledGamepads) {
  const auto supported_versions = std::format(">= {}", LIBVIRTUALHID_MACOS_MINIMUM_VERSION);
  config::input.gamepad_driver = config::GAMEPAD_DRIVER_NONE;
  system_tray::update_tray_virtualhid_driver(true, "2026.829.2338", false, supported_versions);  // NOSONAR(cpp:S1313): not an IP address

  const auto &tray_data = system_tray::tray_data_for_testing();
  EXPECT_EQ(tray_data.notification_title, nullptr);
  EXPECT_EQ(tray_data.notification_text, nullptr);

  config::input.gamepad_driver.clear();
  system_tray::update_tray_virtualhid_driver(true, "2026.829.2338", false, supported_versions);  // NOSONAR(cpp:S1313): not an IP address
  EXPECT_STREQ(tray_data.notification_title, "Update Virtual HID Broker");
}

TEST_F(SystemTrayTest, ShowsLicensedMacBrokerDetailsBeforeInitialization) {
  lvh::LicenseStatus license;
  license.service_available = true;
  license.state = lvh::LicenseState::licensed;
  license.plan_name = "Yearly";
  license.customer_email = "customer@example.com";
  license.activation_usage = 1;
  license.activation_limit = 5;

  system_tray::update_tray_virtualhid_license(license, true);

  const auto &tray_data = system_tray::tray_data_for_testing();
  ASSERT_EQ(tray_data.iconPathCount, 5);
  const auto *menu = tray_data.menu[3].submenu;
  ASSERT_NE(menu, nullptr);
  EXPECT_STREQ(menu[0].text, "Status: Licensed");
  EXPECT_STREQ(menu[1].text, "Plan: Yearly");
  EXPECT_STREQ(menu[2].text, "Customer: customer@example.com");
  EXPECT_STREQ(menu[3].text, "Machine activation limit: 5");
  EXPECT_STREQ(menu[4].text, "-");
  EXPECT_STREQ(menu[5].text, "Get/Manage License");
  EXPECT_NE(menu[5].cb, nullptr);
  EXPECT_STREQ(menu[6].text, "Download Virtual HID Broker");
  EXPECT_NE(menu[6].cb, nullptr);
  EXPECT_EQ(menu[7].text, nullptr);
  EXPECT_EQ(tray_data.notification_title, nullptr);
}

TEST_F(SystemTrayTest, ShowsMacBrokerLicenseAndAvailabilityWithOptionalStartupNotifications) {
  lvh::LicenseStatus license;
  license.service_available = true;
  license.state = lvh::LicenseState::unlicensed;

  system_tray::update_tray_virtualhid_license(license, true);

  const auto &tray_data = system_tray::tray_data_for_testing();
  const auto *menu = tray_data.menu[3].submenu;
  ASSERT_NE(menu, nullptr);
  EXPECT_STREQ(menu[0].text, "Status: Not Activated");
  EXPECT_STREQ(menu[1].text, "No license is active on this machine");
  EXPECT_STREQ(menu[2].text, "Virtual gamepads are locked");
  EXPECT_STREQ(menu[3].text, "License service: Available");
  EXPECT_STREQ(tray_data.notification_title, "Virtual HID Broker License");
  EXPECT_STREQ(tray_data.notification_text, "Activate a machine license to use virtual gamepads. Click to manage the license.");
  EXPECT_STREQ(tray_data.notification_icon, tray_data.allIconPaths[4]);
  EXPECT_NE(tray_data.notification_cb, nullptr);

  license.service_available = false;
  license.state = lvh::LicenseState::unavailable;
  system_tray::update_tray_virtualhid_license(license, true);
  EXPECT_STREQ(menu[0].text, "Status: Unavailable");
  EXPECT_STREQ(menu[3].text, "License service: Unavailable");
  EXPECT_STREQ(tray_data.notification_title, "Virtual HID Broker Is Unavailable");
  EXPECT_STREQ(tray_data.notification_text, "Install and start Virtual HID Broker to use virtual gamepads. Click to download.");
  EXPECT_STREQ(tray_data.notification_icon, tray_data.allIconPaths[4]);
  EXPECT_NE(tray_data.notification_cb, nullptr);

  system_tray::update_tray_virtualhid_license(license, false);
  EXPECT_EQ(tray_data.notification_title, nullptr);
  EXPECT_EQ(tray_data.notification_cb, nullptr);

  config::input.gamepad_driver = config::GAMEPAD_DRIVER_NONE;
  system_tray::update_tray_virtualhid_license(license, true);
  EXPECT_EQ(tray_data.notification_title, nullptr);
  EXPECT_EQ(tray_data.notification_cb, nullptr);
  EXPECT_STREQ(menu[0].text, "Status: Unavailable");

  config::input.gamepad_driver = config::GAMEPAD_DRIVER_VIRTUALHID;
  config::input.controller = false;
  system_tray::update_tray_virtualhid_license(license, true);
  EXPECT_EQ(tray_data.notification_title, nullptr);
}
  #endif

/**
 * @brief Verify the tray fallback waits for shutdown using an explicitly owned worker thread.
 */
TEST_F(SystemTrayTest, KeepsWorkersRunningWhenTrayIsUnavailable) {
  ASSERT_FALSE(system_tray::tray_initialized_for_testing());
  auto shutdown_event = std::make_shared<safe::event_t<bool>>();
  std::promise<void> tray_loop_exited;
  auto tray_loop = tray_loop_exited.get_future();
  std::jthread tray_worker([shutdown_event, &tray_loop_exited]() {
    system_tray::run_tray_until_exit(shutdown_event);
    tray_loop_exited.set_value();
  });

  EXPECT_EQ(tray_loop.wait_for(100ms), std::future_status::timeout);
  EXPECT_FALSE(shutdown_event->view(0ms));

  shutdown_event->raise(true);
  EXPECT_EQ(tray_loop.wait_for(5s), std::future_status::ready);
  tray_worker.join();
  EXPECT_TRUE(shutdown_event->peek());
  EXPECT_FALSE(system_tray::tray_initialized_for_testing());
}

TEST_F(SystemTrayTest, HonorsPendingShutdownWhenTrayIsUnavailable) {
  ASSERT_FALSE(system_tray::tray_initialized_for_testing());
  auto shutdown_event = std::make_shared<safe::event_t<bool>>();
  shutdown_event->raise(true);

  system_tray::run_tray_until_exit(shutdown_event);

  EXPECT_TRUE(shutdown_event->peek());
  EXPECT_FALSE(system_tray::tray_initialized_for_testing());
}

  #ifndef _WIN32
TEST_F(SystemTrayTest, LifecycleMenuAndStateTransitions) {
  if (const int result = initialize_tray(); result != 0) {
    GTEST_SKIP() << "System tray is unavailable in this environment (code " << result << ")";
  }

  EXPECT_TRUE(system_tray::tray_initialized_for_testing());
  verify_menu();
  verify_state_transitions();

  auto shutdown_event = std::make_shared<safe::event_t<bool>>();
  std::jthread exit_thread([shutdown_event]() {
    std::this_thread::sleep_for(100ms);
    shutdown_event->raise(true);
  });
  system_tray::run_tray_until_exit(shutdown_event);
  EXPECT_TRUE(shutdown_event->peek());
  exit_thread.join();
  EXPECT_FALSE(system_tray::tray_initialized_for_testing());
}

TEST_F(SystemTrayTest, HonorsShutdownRaisedBeforeTheLoop) {
  if (const int result = initialize_tray(); result != 0) {
    GTEST_SKIP() << "System tray is unavailable in this environment (code " << result << ")";
  }
  auto shutdown_event = std::make_shared<safe::event_t<bool>>();
  shutdown_event->raise(true);

  system_tray::run_tray_until_exit(shutdown_event);

  EXPECT_FALSE(system_tray::tray_initialized_for_testing());
}
  #endif

  #ifdef _WIN32
TEST_F(SystemTrayTest, InitializesTrayForWorkflowConfiguration) {
  std::string configure_tray_icons;
  if (!lizardbyte::common::get_env("SUNSHINE_CONFIGURE_TRAY_ICONS", configure_tray_icons)) {
    GTEST_SKIP() << "Only required while configuring Windows runner tray icon visibility";
  }

  ASSERT_EQ(system_tray::init_tray_threaded(), 0);
  ASSERT_TRUE(wait_for_tray_initialization(10s));
  verify_menu();
  EXPECT_EQ(system_tray::end_tray(), 0);
}
  #endif

  #if defined(__linux__) || defined(__APPLE__) || defined(_WIN32)
/**
 * @brief Fixture that stores visual tray evidence in the test output directory.
 */
class SystemTrayVisualTest: public SystemTrayTest {
protected:
  /**
   * @brief Initialize a clean screenshot output directory for this test suite.
   */
  static void SetUpTestSuite() {
    const std::filesystem::path test_binary_dir {SUNSHINE_TEST_BIN_DIR};
    std::error_code remove_error;
    std::filesystem::remove_all(test_binary_dir / "screenshots", remove_error);
    screenshot::initialize(test_binary_dir);
  }

  /**
   * @brief Wait for a tray notification to be rendered.
   */
  static void wait_for_notification() {
    #ifndef _WIN32
    pump_tray_events();
    #endif
    #if defined(_WIN32) || defined(__APPLE__)
    if (lizardbyte::common::is_github_actions()) {
      #ifdef _WIN32
      std::this_thread::sleep_for(2s);
      #else
      pump_tray_events(40, 50ms);
      #endif
    }
    #endif
    std::this_thread::sleep_for(500ms);
  }

  /**
   * @brief Capture a screenshot and dismiss its native notification.
   *
   * @param name Screenshot filename without the PNG extension.
   */
  static void capture_notification(const std::string &name) {
    wait_for_notification();
    EXPECT_TRUE(screenshot::capture(name));
    waitForNativeNotificationTimeout();
  }
};

TEST_F(SystemTrayVisualTest, CapturesIconTooltipNotificationsAndMenu) {
  std::string unavailable_reason;
  if (!screenshot::is_available(&unavailable_reason)) {
    GTEST_SKIP() << "Screenshot tooling is unavailable: " << unavailable_reason;
  }

  const auto &tray_data = system_tray::tray_data_for_testing();
    #ifdef __APPLE__
  ASSERT_EQ(tray_data.iconPathCount, 5);
    #else
  ASSERT_EQ(tray_data.iconPathCount, 4);
    #endif
  for (int icon_index = 0; icon_index < tray_data.iconPathCount; ++icon_index) {
    ASSERT_NE(tray_data.allIconPaths[icon_index], nullptr);
    ASSERT_TRUE(std::filesystem::is_regular_file(tray_data.allIconPaths[icon_index]))
      << "Missing system tray test icon: " << tray_data.allIconPaths[icon_index];
  }

  if (const int result = initialize_tray(); result != 0) {
    GTEST_SKIP() << "System tray is unavailable in this environment (code " << result << ")";
  }

  verify_menu();
  verify_state(0, PROJECT_NAME, nullptr, nullptr, std::nullopt, false);
  EXPECT_TRUE(screenshot::capture("sunshine_tray_initial"));

  const int tooltip_position_result = tray_position_mouse_over_icon();
  if (lizardbyte::common::is_github_actions()) {
    ASSERT_EQ(tooltip_position_result, 0);
  }
  if (tooltip_position_result == 0) {
    #ifdef _WIN32
    std::this_thread::sleep_for(1s);
    #else
    pump_tray_events(20, 50ms);
    #endif
    EXPECT_TRUE(screenshot::capture("sunshine_tray_tooltip"));
    EXPECT_EQ(tray_restore_mouse_position(), 0);
  }

  dismissNativeNotifications();
  system_tray::update_tray_playing("Moonlight");
  verify_state(2, "Streaming started for Moonlight", "Stream Started", "Streaming started for Moonlight", 2, false);
  capture_notification("sunshine_tray_streaming");
  system_tray::update_tray_pausing("Moonlight");
  verify_state(3, "Streaming paused for Moonlight", "Stream Paused", "Streaming paused for Moonlight", 3, false);
  capture_notification("sunshine_tray_paused");
  system_tray::update_tray_stopped("Moonlight");
  verify_state(0, PROJECT_NAME, "Application Stopped", "Application Moonlight successfully stopped", 0, false);
  capture_notification("sunshine_tray_stopped");
  system_tray::update_tray_require_pin();
  verify_state(0, PROJECT_NAME, "Incoming Pairing Request", "Click here to complete the pairing process", 1, true);
  capture_notification("sunshine_tray_pairing_request");

  int menu_position_result = -1;
  if (lizardbyte::common::is_github_actions()) {
    #ifdef _WIN32
    std::this_thread::sleep_for(500ms);
    #else
    pump_tray_events();
    #endif
    menu_position_result = tray_position_mouse_over_icon();
    ASSERT_EQ(menu_position_result, 0);
  }

  std::atomic_bool capture_result {false};
  std::jthread capture_thread([&capture_result]() {
    capture_result.store(screenshot::capture("sunshine_tray_menu"), std::memory_order_release);
    std::ignore = system_tray::end_tray();
  });

  tray_show_menu();
  if (menu_position_result == 0) {
    EXPECT_EQ(tray_restore_mouse_position(), 0);
  }
    #ifdef _WIN32
  capture_thread.join();
    #else
  EXPECT_NE(system_tray::process_tray_events(), 0);
  capture_thread.join();
    #endif
  EXPECT_TRUE(capture_result.load(std::memory_order_acquire));
}
  #endif

#else

TEST(SystemTrayDisabled, ReportsDisabledBuild) {
  GTEST_SKIP() << "System tray support is disabled in this build";
}

#endif
