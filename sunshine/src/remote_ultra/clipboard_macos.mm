/**
 * @file src/remote_ultra/clipboard_macos.mm
 * @brief macOS clipboard details that Qt does not expose.
 */
// platform includes
#import <AppKit/AppKit.h>

// local includes
#include "clipboard_desktop.h"

namespace remote_ultra::clipboard {
  long pasteboard_change_count() {
    return NSPasteboard.generalPasteboard.changeCount;
  }

  bool pasteboard_is_sensitive() {
    // Conventions of http://nspasteboard.org
    NSArray<NSPasteboardType> *types = NSPasteboard.generalPasteboard.types;
    return [types containsObject:@"org.nspasteboard.ConcealedType"] || [types containsObject:@"org.nspasteboard.TransientType"];
  }
}  // namespace remote_ultra::clipboard
