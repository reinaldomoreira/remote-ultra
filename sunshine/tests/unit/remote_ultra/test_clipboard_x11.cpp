/**
 * @file tests/unit/remote_ultra/test_clipboard_x11.cpp
 * @brief Test src/remote_ultra/clipboard_desktop.cpp against the clipboard of an X11 server.
 */
// test includes
#include "../../tests_common.h"

#if defined SUNSHINE_BUILD_X11 && defined SUNSHINE_TRAY && SUNSHINE_TRAY >= 1
  // standard includes
  #include <chrono>
  #include <cstdio>
  #include <cstdlib>
  #include <future>
  #include <string>
  #include <thread>
  #include <unistd.h>
  #include <utility>
  #include <vector>

  // lib includes
  #include <QGuiApplication>

  // local includes
  #include <src/remote_ultra/clipboard_desktop.h>

  // lib includes, last because Xlib defines macros such as `None` and `Bool`
  #include <X11/Xatom.h>
  #include <X11/Xlib.h>

using namespace remote_ultra::clipboard;
using namespace std::literals;

namespace {
  /**
   * @brief Play three apps that copy in turn: text, a password, text.
   *
   * The password is copied while the host is asking what the first app offers, so the host then asks for the text of
   * the first app and gets the password.
   */
  void copy_in_turn() {
    auto *const display = XOpenDisplay(nullptr);
    const auto atom = [display](const char *name) {
      return XInternAtom(display, name, False);
    };
    const auto clipboard = atom("CLIPBOARD");
    const auto targets = atom("TARGETS");
    const auto text = atom("UTF8_STRING");
    const auto hint = atom(password_hint);
    const auto make_app = [display]() {
      return XCreateSimpleWindow(display, DefaultRootWindow(display), 0, 0, 1, 1, 0, 0, 0);
    };
    const auto first = make_app();
    const auto password_manager = make_app();
    const auto last = make_app();

    XSetSelectionOwner(display, clipboard, first, CurrentTime);
    for (bool done = false; !done;) {
      XEvent event;
      XNextEvent(display, &event);
      if (event.type != SelectionRequest) {
        continue;
      }
      const auto &request = event.xselectionrequest;
      const auto answer = [&](const Atom type, const int format, const void *data, const std::size_t count) {
        XChangeProperty(display, request.requestor, request.property, type, format, PropModeReplace, static_cast<const unsigned char *>(data), static_cast<int>(count));
      };

      bool answered = true;
      if (request.target == targets) {
        std::vector<Atom> formats {targets, text};
        if (request.owner == first) {
          XSetSelectionOwner(display, clipboard, password_manager, CurrentTime);
        } else if (request.owner == password_manager) {
          formats.push_back(hint);
        }
        answer(XA_ATOM, 32, formats.data(), formats.size());
      } else if (request.target == text) {
        const auto body = request.owner == first ? "first"sv : request.owner == password_manager ? "password"sv :
                                                                                                   "last"sv;
        answer(text, 8, body.data(), body.size());
        done = request.owner == last;
      } else if (request.target == hint && request.owner == password_manager) {
        answer(hint, 8, "secret", 6);
        XSetSelectionOwner(display, clipboard, last, CurrentTime);
      } else {
        answered = false;
      }

      XEvent reply {};
      reply.xselection.type = SelectionNotify;
      reply.xselection.requestor = request.requestor;
      reply.xselection.selection = request.selection;
      reply.xselection.target = request.target;
      reply.xselection.property = answered ? request.property : 0;
      reply.xselection.time = request.time;
      XSendEvent(display, request.requestor, False, NoEventMask, &reply);
      XFlush(display);
    }
    // Left open: closing it would take the last text off the clipboard.
  }

  /**
   * @brief Share the clipboard while the apps copy, then end the process.
   */
  [[noreturn]] void share_and_exit() {
    alarm(20);  // nothing below may wait forever
    qputenv("QT_QPA_PLATFORM", "xcb");
    qputenv("WAYLAND_DISPLAY", "none");
    static int argc = 1;
    static char name[] = "test_sunshine";
    static char *argv[] = {name, nullptr};
    new QGuiApplication(argc, argv);

    // As in the host, where the web server's thread starts it.
    std::thread {[]() {
      static std::promise<std::string> shared;
      static const auto first_shared = shared.get_future().share();
      static bool is_first = true;
      static int changes = 0;
      const bool started = desktop_start(
        [](content_t content) {
          if (std::exchange(is_first, false)) {
            shared.set_value(std::move(content.body));
          }
        },
        []() {
          // Handling the second change slowly leaves a password read during the first one all the time to get out.
          if (++changes == 2) {
            first_shared.wait_for(500ms);
          }
          return true;
        }
      );
      if (!started) {
        std::fputs("not started", stderr);
        std::_Exit(1);
      }
      copy_in_turn();
      std::fprintf(stderr, "shared: %s\n", first_shared.get().c_str());
      std::_Exit(0);
    }}.detach();
    QGuiApplication::exec();
    std::_Exit(1);
  }
}  // namespace

/**
 * @brief Runs its tests in a new process. Not a BaseTest: that one captures the output, which death tests do as well.
 */
class ClipboardX11Test: public testing::Test {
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
TEST_F(ClipboardX11Test, PasswordCopiedDuringAReadIsNotShared) {
  if (!std::getenv("REMOTE_ULTRA_TEST_X11")) {
    GTEST_SKIP() << "REMOTE_ULTRA_TEST_X11 is not set";
  }
  EXPECT_EXIT(share_and_exit(), testing::ExitedWithCode(0), "shared: last");
}
#endif
