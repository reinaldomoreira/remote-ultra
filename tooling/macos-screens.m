// What e2e-virtual-macos.mjs needs to see of a Mac's screens. That test builds and runs it:
//   state                      the displays and whether the session is locked, as JSON
//   paint <display> <rrggbb>   covers a display with a color until it is killed
//   color display <id> | color window <pid>   the color of a display, or of a client's stream
//   watch <display>            prints the color of a display and whether it is captured and the session locked, over and
//                              over, until it is killed
//   disable <display>          disconnects a display until it is killed
#import <AppKit/AppKit.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#import <QuartzCore/QuartzCore.h>
#include <dlfcn.h>

static int fail(NSString *text) {
  fprintf(stderr, "%s\n", text.UTF8String);
  return 1;
}

static void print_json(id value) {
  NSData *json = [NSJSONSerialization dataWithJSONObject:value options:0 error:nil];
  printf("%.*s\n", (int) json.length, (const char *) json.bytes);
}

static BOOL is_locked(void) {
  NSDictionary *session = CFBridgingRelease(CGSessionCopyCurrentDictionary());
  return !session || [session[@"CGSSessionScreenIsLocked"] boolValue];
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
    if (!mode) {
      continue;  // it went away since
    }
    [displays addObject:@{
      @"id": @(ids[i]),
      @"main": @((BOOL) CGDisplayIsMain(ids[i])),
      @"mirrored": @((BOOL) CGDisplayIsInMirrorSet(ids[i])),
      @"captured": @((BOOL) CGDisplayIsCaptured(ids[i])),
      @"points": [NSString stringWithFormat:@"%zux%zu", CGDisplayModeGetWidth(mode), CGDisplayModeGetHeight(mode)],
      @"pixels": [NSString stringWithFormat:@"%zux%zu", CGDisplayModeGetPixelWidth(mode), CGDisplayModeGetPixelHeight(mode)],
      @"hz": @(CGDisplayModeGetRefreshRate(mode)),
    }];
    CGDisplayModeRelease(mode);
  }
  print_json(@{@"locked": @(is_locked()), @"displays": displays});
  return 0;
}

static NSScreen *screen_of(CGDirectDisplayID display) {
  for (NSScreen *screen in NSScreen.screens) {
    if ([screen.deviceDescription[@"NSScreenNumber"] unsignedIntValue] == display) {
      return screen;
    }
  }
  return nil;
}

static int paint(CGDirectDisplayID display, unsigned rgb) {
  [NSApplication sharedApplication];
  [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
  NSScreen *screen = screen_of(display);
  if (!screen) {
    return fail(@"no such screen");
  }
  NSWindow *window = [[NSWindow alloc] initWithContentRect:screen.frame styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:NO];
  window.backgroundColor = [NSColor colorWithSRGBRed:(rgb >> 16 & 255) / 255.0 green:(rgb >> 8 & 255) / 255.0 blue:(rgb & 255) / 255.0 alpha:1];
  window.level = NSScreenSaverWindowLevel;
  if (getenv("HALF")) {  // TEMPORARY
    window.level = CGShieldingWindowLevel();
    NSRect half = screen.frame; half.origin.x += half.size.width / 2; half.size.width /= 2;
    [window setFrame:half display:YES];
  }
  [window orderFrontRegardless];
  // Screens move and change size as others come and go, and the windows of one that went move to another
  [NSNotificationCenter.defaultCenter addObserverForName:NSApplicationDidChangeScreenParametersNotification object:nil queue:nil usingBlock:^(NSNotification *note) {
    NSScreen *now = screen_of(display);
    if (!now) {
      exit(0);
    }
    NSRect frame = now.frame;
    if (getenv("HALF")) { frame.origin.x += frame.size.width / 2; frame.size.width /= 2; }
    [window setFrame:frame display:YES];
  }];
  [NSApp run];
  return 0;
}

// What to take pictures of, or nil
static SCContentFilter *filter_of(BOOL of_window, uint32_t number, NSString **problem) {
  [NSApplication sharedApplication];  // a window's filter needs the connection to the window server that this opens
  dispatch_semaphore_t done = dispatch_semaphore_create(0);
  __block SCContentFilter *filter = nil;
  __block NSString *why = @"not found";
  // The client titles its stream with the name of the host, and its other window without it
  char host[256] = {0};
  gethostname(host, sizeof(host) - 1);
  NSString *title = @(host);
  [SCShareableContent getShareableContentExcludingDesktopWindows:NO onScreenWindowsOnly:NO completionHandler:^(SCShareableContent *content, NSError *error) {
    if (error) {
      why = error.description;
    }
    CGFloat area = 0;
    for (SCWindow *window in of_window ? content.windows : @[]) {
      if (window.owningApplication.processID == (pid_t) number && [window.title containsString:title] && window.frame.size.width * window.frame.size.height > area) {
        area = window.frame.size.width * window.frame.size.height;
        filter = [[SCContentFilter alloc] initWithDesktopIndependentWindow:window];
      }
    }
    for (SCDisplay *display in of_window ? @[] : content.displays) {
      if (display.displayID == number) {
        filter = [[SCContentFilter alloc] initWithDisplay:display excludingWindows:@[]];
      }
    }
    dispatch_semaphore_signal(done);
  }];
  if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 15 * NSEC_PER_SEC)) != 0) {
    why = @"no answer from ScreenCaptureKit";
  }
  *problem = why;
  return filter;
}

