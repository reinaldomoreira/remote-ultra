/**
 * @file tests/unit/remote_ultra/test_access.cpp
 * @brief Test src/remote_ultra/access.cpp with injected clocks.
 */
// test includes
#include "../../tests_common.h"

// standard includes
#include <limits>

// lib includes
extern "C" {
#include <moonlight-common-c/src/Input.h>
}

// local includes
#include <src/process.h>
#include <src/remote_ultra/access.h>

namespace {
  using namespace std::literals;
  using namespace remote_ultra::access;

  constexpr std::int64_t start = 1'800'000'000;  ///< UTC seconds at which every test starts.

  /**
   * @brief Build a moment from the distance each clock moved.
   * @param utc Seconds that UTC moved.
   * @param monotonic Seconds that really passed.
   * @return The moment.
   */
  instant_t after(std::int64_t utc, std::int64_t monotonic) {
    return {start + utc, std::chrono::steady_clock::time_point {std::chrono::seconds {1000 + monotonic}}};
  }

  /**
   * @brief Build a moment at which both clocks agree.
   * @param seconds Seconds since the start.
   * @return The moment.
   */
  instant_t after(std::int64_t seconds) {
    return after(seconds, seconds);
  }

  /**
   * @brief Build an enabled device.
   * @param grant Its access.
   * @return The device.
   */
  device_t device(grant_t grant) {
    return {"cert", "uuid", "name", true, grant};
  }

  /**
   * @brief Start and end with no devices.
   */
  struct AccessTest: BaseTest {
    void SetUp() override {
      BaseTest::SetUp();
      sync({}, after(0));
    }

    void TearDown() override {
      sync({}, after(0));
      BaseTest::TearDown();
    }
  };

  TEST_F(AccessTest, PointerKeyboardAndTouchNeedFullAccess) {
    for (const std::uint32_t magic : {MOUSE_MOVE_REL_MAGIC_GEN5, MOUSE_MOVE_ABS_MAGIC, MOUSE_BUTTON_DOWN_EVENT_MAGIC_GEN5, MOUSE_BUTTON_UP_EVENT_MAGIC_GEN5, SCROLL_MAGIC_GEN5, SS_HSCROLL_MAGIC, KEY_DOWN_EVENT_MAGIC, KEY_UP_EVENT_MAGIC, UTF8_TEXT_EVENT_MAGIC, SS_TOUCH_MAGIC, SS_PEN_MAGIC}) {
      EXPECT_FALSE(allows(level_e::none, magic)) << magic;
      EXPECT_FALSE(allows(level_e::view, magic)) << magic;
      EXPECT_FALSE(allows(level_e::gamepad, magic)) << magic;
      EXPECT_TRUE(allows(level_e::full, magic)) << magic;
    }
  }

  TEST_F(AccessTest, ControllersNeedGamepadAccess) {
    for (const std::uint32_t magic : {MULTI_CONTROLLER_MAGIC_GEN5, SS_CONTROLLER_ARRIVAL_MAGIC, SS_CONTROLLER_MOTION_MAGIC, SS_CONTROLLER_BATTERY_MAGIC}) {
      EXPECT_FALSE(allows(level_e::none, magic)) << magic;
      EXPECT_FALSE(allows(level_e::view, magic)) << magic;
      EXPECT_TRUE(allows(level_e::gamepad, magic)) << magic;
      EXPECT_TRUE(allows(level_e::full, magic)) << magic;
    }
  }

  TEST_F(AccessTest, ControllerTouchpadNeedsFullAccessWhereItMovesThePointer) {
#ifdef __linux__
    EXPECT_FALSE(allows(level_e::gamepad, SS_CONTROLLER_TOUCH_MAGIC));
#else
    EXPECT_TRUE(allows(level_e::gamepad, SS_CONTROLLER_TOUCH_MAGIC));
#endif
    EXPECT_FALSE(allows(level_e::view, SS_CONTROLLER_TOUCH_MAGIC));
    EXPECT_TRUE(allows(level_e::full, SS_CONTROLLER_TOUCH_MAGIC));
  }

  TEST_F(AccessTest, UnknownInputTypeNeedsFullAccess) {
    EXPECT_FALSE(allows(level_e::none, 0xDEADBEEF));
    EXPECT_FALSE(allows(level_e::view, 0xDEADBEEF));
    EXPECT_FALSE(allows(level_e::gamepad, 0xDEADBEEF));
    EXPECT_TRUE(allows(level_e::full, 0xDEADBEEF));
  }

