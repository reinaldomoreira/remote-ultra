/**
 * @file tests/unit/remote_ultra/test_pipewire_plugins.cpp
 * @brief Test the PipeWire capture on a machine without PipeWire's plugins.
 */
#if defined(SUNSHINE_BUILD_KWIN) || defined(SUNSHINE_BUILD_PORTAL)
  // test includes
  #include "../../tests_common.h"

  // standard includes
  #include <cstdlib>
  #include <iostream>
  #include <memory>
  #include <string>

  // lib includes
  #include <boost/core/null_deleter.hpp>
  #include <boost/log/core.hpp>
  #include <boost/log/sinks/sync_frontend.hpp>
  #include <boost/log/sinks/text_ostream_backend.hpp>
  #include <boost/make_shared.hpp>
  #include <boost/shared_ptr.hpp>
  #include <fcntl.h>
  #include <unistd.h>

  // local includes
  #include "src/platform/linux/pipewire.cpp"

namespace {
  /**
   * @brief Go through a capture without plugins and end the process, with 0 when each step was refused.
   */
  [[noreturn]] void capture_without_plugins() {
    setenv("SPA_PLUGIN_DIR", "/nonexistent", 1);
    // A death test reads the standard error, where the tests' log does not go
    const auto sink = boost::make_shared<boost::log::sinks::synchronous_sink<boost::log::sinks::text_ostream_backend>>();
    sink->locked_backend()->add_stream(boost::shared_ptr<std::ostream> {&std::cerr, boost::null_deleter()});
    boost::log::core::get()->add_sink(sink);
    pw_init(nullptr, nullptr);

    const int stream_fd = open("/dev/null", O_RDONLY | O_CLOEXEC);
    bool refused = stream_fd >= 0;
    {
      pipewire::pipewire_t pipewire;
      egl::img_descriptor_t img {};
      img.sd.fds.fill(-1);
      refused = refused && pipewire.init(stream_fd, PW_ID_ANY, SPA_ID_INVALID, std::make_shared<pipewire::shared_state_t>()) < 0;
      refused = refused && fcntl(stream_fd, F_GETFD) < 0;  // init() takes it over also when it fails
      refused = refused && pipewire.ensure_stream(platf::mem_type_e::system, 640, 480, {60, 1}, nullptr, 0, false) < 0;
      refused = refused && pipewire.fill_img(&img, SPA_DATA_MemPtr) == platf::capture_e::capture_error;
    }
    std::_Exit(refused ? 0 : 1);
  }
}  // namespace

/**
 * @brief Runs its tests in a new process, because PipeWire loads its plugins once. Not a BaseTest: that one captures the
 *        output, which death tests do as well.
 */
class PipeWirePluginsTest: public testing::Test {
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

TEST_F(PipeWirePluginsTest, CaptureWithoutPluginsIsRefusedWithAnError) {
  EXPECT_EXIT(capture_without_plugins(), testing::ExitedWithCode(0), "SPA plugins may be missing");
}
#endif
