/**
 * @file tests/unit/remote_ultra/test_state_file.cpp
 * @brief Test src/remote_ultra/state_file.cpp and its two callers in a private directory.
 */
// test includes
#include "../../tests_common.h"

// standard includes
#include <array>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <thread>

// lib includes
#include <boost/property_tree/json_parser.hpp>

// platform includes
#ifndef _WIN32
  #include <csignal>
  #include <sys/resource.h>
  #include <sys/stat.h>
  #include <unistd.h>
#endif

// local includes
#include <src/config.h>
#include <src/httpcommon.h>
#include <src/logging.h>
#include <src/nvhttp.h>
#include <src/remote_ultra/state_file.h>
#include <src/utility.h>
#include <src/uuid.h>

#ifdef _WIN32
  // Boost.Asio, in the headers above, refuses to come after Windows.h
  #include <Windows.h>
  // Windows.h must come first
  #include <sddl.h>
#endif

namespace {
  using remote_ultra::state_file::write;
  namespace fs = std::filesystem;
  namespace pt = boost::property_tree;

  /**
   * @brief Give each test an empty directory.
   */
  struct StateFileTest: BaseTest {
    void SetUp() override {
      BaseTest::SetUp();
      directory = fs::path {SUNSHINE_TEST_BIN_DIR} / ("state-" + uuid_util::uuid_t::generate().string());
      ASSERT_TRUE(fs::create_directory(directory));
      file = directory / "state.json";
    }

    void TearDown() override {
      std::error_code ec;
      fs::permissions(directory, fs::perms::owner_all, ec);
      fs::remove_all(directory, ec);
      BaseTest::TearDown();
    }

    /**
     * @brief Build a content.
     * @param value Its only value.
     * @return The content.
     */
    static pt::ptree tree(const std::string &value) {
      pt::ptree result;
      result.put("value", value);
      return result;
    }

    /**
     * @brief Read the value back.
     * @param path File to read.
     * @return The value.
     */
    static std::string value(const fs::path &path) {
      pt::ptree result;
      pt::read_json(path.string(), result);
      return result.get<std::string>("value");
    }

    /**
     * @brief Count what is in the directory.
     * @return Number of entries.
     */
    std::ptrdiff_t entries() const {
      return std::distance(fs::directory_iterator {directory}, {});
    }

    fs::path directory;  ///< Private directory.
    fs::path file;  ///< File under test, which does not exist.
  };

  TEST_F(StateFileTest, NewFileIsCreatedAlone) {
    write(file.string(), tree("new"));
    EXPECT_EQ(value(file), "new");
    EXPECT_EQ(entries(), 1);
  }

  TEST_F(StateFileTest, OldContentIsNeverOverwritten) {
    write(file.string(), tree("old"));
    const auto witness = directory / "witness";
    fs::create_hard_link(file, witness);
    write(file.string(), tree("new"));
    EXPECT_EQ(value(file), "new");
    EXPECT_EQ(value(witness), "old");
    EXPECT_EQ(entries(), 2);
  }

  TEST_F(StateFileTest, LeftoverOfAKilledHostIsReplaced) {
    write(file.string(), tree("old"));
    std::ofstream {directory / "state.json.tmp"} << "{\"val";
    write(file.string(), tree("new"));
    EXPECT_EQ(value(file), "new");
    EXPECT_EQ(entries(), 1);
  }

  TEST_F(StateFileTest, PasswordAndDevicesSavedAtOnceAreBothKept) {
    const auto restore = util::fail_guard([state = config::nvhttp.file_state]() {
      config::nvhttp.file_state = state;
      nvhttp::test_support::reset_client_state();
    });
    config::nvhttp.file_state = file.string();
    nvhttp::test_support::reset_client_state();
    for (int round = 0; round < 50; ++round) {
      fs::remove(file);
      std::jthread password {[this]() {
        EXPECT_EQ(http::save_user_creds(file.string(), "user", "password"), 0);
      }};
      EXPECT_TRUE(nvhttp::erase_all_clients());
      password.join();
      pt::ptree saved;
      pt::read_json(file.string(), saved);
      ASSERT_EQ(saved.count("username"), 1) << "round " << round;
      ASSERT_EQ(saved.count("root"), 1) << "round " << round;
    }
  }

#ifndef _WIN32
  TEST_F(StateFileTest, LinkStaysAndItsTargetIsReplaced) {
    fs::create_directory(directory / "elsewhere");
    const auto target = directory / "elsewhere" / "real.json";
    write(target.string(), tree("old"));
    fs::create_symlink("elsewhere/real.json", file);
    write(file.string(), tree("new"));
    EXPECT_TRUE(fs::is_symlink(file));
    EXPECT_EQ(value(target), "new");
  }

