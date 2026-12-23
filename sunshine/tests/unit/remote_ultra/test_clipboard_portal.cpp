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
  #include <atomic>
  #include <chrono>
  #include <cstdio>
  #include <cstdlib>
  #include <filesystem>
  #include <functional>
  #include <mutex>
  #include <string>
  #include <vector>

  // local includes
  #include <src/platform/common.h>
  #include <src/platform/linux/misc.h>
  #include <src/remote_ultra/linux/clipboard_portal.h>
  #include <src/utility.h>
  #include <src/video.h>

using namespace remote_ultra::clipboard;
using namespace std::literals;

namespace platf {
  std::vector<std::string> portal_display_names(bool allow_start_timeout);
  std::shared_ptr<display_t> portal_display(mem_type_e hwdevice_type, const std::string &display_name, const video::config_t &config);
}  // namespace platf

namespace {
  constexpr auto ALLOW = "is";  ///< Keys that, with Alt, turn "Allow Remote Interaction" on and press "Share".
  constexpr auto REFUSE = "\x1b";  ///< Escape.
}  // namespace

// Answers the questions of the desktop it runs in, so it only runs on request: see gnome-session.sh.
class ClipboardPortalSessionTest: public testing::Test {
protected:
  void SetUp() override {
    if (!std::getenv("REMOTE_ULTRA_TEST_GNOME")) {
      GTEST_SKIP() << "REMOTE_ULTRA_TEST_GNOME is not set";
    }
    ASSERT_TRUE(portal::forget());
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

  static bool has_question() {
    return shell("global.get_window_actors().some(a => a.meta_window.has_focus() && /portal/.test(a.meta_window.get_wm_class()))").contains("true");
  }

  static void answer(const std::string &keys) {
    wait_until("the question", has_question);
    for (const auto key : keys) {
      const auto text = key == '\x1b' ? "[Clutter.KEY_Escape]"s : "[Clutter.KEY_Alt_L, Clutter.KEY_"s + key + "]";
      shell(
        "const {Clutter} = imports.gi; globalThis.keyboard ??= Clutter.get_default_backend().get_default_seat().create_virtual_device(Clutter.InputDeviceType.KEYBOARD_DEVICE);"
        "const keys = " + text + "; keys.forEach(k => keyboard.notify_keyval(0, k, 1)); keys.reverse().forEach(k => keyboard.notify_keyval(0, k, 0))"
      );
    }
    wait_until("the end of the question", []() {
      return !has_question();
    });
  }

  static bool is_shared() {
    return shell("Main.panel.statusArea.quickSettings._remoteAccess._handles.size > 0").contains("true");
  }

  static bool ask_for_clipboard() {
    is_streaming = true;
    return portal::start(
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
      return !portal::write({text_type, "too late"});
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
#endif
