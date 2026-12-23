/**
 * @file tests/unit/remote_ultra/test_gamepads_macos.cpp
 * @brief A Mac host has no gamepads: it ignores those of a client and starts with any setting for them.
 */
// test includes
#include "../../tests_common.h"

#ifdef __APPLE__
  // standard includes
  #include <algorithm>
  #include <cstring>
  #include <memory>
  #include <sstream>
  #include <utility>
  #include <vector>

  // lib includes
  #include <boost/log/core.hpp>
  #include <boost/log/expressions.hpp>
  #include <boost/log/sinks.hpp>
  #include <boost/make_shared.hpp>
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

    static void plug_gamepad(const std::shared_ptr<input::input_t> &stream) {
      SS_CONTROLLER_ARRIVAL_PACKET arrival {};
      arrival.type = LI_CTYPE_XBOX;
      send(stream, arrival, SS_CONTROLLER_ARRIVAL_MAGIC);
      NV_MULTI_CONTROLLER_PACKET state {};
      state.activeGamepadMask = 1;
      send(stream, state, MULTI_CONTROLLER_MAGIC_GEN5);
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
}

INSTANTIATE_TEST_SUITE_P(Settings, MacGamepadSettingTest, testing::Values("", "virtualhid", "all", "vigembus", "none"));

TEST_F(MacGamepadsTest, IgnoresTheGamepadOfAClientAndSaysSoOnce) {
  config::input.gamepad_driver = "virtualhid";
  auto platform_input = platf::input();
  auto &context = platf::virtualhid::get_input_context(platform_input);
  context = platf::virtualhid::input_context_t {lvh::BackendKind::fake};
  input::testing::set_platform_input(std::move(platform_input));
  input::testing::set_input_task_sink([](std::shared_ptr<input::input_t>) {
  });
  const auto before = input::alloc(std::make_shared<safe::mail_raw_t>(), "gamepads-on");
  plug_gamepad(before);
  ASSERT_GE(input::testing::gamepad_id(before, 0), 0);  // the packets are good
  const auto stream = input::alloc(std::make_shared<safe::mail_raw_t>(), "gamepads-off");

  using sink_t = boost::log::sinks::synchronous_sink<boost::log::sinks::text_ostream_backend>;
  const auto sink = boost::make_shared<sink_t>();
  const auto output = boost::make_shared<std::ostringstream>();
  sink->locked_backend()->add_stream(output);
  sink->set_filter(boost::log::expressions::attr<int>("Severity") >= 2);  // info and above
  boost::log::core::get()->add_sink(sink);
  remote_ultra::gamepads::turn_off();
  plug_gamepad(stream);
  plug_gamepad(stream);
  boost::log::core::get()->remove_sink(sink);

  EXPECT_EQ(input::testing::gamepad_id(stream, 0), -1);
  const auto lines = output->str();
  EXPECT_EQ(std::ranges::count(lines, '\n'), 1) << lines;
}

TEST(MacPaidDriverTest, IsNotInTheBuild) {
  const auto license = lvh::get_license_status().license;

  EXPECT_FALSE(license.service_available);
  EXPECT_TRUE(license.purchase_url.empty());
}
#endif
