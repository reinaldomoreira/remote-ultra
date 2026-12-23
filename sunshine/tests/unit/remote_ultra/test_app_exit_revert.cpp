/**
 * @file tests/unit/remote_ultra/test_app_exit_revert.cpp
 * @brief Test when the exit of an app restores the display configuration.
 */
// test includes
#include "../../tests_common.h"

// standard includes
#include <atomic>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// lib includes
#include <boost/process/v1.hpp>
#include <display_device/settings_manager_interface.h>

// local includes
#include <src/config.h>
#include <src/display_device.h>
#include <src/process.h>
#include <src/remote_ultra/access.h>
#include <src/rtsp.h>
#include <src/stream.h>

namespace stream::session {
  extern std::atomic_uint running_sessions;
  extern std::atomic_int running_app_sessions;
  bool disconnect_reverts_display(bool is_monitor);
}  // namespace stream::session

namespace nvhttp {
  bool may_configure_display(const rtsp_stream::launch_session_t &session);
}

namespace {
  using remote_ultra::access::level_e;

  class counting_settings_manager_t: public display_device::SettingsManagerInterface {
  public:
    explicit counting_settings_manager_t(std::atomic_int &reverts):
        reverts {reverts} {
    }

    [[nodiscard]] display_device::EnumeratedDeviceList enumAvailableDevices() const override {
      // The scheduler skips a revert while the list equals the empty one it starts with.
      display_device::EnumeratedDevice device {};
      device.m_device_id = "panel";
      return {device};
    }

    [[nodiscard]] std::string getDisplayName(const std::string &device_id) const override {
      return device_id;
    }

    [[nodiscard]] ApplyResult applySettings(const display_device::SingleDisplayConfiguration &) override {
      return ApplyResult::Ok;
    }

    [[nodiscard]] RevertResult revertSettings() override {
      ++reverts;
      return RevertResult::Ok;
    }

    [[nodiscard]] bool resetPersistence() override {
      return true;
    }

  private:
    std::atomic_int &reverts;
  };

  class AppExitRevertTest: public testing::Test {
  protected:
    void SetUp() override {
      saved = std::move(proc::proc);
      proc::ctx_t app;
      app.name = "Desktop";
      app.id = "42";
      std::vector<proc::ctx_t> apps;
      apps.push_back(std::move(app));
      proc::proc = proc::proc_t {boost::this_process::environment(), std::move(apps)};
      ASSERT_EQ(proc::proc.execute(42, std::make_shared<rtsp_stream::launch_session_t>()), 0);
      display_device::test_install_settings_manager(std::make_unique<counting_settings_manager_t>(reverts), display_device::test_make_watched_persistence());
    }

    void TearDown() override {
      remote_ultra::access::sync({});
      stream::session::running_sessions = 0;
      stream::session::running_app_sessions = 0;
      stream::session::pretend_virtual_monitor_for_testing(false);
      config::video.dd.config_revert_on_disconnect = revert_on_disconnect;
      proc::proc.terminate();
      display_device::test_reset_display_device();
      proc::proc = std::move(saved);
    }

    /**
     * @brief Describe the launch of a paired client.
     *
     * @param level Its access.
     * @return The launch.
     */
    static rtsp_stream::launch_session_t session_of(level_e level) {
      remote_ultra::access::sync({{"client", "", "", true, {level}}});
      rtsp_stream::launch_session_t session {};
      session.client_cert = "client";
      return session;
    }

    std::atomic_int reverts {0};
    proc::proc_t saved;
    const bool revert_on_disconnect {config::video.dd.config_revert_on_disconnect};
  };
}  // namespace

TEST_F(AppExitRevertTest, LastAppExitRestoresTheDisplays) {
  proc::proc.terminate();
  EXPECT_EQ(reverts, 1);
}

TEST_F(AppExitRevertTest, AppExitRestoresTheDisplaysWhileOnlyPhysicalMonitorsAreStreamed) {
  stream::session::running_sessions = 1;
  proc::proc.terminate();
  EXPECT_EQ(reverts, 1);
}

TEST_F(AppExitRevertTest, AppExitKeepsTheVirtualMonitorsOfOtherSessions) {
  stream::session::running_sessions = 1;
  stream::session::pretend_virtual_monitor_for_testing(true);
  proc::proc.terminate();
  EXPECT_EQ(reverts, 0);
}

TEST_F(AppExitRevertTest, AppExitKeepsTheVirtualMonitorOfALaunch) {
  stream::session::pretend_virtual_monitor_for_testing(true);
  rtsp_stream::launch_session_raise(std::make_shared<rtsp_stream::launch_session_t>());
  proc::proc.terminate();
  rtsp_stream::launch_session_clear(0);
  EXPECT_EQ(reverts, 0);
}

TEST_F(AppExitRevertTest, FirstAppLaunchConfiguresTheDisplays) {
  EXPECT_TRUE(nvhttp::may_configure_display(session_of(level_e::full)));
}

TEST_F(AppExitRevertTest, LimitedGuestKeepsTheDisplays) {
  EXPECT_FALSE(nvhttp::may_configure_display(session_of(level_e::gamepad)));
}

TEST_F(AppExitRevertTest, MonitorLaunchKeepsTheDisplays) {
  auto session = session_of(level_e::full);
  session.is_monitor = true;
  EXPECT_FALSE(nvhttp::may_configure_display(session));
}

TEST_F(AppExitRevertTest, JoiningAnAppKeepsTheDisplays) {
  stream::session::running_app_sessions = 1;
  EXPECT_FALSE(nvhttp::may_configure_display(session_of(level_e::full)));
}

TEST_F(AppExitRevertTest, AppLaunchKeepsTheVirtualMonitorsOfOtherSessions) {
  stream::session::running_sessions = 1;
  stream::session::pretend_virtual_monitor_for_testing(true);
  EXPECT_FALSE(nvhttp::may_configure_display(session_of(level_e::full)));
}

TEST_F(AppExitRevertTest, AppDisconnectKeepsTheVirtualMonitorsOfOtherSessions) {
  config::video.dd.config_revert_on_disconnect = true;
  stream::session::running_sessions = 1;
  stream::session::pretend_virtual_monitor_for_testing(true);
  EXPECT_FALSE(stream::session::disconnect_reverts_display(false));
}

TEST_F(AppExitRevertTest, LastMonitorDisconnectRestoresWhatTheAppLeftApplied) {
  config::video.dd.config_revert_on_disconnect = true;
  stream::session::pretend_virtual_monitor_for_testing(true);
  EXPECT_TRUE(stream::session::disconnect_reverts_display(true));
}
