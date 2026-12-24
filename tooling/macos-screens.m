// What e2e-virtual-macos.mjs and e2e-windows-macos.mjs need to see of a Mac's screens. The first one builds and runs it:
//   state                      the displays and whether the session is locked, as JSON
//   paint <display> <rrggbb>   covers a display with a color until it is killed
//   color display <id> | color window <pid>   the color of a display, or of a client's stream
//   watch <display>            prints the color of a display and whether it is captured and the session locked, over and
//                              over, until it is killed
//   disable <display>          disconnects a display until it is killed
//   display <width> <height>   adds a virtual display to the right of the main one until it is killed
//   resize <display> <width> <height>   gives a display another size, which stays
//   windows                    the windows of apps, front to back, and the process id of the app in front, as JSON
//   place <pid> <x> <y> <width> <height>   moves the window of a program
//   front <pid>                brings a program to the front, as its icon in the Dock does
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

// Private; what the apps that add a display use
@interface CGVirtualDisplayMode : NSObject
- (instancetype)initWithWidth:(uint32_t)width height:(uint32_t)height refreshRate:(double)rate;
@end
@interface CGVirtualDisplaySettings : NSObject
@property(nonatomic) uint32_t hiDPI;
@property(retain, nonatomic) NSArray *modes;
@end
@interface CGVirtualDisplayDescriptor : NSObject
@property(retain, nonatomic) dispatch_queue_t queue;
@property(retain, nonatomic) NSString *name;
@property(nonatomic) uint32_t maxPixelsWide, maxPixelsHigh, vendorID, productID, serialNum;
@property(nonatomic) CGSize sizeInMillimeters;
@end
@interface CGVirtualDisplay : NSObject
@property(readonly, nonatomic) CGDirectDisplayID displayID;
- (instancetype)initWithDescriptor:(CGVirtualDisplayDescriptor *)descriptor;
- (BOOL)applySettings:(CGVirtualDisplaySettings *)settings;
@end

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
    const CGRect bounds = CGDisplayBounds(ids[i]);
    [displays addObject:@{
      @"id": @(ids[i]),
      @"x": @(bounds.origin.x),
      @"y": @(bounds.origin.y),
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
  [window orderFrontRegardless];
  // Screens move and change size as others come and go, and the windows of one that went move to another
  [NSNotificationCenter.defaultCenter addObserverForName:NSApplicationDidChangeScreenParametersNotification object:nil queue:nil usingBlock:^(NSNotification *note) {
    NSScreen *now = screen_of(display);
    if (!now) {
      exit(0);
    }
    [window setFrame:now.frame display:YES];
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
  host[64] = 0;  // the client shows no more of a name, and those of GitHub's Macs are longer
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
  CGImageRef part = CGImageCreateWithImageInRect(image, CGRectMake(width * 0.4, height * 0.7, width * 0.2, height * 0.2));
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
          print_json(@{@"captured": @(captured), @"shown": shown, @"locked": @(is_locked())});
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

static int display(uint32_t width, uint32_t height) {
  // Not linked: the names are missing from the SDK
  CGVirtualDisplayDescriptor *descriptor = [[NSClassFromString(@"CGVirtualDisplayDescriptor") alloc] init];
  descriptor.queue = dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0);
  descriptor.name = @"Second";
  descriptor.maxPixelsWide = width;
  descriptor.maxPixelsHigh = height;
  descriptor.sizeInMillimeters = CGSizeMake(width / 4.0, height / 4.0);
  descriptor.vendorID = descriptor.productID = descriptor.serialNum = 0x7265;
  CGVirtualDisplaySettings *settings = [[NSClassFromString(@"CGVirtualDisplaySettings") alloc] init];
  settings.modes = @[[[NSClassFromString(@"CGVirtualDisplayMode") alloc] initWithWidth:width height:height refreshRate:60]];
  __attribute__((objc_precise_lifetime)) CGVirtualDisplay *added = [[NSClassFromString(@"CGVirtualDisplay") alloc] initWithDescriptor:descriptor];
  if (![added applySettings:settings]) {
    return fail(@"macOS adds no display");
  }
  CGDisplayConfigRef config;
  CGError error = CGBeginDisplayConfiguration(&config);
  if (!error) error = CGConfigureDisplayOrigin(config, added.displayID, CGDisplayBounds(CGMainDisplayID()).size.width, 0);
  if (!error) error = CGCompleteDisplayConfiguration(config, kCGConfigureForSession);
  if (error) {
    return fail([NSString stringWithFormat:@"placing the display failed: %d", error]);
  }
  CFRunLoopRun();
  return 0;
}

static int resize(CGDirectDisplayID display, size_t width, size_t height) {
  NSArray *modes = CFBridgingRelease(CGDisplayCopyAllDisplayModes(display, NULL));
  for (id mode in modes) {
    if (CGDisplayModeGetWidth((__bridge CGDisplayModeRef) mode) != width || CGDisplayModeGetHeight((__bridge CGDisplayModeRef) mode) != height) {
      continue;
    }
    CGDisplayConfigRef config;
    CGError error = CGBeginDisplayConfiguration(&config);
    if (!error) error = CGConfigureDisplayWithDisplayMode(config, display, (__bridge CGDisplayModeRef) mode, NULL);
    if (!error) error = CGCompleteDisplayConfiguration(config, kCGConfigureForSession);
    if (error) {
      return fail([NSString stringWithFormat:@"changing the size failed: %d", error]);
    }
    print_json(@[]);
    return 0;
  }
  return fail(@"the display has no such size");
}

static int windows(void) {
  NSArray *all = CFBridgingRelease(CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGNullWindowID));
  NSMutableArray *found = [NSMutableArray array];
  for (NSDictionary *window in all) {
    if ([window[(id) kCGWindowLayer] intValue] != 0) {
      continue;
    }
    CGRect bounds;
    CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef) window[(id) kCGWindowBounds], &bounds);
    [found addObject:@{
      @"pid": window[(id) kCGWindowOwnerPID],
      @"title": window[(id) kCGWindowName] ?: @"",
      @"x": @(bounds.origin.x),
      @"y": @(bounds.origin.y),
      @"width": @(bounds.size.width),
      @"height": @(bounds.size.height),
    }];
  }
  print_json(@{@"front": @(NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier), @"windows": found});
  return 0;
}

