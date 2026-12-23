/**
 * @file tests/unit/remote_ultra/test_files_user.cpp
 * @brief Test src/remote_ultra/files_user.cpp.
 */
// test includes
#include "../../tests_common.h"

// standard includes
#include <array>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>

#ifdef __APPLE__
  // platform includes
  #include <sys/xattr.h>
#endif

#if defined SUNSHINE_BUILD_X11 && defined SUNSHINE_TRAY && SUNSHINE_TRAY >= 1
  // platform includes
  #include <unistd.h>

  // lib includes
  #include <QClipboard>
  #include <QGuiApplication>
  #include <QMimeData>
  #include <QUrl>
#endif

// local includes
#include <src/remote_ultra/files_user.h>
#include <src/utility.h>
#include <src/uuid.h>

using namespace remote_ultra::files;
namespace fs = std::filesystem;

namespace {
  /**
   * @brief Folder that exists during one test.
   */
  struct FilesUserTest: BaseTest {
    void SetUp() override {
      BaseTest::SetUp();
      fs::create_directory(folder);
    }

    void TearDown() override {
      std::error_code ec;
      fs::remove_all(folder, ec);
      BaseTest::TearDown();
    }

    const fs::path folder = fs::path {SUNSHINE_TEST_BIN_DIR} / ("files-user-" + uuid_util::uuid_t::generate().string());  ///< The folder.
  };
}  // namespace

TEST_F(FilesUserTest, ErrorsReachTheCaller) {
  EXPECT_THROW(as_user([]() {
                 throw std::runtime_error {"failed"};
               }),
               std::runtime_error);
}

TEST_F(FilesUserTest, OrdinaryFileIsNotALink) {
  std::ofstream {folder / "file"} << "x";
  EXPECT_FALSE(is_link(folder / "file"));
  EXPECT_FALSE(is_link(folder / "missing"));
}

#ifndef _WIN32  // Creating a link needs a privilege there.
TEST_F(FilesUserTest, BrokenLinkIsALink) {
  fs::create_symlink(folder / "missing", folder / "link");
  EXPECT_TRUE(is_link(folder / "link"));
}
#endif

#ifdef __linux__
TEST_F(FilesUserTest, DownloadsAreNeverTheHomeFolder) {
  const auto set = [](const char *name, const fs::path &value) {
    const char *const old = std::getenv(name);
    const std::optional<std::string> saved = old ? std::optional<std::string> {old} : std::nullopt;
    setenv(name, value.c_str(), 1);
    return util::fail_guard([name, saved]() {
      saved ? setenv(name, saved->c_str(), 1) : unsetenv(name);
    });
  };
  const auto restore_home = set("HOME", folder.string() + "/");
  const auto restore_config = set("XDG_CONFIG_HOME", folder);
  std::ofstream {folder / "user-dirs.dirs"} << "XDG_DOWNLOAD_DIR=\"$HOME/\"\n";
  EXPECT_EQ(fs::canonical(downloads()), fs::canonical(folder) / "Downloads");
}
#endif

#if defined _WIN32 || defined __APPLE__
TEST_F(FilesUserTest, MarkIsKeptThroughARename) {
  std::ofstream {folder / "part"} << "x";
  mark_downloaded(folder / "part");
  fs::rename(folder / "part", folder / "file.exe");
  #ifdef _WIN32
  std::ifstream stream {folder / "file.exe:Zone.Identifier", std::ios::binary};
  const std::string mark {std::istreambuf_iterator<char> {stream}, {}};
  EXPECT_EQ(mark, "[ZoneTransfer]\r\nZoneId=3\r\n");
  #else
  std::array<char, 64> mark {};
  ASSERT_GT(getxattr((folder / "file.exe").c_str(), "com.apple.quarantine", mark.data(), mark.size(), 0, 0), 0);
  EXPECT_TRUE(std::string {mark.data()}.starts_with("0081;"));
  #endif
}
#endif

#if defined SUNSHINE_BUILD_X11 && defined SUNSHINE_TRAY && SUNSHINE_TRAY >= 1
namespace {
  /**
   * @brief Copy a file, a folder and a link to a site, read them back as the host does, then end the process.
   */
  [[noreturn]] void copy_and_exit() {
    alarm(20);  // nothing below may wait forever
    qputenv("QT_QPA_PLATFORM", "xcb");
    qunsetenv("WAYLAND_DISPLAY");
    qunsetenv("XDG_SESSION_TYPE");
    static int argc = 1;
    static char name[] = "test_sunshine";
    static char *argv[] = {name, nullptr};
    new QGuiApplication(argc, argv);
    auto *const mime = new QMimeData;
    mime->setUrls({QUrl::fromLocalFile("/a b.txt"), QUrl {"https://example.com/c"}, QUrl::fromLocalFile("/d")});
    QGuiApplication::clipboard()->setMimeData(mime);
    std::thread {[]() {
      const auto paths = copied();
      std::fputs("copied:", stderr);
      for (const auto &path : paths.value()) {
        std::fprintf(stderr, " <%s>", path.c_str());
      }
      std::_Exit(0);
    }}.detach();
    QGuiApplication::exec();
    std::_Exit(1);
  }
}  // namespace

/**
 * @brief Runs its test in a new process. Not a BaseTest: that one captures the output, which death tests do as well.
 */
class FilesX11Test: public testing::Test {
protected:
  void SetUp() override {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
  }

  void TearDown() override {
    GTEST_FLAG_SET(death_test_style, saved_style_);
  }

private:
  std::string saved_style_ = GTEST_FLAG_GET(death_test_style);
};

// Replaces the clipboard of the X server it runs on, so it only runs on request: REMOTE_ULTRA_TEST_X11=1 inside xvfb-run.
TEST_F(FilesX11Test, CopiedFilesAndFoldersAreRead) {
  if (!std::getenv("REMOTE_ULTRA_TEST_X11")) {
    GTEST_SKIP() << "REMOTE_ULTRA_TEST_X11 is not set";
  }
  EXPECT_EXIT(copy_and_exit(), testing::ExitedWithCode(0), "copied: </a b.txt> </d>");
}
#endif
