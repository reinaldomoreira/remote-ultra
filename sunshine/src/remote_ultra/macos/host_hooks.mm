/**
 * @file src/remote_ultra/macos/host_hooks.mm
 * @brief What virtual monitors need from the rest of the macOS host.
 *
 * Adapted from https://github.com/dave-atx/sunshine-macos-gamepads/commit/8c81cf0d (GPL-3.0).
 */
// standard includes
#include <chrono>
#include <future>

// platform includes
#import <AppKit/AppKit.h>

// local includes
#include "src/remote_ultra/macos/host_hooks.h"

namespace remote_ultra::virtual_display {
  std::atomic_bool removal_pending {false};

  void run_main_event_loop(std::shared_ptr<safe::event_t<bool>> shutdown_event) {
    @autoreleasepool {
      // Display changes only reach a running NSApplication; a bare CFRunLoop isn't enough.
      [NSApplication sharedApplication];
      [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
      [NSTimer scheduledTimerWithTimeInterval:0.5
                                      repeats:YES
                                        block:^(NSTimer *timer) {
                                          if (!shutdown_event->peek()) {
                                            return;
                                          }
                                          [timer invalidate];
                                          [NSApp stop:nil];
                                          // stop: takes effect after the next event.
                                          [NSApp postEvent:[NSEvent otherEventWithType:NSEventTypeApplicationDefined location:NSZeroPoint modifierFlags:0 timestamp:0 windowNumber:0 context:nil subtype:0 data1:0 data2:0] atStart:YES];
                                        }];
      [NSApp run];
    }
  }

  void serve_events_during(const std::function<void()> &task) {
    const auto done = std::async(std::launch::async, task);
    // Usually there is nothing to remove, and a Mac without a session at its screen has no NSApplication to offer.
    if (done.wait_for(std::chrono::milliseconds {100}) == std::future_status::ready) {
      return;
    }
    while (done.wait_for(std::chrono::seconds {0}) != std::future_status::ready) {
      @autoreleasepool {
        NSEvent *event = [[NSApplication sharedApplication] nextEventMatchingMask:NSEventMaskAny untilDate:[NSDate dateWithTimeIntervalSinceNow:0.05] inMode:NSDefaultRunLoopMode dequeue:YES];
        if (event) {
          [NSApp sendEvent:event];
        }
      }
    }
  }
}  // namespace remote_ultra::virtual_display
