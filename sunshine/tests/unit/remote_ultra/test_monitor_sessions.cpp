/**
 * @file tests/unit/remote_ultra/test_monitor_sessions.cpp
 * @brief Tests for the input state and lifetime of sessions pinned to a monitor.
 */

// test includes
#include "../../tests_common.h"

// standard includes
#include <chrono>
#include <cstring>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

// lib includes
extern "C" {
#include <moonlight-common-c/src/Input.h>
}

#include <boost/process/v1.hpp>
#ifdef _WIN32
  #include <boost/process/v1/windows.hpp>
#else
  #include <cerrno>
  #include <sys/wait.h>
  #include <unistd.h>
#endif

// local includes
#include "src/audio.h"
#include "src/config.h"
#include "src/globals.h"
#include "src/input.h"
#include "src/platform/virtualhid_input.h"
#include "src/process.h"
#include "src/remote_ultra/access.h"
#include "src/stream.h"
#include "src/utility.h"
#include "src/video.h"

namespace stream {
  std::vector<bool> test_app_exit(const std::vector<bool> &monitors);
  std::optional<std::vector<std::uint16_t>> test_stop_messages(bool on_purpose);
  std::shared_ptr<session_t> test_monitor_session(const std::string &cert);
  void test_apply_access(session_t &session);
  void test_pass_input(session_t &session, std::vector<std::uint8_t> packet);
  std::shared_ptr<input::input_t> test_input(const session_t &session);
}  // namespace stream

namespace {
  using remote_ultra::access::level_e;

  constexpr platf::gamepad_arrival_t xbox_arrival {LI_CTYPE_XBOX, 0, 0};  ///< Controller without motion sensors.

  /**
   * @brief Fixture with fake input devices, so nothing reaches the operating system.
   */
  class MonitorInputTest: public ::testing::Test {
  protected:
    void SetUp() override {
      original_input_ = config::input;
      config::input.controller = false;
      auto platform_input = platf::input();
      ASSERT_TRUE(platform_input);
      context_ = &platf::virtualhid::get_input_context(platform_input);
      *context_ = platf::virtualhid::input_context_t {lvh::BackendKind::fake};
      input::testing::set_platform_input(std::move(platform_input));
      input::testing::set_input_task_sink([](std::shared_ptr<input::input_t>) {
      });
      config::input.controller = true;
      config::input.mouse = true;
      config::input.gamepad = "xseries";
    }

    void TearDown() override {
      input::testing::set_input_task_sink({});
      input::testing::set_platform_input({});
      config::input = std::move(original_input_);
    }

    /**
     * @brief Press buttons on a controller of a session.
     *
     * @param session Session that sends the packet.
     * @param buttons Pressed buttons.
     * @param controller Number of the controller.
     */
    static void send_buttons(std::shared_ptr<input::input_t> &session, short buttons, short controller = 0) {
      NV_MULTI_CONTROLLER_PACKET packet {};
      packet.header.size = util::endian::big<std::uint32_t>(sizeof(packet) - sizeof(packet.header.size));
      packet.header.magic = util::endian::little<std::uint32_t>(MULTI_CONTROLLER_MAGIC_GEN5);
      packet.controllerNumber = controller;
      packet.activeGamepadMask = 1 << controller;
      packet.buttonFlags = buttons;
      std::vector<std::uint8_t> bytes(sizeof(packet));
      std::memcpy(bytes.data(), &packet, sizeof(packet));
      input::passthrough(session, std::move(bytes));
      input::testing::process_queued_messages(session);
    }

    /**
     * @brief Rumble the first controller of a session.
     *
     * @param session Session owning the controller.
     * @param strength Motor strength; repeated values are not forwarded.
     */
    void rumble(const std::shared_ptr<input::input_t> &session, std::uint16_t strength) {
      auto *adapter = platf::virtualhid::gamepad_adapter_for_testing(*context_, input::testing::gamepad_id(session, 0));
      ASSERT_NE(adapter, nullptr);
      lvh::GamepadOutput output;
      output.kind = lvh::GamepadOutputKind::rumble;
      output.low_frequency_rumble = strength;
      ASSERT_TRUE(adapter->dispatch_output(output).ok());
    }

    /**
     * @brief Take the next feedback message of a session.
     *
     * @param mail Mailbox of the session.
     * @return Whether a message was waiting.
     */
    static bool take_feedback(const safe::mail_t &mail) {
      return static_cast<bool>(mail->queue<platf::gamepad_feedback_msg_t>(mail::gamepad_feedback)->pop(std::chrono::milliseconds {0}));
    }

    /**
     * @brief End the stream of a session and run the cleanup it queues.
     *
     * @param session Session that ends.
     */
    static void end_stream(std::shared_ptr<input::input_t> &session) {
      ASSERT_FALSE(task_pool.running());
      input::reset(session);
      while (auto task = task_pool.pop()) {
        (*task)->run();
      }
    }

