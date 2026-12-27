/**
 * @file src/remote_ultra/linux/upright.cpp
 * @brief Turns the picture of a rotated monitor upright.
 */
// this include
#include "upright.h"

// standard includes
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

// local includes
#include "src/file_handler.h"
#include "src/logging.h"
#include "src/platform/linux/graphics.h"

#ifndef SUNSHINE_SHADERS_DIR  // as in graphics.cpp
  #define SUNSHINE_SHADERS_DIR SUNSHINE_ASSETS_DIR "/shaders/opengl"
#endif

namespace remote_ultra::upright {
  namespace {
    struct image_t: platf::img_t {
      image_t(const int image_width, const int image_height):
          pixels(static_cast<std::size_t>(image_width) * image_height * 4) {
        data = pixels.data();
        width = image_width;
        height = image_height;
        pixel_pitch = 4;
        row_pitch = image_width * 4;
      }

      std::vector<std::uint8_t> pixels;
    };
  }  // namespace

  rect_t place(const rect_t &part, const int width, const int height, const int transform) {
    const auto [right, down, origin] = map(transform);
    const auto upright = [&](const int x, const int y) {
      const int from_x = x - origin[0] * width;
      const int from_y = y - origin[1] * height;
      return std::pair {right[0] * from_x + right[1] * from_y, down[0] * from_x + down[1] * from_y};
    };
    const auto [x1, y1] = upright(part.x, part.y);
    const auto [x2, y2] = upright(part.x + part.width, part.y + part.height);
    return {std::min(x1, x2), std::min(y1, y2), std::abs(x2 - x1), std::abs(y2 - y1)};
  }

  void turn_pixels(const platf::img_t &captured, platf::img_t &upright, const int transform) {
    const auto [right, down, origin] = map(transform);
    const std::ptrdiff_t row = captured.row_pitch / 4;
    const std::ptrdiff_t step_right = right[0] + right[1] * row;
    const std::ptrdiff_t step_down = down[0] + down[1] * row;
    const auto *const first = reinterpret_cast<const std::uint32_t *>(captured.data) + origin[0] * (captured.width - 1) + origin[1] * (captured.height - 1) * row;

    // Copies: the compiler has to assume that writing pixels changes the picture's own fields, and reads them again for each
    const int width = upright.width;
    const int height = upright.height;
    // In blocks: a row of the one picture is a column of the other, which would miss the cache at every pixel.
    // This size was the fastest at 4K in both directions
    constexpr int block = 128;
    for (int top = 0; top < height; top += block) {
      for (int left = 0; left < width; left += block) {
        for (int y = top; y < std::min(top + block, height); ++y) {
          auto *const to = reinterpret_cast<std::uint32_t *>(upright.data + static_cast<std::ptrdiff_t>(y) * upright.row_pitch);
          for (int x = left; x < std::min(left + block, width); ++x) {
            to[x] = first[x * step_right + y * step_down];
          }
        }
      }
    }
  }

  platf::img_t &captured_t::canvas(platf::img_t &img) {
    if (!transform) {
      return img;
    }
    if (!sideways) {
      sideways = std::make_shared<image_t>(width, height);
    }
    return *sideways;
  }

  void captured_t::finish(platf::img_t &img) const {
    if (transform) {
      turn_pixels(*sideways, img, transform);
    }
  }

  std::unique_ptr<platf::avcodec_encode_device_t> captured_t::turned(std::unique_ptr<platf::avcodec_encode_device_t> device) const {
    if (device) {
      device->transform = transform;
    }
    return device;
  }

  captured_t turn(platf::display_t &display) {
    captured_t captured {.width = display.width, .height = display.height, .transform = std::exchange(display.transform, 0)};
    if (captured.transform % 2) {
      std::swap(display.width, display.height);
    }
    return captured;
  }

  int turn(egl::sws_t &sws, const int transform, const int frame_width, const int frame_height, const bool is_yuv444) {
    if (!transform) {
      return 0;
    }

    const auto compile = [](const std::string &name, const GLenum type) {
      auto shader = gl::shader_t::compile(file_handler::read_file((SUNSHINE_SHADERS_DIR "/" + name).c_str()), type);
      if (shader.has_right()) {
        BOOST_LOG(error) << name << ": " << shader.right();
      }
      return shader;
    };
    const auto vertex = compile("Upright.vert", GL_VERTEX_SHADER);
    if (vertex.has_right()) {
      return -1;
    }

    const auto [captured_width, captured_height] = std::pair {static_cast<float>(sws.in_width), static_cast<float>(sws.in_height)};
    const float width = transform % 2 ? captured_height : captured_width;
    const float height = transform % 2 ? captured_width : captured_height;
    const float scale = std::min(frame_width / width, frame_height / height);
    sws.out_width = static_cast<int>(width * scale);
    sws.out_height = static_cast<int>(height * scale);
    sws.offsetX = (frame_width - sws.out_width) / 2;
    sws.offsetY = (frame_height - sws.out_height) / 2;

    const auto [right, down, origin] = map(transform);
    const std::array<GLfloat, 6> uniform {
      static_cast<float>(right[0]),
      static_cast<float>(right[1]),
      static_cast<float>(down[0]),
      static_cast<float>(down[1]),
      static_cast<float>(origin[0]),
      static_cast<float>(origin[1]),
    };

    // The last program draws the cursor into the captured picture, which is turned afterwards
    const auto planes = is_yuv444 ? std::vector<const char *> {"ConvertY.frag", "ConvertU.frag", "ConvertV.frag"} : std::vector<const char *> {"ConvertY.frag", "UprightUV.frag"};
    for (std::size_t i = 0; i < planes.size(); ++i) {
      const auto fragment = compile(planes[i], GL_FRAGMENT_SHADER);
      if (fragment.has_right()) {
        return -1;
      }
      auto program = gl::program_t::link(vertex.left(), fragment.left());
      if (program.has_right()) {
        BOOST_LOG(error) << "GL linker (" << planes[i] << "): " << program.right();
        return -1;
      }
      sws.program[i] = std::move(program.left());
      sws.program[i].bind(sws.color_matrix);
      gl::ctx.Uniform2fv(gl::ctx.GetUniformLocation(sws.program[i].handle(), "turn"), 3, uniform.data());
      gl::ctx.Uniform1f(gl::ctx.GetUniformLocation(sws.program[i].handle(), "width_i"), 1.0F / sws.out_width);
    }
    return 0;
  }
}  // namespace remote_ultra::upright
