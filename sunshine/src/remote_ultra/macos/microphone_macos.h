/**
 * @file src/remote_ultra/macos/microphone_macos.h
 * @brief What the client's microphone needs from the host's sound capture on macOS.
 */
#pragma once

// platform includes
#import <Foundation/Foundation.h>

namespace remote_ultra::microphone {
  /**
   * @brief List what the capture of the host's sound must leave out and not mute: the microphone we play ourselves.
   *
   * @return Core Audio object of this process, or an empty list if it has none. Autoreleased.
   */
  NSArray *own_audio_process();
}  // namespace remote_ultra::microphone
