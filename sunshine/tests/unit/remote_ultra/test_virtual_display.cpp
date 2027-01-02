/**
 * @file tests/unit/remote_ultra/test_virtual_display.cpp
 * @brief Test src/remote_ultra/virtual_display.*.
 */

// test includes
#include "../../tests_common.h"

// standard includes
#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// local includes
#include <src/config.h>
#include <src/remote_ultra/virtual_display_manager.h>
#include <src/rtsp.h>

namespace {
  using namespace std::literals;
  using namespace remote_ultra::virtual_display;
  using events_t = std::vector<std::string>;

  constexpr int VIRTUAL_APPID = 0x52555644;

  /**
   * @brief The simulated host, which outlives the backend so tests can check it afterwards.
   */
  struct host_t {
    bool supported {true};
    std::string blocker;
    bool physical {true};
    bool leftovers {false};
    bool can_create {true};
    int failing_darkens {0};
    int failing_relights {0};
    int failing_locks {0};
    int unsettled {0};
    bool recovery_relights {true};
    bool dark {false};
    bool settled {false};
    bool pending_revert {false};
    std::vector<request_t> created;
    events_t events;
  };

  class fake_monitor_t: public monitor_t {
  public:
    fake_monitor_t(host_t &host, std::string name):
        host {host},
        name {std::move(name)} {
    }

    ~fake_monitor_t() override {
      host.events.push_back("remove " + name);
    }

    std::string selector() const override {
      return name;
    }

    void make_primary() override {
      host.events.push_back("primary " + name);
    }

  private:
    host_t &host;
    std::string name;
  };

  class fake_backend_t: public backend_t {
  public:
    explicit fake_backend_t(host_t &host):
        host {host} {
    }

    std::expected<std::unique_ptr<monitor_t>, std::string> create(const request_t &request) override {
      if (!host.can_create) {
        return std::unexpected {"broken driver"s};
      }
      EXPECT_TRUE(std::exchange(host.settled, false)) << "a pending revert would remove the monitor";
      host.created.push_back(request);
      auto name = "v" + std::to_string(host.created.size());
      host.events.push_back("create " + name);
      return std::make_unique<fake_monitor_t>(host, std::move(name));
    }

    bool settle() override {
      if (host.unsettled == 0) {
        return false;
      }
      host.events.push_back("settle");
      return --host.unsettled > 0;
    }

    bool has_physical_display() override {
      return host.physical;
    }

    bool set_physical_dark(bool dark) override {
      if (!dark && !host.dark) {
        return true;
      }
      host.events.push_back(dark ? "dark" : "relight");
      auto &failures = dark ? host.failing_darkens : host.failing_relights;
      if (failures > 0) {
        --failures;
        // A failed attempt to darken turns some off, or lights what was dark.
        host.dark = !host.dark || !dark;
        return false;
      }
      host.dark = dark;
      return true;
    }

    bool lock_host() override {
      host.events.push_back("lock");
      return std::exchange(host.failing_locks, std::max(host.failing_locks - 1, 0)) == 0;
    }

    bool recover(const std::function<void()> &before_relight) override {
      if (!host.leftovers) {
        return false;
      }
      before_relight();
      host.events.push_back("recover");
      host.dark = !host.recovery_relights;
      return true;
    }

  private:
    host_t &host;
  };

  class VirtualDisplayTest: public testing::Test {
  protected:
    static rtsp_stream::launch_session_t session(const std::string &client, const int appid = VIRTUAL_APPID) {
      rtsp_stream::launch_session_t session {};
      session.client_cert = client;
      session.appid = appid;
      session.width = 2560;
      session.height = 1440;
      session.fps = 120;
      return session;
    }

    /// Let the delay of every ended session pass.
    void expire() {
      for (const auto &task : std::exchange(tasks, {})) {
        task();
      }
    }

    /// Let the interval between two checks of the monitors pass.
    void check_screens() {
      for (const auto &check : std::exchange(checks, {})) {
        check();
      }
    }