static int place(pid_t program, CGPoint origin, CGSize size) {
  AXUIElementRef app = AXUIElementCreateApplication(program);
  CFTypeRef list = NULL;
  AXError error = AXUIElementCopyAttributeValue(app, kAXWindowsAttribute, &list);
  NSArray *own = CFBridgingRelease(list);
  if (error || own.count == 0) {
    return fail([NSString stringWithFormat:@"the program shows no window: %d", error]);
  }
  AXUIElementRef window = (__bridge AXUIElementRef) own[0];
  id position = CFBridgingRelease(AXValueCreate(kAXValueTypeCGPoint, &origin)), extent = CFBridgingRelease(AXValueCreate(kAXValueTypeCGSize, &size));
  error = AXUIElementSetAttributeValue(window, kAXPositionAttribute, (__bridge CFTypeRef) position);
  if (!error) error = AXUIElementSetAttributeValue(window, kAXSizeAttribute, (__bridge CFTypeRef) extent);
  if (error) {
    return fail([NSString stringWithFormat:@"moving the window failed: %d", error]);
  }
  print_json(@[]);
  return 0;
}

static NSString *seen(AXUIElementRef window) {
  CFTypeRef p = NULL, s = NULL;
  CGPoint point = {0}; CGSize size = {0};
  AXUIElementCopyAttributeValue(window, kAXPositionAttribute, &p);
  AXUIElementCopyAttributeValue(window, kAXSizeAttribute, &s);
  if (p) AXValueGetValue(p, kAXValueTypeCGPoint, &point);
  if (s) AXValueGetValue(s, kAXValueTypeCGSize, &size);
  return [NSString stringWithFormat:@"%g,%g %gx%g", point.x, point.y, size.width, size.height];
}
static int place2(int way, pid_t program, CGPoint origin, CGSize size) {
  AXUIElementRef app = AXUIElementCreateApplication(program);
  CFTypeRef list = NULL;
  AXUIElementCopyAttributeValue(app, kAXWindowsAttribute, &list);
  NSArray *own = CFBridgingRelease(list);
  if (own.count == 0) return fail(@"no window");
  AXUIElementRef window = (__bridge AXUIElementRef) own[0];
  id position = CFBridgingRelease(AXValueCreate(kAXValueTypeCGPoint, &origin)), extent = CFBridgingRelease(AXValueCreate(kAXValueTypeCGSize, &size));
  NSMutableArray *log = [NSMutableArray array];
  if (way == 2) { [log addObject:@(AXUIElementSetAttributeValue(window, kAXSizeAttribute, (__bridge CFTypeRef) extent))]; [log addObject:seen(window)]; }
  [log addObject:@(AXUIElementSetAttributeValue(window, kAXPositionAttribute, (__bridge CFTypeRef) position))]; [log addObject:seen(window)];
  if (way == 1) { usleep(1000000); [log addObject:seen(window)]; }
  if (way != 2) { [log addObject:@(AXUIElementSetAttributeValue(window, kAXSizeAttribute, (__bridge CFTypeRef) extent))]; [log addObject:seen(window)]; }
  print_json(log);
  return 0;
}
static int plain(void) {
  [NSApplication sharedApplication];
  [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
  NSWindow *window = [[NSWindow alloc] initWithContentRect:NSMakeRect(100, 100, 800, 600) styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskResizable | NSWindowStyleMaskClosable backing:NSBackingStoreBuffered defer:NO];
  window.title = @"plain";
  [window orderFrontRegardless];
  [NSApp run];
  return 0;
}

static int front(pid_t program) {
  const AXError error = AXUIElementSetAttributeValue(AXUIElementCreateApplication(program), kAXFrontmostAttribute, kCFBooleanTrue);
  if (error) {
    return fail([NSString stringWithFormat:@"bringing the program to the front failed: %d", error]);
  }
  print_json(@[]);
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
    if ([command isEqual:@"display"] && argc == 4) return display(atoi(argv[2]), atoi(argv[3]));
    if ([command isEqual:@"resize"] && argc == 5) return resize(strtoul(argv[2], NULL, 10), atoi(argv[3]), atoi(argv[4]));
    if ([command isEqual:@"plain"]) return plain();
    if ([command isEqual:@"place-late"] || [command isEqual:@"size-first"]) return place2([command isEqual:@"size-first"] ? 2 : 1, atoi(argv[2]), CGPointMake(atoi(argv[3]), atoi(argv[4])), CGSizeMake(atoi(argv[5]), atoi(argv[6])));
    if ([command isEqual:@"windows"]) return windows();
    if ([command isEqual:@"place"] && argc == 7) return place(atoi(argv[2]), CGPointMake(atoi(argv[3]), atoi(argv[4])), CGSizeMake(atoi(argv[5]), atoi(argv[6])));
    if ([command isEqual:@"front"] && argc == 3) return front(atoi(argv[2]));
    return fail(@"unknown command");
  }
}