static CGFloat region = 0.4;  // TEMPORARY
// The color now, or nil
static NSArray *color_of(SCContentFilter *filter, NSString **problem) {
  dispatch_semaphore_t done = dispatch_semaphore_create(0);
  __block CGImageRef image = nil;
  __block NSString *why = @"no answer from ScreenCaptureKit";
  SCStreamConfiguration *configuration = [[SCStreamConfiguration alloc] init];
  configuration.width = 640;
  configuration.height = 360;
  configuration.showsCursor = NO;
  configuration.preservesAspectRatio = NO;
  [SCScreenshotManager captureImageWithFilter:filter configuration:configuration completionHandler:^(CGImageRef shot, NSError *error) {
    image = CGImageRetain(shot);
    why = error.description;
    dispatch_semaphore_signal(done);
  }];
  if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 15 * NSEC_PER_SEC)) != 0 || !image) {
    *problem = why;
    return nil;
  }
  // A part below the middle, where dialogs don't reach, drawn onto a single pixel
  const CGFloat width = CGImageGetWidth(image), height = CGImageGetHeight(image);
  CGImageRef part = CGImageCreateWithImageInRect(image, CGRectMake(width * region, height * 0.7, width * 0.2, height * 0.2));
  uint8_t pixel[4] = {0};
  CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  CGContextRef context = CGBitmapContextCreate(pixel, 1, 1, 8, 4, space, (CGBitmapInfo) kCGImageAlphaPremultipliedLast);
  CGContextSetInterpolationQuality(context, kCGInterpolationHigh);
  CGContextDrawImage(context, CGRectMake(0, 0, 1, 1), part);
  CGContextRelease(context);
  CGColorSpaceRelease(space);
  CGImageRelease(part);
  CGImageRelease(image);
  return @[@(pixel[0]), @(pixel[1]), @(pixel[2])];
}

static int color(BOOL of_window, uint32_t number) {
  NSString *problem = nil;
  SCContentFilter *filter = filter_of(of_window, number, &problem);
  NSArray *found = filter ? color_of(filter, &problem) : nil;
  if (!found) {
    return fail(problem);
  }
  print_json(found);
  return 0;
}

static int watch(CGDirectDisplayID display) {
  NSString *problem = nil;
  SCContentFilter *filter = filter_of(NO, display, &problem);
  if (!filter) {
    return fail(problem);
  }
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), ^{
    for (;;) {
      @autoreleasepool {
        // Asked in this order, `captured` and `locked` both false mean that the picture is from in between
        const BOOL captured = CGDisplayIsCaptured(display);
        NSString *ignored = nil;  // a picture can fail while the screens change
        NSArray *shown = color_of(filter, &ignored);
        if (shown) {
          NSMutableArray *over = [NSMutableArray array];
          for (NSDictionary *w in CFBridgingRelease(CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly, kCGNullWindowID))) {
            if ([w[(id) kCGWindowLayer] intValue] > 900) {
              NSDictionary *b = w[(id) kCGWindowBounds];
              [over addObject:[NSString stringWithFormat:@"%@:%@@%@,%@ %@x%@ a%@", w[(id) kCGWindowOwnerName], w[(id) kCGWindowLayer], b[@"X"], b[@"Y"], b[@"Width"], b[@"Height"], w[(id) kCGWindowAlpha]]];
            }
          }
          print_json(@{@"captured": @(captured), @"shown": shown, @"locked": @(is_locked()), @"region": @(region), @"t": @((long) (CACurrentMediaTime() * 1000) % 1000000), @"over": over});
          region = region < 0.5 ? 0.7 : 0.2;
          fflush(stdout);
        }
      }
    }
  });
  [NSApp run];  // the state of the displays only changes for a program that serves events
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
    if ([command isEqual:@"watch"] && argc == 3) return watch(strtoul(argv[2], NULL, 10));
    if ([command isEqual:@"disable"] && argc == 3) return disable(strtoul(argv[2], NULL, 10));
    return fail(@"unknown command");
  }
}
