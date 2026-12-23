/**
 * @file src/remote_ultra/macos/keys.mm
 * @brief Posts the keys that libvirtualhid has no macOS key code for.
 */
// platform includes
#include <ApplicationServices/ApplicationServices.h>
#include <Carbon/Carbon.h>

// local includes
#include "src/logging.h"
#include "src/remote_ultra/keys.h"

namespace remote_ultra::keys {
  void post(std::uint16_t macos_key, bool release, std::uint64_t modifiers) {
    // Same kind of source and tap as libvirtualhid's keyboard
    static const CGEventSourceRef source = CGEventSourceCreate(kCGEventSourceStatePrivate);
    const CGEventRef event = CGEventCreateKeyboardEvent(source, macos_key, !release);
    if (!event) {
      BOOST_LOG(warning) << "Couldn't create a macOS keyboard event";
      return;
    }

    CGEventFlags flags = modifiers;
    if (macos_key == kVK_JIS_KeypadComma) {
      flags |= kCGEventFlagMaskNumericPad;
    }
    CGEventSetFlags(event, flags);
    CGEventPost(kCGSessionEventTap, event);
    CFRelease(event);
  }
}  // namespace remote_ultra::keys