    /**
     * @brief Check whether a button of a session's controller is held.
     *
     * @param session Session owning the controller.
     * @param button Button to check.
     * @param controller Number of the controller.
     * @return Whether the virtual device reports the button as pressed.
     */
    bool holds(const std::shared_ptr<input::input_t> &session, lvh::GamepadButton button = lvh::GamepadButton::a, int controller = 0) const {
      const auto *adapter = platf::virtualhid::gamepad_adapter_for_testing(*context_, input::testing::gamepad_id(session, controller));
      return adapter && adapter->state().buttons.test(button);
    }

    platf::virtualhid::input_context_t *context_ = nullptr;  ///< Fake devices.

  private:
    config::input_t original_input_;  ///< Configuration restored after each test.
  };

  /**
   * @brief Build the touch port of a 1920x1080 monitor.
   *
   * @param offset_x Left edge of the monitor.
   * @return Touch port with the client at the native size.
   */
  input::touch_port_t monitor_port(int offset_x) {
    return {
      {.offset_x = offset_x, .offset_y = 0, .width = 1920, .height = 1080, .logical_width = 1920, .logical_height = 1080},
      3840,
      1080,
      0.0F,
      0.0F,
      1.0F,
      1.0F,
      3840,
      1080,
    };
  }
}  // namespace

TEST_F(MonitorInputTest, KeepsSeparateTouchPortsForTwoMonitorsOfOneClient) {
  auto left_mail = std::make_shared<safe::mail_raw_t>();
  auto right_mail = std::make_shared<safe::mail_raw_t>();
  auto left = input::alloc(left_mail, "client", "left");
  auto right = input::alloc(right_mail, "client", "right");
  ASSERT_NE(left, right);
  left_mail->event<input::touch_port_t>(mail::touch_port)->raise(monitor_port(0));
  right_mail->event<input::touch_port_t>(mail::touch_port)->raise(monitor_port(1920));

  input::testing::send_absolute_mouse_packet(right, 100, 50, 1920, 1080);
  EXPECT_EQ(context_->mouse_viewport.offset_x, 1920);
  input::testing::send_absolute_mouse_packet(left, 100, 50, 1920, 1080);
  EXPECT_EQ(context_->mouse_viewport.offset_x, 0);
}

TEST_F(MonitorInputTest, KeepsThePreparedMouseForTheFirstPosition) {
  auto mail = std::make_shared<safe::mail_raw_t>();
  auto session = input::alloc(mail, "client");
  mail->event<input::touch_port_t>(mail::touch_port)->raise(monitor_port(1920));
  input::prepare_mouse(monitor_port(1920));
  ASSERT_NE(context_->mouse, nullptr);
  EXPECT_EQ(context_->mouse_viewport.offset_x, 1920);
  const auto prepared = context_->mouse->device_id();

  input::testing::send_absolute_mouse_packet(session, 100, 50, 1920, 1080);
  EXPECT_EQ(context_->mouse->device_id(), prepared);
  end_stream(session);
}

#ifdef __linux__
TEST_F(MonitorInputTest, KeepsTheMouseWhenAMonitorIsAdded) {
  auto mail = std::make_shared<safe::mail_raw_t>();
  auto session = input::alloc(mail, "client");
  auto port = monitor_port(0);
  mail->event<input::touch_port_t>(mail::touch_port)->raise(port);
  input::testing::send_absolute_mouse_packet(session, 100, 50, 1920, 1080);
  ASSERT_NE(context_->mouse, nullptr);
  const auto in_use = context_->mouse->device_id();

  port.env_width += 1920;
  port.env_logical_width += 1920;
  mail->event<input::touch_port_t>(mail::touch_port)->raise(port);
  input::testing::send_absolute_mouse_packet(session, 100, 50, 1920, 1080);
  EXPECT_EQ(context_->mouse->device_id(), in_use);
  end_stream(session);
}
#endif

TEST_F(MonitorInputTest, KeepsTheMouseInUseWhenAnotherMonitorStarts) {
  auto left = input::alloc(std::make_shared<safe::mail_raw_t>(), "client", "left");
  input::prepare_mouse(monitor_port(0));
  ASSERT_NE(context_->mouse, nullptr);
  const auto in_use = context_->mouse->device_id();

  auto right = input::alloc(std::make_shared<safe::mail_raw_t>(), "client", "right");
  input::prepare_mouse(monitor_port(1920));
  EXPECT_EQ(context_->mouse->device_id(), in_use);
  EXPECT_EQ(context_->mouse_viewport.offset_x, 0);
  end_stream(right);
  end_stream(left);
}

TEST_F(MonitorInputTest, CreatesNoMouseWithoutAStream) {
  input::prepare_mouse(monitor_port(1920));
  EXPECT_EQ(context_->mouse, nullptr);
  EXPECT_EQ(context_->mouse_viewport.offset_x, 0);
}