  TEST_F(AccessTest, UnknownCertificateHasNoAccess) {
    sync({device({})}, after(0));
    EXPECT_EQ(handle("other")->level(after(0)), level_e::none);
  }

  TEST_F(AccessTest, DefaultGrantIsFullAndNeverExpires) {
    sync({device({})}, after(0));
    const auto access = handle("cert");
    EXPECT_EQ(access->level(after(100LL * 365 * 24 * 60 * 60)), level_e::full);
    EXPECT_EQ(access->level(after(-start, 0)), level_e::full);
  }

  TEST_F(AccessTest, ExpiresWhenUtcReachesTheEnd) {
    sync({device({level_e::view, start, start + 60})}, after(0));
    const auto access = handle("cert");
    EXPECT_EQ(access->level(after(59, 0)), level_e::view);
    EXPECT_EQ(access->level(after(60, 0)), level_e::none);
  }

  TEST_F(AccessTest, ExpiresByRealTimeWhenTheClockIsHeldBack) {
    sync({device({level_e::view, start, start + 60})}, after(0));
    const auto access = handle("cert");
    EXPECT_EQ(access->level(after(0, 59)), level_e::view);
    EXPECT_EQ(access->level(after(0, 60)), level_e::none);
  }

  TEST_F(AccessTest, EndsWhenTheClockIsWellBeforeTheGrant) {
    sync({device({level_e::view, start, start + 60})}, after(0));
    const auto access = handle("cert");
    EXPECT_EQ(access->level(after(-300, 0)), level_e::view);
    EXPECT_EQ(access->level(after(-301, 0)), level_e::none);
  }

  TEST_F(AccessTest, SyncWithTheSameExpiryDoesNotExtendIt) {
    const std::vector devices {device({level_e::view, start, start + 60})};
    sync(devices, after(0));
    sync(devices, after(-100, 50));
    EXPECT_EQ(handle("cert")->level(after(-90, 60)), level_e::none);
  }

  TEST_F(AccessTest, RenewalRestoresAnExpiredHandle) {
    sync({device({level_e::view, start, start + 60})}, after(0));
    const auto access = handle("cert");
    ASSERT_EQ(access->level(after(60)), level_e::none);
    sync({device({level_e::view, start + 60, start + 120})}, after(60));
    EXPECT_EQ(access->level(after(119)), level_e::view);
    EXPECT_EQ(access->level(after(120)), level_e::none);
  }

  TEST_F(AccessTest, AccessEndedByAWrongClockIsReportedAsExpired) {
    const std::vector devices {device({level_e::view, start, start + 60})};
    sync(devices, after(3600, 0));
    sync(devices, after(1));
    EXPECT_EQ(handle("cert")->level(after(1)), level_e::none);
    EXPECT_TRUE(handle("cert")->expired(after(1)));
  }

  TEST_F(AccessTest, GrantingAgainRestoresAccessEndedByAWrongClock) {
    sync({device({level_e::view, start, start + 60})}, after(3600, 0));
    sync({device({level_e::view, start + 1, start + 60})}, after(1));
    EXPECT_EQ(handle("cert")->level(after(1)), level_e::view);
    EXPECT_FALSE(handle("cert")->expired(after(1)));
  }

  TEST_F(AccessTest, DisabledDeviceIsNotReportedAsExpired) {
    auto paired = device({level_e::view, start, start + 60});
    paired.enabled = false;
    sync({paired}, after(0));
    EXPECT_FALSE(handle("cert")->expired(after(59)));
    EXPECT_TRUE(handle("cert")->expired(after(60)));
  }

  TEST_F(AccessTest, GrantAlreadyExpiredWhenLoadedHasNoAccess) {
    sync({device({level_e::full, start - 120, start - 60})}, after(0));
    EXPECT_EQ(handle("cert")->level(after(0)), level_e::none);
  }

  TEST_F(AccessTest, LargestExpiryDoesNotOverflow) {
    sync({device({level_e::view, start, std::numeric_limits<std::int64_t>::max()})}, after(0));
    EXPECT_EQ(handle("cert")->level(after(60)), level_e::view);
  }

  TEST_F(AccessTest, NegativeExpiryHasNoAccess) {
    const auto lowest = std::numeric_limits<std::int64_t>::min();
    sync({device({level_e::view, lowest, lowest})}, after(0));
    EXPECT_EQ(handle("cert")->level(after(0)), level_e::none);
  }