    host_t host;
    settings_t settings {.privacy_mode = false, .lock_on_disconnect = false, .keep = 3s, .privacy_blocker = {}};
    std::vector<std::function<void()>> tasks;
    std::vector<std::function<void()>> checks;
    std::shared_ptr<manager_t> manager {std::make_shared<manager_t>(environment_t {
      .make_backend = [this]() -> std::unique_ptr<backend_t> {
        return host.supported ? std::make_unique<fake_backend_t>(host) : nullptr;
      },
      .settings = [this]() {
        return settings;
      },
      .later = [this](std::chrono::milliseconds delay, std::function<void()> task) {
        (delay == settings.keep ? tasks : checks).push_back(std::move(task));
      },
      .settle_displays = [this]() {
        host.settled = true;
        return std::exchange(host.pending_revert, false);
      },
      .blocker = [this]() {
        return host.blocker;
      },
    })};
  };
}  // namespace

TEST_F(VirtualDisplayTest, PhysicalDisplayIsKeptWhenNothingAsksForAVirtualOne) {
  auto desktop = session("a", 1);
  desktop.output_name = "monitor 2";

  EXPECT_FALSE(manager->attach(desktop, false));
  EXPECT_EQ(desktop.output_name, "monitor 2");
  EXPECT_FALSE(desktop.display_lease);
  EXPECT_TRUE(host.created.empty());
}

TEST_F(VirtualDisplayTest, VirtualEntryGetsAMonitorInTheClientsMode) {
  auto asked = session("a");
  asked.enable_hdr = true;

  EXPECT_FALSE(manager->attach(asked, false));
  EXPECT_EQ(asked.output_name, "v1");
  EXPECT_TRUE(asked.display_lease);
  ASSERT_EQ(host.created.size(), 1);
  EXPECT_EQ(host.created[0].width, 2560);
  EXPECT_EQ(host.created[0].height, 1440);
  EXPECT_EQ(host.created[0].refresh_mhz, 120000);
  EXPECT_TRUE(host.created[0].hdr);
  EXPECT_TRUE(host.created[0].primary);
}

TEST_F(VirtualDisplayTest, IsInUseUntilTheMonitorIsRemoved) {
  EXPECT_FALSE(manager->in_use());
  auto asked = session("a");
  EXPECT_FALSE(manager->attach(asked, false));
  EXPECT_TRUE(manager->in_use());

  manager->shutdown();
  EXPECT_FALSE(manager->in_use());
}

TEST_F(VirtualDisplayTest, SelectorsNameTheMonitorsThatExist) {
  EXPECT_TRUE(manager->selectors().empty());
  auto asked = session("a");
  ASSERT_FALSE(manager->attach(asked, false));
  EXPECT_EQ(manager->selectors(), std::vector {asked.output_name});
}

TEST_F(VirtualDisplayTest, IsLeasedFromTheLaunchUntilTheSessionEnds) {
  EXPECT_FALSE(manager->leased());
  auto asked = session("a");
  EXPECT_FALSE(manager->attach(asked, false));
  EXPECT_TRUE(manager->leased());

  asked.display_lease.reset();
  EXPECT_FALSE(manager->leased());
  EXPECT_TRUE(manager->in_use());
}

TEST_F(VirtualDisplayTest, MissingClientModeFallsBackTo1080p60) {
  auto asked = session("a");
  asked.width = asked.height = asked.fps = 0;

  EXPECT_FALSE(manager->attach(asked, false));
  ASSERT_EQ(host.created.size(), 1);
  EXPECT_EQ(host.created[0].width, 1920);
  EXPECT_EQ(host.created[0].height, 1080);
  EXPECT_EQ(host.created[0].refresh_mhz, 60000);
}

TEST_F(VirtualDisplayTest, HeadlessHostGetsAMonitor) {
  host.physical = false;
  auto desktop = session("a", 1);

  EXPECT_FALSE(manager->attach(desktop, false));
  EXPECT_EQ(desktop.output_name, "v1");
}

TEST_F(VirtualDisplayTest, HeadlessHostFallsBackToTheUsualPathWhenCreationFails) {
  host.physical = false;
  host.can_create = false;
  auto desktop = session("a", 1);

  EXPECT_FALSE(manager->attach(desktop, false));
  EXPECT_FALSE(desktop.display_lease);
}

