/**
 * @file tests/unit/remote_ultra/test_gamepad_report.cpp
 * @brief Tests of what the host tells our clients about its gamepads.
 */
// test includes
#include "../../tests_common.h"

// local includes
#include <src/config.h>
#include <src/remote_ultra/gamepad_report.h>

using remote_ultra::gamepads::report;

TEST(GamepadReportTest, WindowsHostWithTheDriverHasGamepads) {
  EXPECT_EQ(report("windows", true, true), "yes");
}

TEST(GamepadReportTest, WindowsHostWithoutTheDriverSaysSo) {
  EXPECT_EQ(report("windows", true, false), "no-driver");
}

TEST(GamepadReportTest, WindowsHostWithGamepadsTurnedOffSaysNothing) {
  EXPECT_EQ(report("windows", false, false), "");
}

TEST(GamepadReportTest, MacHostHasNone) {
  EXPECT_EQ(report("macos", false, false), "unsupported");
}

TEST(GamepadReportTest, LinuxHostSaysNothing) {
  EXPECT_EQ(report("linux", true, false), "");
}

TEST(GamepadReportTest, GamepadsTurnedOffLeaveTheElementOutExceptOnAMac) {
  const auto saved = config::input;
  config::input.gamepad_driver = config::GAMEPAD_DRIVER_NONE;
  boost::property_tree::ptree tree;

  remote_ultra::gamepads::add_server_info(tree);

  config::input = saved;
#ifdef __APPLE__
  EXPECT_EQ(tree.get<std::string>("root.RemoteUltraGamepads"), "unsupported");
#else
  EXPECT_FALSE(tree.get_child_optional("root.RemoteUltraGamepads"));
#endif
}