#ifdef __linux__
TEST_F(MonitorInputTest, KeepsTheMouseWhenThePointerChangesMonitor) {
  auto left_mail = std::make_shared<safe::mail_raw_t>();
  auto right_mail = std::make_shared<safe::mail_raw_t>();
  auto left = input::alloc(left_mail, "client", "left");
  auto right = input::alloc(right_mail, "client", "right");
  left_mail->event<input::touch_port_t>(mail::touch_port)->raise(monitor_port(0));
  right_mail->event<input::touch_port_t>(mail::touch_port)->raise(monitor_port(1920));
  input::testing::send_absolute_mouse_packet(left, 100, 50, 1920, 1080);
  ASSERT_NE(context_->mouse, nullptr);
  const auto in_use = context_->mouse->device_id();

  input::testing::send_absolute_mouse_packet(right, 100, 50, 1920, 1080);
  EXPECT_EQ(context_->mouse->device_id(), in_use);
  end_stream(right);
  end_stream(left);
}

TEST_F(MonitorInputTest, PlacesThePointerOnTheMonitorItsWindowShows) {
  auto mail = std::make_shared<safe::mail_raw_t>();
  auto right = input::alloc(mail, "client", "right");
  mail->event<input::touch_port_t>(mail::touch_port)->raise(monitor_port(1920));
  input::testing::send_absolute_mouse_packet(right, 960, 540, 1920, 1080);
  ASSERT_NE(context_->mouse, nullptr);
  const auto event = context_->mouse->last_submitted_event();
  EXPECT_EQ(event.width, 3840);
  EXPECT_EQ(event.height, 1080);
  EXPECT_NEAR(event.absolute_x, 1920 + 960, 1);
  EXPECT_NEAR(event.absolute_y, 540, 1);
  end_stream(right);
}

TEST_F(MonitorInputTest, KeepsThePointerInsideTheMonitorAtItsEdge) {
  auto mail = std::make_shared<safe::mail_raw_t>();
  auto left = input::alloc(mail, "client", "left");
  mail->event<input::touch_port_t>(mail::touch_port)->raise(monitor_port(0));
  input::testing::send_absolute_mouse_packet(left, 1920, 1080, 1920, 1080);
  ASSERT_NE(context_->mouse, nullptr);
  const auto event = context_->mouse->last_submitted_event();
  EXPECT_NEAR(event.absolute_x, 1919.5F, 0.01F);
  EXPECT_LT(event.absolute_x, 1920);
  end_stream(left);
}
#endif

TEST_F(MonitorInputTest, ReusesTheStateOfAMonitorOnReconnect) {
  auto first = input::alloc(std::make_shared<safe::mail_raw_t>(), "client", "left");
  EXPECT_EQ(input::alloc(std::make_shared<safe::mail_raw_t>(), "client", "left"), first);
  EXPECT_NE(input::alloc(std::make_shared<safe::mail_raw_t>(), "client"), first);
}

TEST_F(MonitorInputTest, SharesGamepadsBetweenSessionsOfOneClientOnly) {
  auto desktop = input::alloc(std::make_shared<safe::mail_raw_t>(), "client");
  auto left = input::alloc(std::make_shared<safe::mail_raw_t>(), "client", "left");
  auto other = input::alloc(std::make_shared<safe::mail_raw_t>(), "other client", "left");

  const auto id = input::testing::alloc_gamepad(desktop, 0, xbox_arrival);
  ASSERT_GE(id, 0);
  EXPECT_EQ(input::testing::alloc_gamepad(left, 0, xbox_arrival), id);
  EXPECT_EQ(input::testing::gamepad_id(other, 0), -1);
}

TEST_F(MonitorInputTest, SendsFeedbackToTheSessionInUse) {
  auto left_mail = std::make_shared<safe::mail_raw_t>();
  auto right_mail = std::make_shared<safe::mail_raw_t>();
  auto left = input::alloc(left_mail, "client", "left");
  auto right = input::alloc(right_mail, "client", "right");
  ASSERT_GE(input::testing::alloc_gamepad(left, 0, xbox_arrival), 0);

  send_buttons(right, A_FLAG);
  while (take_feedback(right_mail)) {
  }
  ASSERT_NO_FATAL_FAILURE(rumble(left, 1000));
  EXPECT_TRUE(take_feedback(right_mail));
  EXPECT_FALSE(take_feedback(left_mail));

  // The same state from the other window is a duplicate, not a change of window.
  send_buttons(left, A_FLAG);
  ASSERT_NO_FATAL_FAILURE(rumble(left, 2000));
  EXPECT_TRUE(take_feedback(right_mail));
  EXPECT_FALSE(take_feedback(left_mail));
}

TEST_F(MonitorInputTest, UnpluggedGamepadStopsVibrating) {
  auto mail = std::make_shared<safe::mail_raw_t>();
  auto session = input::alloc(mail, "client");
  ASSERT_GE(input::testing::alloc_gamepad(session, 0, xbox_arrival), 0);
  ASSERT_NO_FATAL_FAILURE(rumble(session, 1000));

  input::release(session, true);

  std::optional<std::uint16_t> strength;
  const auto feedback = mail->queue<platf::gamepad_feedback_msg_t>(mail::gamepad_feedback);
  while (const auto message = feedback->pop(std::chrono::milliseconds {0})) {
    if (message->type == platf::gamepad_feedback_e::rumble) {
      strength = message->data.rumble.lowfreq;
    }
  }
  EXPECT_EQ(strength, 0);
}