TEST_F(VirtualDisplayTest, FailedCreationRefusesTheVirtualEntry) {
  host.can_create = false;
  auto asked = session("a");

  const auto error = manager->attach(asked, false);
  ASSERT_TRUE(error);
  EXPECT_NE(error->find("broken driver"), std::string::npos);
}

TEST_F(VirtualDisplayTest, UnsupportedHostLeavesOtherSessionsAlone) {
  host.supported = false;
  auto desktop = session("a", 1);

  EXPECT_FALSE(manager->attach(desktop, false));
  EXPECT_FALSE(desktop.display_lease);
  EXPECT_FALSE(manager->startup(true));
}

TEST_F(VirtualDisplayTest, UnsupportedHostRefusesTheVirtualEntry) {
  host.supported = false;
  auto asked = session("a");

  EXPECT_EQ(manager->attach(asked, false), "This host can't create virtual monitors.");
}

TEST_F(VirtualDisplayTest, SettingThatPreventsVirtualMonitorsIsNamedToTheClient) {
  host.supported = false;
  host.blocker = "Wrong setting.";
  auto asked = session("a");
  EXPECT_EQ(manager->attach(asked, false), "This host can't create virtual monitors. Wrong setting.");

  settings.privacy_mode = true;
  auto desktop = session("a", 1);
  EXPECT_EQ(manager->attach(desktop, false), "Privacy mode is on, but this host can't create virtual monitors. Wrong setting.");
}

TEST_F(VirtualDisplayTest, SessionsOfOneClientGetDifferentIds) {
  auto first = session("a");
  auto second = session("a");

  EXPECT_FALSE(manager->attach(first, false));
  EXPECT_FALSE(manager->attach(second, false));
  ASSERT_EQ(host.created.size(), 2);
  EXPECT_NE(host.created[0].id, host.created[1].id);
}

TEST_F(VirtualDisplayTest, ReturningClientGetsTheSameId) {
  for (int i = 0; i < 2; ++i) {
    auto asked = session("a");
    EXPECT_FALSE(manager->attach(asked, false));
    asked.display_lease.reset();
    expire();
  }

  ASSERT_EQ(host.created.size(), 2);
  EXPECT_EQ(host.created[0].id, host.created[1].id);
}

TEST_F(VirtualDisplayTest, SecondMonitorIsNotPrimary) {
  auto first = session("a");
  auto second = session("b");

  EXPECT_FALSE(manager->attach(first, false));
  EXPECT_FALSE(manager->attach(second, false));
  ASSERT_EQ(host.created.size(), 2);
  EXPECT_FALSE(host.created[1].primary);
}

TEST_F(VirtualDisplayTest, MonitorIsNotPrimaryBesideAPhysicalSession) {
  auto asked = session("a");

  EXPECT_FALSE(manager->attach(asked, true));
  ASSERT_EQ(host.created.size(), 1);
  EXPECT_FALSE(host.created[0].primary);
}

// A failed launch and the RTSP timeout both end by dropping the launch session.
TEST_F(VirtualDisplayTest, DroppedLaunchSessionRemovesTheMonitorAfterTheDelay) {
  {
    auto asked = session("a");
    EXPECT_FALSE(manager->attach(asked, false));
  }

  EXPECT_EQ(host.events, (events_t {"create v1"}));
  expire();
  EXPECT_EQ(host.events, (events_t {"create v1", "remove v1"}));
}

TEST_F(VirtualDisplayTest, StreamKeepsTheMonitorAfterItsLaunchSessionIsGone) {
  std::shared_ptr<void> stream;
  {
    auto asked = session("a");
    EXPECT_FALSE(manager->attach(asked, false));
    stream = asked.display_lease;
  }

  EXPECT_TRUE(tasks.empty());
  stream.reset();
  EXPECT_EQ(tasks.size(), 1);
}

