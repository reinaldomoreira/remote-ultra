/**
 * @file tests/unit/remote_ultra/test_gamepads_macos.cpp
 * @brief A Mac host has no gamepads: it ignores those of a client and starts with any setting for them.
 */
// test includes
#include "../../tests_common.h"

#ifdef __APPLE__
  // standard includes
  #include <cstring>
  #include <memory>
  #include <utility>
  #include <vector>

  // lib includes
  #include <libvirtualhid/license.hpp>
extern "C" {
  #include <moonlight-common-c/src/Input.h>
}

  // local includes
  #include <src/config.h>
  #include <src/input.h>
  #include <src/platform/virtualhid_input.h>
  #include <src/remote_ultra/macos/gamepads.h>
  #include <src/utility.h>

namespace {
  class MacGamepadsTest: public testing::Test {
  protected:
    void SetUp() override {
      config::input.controller = true;
    }

    void TearDown() override {
      input::testing::set_input_task_sink({});
      input::terminate_gamepads();
      input::testing::set_platform_input({});
      config::input = saved_;
    }

    template<class Packet>
    static void send(const std::shared_ptr<input::input_t> &stream, Packet packet, const std::uint32_t magic) {
      packet.header.size = util::endian::big<std::uint32_t>(sizeof(packet) - sizeof(packet.header.size));
      packet.header.magic = util::endian::little(magic);
      std::vector<std::uint8_t> bytes(sizeof(packet));
      std::memcpy(bytes.data(), &packet, sizeof(packet));
      input::passthrough(stream, std::move(bytes));
      input::testing::process_queued_messages(stream);
    }

  private:
    config::input_t saved_ = config::input;
  };

  class MacGamepadSettingTest: public MacGamepadsTest, public testing::WithParamInterface<const char *> {};
}  // namespace

TEST_P(MacGamepadSettingTest, TurnsGamepadsOff) {
  config::input.gamepad_driver = GetParam();

  remote_ultra::gamepads::turn_off();

  EXPECT_FALSE(config::input.controller);
  EXPECT_EQ(platf::get_capabilities() & platf::platform_caps::controller_touch, 0U);
}

INSTANTIATE_TEST_SUITE_P(Settings, MacGamepadSettingTest, testing::Values("", "virtualhid", "all", "vigembus", "none"));

TEST_F(MacGamepadsTest, IgnoresTheGamepadOfAClient) {
  auto platform_input = platf::input();
  auto &context = platf::virtualhid::get_input_context(platform_input);
  context = platf::virtualhid::input_context_t {lvh::BackendKind::fake};
  const auto &runtime = *context.runtime;
  input::testing::set_platform_input(std::move(platform_input));
  input::testing::set_input_task_sink([](std::shared_ptr<input::input_t>) {
  });
  remote_ultra::gamepads::turn_off();
  const auto stream = input::alloc(std::make_shared<safe::mail_raw_t>(), "mac-gamepad");
  const auto devices = runtime.active_device_count();

  SS_CONTROLLER_ARRIVAL_PACKET arrival {};
  arrival.type = LI_CTYPE_XBOX;
  send(stream, arrival, SS_CONTROLLER_ARRIVAL_MAGIC);
  NV_MULTI_CONTROLLER_PACKET state {};
  state.activeGamepadMask = 1;
  send(stream, state, MULTI_CONTROLLER_MAGIC_GEN5);

  EXPECT_EQ(input::testing::gamepad_id(stream, 0), -1);
  EXPECT_EQ(runtime.active_device_count(), devices);
}

TEST(MacPaidDriverTest, IsNotInTheBuild) {
  const auto license = lvh::get_license_status().license;

  EXPECT_FALSE(license.service_available);
  EXPECT_TRUE(license.purchase_url.empty());
}
#endif
