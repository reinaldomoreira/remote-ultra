/**
 * @file tests/unit/remote_ultra/test_keys.cpp
 * @brief Tests for src/remote_ultra/keys.*.
 */
// test includes
#include "../../tests_common.h"

// local includes
#include "src/remote_ultra/keys.h"

namespace keys = remote_ultra::keys;

using keys::route_t;

TEST(RemoteUltraKeysTest, WindowsHostTypesEveryKeyThroughLibvirtualhid) {
  for (std::uint16_t key : {0x41, 0xC1, 0xC2, 0xE2}) {
    EXPECT_EQ(keys::route("windows", key), (route_t {key, std::nullopt}));
  }
}

TEST(RemoteUltraKeysTest, LinuxHostTypesTheAbntSeparatorAsPeriod) {
  EXPECT_EQ(keys::route("linux", 0xC2), (route_t {0xBE, std::nullopt}));
  for (std::uint16_t key : {0x41, 0xC1, 0xE2}) {
    EXPECT_EQ(keys::route("linux", key), (route_t {key, std::nullopt}));
  }
}

TEST(RemoteUltraKeysTest, MacHostPostsTheKeysLibvirtualhidDrops) {
  EXPECT_EQ(keys::route("macos", 0xC1), (route_t {0xC1, 0x5E}));
  EXPECT_EQ(keys::route("macos", 0xC2), (route_t {0xC2, 0x5F}));
  EXPECT_EQ(keys::route("macos", 0xE2), (route_t {0xE2, 0x0A}));
  EXPECT_EQ(keys::route("macos", 0x41), (route_t {0x41, std::nullopt}));
}

TEST(RemoteUltraKeysTest, MacModifierStaysUntilBothSidesAreReleased) {
  auto flags = keys::macos_modifiers(0, 0xA0, false);
  EXPECT_EQ(flags, 0x20002);
  flags = keys::macos_modifiers(flags, 0xA1, false);
  EXPECT_EQ(flags, 0x20006);
  flags = keys::macos_modifiers(flags, 0xA0, true);
  EXPECT_EQ(flags, 0x20004);
  EXPECT_EQ(keys::macos_modifiers(flags, 0xA1, true), 0);
}

TEST(RemoteUltraKeysTest, MacModifiersCombine) {
  std::uint64_t flags = 0;
  for (std::uint16_t key : {0x11, 0xA5, 0x5B}) {
    flags = keys::macos_modifiers(flags, key, false);
  }
  EXPECT_EQ(flags, 0x40001 | 0x80040 | 0x100008);
  EXPECT_EQ(keys::macos_modifiers(flags, 0x11, true), 0x80040 | 0x100008);
}

TEST(RemoteUltraKeysTest, OtherKeysKeepTheMacModifiers) {
  EXPECT_EQ(keys::macos_modifiers(0x20002, 0x41, false), 0x20002);
  EXPECT_EQ(keys::macos_modifiers(0x20002, 0xC1, true), 0x20002);
}