TEST_F(VirtualDisplayTest, ResumeWithinTheDelayReusesTheMonitor) {
  auto before = session("a");
  EXPECT_FALSE(manager->attach(before, false));
  before.display_lease.reset();

  auto after = session("a");
  EXPECT_FALSE(manager->attach(after, false));
  expire();

  EXPECT_EQ(after.output_name, "v1");
  EXPECT_EQ(host.events, (events_t {"create v1"}));
}

TEST_F(VirtualDisplayTest, ReopenedPrimaryMonitorIsReusedBesideOtherSessions) {
  auto before = session("a");
  EXPECT_FALSE(manager->attach(before, false));
  before.display_lease.reset();

  auto after = session("a");
  EXPECT_FALSE(manager->attach(after, true));
  expire();

  EXPECT_EQ(after.output_name, "v1");
  EXPECT_EQ(host.events, (events_t {"create v1"}));
}

TEST_F(VirtualDisplayTest, ReusedMonitorBecomesPrimaryForTheOnlySession) {
  auto before = session("a");
  EXPECT_FALSE(manager->attach(before, true));
  before.display_lease.reset();

  auto after = session("a");
  EXPECT_FALSE(manager->attach(after, false));
  EXPECT_EQ(host.events, (events_t {"create v1", "primary v1"}));
}

TEST_F(VirtualDisplayTest, ReturningClientDoesNotCountAsPrimaryAfterAnotherTookOver) {
  auto first = session("a");
  EXPECT_FALSE(manager->attach(first, false));
  first.display_lease.reset();
  auto second = session("b");
  EXPECT_FALSE(manager->attach(second, false));
  auto returned = session("a");
  EXPECT_FALSE(manager->attach(returned, true));
  host.events.clear();

  second.display_lease.reset();
  expire();
  EXPECT_EQ(host.events, (events_t {"remove v2", "primary v1"}));
}

TEST_F(VirtualDisplayTest, PendingRevertReplacesTheIdleMonitor) {
  auto before = session("a");
  EXPECT_FALSE(manager->attach(before, false));
  before.display_lease.reset();
  host.pending_revert = true;

  auto after = session("a");
  EXPECT_FALSE(manager->attach(after, false));
  EXPECT_EQ(after.output_name, "v2");
  EXPECT_EQ(host.events, (events_t {"create v1", "remove v1", "create v2"}));
}

TEST_F(VirtualDisplayTest, ResumeInAnotherModeRecreatesTheMonitor) {
  auto before = session("a");
  EXPECT_FALSE(manager->attach(before, false));
  before.display_lease.reset();

  auto after = session("a");
  after.width = 1280;
  after.height = 720;
  EXPECT_FALSE(manager->attach(after, false));
  expire();

  EXPECT_EQ(host.events, (events_t {"create v1", "remove v1", "create v2"}));
  EXPECT_EQ(host.created[0].id, host.created[1].id);
}

TEST_F(VirtualDisplayTest, OtherClientsDoNotReuseTheMonitor) {
  auto first = session("a");
  EXPECT_FALSE(manager->attach(first, false));
  first.display_lease.reset();

  auto second = session("b");
  EXPECT_FALSE(manager->attach(second, false));
  EXPECT_EQ(second.output_name, "v2");
}

TEST_F(VirtualDisplayTest, PrivacyModeReplacesTheChosenMonitor) {
  settings.privacy_mode = true;
  auto desktop = session("a", 1);
  desktop.output_name = "monitor 2";

  EXPECT_FALSE(manager->attach(desktop, false));
  EXPECT_EQ(desktop.output_name, "v1");
  EXPECT_EQ(host.events, (events_t {"create v1", "dark"}));
}

TEST_F(VirtualDisplayTest, LastDisconnectLocksThenRemovesThenRelights) {
  settings.privacy_mode = true;
  settings.lock_on_disconnect = true;
  auto first = session("a");
  auto second = session("b");
  EXPECT_FALSE(manager->attach(first, false));
  EXPECT_FALSE(manager->attach(second, true));
  manager->started(first.display_lease);
  host.events.clear();

  first.display_lease.reset();
  expire();
  EXPECT_EQ(host.events, (events_t {"remove v1", "primary v2"}));

  second.display_lease.reset();
  expire();
  EXPECT_EQ(host.events, (events_t {"remove v1", "primary v2", "lock", "remove v2", "relight"}));
}

