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
#include <src/display_device.h>
#include <src/process.h>
#include <src/rtsp.h>

namespace stream::session {
  extern std::atomic_uint running_sessions;
}

namespace {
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
      stream::session::running_sessions = 0;
      proc::proc.terminate();
      display_device::test_reset_display_device();
      proc::proc = std::move(saved);
    }

    std::atomic_int reverts {0};
    proc::proc_t saved;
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
