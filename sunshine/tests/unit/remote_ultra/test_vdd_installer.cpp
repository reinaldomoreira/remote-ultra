/**
 * @file tests/unit/remote_ultra/test_vdd_installer.cpp
 * @brief Test the pure parts of tools/remote_ultra_vdd.cpp.
 */
#ifdef _WIN32
  // test includes
  #include "../../tests_common.h"

  // local includes
  #include <tools/remote_ultra_vdd.h>

using namespace remote_ultra::vdd;
using namespace std::literals;

namespace {
  std::optional<options_t> parse_args(std::initializer_list<const char *> args) {
    return parse({args.begin(), args.size()});
  }
}  // namespace

TEST(VddInstallerArguments, InstallShowsThePromptByDefault) {
  const auto options = parse_args({"install"});
  ASSERT_TRUE(options);
  EXPECT_TRUE(options->install);
  EXPECT_FALSE(options->silent);
}

TEST(VddInstallerArguments, SilentInstallSuppressesThePrompt) {
  const auto options = parse_args({"install", "--silent"});
  ASSERT_TRUE(options);
  EXPECT_TRUE(options->install);
  EXPECT_TRUE(options->silent);
}

TEST(VddInstallerArguments, UninstallIsParsed) {
  const auto options = parse_args({"uninstall"});
  ASSERT_TRUE(options);
  EXPECT_FALSE(options->install);
}

TEST(VddInstallerArguments, AnythingElseIsRejected) {
  EXPECT_FALSE(parse_args({}));
  EXPECT_FALSE(parse_args({"remove"}));
  EXPECT_FALSE(parse_args({"install", "--force"}));
  EXPECT_FALSE(parse_args({"uninstall", "--silent"}));
  EXPECT_FALSE(parse_args({"install", "--silent", "--silent"}));
}

TEST(VddInstallerHardwareId, MatchesAnyEntryIgnoringCase) {
  EXPECT_TRUE(has_hardware_id(L"Root\\MttVDD\0\0"sv, L"Root\\MttVDD"));
  EXPECT_TRUE(has_hardware_id(L"Other\0ROOT\\MTTVDD\0\0"sv, L"Root\\MttVDD"));
}

TEST(VddInstallerHardwareId, RejectsPartialMatchesAndTextAfterTheEnd) {
  EXPECT_FALSE(has_hardware_id(L""sv, L"Root\\MttVDD"));
  EXPECT_FALSE(has_hardware_id(L"Root\\MttVDD2\0MttVDD\0\0"sv, L"Root\\MttVDD"));
  EXPECT_FALSE(has_hardware_id(L"Other\0\0Root\\MttVDD\0\0"sv, L"Root\\MttVDD"));
}

TEST(VddInstallerHardwareId, AcceptsAnUnterminatedList) {
  EXPECT_TRUE(has_hardware_id(L"Other\0Root\\MttVDD"sv, L"Root\\MttVDD"));
}

TEST(VddInstallerOwnership, NothingInstalledIsNotForeign) {
  EXPECT_FALSE(is_foreign({}, L"", L"C:\\Ours"));
}

TEST(VddInstallerOwnership, OurInstallationIsNotForeign) {
  const std::vector<std::wstring> devices {L"ROOT\\MTTVDD\\0000"};
  EXPECT_FALSE(is_foreign(devices, L"C:\\Ours", L"C:\\Ours"));
  EXPECT_FALSE(is_foreign({}, L"C:\\Ours", L"C:\\Ours"));
}

TEST(VddInstallerOwnership, AnotherProgramsSettingsAreForeignWithoutADevice) {
  EXPECT_TRUE(is_foreign({}, L"C:\\VirtualDisplayDriver", L"C:\\Ours"));
}

TEST(VddInstallerOwnership, AnotherProgramsDeviceIsForeign) {
  const std::vector<std::wstring> devices {L"ROOT\\DISPLAY\\0000"};
  EXPECT_TRUE(is_foreign(devices, L"", L"C:\\Ours"));
  EXPECT_TRUE(is_foreign(devices, L"C:\\Ours", L"C:\\Ours"));
}

TEST(VddInstallerOwnership, DeviceNameMustMatchWhole) {
  EXPECT_TRUE(is_our_device(L"ROOT\\MTTVDD\\0001"));
  EXPECT_FALSE(is_our_device(L"ROOT\\MTTVDD2\\0000"));
  EXPECT_FALSE(is_our_device(L"ROOT\\MTTVDD"));
}

TEST(VddInstallerExitCode, DistinguishesTrustFromOtherFailures) {
  EXPECT_EQ(to_exit_code(0xE0000242), exit_not_trusted);
  EXPECT_EQ(to_exit_code(0xE0000243), exit_not_trusted);
  EXPECT_EQ(to_exit_code(ERROR_CANCELLED), exit_not_trusted);
  EXPECT_EQ(to_exit_code(ERROR_ACCESS_DENIED), exit_failed);
}

TEST(VddInstallerExitCode, KeepsSuccessAndRestart) {
  EXPECT_EQ(to_exit_code(ERROR_SUCCESS), exit_ok);
  EXPECT_EQ(to_exit_code(ERROR_SUCCESS_REBOOT_REQUIRED), exit_reboot);
}
#endif
