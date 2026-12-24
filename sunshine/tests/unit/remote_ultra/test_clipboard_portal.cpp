/**
 * @file tests/unit/remote_ultra/test_clipboard_portal.cpp
 * @brief Test the questions of src/remote_ultra/linux/clipboard_portal.cpp in a real GNOME session.
 *
 * What is copied and pasted is up to test_clipboard_wayland.cpp, which runs there too.
 */
// test includes
#include "../../tests_common.h"

#if defined SUNSHINE_BUILD_PORTAL && defined SUNSHINE_BUILD_WAYLAND && defined SUNSHINE_TRAY && SUNSHINE_TRAY >= 1
  // standard includes
  #include <algorithm>
  #include <atomic>
  #include <chrono>
  #include <cstdio>
  #include <cstdlib>
  #include <filesystem>
  #include <functional>
  #include <future>
  #include <mutex>
  #include <string>
  #include <vector>

  // lib includes
  #include <glad/egl.h>

  // local includes
  #include <src/platform/common.h>
  #include <src/platform/linux/misc.h>
  #include <src/remote_ultra/linux/clipboard_portal.h>
  #include <src/utility.h>
  #include <src/video.h>

using remote_ultra::clipboard::content_t;
using remote_ultra::clipboard::text_type;
using namespace std::literals;

namespace clipboard_portal = remote_ultra::clipboard::portal;

namespace platf {
  std::vector<std::string> portal_display_names(bool allow_start_timeout);
  std::shared_ptr<display_t> portal_display(mem_type_e hwdevice_type, const std::string &display_name, const video::config_t &config);
}  // namespace platf

namespace {
  // Keys that answer a question
  constexpr auto INTERACTION = "Clutter.KEY_Alt_L, Clutter.KEY_i";  ///< The switch "Allow Remote Interaction".
  constexpr auto SHARE = "Clutter.KEY_Alt_L, Clutter.KEY_s";  ///< The button, which works once that switch has moved.
  constexpr auto CANCEL = "Clutter.KEY_Escape";
}  // namespace

// Answers the questions of the desktop it runs in, so it only runs on request: see gnome-session.sh.
class ClipboardPortalSessionTest: public testing::Test {
protected:
  void SetUp() override {
    if (!std::getenv("REMOTE_ULTRA_TEST_GNOME")) {
      GTEST_SKIP() << "REMOTE_ULTRA_TEST_GNOME is not set";
    }
    std::filesystem::create_directories(platf::appdata());  // as the host does when it starts
    ASSERT_TRUE(clipboard_portal::forget(platf::appdata()));
  }

  void TearDown() override {
    end_stream();
  }

  /**
   * @brief Run JavaScript in GNOME Shell.
   * @param script What to run.
   * @return Its result as JSON.
   */
  static std::string shell(const std::string &script) {
    const auto command = "timeout 20 gdbus call --session -d org.gnome.Shell -o /org/gnome/Shell -m org.gnome.Shell.Eval \"" + script + "\"";
    std::string output;
    auto *const pipe = popen(command.c_str(), "r");
    char buffer[4096];
    while (const auto size = fread(buffer, 1, sizeof(buffer), pipe)) {
      output.append(buffer, size);
    }
    EXPECT_EQ(pclose(pipe), 0) << command;
    EXPECT_TRUE(output.starts_with("(true")) << script << output;
    return output;
  }

  static void wait_until(const std::string &what, const std::function<bool()> &condition) {
    const auto deadline = std::chrono::steady_clock::now() + 30s;
    while (!condition()) {
      ASSERT_LT(std::chrono::steady_clock::now(), deadline) << "Gave up waiting for: " << what;
    }
  }

  /**
   * @brief Find the question that is open.
   * @return Id of its window, or nothing but quotes.
   */
  static std::string question() {
    const auto output = shell("(global.get_window_actors().map(a => a.meta_window).find(w => w.has_focus() && /portal/.test(w.get_wm_class()))?.get_id() ?? '').toString()");
    return output.substr(output.find('\''));
  }

  static bool has_question() {
    return question().find_first_of("0123456789") != std::string::npos;
  }

  static void press(const std::string &keys) {
    shell(
      "const {Clutter} = imports.gi; globalThis.keyboard ||= global.stage.context.get_backend().get_default_seat().create_virtual_device(Clutter.InputDeviceType.KEYBOARD_DEVICE);"
      "const keys = [" + keys + "]; keys.forEach(k => keyboard.notify_keyval(0, k, 1)); keys.reverse().forEach(k => keyboard.notify_keyval(0, k, 0))"
    );
  }

  /**
   * @brief Answer the question that opens, once.
   * @param first Keys to press first.
   * @param then Keys to press until the question closes.
   */
  static void answer(const std::string &first, const std::string &then) {
    wait_until("the question", has_question);
    const auto asked = question();
    wait_until("the end of the question", [&]() {
      // Again after a while: a window that just opened misses keys.
      press(first);
      for (int i = 0; i < 50 && question() == asked; ++i) {
        press(then);
      }
      return question() != asked;
    });
  }