TEST_F(MonitorInputTest, TerminatingAClientClearsAllItsSessions) {
  auto desktop = input::alloc(std::make_shared<safe::mail_raw_t>(), "client");
  auto left = input::alloc(std::make_shared<safe::mail_raw_t>(), "client", "left");
  auto other = input::alloc(std::make_shared<safe::mail_raw_t>(), "other client", "left");
  ASSERT_GE(input::testing::alloc_gamepad(left, 0, xbox_arrival), 0);
  const auto other_id = input::testing::alloc_gamepad(other, 0, xbox_arrival);
  ASSERT_GE(other_id, 0);

  input::terminate_gamepads("client");

  EXPECT_EQ(input::testing::gamepad_id(left, 0), -1);
  EXPECT_EQ(input::testing::gamepad_id(other, 0), other_id);
  EXPECT_NE(input::alloc(std::make_shared<safe::mail_raw_t>(), "client"), desktop);
  EXPECT_NE(input::alloc(std::make_shared<safe::mail_raw_t>(), "client", "left"), left);
}

TEST_F(MonitorInputTest, AppExitKeepsTheGamepadsOfAStreamingMonitor) {
  auto desktop = input::alloc(std::make_shared<safe::mail_raw_t>(), "client");
  auto left = input::alloc(std::make_shared<safe::mail_raw_t>(), "client", "left");
  auto other = input::alloc(std::make_shared<safe::mail_raw_t>(), "other client");
  const auto id = input::testing::alloc_gamepad(desktop, 0, xbox_arrival);
  ASSERT_GE(id, 0);
  ASSERT_GE(input::testing::alloc_gamepad(other, 0, xbox_arrival), 0);

  input::terminate_gamepads();

  EXPECT_EQ(input::testing::gamepad_id(left, 0), id);
  EXPECT_EQ(input::testing::gamepad_id(other, 0), -1);
  auto right = input::alloc(std::make_shared<safe::mail_raw_t>(), "client", "right");
  EXPECT_EQ(input::testing::gamepad_id(right, 0), id);
}

TEST_F(MonitorInputTest, AppExitRemovesTheGamepadsOfAnEndedMonitorStream) {
  auto left = input::alloc(std::make_shared<safe::mail_raw_t>(), "client", "left");
  ASSERT_GE(input::testing::alloc_gamepad(left, 0, xbox_arrival), 0);
  end_stream(left);

  input::terminate_gamepads();

  EXPECT_EQ(input::testing::gamepad_id(left, 0), -1);
}

TEST_F(MonitorInputTest, OnlyTheEndOfTheSessionInUseReleasesGamepadButtons) {
  auto left = input::alloc(std::make_shared<safe::mail_raw_t>(), "client", "left");
  auto right = input::alloc(std::make_shared<safe::mail_raw_t>(), "client", "right");
  send_buttons(left, A_FLAG);
  ASSERT_TRUE(holds(left));

  end_stream(right);
  EXPECT_TRUE(holds(left));
  end_stream(left);
  EXPECT_FALSE(holds(left));
}

/**
 * @brief A running session of a guest, whose access each test changes.
 */
class GuestSessionTest: public MonitorInputTest {
protected:
  void SetUp() override {
    MonitorInputTest::SetUp();
    set_access(level_e::full);
    session_ = stream::test_monitor_session("guest");
    input_ = stream::test_input(*session_);
  }

  void TearDown() override {
    stream::session::stop(*session_);
    stream::session::join(*session_);
    while (auto task = task_pool.pop()) {
      (*task)->run();
    }
    session_.reset();
    input_.reset();
    remote_ultra::access::sync({});
    MonitorInputTest::TearDown();
  }

  /**
   * @brief Change the access of the guest and let its session notice.
   *
   * @param level New level.
   */
  void set_access(level_e level) const {
    remote_ultra::access::sync({{"guest", "", "", level != level_e::none, {level}}});
    if (session_) {
      stream::test_apply_access(*session_);
    }
  }

  /**
   * @brief Send a controller packet as the control stream does, without processing it yet.
   */
  void send_controller() const {
    NV_MULTI_CONTROLLER_PACKET packet {};
    packet.header.size = util::endian::big<std::uint32_t>(sizeof(packet) - sizeof(packet.header.size));
    packet.header.magic = util::endian::little<std::uint32_t>(MULTI_CONTROLLER_MAGIC_GEN5);
    packet.activeGamepadMask = 1;
    std::vector<std::uint8_t> bytes(sizeof(packet));
    std::memcpy(bytes.data(), &packet, sizeof(packet));
    stream::test_pass_input(*session_, std::move(bytes));
  }

  std::shared_ptr<stream::session_t> session_;  ///< Session of the guest.
  std::shared_ptr<input::input_t> input_;  ///< Its input.
};

