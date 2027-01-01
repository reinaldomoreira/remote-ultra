/**
 * @file tests/unit/remote_ultra/test_host_tool.cpp
 * @brief Test the pure parts of tools/remote_ultra_host.cpp.
 */
#ifdef _WIN32
  // test includes
  #include "../../tests_common.h"

  // local includes
  #include <tools/remote_ultra_host.h>

using namespace remote_ultra::host_tool;

namespace {
  constexpr auto HASH = "60e05bd1b195af2f94112fa7197a5c88289058840ce7c6df9693756bc6250f55";

  std::optional<options_t> parse_args(std::initializer_list<const char *> args) {
    return parse({args.begin(), args.size()});
  }
}  // namespace

TEST(HostToolArguments, OnLeavesStockAloneByDefault) {
  const auto options = parse_args({"on"});
  ASSERT_TRUE(options);
  EXPECT_EQ(options->command, command_e::on);
  EXPECT_FALSE(options->replace_stock);
  EXPECT_EQ(options->key_hash, "");
}

TEST(HostToolArguments, OnTakesItsOptionsInAnyOrder) {
  for (const auto &options : {parse_args({"on", "--replace-stock", "--key-hash", HASH}), parse_args({"on", "--key-hash", HASH, "--replace-stock"})}) {
    ASSERT_TRUE(options);
    EXPECT_TRUE(options->replace_stock);
    EXPECT_EQ(options->key_hash, HASH);
  }
}

TEST(HostToolArguments, OffTakesNoOptions) {
  const auto options = parse_args({"off"});
  ASSERT_TRUE(options);
  EXPECT_EQ(options->command, command_e::off);
  EXPECT_FALSE(parse_args({"off", "--replace-stock"}));
  EXPECT_FALSE(parse_args({"off", "--key-hash", HASH}));
}

TEST(HostToolArguments, AllowNeedsAHash) {
  const auto options = parse_args({"allow", "--key-hash", HASH});
  ASSERT_TRUE(options);
  EXPECT_EQ(options->command, command_e::allow);
  EXPECT_EQ(options->key_hash, HASH);
  EXPECT_FALSE(parse_args({"allow"}));
  EXPECT_FALSE(parse_args({"allow", "--key-hash"}));
  EXPECT_FALSE(parse_args({"allow", "--replace-stock", "--key-hash", HASH}));
}

TEST(HostToolArguments, OnlyAWholeLowercaseHashIsAccepted) {
  const std::string hash {HASH};
  for (const auto &wrong : {std::string {}, hash.substr(1), hash + "0", "G" + hash.substr(1), "A" + hash.substr(1), hash.substr(1) + "\n"}) {
    EXPECT_FALSE(parse_args({"on", "--key-hash", wrong.c_str()})) << wrong;
  }
}

TEST(HostToolArguments, AnythingElseIsRejected) {
  EXPECT_FALSE(parse_args({}));
  EXPECT_FALSE(parse_args({"ON"}));
  EXPECT_FALSE(parse_args({"on", "C:\\folder"}));
  EXPECT_FALSE(parse_args({"on", "--replace-stock", "--replace-stock"}));
  EXPECT_FALSE(parse_args({"on", "--key-hash", HASH, "--key-hash", HASH}));
}

TEST(HostToolStock, IsInTheWayUnlessStoppedAndDisabled) {
  EXPECT_TRUE(is_in_the_way({SERVICE_AUTO_START, false, false}));
  EXPECT_TRUE(is_in_the_way({SERVICE_DEMAND_START, false, false}));
  EXPECT_TRUE(is_in_the_way({SERVICE_DISABLED, false, true}));
  EXPECT_FALSE(is_in_the_way({SERVICE_DISABLED, false, false}));
}
#endif
