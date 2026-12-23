// What e2e-virtual-macos.mjs needs to see of a Mac's screens. That test builds and runs it:
//   state                      the displays and whether the session is locked, as JSON
//   paint <display> <rrggbb>   covers a display with a color until it is killed
//   color display <id> | color window <pid>   the color of a display, or of a client's stream
//   watch <display>            prints the color of a display each time a frame changes it, until it is killed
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
  // The client titles its stream with the name of the host, and its other window without it
  char host[256] = {0};
  gethostname(host, sizeof(host) - 1);
  NSString *title = @(host);
  [SCShareableContent getShareableContentExcludingDesktopWindows:NO onScreenWindowsOnly:NO completionHandler:^(SCShareableContent *content, NSError *error) {
    SCContentFilter *filter = nil;
    CGSize size = CGSizeZero;
    if (error) {
      problem = error.description;
    }
    if (of_window) {
      for (SCWindow *window in content.windows) {
        if (window.owningApplication.processID == (pid_t) number && [window.title containsString:title] && window.frame.size.width * window.frame.size.height > size.width * size.height) {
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
  // A part below the middle, where dialogs don't reach, drawn onto a single pixel
  const CGFloat width = CGImageGetWidth(image), height = CGImageGetHeight(image);
  CGImageRef middle = CGImageCreateWithImageInRect(image, CGRectMake(width * 0.4, height * 0.7, width * 0.2, height * 0.2));
  uint8_t pixel[4] = {0};
  CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  CGContextRef context = CGBitmapContextCreate(pixel, 1, 1, 8, 4, space, (CGBitmapInfo) kCGImageAlphaPremultipliedLast);
  CGContextSetInterpolationQuality(context, kCGInterpolationHigh);
  CGContextDrawImage(context, CGRectMake(0, 0, 1, 1), middle);
  print_json(@[@(pixel[0]), @(pixel[1]), @(pixel[2])]);
  return 0;
}

@interface Watcher: NSObject <SCStreamOutput, SCStreamDelegate>
@property uint32_t last;
@end

@implementation Watcher
- (void) stream:(SCStream *) stream didOutputSampleBuffer:(CMSampleBufferRef) sample ofType:(SCStreamOutputType) type {
  CVPixelBufferRef frame = CMSampleBufferGetImageBuffer(sample);
  if (!frame) {
    return;  // nothing changed
  }
  CVPixelBufferLockBaseAddress(frame, kCVPixelBufferLock_ReadOnly);
  const uint8_t *row = (const uint8_t *) CVPixelBufferGetBaseAddress(frame) + CVPixelBufferGetHeight(frame) * 4 / 5 * CVPixelBufferGetBytesPerRow(frame);
  const uint32_t bgra = ((const uint32_t *) row)[CVPixelBufferGetWidth(frame) / 2] | 0xFF000000;
  CVPixelBufferUnlockBaseAddress(frame, kCVPixelBufferLock_ReadOnly);
  if (bgra != self.last) {
    self.last = bgra;
    print_json(@[@(bgra >> 16 & 255), @(bgra >> 8 & 255), @(bgra & 255)]);
    fflush(stdout);
  }
}

- (void) stream:(SCStream *) stream didStopWithError:(NSError *) error {
  exit(fail(error.description));
}
@end

static int watch(CGDirectDisplayID number) {
  [NSApplication sharedApplication];
  static Watcher *watcher;  // the stream doesn't keep it
  static SCStream *stream;
  watcher = [[Watcher alloc] init];
  [SCShareableContent getShareableContentExcludingDesktopWindows:NO onScreenWindowsOnly:NO completionHandler:^(SCShareableContent *content, NSError *error) {
    for (SCDisplay *display in content.displays) {
      if (display.displayID != number) {
        continue;
      }
      SCStreamConfiguration *configuration = [[SCStreamConfiguration alloc] init];
      configuration.width = 320;
      configuration.height = 180;
      configuration.pixelFormat = kCVPixelFormatType_32BGRA;
      configuration.colorSpaceName = kCGColorSpaceSRGB;
      configuration.minimumFrameInterval = CMTimeMake(1, 60);
      stream = [[SCStream alloc] initWithFilter:[[SCContentFilter alloc] initWithDisplay:display excludingWindows:@[]] configuration:configuration delegate:watcher];
      [stream addStreamOutput:watcher type:SCStreamOutputTypeScreen sampleHandlerQueue:dispatch_get_main_queue() error:nil];
      [stream startCaptureWithCompletionHandler:^(NSError *start_error) {
        if (start_error) {
          exit(fail(start_error.description));
        }
      }];
      return;
    }
    exit(fail(error ? error.description : @"no such display"));
  }];
  [NSApp run];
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