TEST_F(GuestSessionTest, PrivacyModeWithoutAVirtualMonitorEndsTheStream) {
  set_access(level_e::view);
  ASSERT_EQ(stream::session::state(*session_), stream::session::state_e::RUNNING);
  config::virtual_display.privacy_mode = true;
  const auto restore = util::fail_guard([]() {
    config::virtual_display.privacy_mode = false;
  });
  set_access(level_e::view);
  EXPECT_EQ(stream::session::state(*session_), stream::session::state_e::STOPPING);
}

TEST_F(GuestSessionTest, GamepadAccessLetsTheControllerThrough) {
  set_access(level_e::gamepad);
  send_controller();
  input::testing::process_queued_messages(input_);
  EXPECT_GE(input::testing::gamepad_id(input_, 0), 0);
}

TEST_F(GuestSessionTest, ViewAccessDropsTheController) {
  set_access(level_e::view);
  send_controller();
  input::testing::process_queued_messages(input_);
  EXPECT_EQ(input::testing::gamepad_id(input_, 0), -1);
}

TEST_F(GuestSessionTest, LoweredAccessDropsWhatIsQueued) {
  send_controller();
  set_access(level_e::view);
  input::testing::process_queued_messages(input_);
  EXPECT_EQ(input::testing::gamepad_id(input_, 0), -1);
}

TEST_F(GuestSessionTest, LoweredAccessReleasesTheHeldKey) {
  std::vector<input::testing::keyboard_event_t> events;
  input::testing::set_keyboard_sink([&events](const auto &event) {
    events.push_back(event);
  });
  const auto restore = util::fail_guard([]() {
    input::testing::reset_keyboard_state();
    input::testing::set_keyboard_sink({});
  });
  input::testing::reset_keyboard_state();
  config::input.keyboard = true;
  config::input.key_repeat_delay = std::chrono::milliseconds {0};
  input::testing::send_keyboard_packet(input_, 'W', 0, 0, false);
  events.clear();

  set_access(level_e::gamepad);
  ASSERT_EQ(events.size(), 1);
  EXPECT_TRUE(events.front().release);
}

TEST_F(MonitorInputTest, EndingASessionLiftsTheFinger) {
  auto session = input::alloc(std::make_shared<safe::mail_raw_t>(), "client", "left");
  auto *client = input::testing::client_context(session);
  platf::touch_update(client, {0, 0, 1920, 1080}, {.eventType = LI_TOUCH_EVENT_DOWN, .pointerId = 7, .x = 0.5f, .y = 0.5f, .pressureOrDistance = 1.0f});
  const auto &touches = platf::virtualhid::get_client_context(client).active_touches;
  ASSERT_TRUE(touches.contains(7));
  end_stream(session);
  EXPECT_TRUE(touches.empty());
}

TEST_F(GuestSessionTest, LoweredAccessLiftsTheFinger) {
  auto *client = input::testing::client_context(input_);
  platf::touch_update(client, {0, 0, 1920, 1080}, {.eventType = LI_TOUCH_EVENT_DOWN, .pointerId = 7, .x = 0.5f, .y = 0.5f, .pressureOrDistance = 1.0f});
  const auto &touches = platf::virtualhid::get_client_context(client).active_touches;
  ASSERT_TRUE(touches.contains(7));
  set_access(level_e::gamepad);
  EXPECT_TRUE(touches.empty());
}

TEST_F(GuestSessionTest, AccessThatEndsEndsTheSession) {
  EXPECT_EQ(stream::session::state(*session_), stream::session::state_e::RUNNING);
  set_access(level_e::none);
  EXPECT_NE(stream::session::state(*session_), stream::session::state_e::RUNNING);
}

TEST_F(GuestSessionTest, AccessThatEndsUnplugsTheGamepad) {
  send_controller();
  input::testing::process_queued_messages(input_);
  ASSERT_GE(input::testing::gamepad_id(input_, 0), 0);
  set_access(level_e::none);
  EXPECT_EQ(input::testing::gamepad_id(input_, 0), -1);
}

TEST_F(GuestSessionTest, GuestWithLoweredAccessCanStillPlay) {
  send_controller();  // its task still waits when the access drops
  int scheduled = 0;
  input::testing::set_input_task_sink([&scheduled](std::shared_ptr<input::input_t>) {
    ++scheduled;
  });
  set_access(level_e::gamepad);
  send_controller();
  input::testing::set_input_task_sink([](std::shared_ptr<input::input_t>) {
  });
  EXPECT_EQ(scheduled, 1);
  input::testing::process_queued_messages(input_);
  EXPECT_GE(input::testing::gamepad_id(input_, 0), 0);
}

TEST_F(GuestSessionTest, LoweredAccessReleasesTheGamepadButton) {
  send_buttons(input_, A_FLAG);
  ASSERT_TRUE(holds(input_));
  set_access(level_e::gamepad);
  EXPECT_GE(input::testing::gamepad_id(input_, 0), 0);
  EXPECT_FALSE(holds(input_));
}

