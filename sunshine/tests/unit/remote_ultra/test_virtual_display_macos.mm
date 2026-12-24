/**
 * @file tests/unit/remote_ultra/test_virtual_display_macos.mm
 * @brief Test src/remote_ultra/macos/virtual_display_macos.*, without touching any real display.
 */
// test includes
#include "../../tests_common.h"

// standard includes
#include <atomic>
#include <mutex>
#include <optional>
#include <set>
#include <utility>
#include <vector>

// local includes
#include <src/remote_ultra/macos/virtual_display_macos.h>

namespace {
  namespace rvd = remote_ultra::virtual_display;
  namespace vdd = ::virtual_display::driver;

  /**
   * @brief A Mac's display system; the library also calls it from its own threads.
   */
  class fake_system_t: public vdd::MacDisplaySystem {
  public:
    std::atomic_bool available {true};
    std::atomic_bool locked {false};
    std::atomic_bool asleep {false};
    std::atomic_int wakes {0};

    std::vector<vdd::MacDisplayParams> created() const {
      std::scoped_lock lock {mutex_};
      return created_;
    }

    bool is_available() const override {
      return available;
    }

    bool is_session_locked() const override {
      return locked;
    }

    bool are_displays_asleep() const override {
      return asleep;
    }

    std::optional<std::uint32_t> create_display(const vdd::MacDisplayParams &params, std::string &) override {
      std::scoped_lock lock {mutex_};
      created_.push_back(params);
      const auto id = static_cast<std::uint32_t>(100 + created_.size());
      online_.insert(id);
      return id;
    }

    std::optional<vdd::MacDisplayInfo> display_info(std::uint32_t) const override {
      return std::nullopt;
    }

    bool is_display_online(const std::uint32_t id) const override {
      std::scoped_lock lock {mutex_};
      return online_.contains(id);
    }

    bool remove_display(const std::uint32_t id) override {
      std::scoped_lock lock {mutex_};
      online_.erase(id);
      return true;
    }

    std::optional<std::uint32_t> prevent_display_sleep() override {
      return 1;
    }

    void allow_display_sleep(std::uint32_t) override {
    }

    bool wake_displays() override {
      ++wakes;
      asleep = false;
      return true;
    }

  private:
    mutable std::mutex mutex_;
    std::vector<vdd::MacDisplayParams> created_;
    std::set<std::uint32_t> online_;
  };

  /**
   * @brief What the fake desktop shows and was asked to do; outlives the backend that owns the desktop.
   */
  struct desktop_state_t {
    std::optional<std::vector<std::uint32_t>> displays {std::in_place};
    std::vector<std::uint32_t> captures;
    std::set<std::uint32_t> captured;
    std::uint32_t uncapturable = 0;
    std::uint32_t primary = 0;
    bool can_lock = true;
    int pauses_until_locked = -1;
    int pauses = 0;
    bool can_cover = true;
    bool covered = false;
    bool exposed = false;  ///< A monitor was on with nothing over it, not even the lock screen.
    int pauses_locked = 0;
  };

  class fake_desktop_t: public rvd::desktop_t {
  public:
    fake_desktop_t(desktop_state_t &state, fake_system_t &system):
        state_ {state},
        system_ {system} {
    }

    std::optional<std::vector<std::uint32_t>> displays() override {
      return state_.displays;
    }

    bool make_primary(const std::uint32_t id) override {
      state_.primary = id;
      return true;
    }

    bool capture(const std::uint32_t id) override {
      if (id == state_.uncapturable) {
        return false;
      }
      state_.captures.push_back(id);
      state_.captured.insert(id);
      return true;
    }

    bool release(const std::uint32_t id) override {
      state_.exposed |= !state_.covered && !system_.locked;
      return state_.captured.erase(id) == 1;
    }

    std::shared_ptr<void> cover(const std::set<std::uint32_t> &) override {
      if (!state_.can_cover) {
        return nullptr;
      }
      state_.covered = true;
      return {&state_, [](desktop_state_t *state) {
                state->covered = false;
                // As on the slowest Mac measured: its lock screen came 1.6 s after the lock.
                state->exposed |= state->captured.empty() && state->pauses_locked < 16;
              }};
    }

