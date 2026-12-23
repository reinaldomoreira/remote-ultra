// What e2e-virtual-macos.mjs needs to see of a Mac's screens. That test builds and runs it:
//   state                      the displays and whether the session is locked, as JSON
//   paint <display> <rrggbb>   covers a display with a color until it is killed
//   color display <id> | color window <pid>   the color in the middle of a display, or of a program's largest window
//   disable <display>          disconnects a display until it is killed
#import <AppKit/AppKit.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#include <dlfcn.h>

static int fail(NSString *text) {
  fprintf(stderr, "%s\n", text.UTF8String);
  return 1;
}

static void print_json(id value) {
  NSData *json = [NSJSONSerialization dataWithJSONObject:value options:0 error:nil];
  printf("%.*s\n", (int) json.length, (const char *) json.bytes);
}

static int state(void) {
  CGDirectDisplayID ids[32];
  uint32_t count = 0;
  if (CGGetOnlineDisplayList(32, ids, &count) != kCGErrorSuccess) {
    return fail(@"macOS does not list its displays");
  }
  NSMutableArray *displays = [NSMutableArray array];
  for (uint32_t i = 0; i < count; ++i) {
    CGDisplayModeRef mode = CGDisplayCopyDisplayMode(ids[i]);
    const CGRect bounds = CGDisplayBounds(ids[i]);
    [displays addObject:@{
      @"id": @(ids[i]),
      @"vendor": @(CGDisplayVendorNumber(ids[i])),
      @"model": @(CGDisplayModelNumber(ids[i])),
      @"mm": @(CGDisplayScreenSize(ids[i]).width),
      @"main": @((BOOL) CGDisplayIsMain(ids[i])),
      @"asleep": @((BOOL) CGDisplayIsAsleep(ids[i])),
      @"mirrored": @((BOOL) CGDisplayIsInMirrorSet(ids[i])),
      @"captured": @((BOOL) CGDisplayIsCaptured(ids[i])),
      @"x": @(bounds.origin.x),
      @"y": @(bounds.origin.y),
      @"points": [NSString stringWithFormat:@"%zux%zu", CGDisplayModeGetWidth(mode), CGDisplayModeGetHeight(mode)],
      @"pixels": [NSString stringWithFormat:@"%zux%zu", CGDisplayModeGetPixelWidth(mode), CGDisplayModeGetPixelHeight(mode)],
      @"hz": @(CGDisplayModeGetRefreshRate(mode)),
    }];
    CGDisplayModeRelease(mode);
  }
  NSDictionary *session = CFBridgingRelease(CGSessionCopyCurrentDictionary());
  print_json(@{@"locked": @((BOOL) (!session || [session[@"CGSSessionScreenIsLocked"] boolValue])), @"displays": displays});
  return 0;
}