TEST_F(GuestSessionTest, ViewAccessUnplugsTheGamepad) {
  set_access(level_e::gamepad);
  send_buttons(input_, A_FLAG);
  const auto id = input::testing::gamepad_id(input_, 0);
  ASSERT_NE(platf::virtualhid::gamepad_adapter_for_testing(*context_, id), nullptr);
  set_access(level_e::view);
  EXPECT_EQ(input::testing::gamepad_id(input_, 0), -1);
  EXPECT_EQ(platf::virtualhid::gamepad_adapter_for_testing(*context_, id), nullptr);
}

TEST_F(GuestSessionTest, GuestLoweredBetweenStreamsComesBackWithoutTheGamepad) {
  send_buttons(input_, A_FLAG);
  stream::session::stop(*session_);
  stream::session::join(*session_);
  while (auto task = task_pool.pop()) {
    (*task)->run();
  }
  ASSERT_GE(input::testing::gamepad_id(input_, 0), 0);
  session_.reset();
  set_access(level_e::view);
  session_ = stream::test_monitor_session("guest");
  EXPECT_EQ(input::testing::gamepad_id(input_, 0), -1);
}

TEST_F(GuestSessionTest, GamepadPluggedInAgainIsOfTheSameKind) {
  config::input.gamepad = "auto";
  const auto kind = [this]() {
    const auto *adapter = platf::virtualhid::gamepad_adapter_for_testing(*context_, input::testing::gamepad_id(input_, 0));
    return adapter ? std::optional {adapter->gamepad()->profile().gamepad_kind} : std::nullopt;
  };
  ASSERT_GE(input::testing::alloc_gamepad(input_, 0, {LI_CTYPE_PS, 0, 0}), 0);
  const auto before = kind();
  set_access(level_e::view);
  ASSERT_EQ(kind(), std::nullopt);
  set_access(level_e::gamepad);
  send_buttons(input_, A_FLAG);
  EXPECT_EQ(kind(), before);
}

TEST_F(GuestSessionTest, LoweredAccessReleasesTheMouseButton) {
  input::testing::send_mouse_button_packet(input_, BUTTON_RIGHT, false);
  ASSERT_NE(context_->mouse, nullptr);
  ASSERT_TRUE(context_->mouse->last_submitted_event().pressed);
  set_access(level_e::gamepad);
  EXPECT_FALSE(context_->mouse->last_submitted_event().pressed);
}

TEST_F(GuestSessionTest, GuestWhoseAccessIsRaisedAgainCanStillPlay) {
  send_buttons(input_, A_FLAG);
  set_access(level_e::view);
  ASSERT_FALSE(holds(input_));
  set_access(level_e::full);
  send_buttons(input_, A_FLAG);
  EXPECT_TRUE(holds(input_));
}

TEST_F(GuestSessionTest, GuestWhoseAccessEndedCanPlayAfterANewApproval) {
  send_buttons(input_, A_FLAG);
  input::testing::send_mouse_button_packet(input_, BUTTON_RIGHT, false);
  set_access(level_e::none);
  EXPECT_FALSE(context_->mouse->last_submitted_event().pressed);
  EXPECT_FALSE(holds(input_));

  set_access(level_e::full);
  auto next = input::alloc(std::make_shared<safe::mail_raw_t>(), "guest", "monitor");
  send_buttons(next, A_FLAG);
  EXPECT_TRUE(holds(next));
  end_stream(next);
}

TEST_F(GuestSessionTest, LoweredAccessForgetsTheHeldModifier) {
  std::vector<input::testing::keyboard_event_t> events;
  input::testing::set_keyboard_sink([&events](const auto &event) {
    events.push_back(event);
  });
  const auto restore = util::fail_guard([]() {
    input::testing::reset_keyboard_state();
    input::testing::set_keyboard_sink({});
  });
  input::testing::reset_keyboard_state();
  config::input.keyboard = true;
  config::input.key_repeat_delay = std::chrono::milliseconds {0};
  constexpr std::uint16_t left_control = 0xA2;
  input::testing::send_keyboard_packet(input_, left_control, MODIFIER_CTRL, 0, false);
  set_access(level_e::gamepad);
  set_access(level_e::full);
  events.clear();

  // The host no longer holds Control, so it has to press it for this key.
  input::testing::send_keyboard_packet(input_, 'C', MODIFIER_CTRL, 0, false);
  EXPECT_GT(events.size(), 1);
}

TEST_F(MonitorInputTest, EndingASessionDropsWhatIsQueued) {
  auto session = input::alloc(std::make_shared<safe::mail_raw_t>(), "client", "left");
  NV_MULTI_CONTROLLER_PACKET packet {};
  packet.header.size = util::endian::big<std::uint32_t>(sizeof(packet) - sizeof(packet.header.size));
  packet.header.magic = util::endian::little<std::uint32_t>(MULTI_CONTROLLER_MAGIC_GEN5);
  std::vector<std::uint8_t> bytes(sizeof(packet));
  std::memcpy(bytes.data(), &packet, sizeof(packet));
  input::passthrough(session, std::move(bytes));
  ASSERT_EQ(input::testing::queued_input_packet_count(session), 1);
  end_stream(session);
  EXPECT_EQ(input::testing::queued_input_packet_count(session), 0);
}