    bool request_lock() override {
      return state_.can_lock;
    }

    void pause() override {
      state_.pauses_locked += system_.locked;
      // As macOS does: a session with a captured display never locks.
      if (state_.captured.empty() && ++state_.pauses == state_.pauses_until_locked) {
        system_.locked = true;
      }
    }

  private:
    desktop_state_t &state_;
    fake_system_t &system_;
  };

  constexpr rvd::request_t REQUEST {.id = 7, .width = 2560, .height = 1440, .refresh_mhz = 120000, .hdr = false, .primary = false};

  class MacVirtualMonitorTest: public BaseTest {
  protected:
    void SetUp() override {
      BaseTest::SetUp();
      backend = rvd::make_backend(system, std::make_unique<fake_desktop_t>(desktop, *system), pending);
      ASSERT_TRUE(backend);
    }

    std::shared_ptr<fake_system_t> system = std::make_shared<fake_system_t>();
    desktop_state_t desktop;
    // Never freed: a backend with a postponed removal keeps reporting after its test.
    std::atomic_bool &pending = *new std::atomic_bool {false};
    std::unique_ptr<rvd::backend_t> backend;
  };
}  // namespace

TEST(MacVirtualMonitorRequestTest, RefreshRateIsClampedToTheSupportedRange) {
  auto request = REQUEST;
  request.refresh_mhz = 10000;
  EXPECT_EQ(rvd::to_library_request(request).refresh_rate_millihz, 24000u);
  request.refresh_mhz = 360000;
  EXPECT_EQ(rvd::to_library_request(request).refresh_rate_millihz, 240000u);
  request.refresh_mhz = 59940;
  EXPECT_EQ(rvd::to_library_request(request).refresh_rate_millihz, 59940u);
}

TEST(MacVirtualMonitorRequestTest, ZeroIdBecomesAValidIdentity) {
  auto request = REQUEST;
  request.id = 0;
  EXPECT_EQ(rvd::to_library_request(request).display_id, 1u);
}

TEST(MacVirtualMonitorBackendTest, NoBackendWithoutTheSystemApi) {
  desktop_state_t desktop;
  const auto system = std::make_shared<fake_system_t>();
  system->available = false;
  std::atomic_bool pending {false};
  EXPECT_FALSE(rvd::make_backend(system, std::make_unique<fake_desktop_t>(desktop, *system), pending));
}

TEST_F(MacVirtualMonitorTest, CreateReturnsTheDisplayIdAsSelector) {
  const auto monitor = backend->create(REQUEST);
  ASSERT_TRUE(monitor) << monitor.error();
  EXPECT_EQ((*monitor)->selector(), "101");
  ASSERT_EQ(system->created().size(), 1u);
  EXPECT_EQ(system->created()[0].width, 2560u);
  EXPECT_EQ(system->created()[0].height, 1440u);
  EXPECT_EQ(system->created()[0].refresh_rate_millihz, 120000u);
}

TEST_F(MacVirtualMonitorTest, PrimaryRequestMakesTheMonitorPrimary) {
  auto request = REQUEST;
  request.primary = true;
  const auto monitor = backend->create(request);
  ASSERT_TRUE(monitor) << monitor.error();
  EXPECT_EQ(desktop.primary, 101u);
}

TEST_F(MacVirtualMonitorTest, MonitorCanBecomePrimaryLater) {
  const auto monitor = backend->create(REQUEST);
  ASSERT_TRUE(monitor) << monitor.error();
  EXPECT_EQ(desktop.primary, 0u);
  (*monitor)->make_primary();
  EXPECT_EQ(desktop.primary, 101u);
}

TEST_F(MacVirtualMonitorTest, DifferentIdsGetTheirOwnMonitors) {
  auto other = REQUEST;
  other.id = 8;
  const auto first = backend->create(REQUEST);
  const auto second = backend->create(other);
  ASSERT_TRUE(first && second);
  EXPECT_NE((*first)->selector(), (*second)->selector());
  EXPECT_NE(system->created()[0].serial_number, system->created()[1].serial_number);
}

