/**
 * @file tests/unit/remote_ultra/test_upright.cpp
 * @brief Test src/remote_ultra/linux/upright.*.
 */
#ifdef __linux__

  // test includes
  #include "../../tests_common.h"

  // standard includes
  #include <algorithm>
  #include <array>
  #include <atomic>
  #include <cstdint>
  #include <cstdlib>
  #include <memory>
  #include <optional>
  #include <string>
  #include <utility>
  #include <vector>

  // local includes
  #include <src/platform/linux/graphics.h>
  #include <src/remote_ultra/linux/upright.h>
  #include <src/video_colorspace.h>

using namespace remote_ultra;

namespace {
  struct picture_t: platf::img_t {
    // `padding`: pixels after each row
    picture_t(const int picture_width, const int picture_height, const int padding = 0):
        pixels((picture_width + padding) * picture_height) {
      data = reinterpret_cast<std::uint8_t *>(pixels.data());
      width = picture_width;
      height = picture_height;
      pixel_pitch = 4;
      row_pitch = (picture_width + padding) * 4;
    }

    std::uint32_t &at(const int x, const int y) {
      return pixels[y * (row_pitch / 4) + x];
    }

    std::vector<std::uint32_t> pixels;
  };

  class sized_display_t: public platf::display_t {
  public:
    platf::capture_e capture(const push_captured_image_cb_t &, const pull_free_image_cb_t &, const std::atomic<bool> *) override {
      return platf::capture_e::capture_error;
    }

    std::shared_ptr<platf::img_t> alloc_img() override {
      return nullptr;
    }

    int dummy_img(platf::img_t *) override {
      return 0;
    }
  };
}  // namespace

TEST(UprightTests, TurnsThePixelsForEachTransform) {
  // The panel shows 1 2 3 above 4 5 6
  const std::array<std::vector<std::uint32_t>, 8> expected {{
    {1, 2, 3, 4, 5, 6},
    {4, 1, 5, 2, 6, 3},
    {6, 5, 4, 3, 2, 1},
    {3, 6, 2, 5, 1, 4},
    {3, 2, 1, 6, 5, 4},
    {1, 4, 2, 5, 3, 6},
    {4, 5, 6, 1, 2, 3},
    {6, 3, 5, 2, 4, 1},
  }};
  for (int transform = 0; transform < 8; ++transform) {
    picture_t captured {3, 2, 1};
    for (int i = 0; i < 6; ++i) {
      captured.at(i % 3, i / 3) = i + 1;
    }
    picture_t turned {transform % 2 ? 2 : 3, transform % 2 ? 3 : 2, 2};
    upright::turn_pixels(captured, turned, transform);
    std::vector<std::uint32_t> pixels;
    for (int i = 0; i < 6; ++i) {
      pixels.push_back(turned.at(i % turned.width, i / turned.width));
    }
    EXPECT_EQ(pixels, expected[transform]) << "transform " << transform;
  }
}

TEST(UprightTests, GivesAPictureLargerThanABlockBackAfterFourTurns) {
  for (int transform = 1; transform < 8; ++transform) {
    picture_t picture {300, 130};
    for (std::size_t i = 0; i < picture.pixels.size(); ++i) {
      picture.pixels[i] = i;
    }
    const auto original = picture.pixels;
    for (int turn = 0; turn < 2; ++turn) {
      picture_t turned {transform % 2 ? 130 : 300, transform % 2 ? 300 : 130};
      upright::turn_pixels(picture, turned, transform);
      upright::turn_pixels(turned, picture, transform);
    }
    EXPECT_EQ(picture.pixels, original) << "transform " << transform;
  }
}

TEST(UprightTests, PlacesAPartWhereItsPixelsGo) {
  constexpr upright::rect_t part {5, 20, 7, 3};
  for (int transform = 0; transform < 8; ++transform) {
    picture_t captured {40, 30};
    for (int y = part.y; y < part.y + part.height; ++y) {
      for (int x = part.x; x < part.x + part.width; ++x) {
        captured.at(x, y) = 1;
      }
    }
    picture_t turned {transform % 2 ? 30 : 40, transform % 2 ? 40 : 30};
    upright::turn_pixels(captured, turned, transform);
    int left = turned.width;
    int top = turned.height;
    int right = 0;
    int bottom = 0;
    for (int y = 0; y < turned.height; ++y) {
      for (int x = 0; x < turned.width; ++x) {
        if (turned.at(x, y)) {
          left = std::min(left, x);
          top = std::min(top, y);
          right = std::max(right, x + 1);
          bottom = std::max(bottom, y + 1);
        }
      }
    }
    const upright::rect_t found {left, top, right - left, bottom - top};
    EXPECT_EQ(upright::place(part, 40, 30, transform), found) << "transform " << transform;
  }
}

TEST(UprightTests, GivesTheDisplayTheUprightSizeAndLeavesNoTurnForInput) {
  for (int transform = 0; transform < 8; ++transform) {
    sized_display_t display;
    display.width = 1920;
    display.height = 1080;
    display.transform = transform;
    const auto captured = upright::turn(display);
    EXPECT_EQ(captured.width, 1920);
    EXPECT_EQ(captured.height, 1080);
    EXPECT_EQ(captured.transform, transform);
    EXPECT_EQ(display.width, transform % 2 ? 1080 : 1920);
    EXPECT_EQ(display.height, transform % 2 ? 1920 : 1080);
    EXPECT_EQ(display.transform, 0);
  }
}