TEST_F(MonitorInputTest, ReleasesHeldGamepadButtonsAfterAnotherSessionTookTheFeedback) {
  auto left = input::alloc(std::make_shared<safe::mail_raw_t>(), "client", "left");
  auto right = input::alloc(std::make_shared<safe::mail_raw_t>(), "client", "right");
  send_buttons(left, A_FLAG);
  input::testing::alloc_gamepad(right, 0, xbox_arrival);
  ASSERT_TRUE(holds(left));

  end_stream(left);
  EXPECT_FALSE(holds(right));
  end_stream(right);
}

TEST_F(MonitorInputTest, ReleasesHeldGamepadButtonsAfterAnotherSessionResumed) {
  auto left = input::alloc(std::make_shared<safe::mail_raw_t>(), "client", "left");
  auto right = input::alloc(std::make_shared<safe::mail_raw_t>(), "client", "right");
  send_buttons(left, A_FLAG);
  end_stream(right);
  right = input::alloc(std::make_shared<safe::mail_raw_t>(), "client", "right");
  ASSERT_TRUE(holds(left));

  end_stream(left);
  EXPECT_FALSE(holds(right));
  end_stream(right);
}

TEST_F(MonitorInputTest, ReleasesTheFirstGamepadWhileAnotherSessionUsesTheSecond) {
  auto left = input::alloc(std::make_shared<safe::mail_raw_t>(), "client", "left");
  auto right = input::alloc(std::make_shared<safe::mail_raw_t>(), "client", "right");
  send_buttons(left, A_FLAG);
  send_buttons(right, B_FLAG, 1);
  ASSERT_TRUE(holds(left));

  end_stream(left);
  EXPECT_FALSE(holds(right));
  EXPECT_TRUE(holds(right, lvh::GamepadButton::b, 1));
  end_stream(right);
}

TEST_F(MonitorInputTest, ReleasesHeldGamepadButtonsAfterATouchFromAnotherSession) {
  auto left = input::alloc(std::make_shared<safe::mail_raw_t>(), "client", "left");
  auto right = input::alloc(std::make_shared<safe::mail_raw_t>(), "client", "right");
  send_buttons(left, A_FLAG);
  SS_CONTROLLER_TOUCH_PACKET packet {};
  packet.header.size = util::endian::big<std::uint32_t>(sizeof(packet) - sizeof(packet.header.size));
  packet.header.magic = util::endian::little<std::uint32_t>(SS_CONTROLLER_TOUCH_MAGIC);
  packet.eventType = LI_TOUCH_EVENT_DOWN;
  std::vector<std::uint8_t> bytes(sizeof(packet));
  std::memcpy(bytes.data(), &packet, sizeof(packet));
  input::passthrough(right, std::move(bytes));
  input::testing::process_queued_messages(right);
  ASSERT_TRUE(holds(left));

  end_stream(left);
  EXPECT_FALSE(holds(right));
  end_stream(right);
}

TEST_F(MonitorInputTest, KeepsTheGamepadButtonHeldInAnotherSessionAfterAnnouncingTheGamepad) {
  auto left = input::alloc(std::make_shared<safe::mail_raw_t>(), "client", "left");
  auto right = input::alloc(std::make_shared<safe::mail_raw_t>(), "client", "right");
  send_buttons(right, A_FLAG);
  input::testing::alloc_gamepad(left, 0, xbox_arrival);

  end_stream(left);
  EXPECT_TRUE(holds(right));
  end_stream(right);
}

TEST_F(MonitorInputTest, EndingOneSessionKeepsTheKeysHeldInAnother) {
  std::vector<input::testing::keyboard_event_t> events;
  input::testing::set_keyboard_sink([&events](const auto &event) {
    events.push_back(event);
  });
  const auto restore = util::fail_guard([]() {
    input::testing::reset_keyboard_state();
    input::testing::set_keyboard_sink({});
  });
  input::testing::reset_keyboard_state();
  config::input.keyboard = true;
  config::input.key_repeat_delay = std::chrono::milliseconds {0};
  auto left = input::alloc(std::make_shared<safe::mail_raw_t>(), "client", "left");
  auto right = input::alloc(std::make_shared<safe::mail_raw_t>(), "client", "right");
  input::testing::send_keyboard_packet(left, 'W', 0, 0, false);
  events.clear();

  end_stream(right);
  EXPECT_TRUE(events.empty());
  end_stream(left);
  ASSERT_EQ(events.size(), 1);
  EXPECT_EQ(events.front().key_code, 'W');
  EXPECT_TRUE(events.front().release);
}

TEST_F(MonitorInputTest, EndingOneSessionKeepsTheMouseButtonsHeldInAnother) {
  auto left = input::alloc(std::make_shared<safe::mail_raw_t>(), "client", "left");
  auto right = input::alloc(std::make_shared<safe::mail_raw_t>(), "client", "right");
  const auto other = input::alloc(std::make_shared<safe::mail_raw_t>(), "other client");  // the mouse goes away with the last stream
  input::testing::send_mouse_button_packet(left, BUTTON_MIDDLE, false);
  const auto is_released = [this]() {
    const auto event = context_->mouse->last_submitted_event();
    return event.kind == lvh::MouseEventKind::button && event.button == lvh::MouseButton::middle && !event.pressed;
  };

  end_stream(right);
  EXPECT_FALSE(is_released());
  end_stream(left);
  EXPECT_TRUE(is_released());
}