  TEST_F(StateFileTest, LinkToNothingCreatesItsTarget) {
    fs::create_symlink("real.json", file);
    write(file.string(), tree("new"));
    EXPECT_TRUE(fs::is_symlink(file));
    EXPECT_EQ(value(directory / "real.json"), "new");
  }

  TEST_F(StateFileTest, PermissionsAreKept) {
    write(file.string(), tree("old"));
    for (const auto mode : {0600, 0664}) {
      fs::permissions(file, static_cast<fs::perms>(mode));
      write(file.string(), tree("new"));
      EXPECT_EQ(fs::status(file).permissions(), static_cast<fs::perms>(mode));
    }
  }

  TEST_F(StateFileTest, WriteProtectedFileIsRefused) {
    if (geteuid() == 0) {
      GTEST_SKIP() << "Root may write everything";
    }
    write(file.string(), tree("old"));
    fs::permissions(file, fs::perms::owner_read);
    EXPECT_ANY_THROW(write(file.string(), tree("new")));
    EXPECT_EQ(value(file), "old");
  }

  TEST_F(StateFileTest, OwnerIsKept) {
    if (geteuid() != 0) {
      GTEST_SKIP() << "Only root can give a file away";
    }
    write(file.string(), tree("old"));
    ASSERT_EQ(chown(file.c_str(), 12345, 23456), 0);
    write(file.string(), tree("new"));
    struct stat status {};
    ASSERT_EQ(stat(file.c_str(), &status), 0);
    EXPECT_EQ(status.st_uid, 12345);
    EXPECT_EQ(status.st_gid, 23456);
  }

  TEST_F(StateFileTest, FileInAReadOnlyFolderIsStillWritten) {
    write(file.string(), tree("old"));
    fs::permissions(directory, fs::perms::owner_read | fs::perms::owner_exec);
    write(file.string(), tree("new"));
    EXPECT_EQ(value(file), "new");
  }

  TEST_F(StateFileTest, WriteThatFailsHalfwayKeepsTheFile) {
    write(file.string(), tree("old"));
    rlimit limit {};
    ASSERT_EQ(getrlimit(RLIMIT_FSIZE, &limit), 0);
    auto *const handler = std::signal(SIGXFSZ, SIG_IGN);
    logging::log_flush();  // The limit is for the whole process.
    const rlimit small {16, limit.rlim_max};
    ASSERT_EQ(setrlimit(RLIMIT_FSIZE, &small), 0);
    EXPECT_THROW(write(file.string(), tree("a longer value than fits")), std::system_error);
    setrlimit(RLIMIT_FSIZE, &limit);
    std::signal(SIGXFSZ, handler);
    EXPECT_EQ(value(file), "old");
    EXPECT_EQ(entries(), 1);
  }
#else
  TEST_F(StateFileTest, PermissionsAreKept) {
    write(file.string(), tree("old"));
    // As the installer does: nothing inherited from the folder.
    PSECURITY_DESCRIPTOR wanted = nullptr;
    ASSERT_TRUE(ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;FA;;;SY)(A;;FA;;;BA)(A;;FA;;;OW)", SDDL_REVISION_1, &wanted, nullptr));
    const auto release = util::fail_guard([wanted]() {
      LocalFree(wanted);
    });
    ASSERT_TRUE(SetFileSecurityW(file.c_str(), DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, wanted));
    const auto permissions = [this]() {
      std::array<std::byte, 1024> buffer;
      DWORD size = 0;
      LPWSTR text = nullptr;
      EXPECT_TRUE(GetFileSecurityW(file.c_str(), DACL_SECURITY_INFORMATION, buffer.data(), buffer.size(), &size));
      EXPECT_TRUE(ConvertSecurityDescriptorToStringSecurityDescriptorW(buffer.data(), SDDL_REVISION_1, DACL_SECURITY_INFORMATION, &text, nullptr));
      const std::wstring result {text};
      LocalFree(text);
      return result;
    };
    const auto before = permissions();
    EXPECT_NE(before.find(L"(A;;FA;;;BA)"), std::wstring::npos);
    write(file.string(), tree("new"));
    EXPECT_EQ(value(file), "new");
    EXPECT_EQ(permissions().substr(permissions().find(L'(')), before.substr(before.find(L'(')));
    EXPECT_TRUE(permissions().starts_with(L"D:P"));
  }
#endif
}  // namespace