TEST_F(VirtualDisplayTest, OnlyItsOwnLeasesKeepAVirtualMonitor) {
  auto asked = session("a");
  EXPECT_FALSE(manager->attach(asked, false));
  EXPECT_TRUE(manager->is_lease(asked.display_lease));
  EXPECT_FALSE(manager->is_lease(nullptr));
  EXPECT_FALSE(manager->is_lease(std::make_shared<int>()));
}

TEST_F(VirtualDisplayTest, LaunchThatNeverStartedDoesNotLock) {
  settings.lock_on_disconnect = true;
  auto asked = session("a");
  EXPECT_FALSE(manager->attach(asked, false));
  asked.display_lease.reset();
  expire();

  EXPECT_EQ(host.events, (events_t {"create v1", "remove v1"}));
}

TEST_F(VirtualDisplayTest, SessionWithoutAVirtualMonitorDoesNotLock) {
  settings.lock_on_disconnect = true;
  auto asked = session("a");
  EXPECT_FALSE(manager->attach(asked, false));
  manager->started(nullptr);
  manager->started(std::make_shared<int>());
  asked.display_lease.reset();
  expire();

  EXPECT_EQ(std::ranges::count(host.events, "lock"), 0);
}

TEST_F(VirtualDisplayTest, LimitedAccessCreatesNoVirtualMonitor) {
  EXPECT_FALSE(manager->admit_limited(1));
  EXPECT_TRUE(manager->admit_limited(VIRTUAL_APPID));
}

TEST_F(VirtualDisplayTest, PrivacyModeAdmitsLimitedAccessOnlyBesideAVirtualMonitor) {
  settings.privacy_mode = true;
  EXPECT_TRUE(manager->admit_limited(1));

  auto owner = session("a");
  EXPECT_FALSE(manager->attach(owner, false));
  EXPECT_FALSE(manager->admit_limited(1));
}

TEST_F(VirtualDisplayTest, BlockedPrivacyModeRefusesLimitedAccessWithItsReason) {
  settings.privacy_mode = true;
  settings.privacy_blocker = "bad driver";
  EXPECT_EQ(manager->admit_limited(1), "bad driver");
}

TEST_F(VirtualDisplayTest, PrivacyIsLostWithTheLastVirtualMonitor) {
  settings.privacy_mode = true;
  auto owner = session("a");
  EXPECT_FALSE(manager->attach(owner, false));
  owner.display_lease.reset();
  EXPECT_FALSE(manager->privacy_lost()) << "it still waits for its client";
  expire();
  EXPECT_TRUE(manager->privacy_lost());

  settings.privacy_mode = false;
  EXPECT_FALSE(manager->privacy_lost());
}

TEST_F(VirtualDisplayTest, HostIsNotLockedWithoutTheOption) {
  auto asked = session("a");
  EXPECT_FALSE(manager->attach(asked, false));
  manager->started(asked.display_lease);
  asked.display_lease.reset();
  expire();

  EXPECT_EQ(std::ranges::count(host.events, "lock"), 0);
}

TEST_F(VirtualDisplayTest, ModeChangeInPrivacyModeNeverLeavesOnlyPhysicalMonitors) {
  settings.privacy_mode = true;
  auto before = session("a");
  EXPECT_FALSE(manager->attach(before, false));
  before.display_lease.reset();
  host.events.clear();

  auto after = session("a");
  after.fps = 60;
  EXPECT_FALSE(manager->attach(after, false));
  EXPECT_EQ(host.events, (events_t {"create v2", "remove v1", "dark"}));
}

TEST_F(VirtualDisplayTest, PrivacyFailureRefusesTheConnection) {
  settings.privacy_mode = true;
  settings.lock_on_disconnect = true;
  host.failing_darkens = 1;
  auto desktop = session("a", 1);

  EXPECT_TRUE(manager->attach(desktop, false));
  EXPECT_FALSE(desktop.display_lease);
  EXPECT_EQ(host.events, (events_t {"create v1", "dark", "remove v1", "relight"}));
}

