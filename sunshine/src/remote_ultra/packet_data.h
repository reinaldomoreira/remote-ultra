/**
 * @file src/remote_ultra/packet_data.h
 * @brief Lets an encoded packet outlive its encoder.
 */
#pragma once

// standard includes
#include <algorithm>

// lib includes
extern "C" {
#include <libavcodec/avcodec.h>
}

namespace remote_ultra {
  /**
   * @brief Move the packet's data to a buffer that belongs to nothing else, and free the old one.
   *
   * av_packet_make_writable() doesn't: it keeps a buffer with a single owner.
   *
   * @param packet Packet to change.
   * @return 0, or FFmpeg's error, with the packet unchanged.
   */
  inline int own_packet_data(AVPacket &packet) {
    auto *buffer = av_buffer_allocz(packet.size + AV_INPUT_BUFFER_PADDING_SIZE);
    if (!buffer) {
      return AVERROR(ENOMEM);
    }
    std::copy_n(packet.data, packet.size, buffer->data);
    av_buffer_unref(&packet.buf);
    packet.buf = buffer;
    packet.data = buffer->data;
    return 0;
  }
}  // namespace remote_ultra
