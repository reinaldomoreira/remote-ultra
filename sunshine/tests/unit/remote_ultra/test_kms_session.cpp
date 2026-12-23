// TEMPORARY: reproduces issue 67 on a virtual KMS card.
#if defined(__linux__) && defined(SUNSHINE_BUILD_DRM) && defined(SUNSHINE_BUILD_WAYLAND)
  #include "../../tests_common.h"

  #include <atomic>
  #include <chrono>
  #include <cstdlib>
  #include <iostream>
  #include <src/config.h>
  #include <src/remote_ultra/linux/desktop_layout.h>
  #include <src/video.h>
  #include <thread>

namespace platf {
  std::vector<std::string> kms_display_names(mem_type_e hwdevice_type);
  std::shared_ptr<display_t> kms_display(mem_type_e hwdevice_type, const std::string &display_name, const ::video::config_t &config);
}  // namespace platf

using namespace std::chrono_literals;
namespace layout = remote_ultra::desktop_layout;

template<class T>
static bool eventually(const T &reached) {
  for (int i = 0; i < 200; ++i) {
    if (reached()) {
      return true;
    }
    std::this_thread::sleep_for(100ms);
  }
  return false;
}

TEST(KmsSessionTest, TakesTheLayoutOfACompositorThatComesBack) {
  const auto *const name = std::getenv("REMOTE_ULTRA_TEST_KMS");
  if (!name) {
    GTEST_SKIP();
  }
  config::video.capture = "kms";
  const auto deinit = platf::init();
  layout::start();
  ASSERT_TRUE(eventually([] {
    return layout::revision() > 0;
  }));
  const video::config_t config {1024, 768, 60, 6000, 4000, 1, 1, 1, 0, 0, 0, 0, name};
  auto display = platf::kms_display(platf::mem_type_e::system, name, config);
  ASSERT_TRUE(display);
  std::cout << "FIRST logical " << display->logical_width << " at " << display->offset_x << ',' << display->offset_y << std::endl;
  EXPECT_GT(display->logical_width, 0);
  EXPECT_EQ(display->offset_x, 300);

  const std::atomic<bool> cursor = false;
  const auto capture = [&](std::chrono::seconds limit) {
    const auto end = std::chrono::steady_clock::now() + limit;
    auto image = display->alloc_img();
    return display->capture(
      [&](std::shared_ptr<platf::img_t> &&, bool) {
        return std::chrono::steady_clock::now() < end;
      },
      [&](std::shared_ptr<platf::img_t> &out) {
        out = image;
        return true;
      },
      &cursor
    );
  };
  ASSERT_EQ(std::system("pkill -x sway"), 0);
  std::cout << "AFTER THE END " << static_cast<int>(capture(10s)) << " (reinit is " << static_cast<int>(platf::capture_e::reinit) << ')' << std::endl;
  display.reset();
  ASSERT_TRUE(eventually([&] {
    display = platf::kms_display(platf::mem_type_e::system, name, config);
    return display != nullptr;
  })) << "no picture without a compositor";
  std::cout << "WITHOUT COMPOSITOR logical " << display->logical_width << " at " << display->offset_x << ',' << display->offset_y << std::endl;
  EXPECT_EQ(display->logical_width, 0);
  EXPECT_NE(capture(3s), platf::capture_e::reinit) << "restarts without a compositor";

  ASSERT_EQ(std::system("touch \"$XDG_RUNTIME_DIR/start\""), 0);
  const auto status = capture(20s);
  std::cout << "COMPOSITOR BACK status " << static_cast<int>(status) << ", revision " << layout::revision() << std::endl;
  EXPECT_EQ(status, platf::capture_e::reinit) << "the capture kept the wrong layout";
  if (status == platf::capture_e::reinit) {
    display.reset();
    display = platf::kms_display(platf::mem_type_e::system, name, config);
    ASSERT_TRUE(display);
    std::cout << "RESTARTED logical " << display->logical_width << " at " << display->offset_x << ',' << display->offset_y << std::endl;
    EXPECT_EQ(display->offset_x, 300);
    EXPECT_GT(display->logical_width, 0);
    EXPECT_NE(capture(3s), platf::capture_e::reinit) << "restarts again";
  }
}
#endif