TEST_F(VirtualDisplayTest, PrivacyFailureKeepsOtherSessionsDark) {
  settings.privacy_mode = true;
  auto first = session("a");
  EXPECT_FALSE(manager->attach(first, false));
  host.failing_darkens = 1;
  auto second = session("b");

  EXPECT_TRUE(manager->attach(second, true));
  EXPECT_TRUE(host.dark);
}

TEST_F(VirtualDisplayTest, PrivacyModeWithoutABackendRefusesTheConnection) {
  settings.privacy_mode = true;
  host.supported = false;
  auto desktop = session("a", 1);

  EXPECT_TRUE(manager->attach(desktop, false));
}

TEST_F(VirtualDisplayTest, BlockedPrivacyModeRefusesWithItsReasonBeforeTouchingDisplays) {
  settings.privacy_mode = true;
  settings.privacy_blocker = "bad driver";
  auto desktop = session("a", 1);

  EXPECT_EQ(manager->attach(desktop, false), "bad driver");
  EXPECT_TRUE(host.events.empty());
}

TEST_F(VirtualDisplayTest, RemovedPrimaryMonitorHandsOverToTheClientsNewOne) {
  auto stale = session("a");
  auto other = session("b");
  auto reconnected = session("a");
  EXPECT_FALSE(manager->attach(stale, false));
  EXPECT_FALSE(manager->attach(other, true));
  EXPECT_FALSE(manager->attach(reconnected, true));
  host.events.clear();

  stale.display_lease.reset();
  expire();
  EXPECT_EQ(host.events, (events_t {"remove v1", "primary v3"}));
}

TEST_F(VirtualDisplayTest, RemovedSecondaryMonitorKeepsThePrimaryOne) {
  auto first = session("a");
  auto second = session("b");
  EXPECT_FALSE(manager->attach(first, false));
  EXPECT_FALSE(manager->attach(second, true));
  host.events.clear();

  second.display_lease.reset();
  expire();
  EXPECT_EQ(host.events, (events_t {"remove v2"}));
}

TEST_F(VirtualDisplayTest, NewMonitorIsCheckedUntilTheSystemSettles) {
  host.unsettled = 2;
  auto asked = session("a");
  EXPECT_FALSE(manager->attach(asked, false));
  EXPECT_EQ(host.events, (events_t {"create v1"}));

  check_screens();
  check_screens();
  EXPECT_EQ(host.events, (events_t {"create v1", "settle", "settle"}));
  EXPECT_TRUE(checks.empty());
}

TEST_F(VirtualDisplayTest, OtherMonitorsAreCheckedAfterAFailedCreation) {
  auto first = session("a");
  auto second = session("b");
  EXPECT_FALSE(manager->attach(first, false));
  check_screens();
  host.events.clear();
  host.can_create = false;
  host.unsettled = 1;
  EXPECT_TRUE(manager->attach(second, true));

  check_screens();
  EXPECT_EQ(host.events, (events_t {"settle"}));
}

TEST_F(VirtualDisplayTest, MonitorsCreatedTogetherShareTheChecks) {
  auto first = session("a");
  auto second = session("b");
  EXPECT_FALSE(manager->attach(first, false));
  EXPECT_FALSE(manager->attach(second, true));
  EXPECT_EQ(checks.size(), 1);
}

TEST_F(VirtualDisplayTest, MonitorPluggedInDuringPrivacyModeIsTurnedOff) {
  settings.privacy_mode = true;
  auto asked = session("a");
  EXPECT_FALSE(manager->attach(asked, false));

  for (int i = 0; i < 2; ++i) {
    host.dark = false;
    check_screens();
    EXPECT_TRUE(host.dark);
  }
}

TEST_F(VirtualDisplayTest, ScreenChecksEndWithPrivacyMode) {
  settings.privacy_mode = true;
  auto asked = session("a");
  EXPECT_FALSE(manager->attach(asked, false));
  asked.display_lease.reset();
  expire();

  check_screens();
  EXPECT_FALSE(host.dark);
  EXPECT_TRUE(checks.empty());
}