TEST_F(MacVirtualMonitorTest, RemovedMonitorIsCreatedAgainInANewMode) {
  auto monitor = backend->create(REQUEST);
  ASSERT_TRUE(monitor) << monitor.error();
  monitor->reset();
  EXPECT_FALSE(pending);

  auto request = REQUEST;
  request.width = 1920;
  request.height = 1080;
  monitor = backend->create(request);
  ASSERT_TRUE(monitor) << monitor.error();
  EXPECT_EQ((*monitor)->selector(), "102");
  EXPECT_FALSE(system->is_display_online(101));
}

TEST_F(MacVirtualMonitorTest, OutOfRangeModeIsRefusedWithTheReason) {
  auto request = REQUEST;
  request.width = 320;
  const auto monitor = backend->create(request);
  ASSERT_FALSE(monitor);
  EXPECT_NE(monitor.error().find("out of range"), std::string::npos) << monitor.error();
}

TEST_F(MacVirtualMonitorTest, LockedMacRefusesANewMonitor) {
  system->locked = true;
  const auto monitor = backend->create(REQUEST);
  ASSERT_FALSE(monitor);
  EXPECT_NE(monitor.error().find("locked"), std::string::npos) << monitor.error();
  EXPECT_TRUE(system->created().empty());
}

TEST_F(MacVirtualMonitorTest, MonitorRemovedWhileLockedStaysUntilItIsSafe) {
  auto monitor = backend->create(REQUEST);
  ASSERT_TRUE(monitor) << monitor.error();
  system->locked = true;
  monitor->reset();
  EXPECT_TRUE(pending);
  EXPECT_TRUE(system->is_display_online(101));
}

TEST_F(MacVirtualMonitorTest, BackendGoneWhileLockedLeavesTheMonitorAlone) {
  auto monitor = backend->create(REQUEST);
  ASSERT_TRUE(monitor) << monitor.error();
  system->locked = true;
  monitor->reset();
  backend.reset();
  EXPECT_TRUE(system->is_display_online(101));
}

TEST_F(MacVirtualMonitorTest, ReconnectWhileLockedReusesTheMonitorInItsOldMode) {
  auto monitor = backend->create(REQUEST);
  ASSERT_TRUE(monitor) << monitor.error();
  system->locked = true;
  monitor->reset();

  auto request = REQUEST;
  request.width = 1920;
  request.height = 1080;
  monitor = backend->create(request);
  ASSERT_TRUE(monitor) << monitor.error();
  EXPECT_EQ((*monitor)->selector(), "101");
  EXPECT_EQ(system->created().size(), 1u);
  EXPECT_FALSE(pending);
}

TEST_F(MacVirtualMonitorTest, SleepingDisplaysAreWokenFirst) {
  system->asleep = true;
  const auto monitor = backend->create(REQUEST);
  ASSERT_TRUE(monitor) << monitor.error();
  EXPECT_EQ(system->wakes, 1);
}

TEST_F(MacVirtualMonitorTest, SleepingDisplaysAreNotWokenWhileARemovalIsPending) {
  auto monitor = backend->create(REQUEST);
  ASSERT_TRUE(monitor) << monitor.error();
  system->asleep = true;
  monitor->reset();

  auto other = REQUEST;
  other.id = 8;
  EXPECT_FALSE(backend->create(other));
  EXPECT_EQ(system->wakes, 0);
}

TEST_F(MacVirtualMonitorTest, OwnMonitorsAreNotPhysical) {
  auto monitor = backend->create(REQUEST);
  ASSERT_TRUE(monitor) << monitor.error();
  desktop.displays = {101};
  EXPECT_FALSE(backend->has_physical_display());

  // Also while its removal waits for the unlock.
  system->locked = true;
  monitor->reset();
  EXPECT_FALSE(backend->has_physical_display());

  desktop.displays = {101, 1};
  EXPECT_TRUE(backend->has_physical_display());
}