static int paint(CGDirectDisplayID display, unsigned rgb) {
  [NSApplication sharedApplication];
  [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
  for (NSScreen *screen in NSScreen.screens) {
    if ([screen.deviceDescription[@"NSScreenNumber"] unsignedIntValue] != display) {
      continue;
    }
    NSWindow *window = [[NSWindow alloc] initWithContentRect:screen.frame styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:NO];
    window.backgroundColor = [NSColor colorWithSRGBRed:(rgb >> 16 & 255) / 255.0 green:(rgb >> 8 & 255) / 255.0 blue:(rgb & 255) / 255.0 alpha:1];
    window.level = NSScreenSaverWindowLevel;
    [window orderFrontRegardless];
    [NSApp run];
  }
  return fail(@"no such screen");
}

static int color(BOOL of_window, uint32_t number) {
  [NSApplication sharedApplication];  // a window's filter needs the connection to the window server that this opens
  dispatch_semaphore_t done = dispatch_semaphore_create(0);
  __block CGImageRef image = nil;
  __block NSString *problem = @"not found";
  [SCShareableContent getShareableContentExcludingDesktopWindows:NO onScreenWindowsOnly:NO completionHandler:^(SCShareableContent *content, NSError *error) {
    SCContentFilter *filter = nil;
    CGSize size = CGSizeZero;
    if (error) {
      problem = error.description;
    }
    if (of_window) {
      for (SCWindow *window in content.windows) {
        if (window.owningApplication.processID == (pid_t) number && window.frame.size.width * window.frame.size.height > size.width * size.height) {
          size = window.frame.size;
          filter = [[SCContentFilter alloc] initWithDesktopIndependentWindow:window];
        }
      }
    } else {
      for (SCDisplay *display in content.displays) {
        if (display.displayID == number) {
          size = display.frame.size;
          filter = [[SCContentFilter alloc] initWithDisplay:display excludingWindows:@[]];
        }
      }
    }
    if (!filter) {
      dispatch_semaphore_signal(done);
      return;
    }
    SCStreamConfiguration *configuration = [[SCStreamConfiguration alloc] init];
    configuration.width = size.width;
    configuration.height = size.height;
    configuration.showsCursor = NO;
    [SCScreenshotManager captureImageWithFilter:filter configuration:configuration completionHandler:^(CGImageRef shot, NSError *shot_error) {
      image = CGImageRetain(shot);
      problem = shot_error.description;
      dispatch_semaphore_signal(done);
    }];
  }];
  if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 15 * NSEC_PER_SEC)) != 0) {
    return fail(@"no answer from ScreenCaptureKit");
  }
  if (!image) {
    return fail(problem);
  }
  if (getenv("SHOTS")) {  // TEMPORARY
    NSString *path = [NSString stringWithFormat:@"%s/%lld-%s-%u.png", getenv("SHOTS"), (long long) (NSDate.date.timeIntervalSince1970 * 1000), of_window ? "window" : "display", number];
    [[[[NSBitmapImageRep alloc] initWithCGImage:image] representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:path atomically:YES];
  }
  // The middle fifth, drawn onto a single pixel
  const CGFloat width = CGImageGetWidth(image), height = CGImageGetHeight(image);
  CGImageRef middle = CGImageCreateWithImageInRect(image, CGRectMake(width * 0.4, height * 0.4, width * 0.2, height * 0.2));
  uint8_t pixel[4] = {0};
  CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  CGContextRef context = CGBitmapContextCreate(pixel, 1, 1, 8, 4, space, (CGBitmapInfo) kCGImageAlphaPremultipliedLast);
  CGContextSetInterpolationQuality(context, kCGInterpolationHigh);
  CGContextDrawImage(context, CGRectMake(0, 0, 1, 1), middle);
  print_json(@[@(pixel[0]), @(pixel[1]), @(pixel[2])]);
  return 0;
}

static CGError set_enabled(CGDirectDisplayID display, bool enabled) {
  // Private; what the tools that "disconnect" a display use
  void *library = dlopen("/System/Library/PrivateFrameworks/SkyLight.framework/SkyLight", RTLD_LAZY);
  CGError (*enable)(CGDisplayConfigRef, CGDirectDisplayID, bool) = library ? dlsym(library, "SLSConfigureDisplayEnabled") : NULL;
  if (!enable) {
    return kCGErrorNotImplemented;
  }
  CGDisplayConfigRef config;
  CGError error = CGBeginDisplayConfiguration(&config);
  if (!error) error = enable(config, display, enabled);
  return error ? error : CGCompleteDisplayConfiguration(config, kCGConfigureForAppOnly);
}

static int disable(CGDirectDisplayID display) {
  const CGError error = set_enabled(display, false);
  if (error) {
    return fail([NSString stringWithFormat:@"disconnecting failed: %d", error]);
  }
  // It stays disconnected after this process ends
  signal(SIGTERM, SIG_IGN);
  dispatch_source_t stop = dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, SIGTERM, 0, dispatch_get_main_queue());
  dispatch_source_set_event_handler(stop, ^{
    exit(set_enabled(display, true));
  });
  dispatch_resume(stop);
  CFRunLoopRun();
  return 0;
}

int main(int argc, char *argv[]) {
  @autoreleasepool {
    const NSString *command = argc > 1 ? @(argv[1]) : @"";
    if ([command isEqual:@"state"]) return state();
    if ([command isEqual:@"paint"] && argc == 4) return paint(strtoul(argv[2], NULL, 10), strtoul(argv[3], NULL, 16));
    if ([command isEqual:@"color"] && argc == 4) return color(strcmp(argv[2], "window") == 0, strtoul(argv[3], NULL, 10));
    if ([command isEqual:@"lock"]) {  // TEMPORARY
      void *library = dlopen("/System/Library/PrivateFrameworks/login.framework/Versions/Current/login", RTLD_LAZY);
      int (*lock)(void) = library ? dlsym(library, "SACLockScreenImmediate") : NULL;
      fprintf(stderr, "lock: %p returned %d\n", lock, lock ? lock() : -1);
      sleep(8);
      NSLog(@"session %@", CFBridgingRelease(CGSessionCopyCurrentDictionary()));
      return state();
    }
    if ([command isEqual:@"disable"] && argc == 3) return disable(strtoul(argv[2], NULL, 10));
    return fail(@"unknown command");
  }
}