TEST(UprightTests, CapturesAnUnrotatedMonitorStraightIntoTheImage) {
  picture_t image {3, 2};
  upright::captured_t captured {.width = 3, .height = 2};
  EXPECT_EQ(&captured.canvas(image), &image);
}

// The conversion for hardware encoders, on any OpenGL there is, such as Mesa's on the processor
class UprightConversionTest: public ::testing::Test {
protected:
  void SetUp() override {
    if (!open_display()) {
      if (std::getenv("CI")) {
        FAIL() << "CI has to have Mesa's EGL";
      }
      GTEST_SKIP() << "no EGL display without a screen";
    }
    constexpr std::array config_attributes {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_NONE};
    constexpr std::array context_attributes {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    EGLConfig config {};
    int count = 0;
    ASSERT_TRUE(eglChooseConfig(display.get(), config_attributes.data(), &config, 1, &count));
    ASSERT_TRUE(eglBindAPI(EGL_OPENGL_API));
    const auto raw = eglCreateContext(display.get(), config, EGL_NO_CONTEXT, context_attributes.data());
    ASSERT_NE(raw, EGL_NO_CONTEXT);
    context.emplace(display.get(), raw);
    ASSERT_TRUE(eglMakeCurrent(display.get(), EGL_NO_SURFACE, EGL_NO_SURFACE, raw));
    ASSERT_TRUE(gladLoadGLContext(&gl::ctx, eglGetProcAddress));
    gl::ctx.PixelStorei(GL_PACK_ALIGNMENT, 1);
  }

  bool open_display() {
    if (!gladLoaderLoadEGL(nullptr) || !eglGetPlatformDisplayEXT) {
      return false;
    }
    constexpr EGLenum surfaceless = 0x31DD;  // EGL_PLATFORM_SURFACELESS_MESA: needs neither a screen nor a GPU
    display = egl::display_t {eglGetPlatformDisplayEXT(surfaceless, nullptr, nullptr)};
    return display && eglInitialize(display.get(), nullptr, nullptr) && gladLoaderLoadEGL(display.get());
  }

  static std::vector<std::uint8_t> read(const GLuint texture, const GLenum format, const std::size_t size) {
    std::vector<std::uint8_t> bytes(size);
    gl::ctx.BindTexture(GL_TEXTURE_2D, texture);
    gl::ctx.GetTexImage(GL_TEXTURE_2D, 0, format, GL_UNSIGNED_BYTE, bytes.data());
    return bytes;
  }

  // The planes of the encoder's frame, one after the other
  static std::vector<std::uint8_t> convert(picture_t &picture, const int transform, const int width, const int height, const bool is_yuv444) {
    const auto format = is_yuv444 ? AV_PIX_FMT_YUV444P : AV_PIX_FMT_NV12;
    auto sws = egl::sws_t::make(picture.width, picture.height, width, height, format, is_yuv444);
    if (!sws || upright::turn(*sws, transform, width, height, is_yuv444)) {
      return {};
    }
    sws->apply_colorspace({video::colorspace_e::rec709, false, 8}, is_yuv444);
    sws->load_ram(picture);

    std::vector<std::uint8_t> planes;
    const auto add = [&](const GLuint texture, const GLenum plane_format, const std::size_t size) {
      const auto bytes = read(texture, plane_format, size);
      planes.insert(planes.end(), bytes.begin(), bytes.end());
    };
    if (is_yuv444) {
      auto target = egl::create_yuv444_target(width, height, format, {});
      sws->convert_yuv444((*target)->buf);
      for (int plane = 0; plane < 3; ++plane) {
        add((*target)->tex[plane], GL_RED, width * height);
      }
    } else {
      auto target = egl::create_nv12_target(width, height, format, {});
      sws->convert_nv12((*target)->buf);
      add((*target)->tex[0], GL_RED, width * height);
      add((*target)->tex[1], GL_RG, width * height / 2);
    }
    return planes;
  }

  // Turning on the GPU gives what the usual conversion makes of a picture that is upright already
  static void expect_upright(const int frame_width, const int frame_height, const bool is_yuv444) {
    for (int transform = 1; transform < 8; ++transform) {
      picture_t captured {64, 32};
      for (int y = 0; y < captured.height; ++y) {
        for (int x = 0; x < captured.width; ++x) {
          captured.at(x, y) = 0xFF000000U | (x * 4) << 16 | (y * 8) << 8 | (255 - x * 2 - y * 4);
        }
      }
      picture_t turned {transform % 2 ? 32 : 64, transform % 2 ? 64 : 32};
      upright::turn_pixels(captured, turned, transform);
      const int width = transform % 2 ? frame_height : frame_width;
      const int height = transform % 2 ? frame_width : frame_height;

      const auto expected = convert(turned, 0, width, height, is_yuv444);
      const auto found = convert(captured, transform, width, height, is_yuv444);
      ASSERT_FALSE(expected.empty());
      ASSERT_EQ(found.size(), expected.size());
      int worst = 0;
      for (std::size_t i = 0; i < found.size(); ++i) {
        worst = std::max(worst, std::abs(found[i] - expected[i]));
      }
      EXPECT_LE(worst, 1) << "transform " << transform;
    }
  }

  egl::display_t display;
  std::optional<egl::ctx_t> context;
};

TEST_F(UprightConversionTest, TurnsNv12) {
  expect_upright(64, 32, false);
}

TEST_F(UprightConversionTest, CentersThePictureInAFrameOfAnotherShape) {
  expect_upright(96, 32, false);
}

TEST_F(UprightConversionTest, TurnsYuv444) {
  expect_upright(64, 32, true);
}

#endif