TEST_F(MacVirtualMonitorTest, UnknownDisplaysCountAsPhysical) {
  desktop.displays = std::nullopt;
  EXPECT_TRUE(backend->has_physical_display());
}

TEST_F(MacVirtualMonitorTest, DarkCapturesOnlyPhysicalDisplaysOnce) {
  const auto monitor = backend->create(REQUEST);
  ASSERT_TRUE(monitor) << monitor.error();
  desktop.displays = {1, 101};
  EXPECT_TRUE(backend->set_physical_dark(true));
  desktop.displays = {1, 101, 2};
  EXPECT_TRUE(backend->set_physical_dark(true));
  EXPECT_EQ(desktop.captures, (std::vector<std::uint32_t> {1, 2}));
}

TEST_F(MacVirtualMonitorTest, ReconnectedDisplayIsCapturedAgain) {
  desktop.displays = {1, 2};
  EXPECT_TRUE(backend->set_physical_dark(true));
  desktop.displays = {1};
  EXPECT_TRUE(backend->set_physical_dark(true));
  desktop.displays = {1, 2};
  EXPECT_TRUE(backend->set_physical_dark(true));
  EXPECT_EQ(desktop.captures, (std::vector<std::uint32_t> {1, 2, 2}));
}

TEST_F(MacVirtualMonitorTest, DarkFailsWhenADisplayCannotBeCaptured) {
  desktop.displays = {1, 2};
  desktop.uncapturable = 2;
  EXPECT_FALSE(backend->set_physical_dark(true));
  EXPECT_TRUE(backend->set_physical_dark(false));
  EXPECT_TRUE(desktop.captured.empty());
}

TEST_F(MacVirtualMonitorTest, LightReleasesEveryDisplay) {
  desktop.displays = {1, 2};
  EXPECT_TRUE(backend->set_physical_dark(true));
  EXPECT_TRUE(backend->set_physical_dark(false));
  EXPECT_TRUE(desktop.captured.empty());
}

TEST_F(MacVirtualMonitorTest, LockWaitsUntilTheSessionIsLocked) {
  desktop.pauses_until_locked = 3;
  EXPECT_TRUE(backend->lock_host());
  EXPECT_EQ(desktop.pauses, 3);
}

TEST_F(MacVirtualMonitorTest, DarkMacLocksWithoutShowingItsDesktop) {
  desktop.displays = {1, 2};
  ASSERT_TRUE(backend->set_physical_dark(true));
  desktop.pauses_until_locked = 3;
  EXPECT_TRUE(backend->lock_host());
  EXPECT_FALSE(desktop.exposed);
  EXPECT_FALSE(desktop.covered);
}

TEST_F(MacVirtualMonitorTest, DarkMacThatCannotLockStaysDark) {
  desktop.displays = {1, 2};
  ASSERT_TRUE(backend->set_physical_dark(true));
  EXPECT_FALSE(backend->lock_host());
  EXPECT_FALSE(desktop.exposed);
  EXPECT_EQ(desktop.captured, (std::set<std::uint32_t> {1, 2}));
}

TEST_F(MacVirtualMonitorTest, DarkMacStaysDarkWhenItsScreensCannotBeCovered) {
  desktop.displays = {1};
  ASSERT_TRUE(backend->set_physical_dark(true));
  desktop.can_cover = false;
  EXPECT_FALSE(backend->lock_host());
  EXPECT_FALSE(desktop.exposed);
  EXPECT_EQ(desktop.captured, (std::set<std::uint32_t> {1}));
}

TEST_F(MacVirtualMonitorTest, LockFailsWhenTheSessionStaysUnlocked) {
  EXPECT_FALSE(backend->lock_host());
}

TEST_F(MacVirtualMonitorTest, LockFailsWhenMacOSCannotBeAsked) {
  desktop.can_lock = false;
  EXPECT_FALSE(backend->lock_host());
  EXPECT_EQ(desktop.pauses, 0);
}

TEST_F(MacVirtualMonitorTest, NothingToRecover) {
  EXPECT_FALSE(backend->recover([]() {
    FAIL() << "nothing to lock for";
  }));
}
