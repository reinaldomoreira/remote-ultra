/**
 * @file src/remote_ultra/linux/upright.h
 * @brief Turns the picture of a rotated monitor upright. KMS and wlr capture deliver it as the panel shows it.
 */
#pragma once

// standard includes
#include <array>
#include <memory>

// local includes
#include "src/platform/common.h"

namespace egl {
  class sws_t;
}

namespace remote_ultra::upright {
  /**
   * @brief The place in the captured picture of a point of the upright one: `right * x + down * y + origin`.
   *
   * Both pictures go from 0 to 1 on each axis, from their top left corner.
   */
  struct map_t {
    std::array<int, 2> right;
    std::array<int, 2> down;
    std::array<int, 2> origin;
  };

  /**
   * @brief Get the map for a monitor. Vulkan's rgb2yuv.comp gets its six numbers in this order.
   *
   * @param transform Wayland output transform of the monitor.
   * @return The map from the upright picture to the captured one.
   */
  constexpr map_t map(const int transform) {
    constexpr std::array<map_t, 8> maps {{
      {{1, 0}, {0, 1}, {0, 0}},  // normal
      {{0, -1}, {1, 0}, {0, 1}},  // 90
      {{-1, 0}, {0, -1}, {1, 1}},  // 180
      {{0, 1}, {-1, 0}, {1, 0}},  // 270
      {{-1, 0}, {0, 1}, {1, 0}},  // flipped
      {{0, 1}, {1, 0}, {0, 0}},  // flipped, 90
      {{1, 0}, {0, -1}, {0, 1}},  // flipped, 180
      {{0, -1}, {-1, 0}, {1, 1}},  // flipped, 270
    }};
    return maps[transform & 7];
  }

  struct rect_t {
    int x;
    int y;
    int width;
    int height;
    bool operator==(const rect_t &) const = default;
  };

  /**
   * @brief Find the place of a part of the captured picture in the upright one.
   *
   * @param part Part of the captured picture, such as the cursor.
   * @param width Width of the captured picture.
   * @param height Height of the captured picture.
   * @param transform Wayland output transform of the monitor.
   * @return The same part in the upright picture.
   */
  rect_t place(const rect_t &part, int width, int height, int transform);

  /**
   * @brief Turn a picture with 4 bytes per pixel.
   *
   * @param captured Picture as captured.
   * @param upright Picture to write, with width and height swapped for 90 and 270 degrees.
   * @param transform Wayland output transform of the monitor.
   */
  void turn_pixels(const platf::img_t &captured, platf::img_t &upright, int transform);

  /**
   * @brief The picture as the capture gets it, while the display already has the upright size.
   */
  struct captured_t {
    int width {};
    int height {};
    int transform {};  ///< Wayland output transform of the monitor.
    std::shared_ptr<platf::img_t> sideways {};  ///< Made by canvas().

    /**
     * @brief Get the image to capture into: `img` itself, unless its picture has to be turned.
     *
     * @param img Image for the encoder.
     * @return Image of the captured size. finish() brings it into `img`.
     */
    platf::img_t &canvas(platf::img_t &img);

    void finish(platf::img_t &img) const;

    /**
     * @brief Make an encode device for captured GPU images turn them.
     *
     * @param device Device made for the captured size, or null.
     * @return The same device.
     */
    std::unique_ptr<platf::avcodec_encode_device_t> turned(std::unique_ptr<platf::avcodec_encode_device_t> device) const;
  };

  /**
   * @brief Give a display the size of the upright picture.
   *
   * @param display Display with the size of the captured picture and the transform of its monitor. The transform becomes
   * 0, as input then needs no turn.
   * @return What the capture delivers.
   */
  captured_t turn(platf::display_t &display);

  /**
   * @brief Make a new conversion turn the picture and fit the upright one into the frame.
   *
   * @param sws Conversion made for the captured size. Its GL context must be current.
   * @param transform Wayland output transform of the monitor; 0 changes nothing.
   * @param frame_width Width of the encoder's frame.
   * @param frame_height Height of the encoder's frame.
   * @param is_yuv444 Whether it writes three planes of full size instead of NV12.
   * @return 0 on success.
   */
  int turn(egl::sws_t &sws, int transform, int frame_width, int frame_height, bool is_yuv444);
}  // namespace remote_ultra::upright