  static void allow() {
    answer(INTERACTION, SHARE);
  }

  static bool is_shared() {
    return shell("Main.panel.statusArea.quickSettings._remoteAccess._handles.size > 0").contains("'true'");
  }

  static bool ask_for_clipboard() {
    is_streaming = true;
    return clipboard_portal::start(
      [](content_t content) {
        const std::scoped_lock lock {mutex};
        items.push_back(std::move(content.body));
      },
      []() {
        return is_streaming.load();
      }
    );
  }

  static void end_stream() {
    is_streaming = false;
    wait_until("the end of the clipboard's thread", []() {
      return !clipboard_portal::write({text_type, "too late"});
    });
  }

  static void copy(const std::string &text) {
    shell("imports.gi.St.Clipboard.get_default().set_text(imports.gi.St.ClipboardType.CLIPBOARD, '" + text + "')");
  }

  static void expect_item(const std::string &text) {
    wait_until("'" + text + "'", [&text]() {
      const std::scoped_lock lock {mutex};
      return std::ranges::contains(items, text);
    });
  }

  /**
   * @brief Copy until it arrives: only that tells that a session has started, and what is copied before is not shared.
   */
  static void expect_shared() {
    static int count = 0;
    wait_until("the clipboard", []() {
      const auto text = "copy " + std::to_string(++count);
      copy(text);
      is_shared();
      const std::scoped_lock lock {mutex};
      return !items.empty();
    });
    const std::scoped_lock lock {mutex};
    items.clear();
  }

  static inline std::atomic<bool> is_streaming;
  static inline std::mutex mutex;
  static inline std::vector<std::string> items;
};

TEST_F(ClipboardPortalSessionTest, AsksOnceAndNotForTheNextStream) {
  ASSERT_TRUE(ask_for_clipboard());
  allow();
  expect_shared();
  end_stream();
  EXPECT_FALSE(is_shared());

  ASSERT_TRUE(ask_for_clipboard());
  expect_shared();
  EXPECT_FALSE(has_question());
}

TEST_F(ClipboardPortalSessionTest, RemembersThatTheUserRefused) {
  ASSERT_TRUE(ask_for_clipboard());
  answer(CANCEL, CANCEL);
  wait_until("the refusal", []() {
    return !ask_for_clipboard();
  });
  end_stream();

  EXPECT_FALSE(ask_for_clipboard());
  EXPECT_FALSE(has_question());
}

TEST_F(ClipboardPortalSessionTest, SharesAgainAfterTheScreenWasLocked) {
  ASSERT_TRUE(ask_for_clipboard());
  allow();
  expect_shared();

  // What GNOME Shell does for its lock screen, which a session without a login manager lacks
  shell("global.backend.get_remote_access_controller().inhibit_remote_access()");
  wait_until("the lock", []() {
    return !is_shared();
  });
  shell("global.backend.get_remote_access_controller().uninhibit_remote_access()");

  expect_shared();
  EXPECT_FALSE(has_question());
}

TEST_F(ClipboardPortalSessionTest, StaysStoppedForTheStreamThatTheUserStopped) {
  ASSERT_TRUE(ask_for_clipboard());
  allow();
  expect_shared();

  shell("Main.panel.statusArea.quickSettings._remoteAccess._handles.forEach(h => h.stop())");
  wait_until("the end of the session", []() {
    return !is_shared();
  });
  for (int i = 0; i < 20; ++i) {
    ASSERT_TRUE(ask_for_clipboard());  // as clients keep doing
    ASSERT_FALSE(is_shared());
  }
  end_stream();

  ASSERT_TRUE(ask_for_clipboard());
  expect_shared();
  EXPECT_FALSE(has_question());
}

// In a process of its own: the clipboard stays with the capture once it was there.
class ClipboardPortalCaptureSessionTest: public ClipboardPortalSessionTest {};

TEST_F(ClipboardPortalCaptureSessionTest, SharesWithTheOneQuestionOfTheCapture) {
  auto names = std::async(std::launch::async, []() {
    return platf::portal_display_names(false);
  });
  wait_until("the question of the capture", has_question);
  ASSERT_TRUE(ask_for_clipboard());  // a stream with another capture meanwhile
  allow();
  ASSERT_FALSE(names.get().empty());

  ASSERT_TRUE(gladLoaderLoadEGL(nullptr));  // as the host does when it starts
  auto display = platf::portal_display(platf::mem_type_e::system, "", {.width = 1280, .height = 800, .framerate = 60});
  ASSERT_TRUE(display);
  expect_shared();
  EXPECT_FALSE(has_question());

  display.reset();
  wait_until("the end of the capture", []() {
    return !is_shared();
  });
  EXPECT_TRUE(ask_for_clipboard());
  EXPECT_FALSE(has_question());
}
#endif