TEST_F(MonitorInputTest, FailedRebindDropsTheGamepadUntilTheNextPacket) {
  auto left = input::alloc(std::make_shared<safe::mail_raw_t>(), "client", "left");
  auto right = input::alloc(std::make_shared<safe::mail_raw_t>(), "client", "right");
  const auto id = input::testing::alloc_gamepad(left, 0, xbox_arrival);
  ASSERT_GE(id, 0);
  platf::virtualhid::free_gamepad(*context_, id);

  send_buttons(right, A_FLAG);
  EXPECT_EQ(input::testing::gamepad_id(right, 0), -1);
  send_buttons(right, A_FLAG);
  EXPECT_TRUE(holds(right));
}

TEST_F(MonitorInputTest, EndingASessionDropsOnlyItsUnsentPackets) {
  const auto video = mail::man->queue<video::packet_t>(mail::video_packets);
  const auto audio = mail::man->queue<audio::packet_t>(mail::audio_packets, audio::max_queued_packets);
  const auto ended = stream::test_monitor_session("ended");
  const auto running = stream::test_monitor_session("running");
  for (auto *const session : {ended.get(), running.get()}) {
    auto packet = std::make_unique<video::packet_raw_generic>(std::vector<std::uint8_t> {0}, 1, true);
    packet->channel_data = session;
    video->raise(std::move(packet));
    audio->raise(session, audio::buffer_t {1});
  }

  stream::session::stop(*ended);
  stream::session::join(*ended);

  ASSERT_EQ(video->unsafe().size(), 1U);
  EXPECT_EQ(video->unsafe().front()->channel_data, running.get());
  ASSERT_EQ(audio->unsafe().size(), 1U);
  EXPECT_EQ(audio->unsafe().front().first, running.get());

  stream::session::stop(*running);
  stream::session::join(*running);
}

TEST(MonitorSessionLifetimeTest, AppExitEndsOnlyAppSessions) {
  EXPECT_EQ(stream::test_app_exit({false, true, false}), (std::vector {false, true, false}));
}

TEST(SessionStopTest, TellsTheClientThatItsSessionWasEndedOnPurpose) {
  constexpr std::uint16_t termination = 0x0109;
  EXPECT_EQ(stream::test_stop_messages(true), (std::vector {termination}));
}

TEST(SessionStopTest, GivesNoReasonForAFailure) {
  EXPECT_EQ(stream::test_stop_messages(false), std::vector<std::uint16_t> {});
}

TEST(AppPollTest, ReportsAnExitedAppWithoutCleaningUp) {
  boost::process::v1::environment env = boost::this_process::environment();
  proc::proc_t process(std::move(env), {});
  const auto cleanup = util::fail_guard([&process]() {
    process.terminate();
  });
  using enum proc::proc_t::state_e;
  EXPECT_EQ(process.poll(), stopped);
  // execute() launches with CREATE_BREAKAWAY_FROM_JOB, which Windows refuses inside the CI runner's job.
#ifdef _WIN32
  boost::process::v1::child child {"cmd.exe /c exit", boost::process::v1::windows::create_no_window};
#else
  boost::process::v1::child child {"/bin/sh -c exit"};
#endif
  process.adopt_for_testing(42, std::move(child));

  while (process.poll() == running) {
    std::this_thread::yield();
  }

  EXPECT_EQ(process.poll(), exited);
  EXPECT_EQ(process.running(), 0);
  EXPECT_EQ(process.poll(), stopped);
}

#ifndef _WIN32
TEST(AppPollTest, LeavesOtherChildrenToTheirWaiterUntilTheRegularCheck) {
  const auto child = fork();
  if (child == 0) {
    _exit(0);
  }
  ASSERT_GT(child, 0);
  siginfo_t info {};
  ASSERT_EQ(waitid(P_PID, child, &info, WEXITED | WNOWAIT), 0);
  boost::process::v1::environment env = boost::this_process::environment();
  proc::proc_t process(std::move(env), {});

  process.poll();
  EXPECT_EQ(waitid(P_PID, child, &info, WEXITED | WNOWAIT), 0);

  process.running();
  EXPECT_EQ(waitid(P_PID, child, &info, WEXITED | WNOWAIT | WNOHANG), -1);
  EXPECT_EQ(errno, ECHILD);
}
#endif

TEST(AppPollTest, DoesNotWaitWhileAnotherThreadStartsOrEndsAnApp) {
  const auto lock = proc::proc_t::lock_for_testing();
  const auto state = std::async(std::launch::async, []() {
    return proc::proc.poll();
  }).get();
  EXPECT_EQ(state, proc::proc_t::state_e::busy);
}