  TEST_F(AccessTest, LevelChangesReachExistingHandles) {
    sync({device({level_e::view})}, after(0));
    const auto access = handle("cert");
    sync({device({level_e::full})}, after(1));
    EXPECT_EQ(access->level(after(1)), level_e::full);
    sync({device({level_e::gamepad})}, after(2));
    EXPECT_EQ(access->level(after(2)), level_e::gamepad);
  }

  TEST_F(AccessTest, DisablingEndsAccessUntilEnabledAgain) {
    auto paired = device({});
    sync({paired}, after(0));
    const auto access = handle("cert");
    paired.enabled = false;
    sync({paired}, after(1));
    EXPECT_EQ(access->level(after(1)), level_e::none);
    paired.enabled = true;
    sync({paired}, after(2));
    EXPECT_EQ(access->level(after(2)), level_e::full);
  }

  TEST_F(AccessTest, RemovedHandleStaysDeadAfterPairingAgain) {
    sync({device({})}, after(0));
    const auto access = handle("cert");
    sync({}, after(1));
    EXPECT_EQ(access->level(after(1)), level_e::none);
    sync({device({})}, after(2));
    EXPECT_EQ(access->level(after(2)), level_e::none);
    EXPECT_EQ(handle("cert")->level(after(2)), level_e::full);
  }

  TEST_F(AccessTest, CertificateListedTwiceHasNoAccess) {
    sync({device({}), device({})}, after(0));
    EXPECT_EQ(handle("cert")->level(after(0)), level_e::none);
  }

  TEST_F(AccessTest, OnlyAnAppWithoutCommandsStartsNothing) {
    EXPECT_TRUE(starts_nothing({}));
    proc::ctx_t command;
    command.cmd = "game";
    EXPECT_FALSE(starts_nothing(command));
    proc::ctx_t detached;
    detached.detached = {"game"};
    EXPECT_FALSE(starts_nothing(detached));
    proc::ctx_t prepared;
    prepared.prep_cmds.emplace_back("do", "undo", false);
    EXPECT_FALSE(starts_nothing(prepared));
  }

  TEST_F(AccessTest, LimitedAccessLaunchesOnlyWhatStartsNothing) {
    proc::ctx_t desktop;
    desktop.id = "1";
    proc::ctx_t game;
    game.id = "2";
    game.cmd = "game";
    const std::vector apps {desktop, game};
    EXPECT_TRUE(may_launch(level_e::view, apps, 1));
    EXPECT_FALSE(may_launch(level_e::gamepad, apps, 2));
    EXPECT_FALSE(may_launch(level_e::gamepad, apps, 3));
    EXPECT_TRUE(may_launch(level_e::full, apps, 2));
  }

  TEST_F(AccessTest, GrantLastsFromNow) {
    EXPECT_EQ(make_grant(level_e::view, 60, after(0)).expires_at, start + 60);
    EXPECT_EQ(make_grant(level_e::view, 0, after(0)).expires_at, 0);
  }

  TEST_F(AccessTest, ChoiceHoldsOnlyWhatTheBodyHas) {
    const auto choice = read_choice({{"access", "gamepad"}});
    EXPECT_EQ(choice.level, level_e::gamepad);
    EXPECT_FALSE(choice.expires_in);
    EXPECT_EQ(read_choice(nlohmann::json::parse(R"({"expires_in": 0})")).expires_in, 0);
  }

  TEST_F(AccessTest, InvalidChoicesAreRejected) {
    for (const auto *body : {R"({"access": "none"})", R"({"access": 1})", R"({"access": null})", R"({"expires_in": -1})", R"({"expires_in": 1.5})", R"({"expires_in": "5"})", R"({"expires_in": 999999999999})"}) {
      EXPECT_THROW(read_choice(nlohmann::json::parse(body)), std::invalid_argument) << body;
    }
  }

  TEST_F(AccessTest, GrantableLevelNamesRoundTrip) {
    for (const auto level : {level_e::view, level_e::gamepad, level_e::full}) {
      EXPECT_EQ(parse_level(to_string(level)), level);
    }
  }

  TEST_F(AccessTest, OtherLevelNamesAreRejected) {
    for (const auto name : {"none"sv, ""sv, "Full"sv, "admin"sv}) {
      EXPECT_FALSE(parse_level(name)) << name;
    }
  }
}  // namespace