TEST_F(VirtualDisplayTest, FailedRelightIsRetriedUntilItWorks) {
  settings.privacy_mode = true;
  host.failing_relights = 2;
  auto asked = session("a");
  EXPECT_FALSE(manager->attach(asked, false));
  asked.display_lease.reset();
  expire();
  EXPECT_TRUE(host.dark);

  check_screens();
  EXPECT_TRUE(host.dark);
  check_screens();
  EXPECT_FALSE(host.dark);
  EXPECT_TRUE(checks.empty());
}

TEST_F(VirtualDisplayTest, FailedRelightAfterACrashIsRetried) {
  host.leftovers = true;
  host.recovery_relights = false;
  host.failing_relights = 1;

  EXPECT_FALSE(manager->startup(true));
  EXPECT_TRUE(host.dark);
  check_screens();
  EXPECT_FALSE(host.dark);
}

TEST_F(VirtualDisplayTest, RelightRetryDoesNotDarkenASessionWithoutPrivacyMode) {
  host.leftovers = true;
  host.recovery_relights = false;
  host.failing_relights = 1;
  auto asked = session("a");
  EXPECT_FALSE(manager->attach(asked, false));

  check_screens();
  EXPECT_FALSE(host.dark);
}

TEST_F(VirtualDisplayTest, FailedLockIsRetriedOnceBeforeTheScreensTurnOn) {
  settings.privacy_mode = true;
  settings.lock_on_disconnect = true;
  host.failing_locks = 2;
  auto asked = session("a");
  EXPECT_FALSE(manager->attach(asked, false));
  manager->started(asked.display_lease);
  host.events.clear();
  asked.display_lease.reset();
  expire();

  EXPECT_EQ(host.events, (events_t {"lock", "lock", "remove v1", "relight"}));
}

TEST_F(VirtualDisplayTest, RecoveryLocksBeforeTheScreensTurnOn) {
  settings.lock_on_disconnect = true;
  host.leftovers = true;

  EXPECT_FALSE(manager->startup(true));
  EXPECT_EQ(host.events, (events_t {"lock", "recover"}));
}

TEST_F(VirtualDisplayTest, RecoveryDoesNotLockAfterACleanExit) {
  settings.lock_on_disconnect = true;

  EXPECT_FALSE(manager->startup(true));
  EXPECT_TRUE(host.events.empty());
}

TEST_F(VirtualDisplayTest, HeadlessStartupKeepsAMonitorOnlyDuringTheProbe) {
  settings.lock_on_disconnect = true;
  host.physical = false;

  auto probe = manager->startup(true);
  EXPECT_EQ(host.events, (events_t {"create v1"}));
  probe.reset();
  EXPECT_EQ(host.events, (events_t {"create v1", "remove v1"}));
}

TEST_F(VirtualDisplayTest, ShutdownRemovesMonitorsStillInUse) {
  settings.privacy_mode = true;
  auto asked = session("a");
  EXPECT_FALSE(manager->attach(asked, false));

  manager->shutdown();
  EXPECT_EQ(host.events, (events_t {"create v1", "dark", "remove v1", "relight"}));
  asked.display_lease.reset();
  EXPECT_TRUE(tasks.empty());
}

TEST_F(VirtualDisplayTest, LaunchAfterTheShutdownGetsNoMonitor) {
  manager->shutdown();
  auto asked = session("a");
  EXPECT_TRUE(manager->attach(asked, false));
  EXPECT_FALSE(manager->available());

  settings.privacy_mode = true;
  auto desktop = session("a", 1);
  EXPECT_TRUE(manager->attach(desktop, false));
  EXPECT_TRUE(host.created.empty());
}

TEST(VirtualDisplayConfigTest, OptionsAreOffByDefault) {
  EXPECT_FALSE(config::virtual_display.privacy_mode);
  EXPECT_FALSE(config::virtual_display.lock_on_disconnect);
}
