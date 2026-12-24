/**
 * @file src/remote_ultra/macos/stock.mm
 * @brief Keeps the host from running next to stock Sunshine, which uses the same ports and settings.
 */
// standard includes
#include <algorithm>
#include <array>

// platform includes
#import <AppKit/AppKit.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

// local includes
#include "src/confighttp.h"
#include "src/logging.h"
#include "src/network.h"
#include "src/nvhttp.h"
#include "src/remote_ultra/desktop_texts.h"
#include "src/remote_ultra/macos/stock.h"
#include "src/rtsp.h"

#define REASON "Sunshine or another copy of " PROJECT_NAME " is running on this Mac, and only one of them can. Quit it, then turn " PROJECT_NAME " on again."

namespace remote_ultra::stock {
  namespace {
    /**
     * @brief Check for the stock app, which may have yet to open its ports when both start at login.
     *
     * @return `true` when it runs. Always `false` in a build that is not inside the combined app: it has stock's id itself.
     */
    bool is_app_running() {
      @autoreleasepool {
        NSString *stock_id = @PROJECT_FQDN;
        return ![NSBundle.mainBundle.bundleIdentifier isEqualToString:stock_id] &&
               [NSRunningApplication runningApplicationsWithBundleIdentifier:stock_id].count > 0;
      }
    }

  }  // namespace

  bool is_port_taken(std::uint16_t port) {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
      return false;
    }
    sockaddr_in address {};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    const bool taken = connect(fd, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) == 0;
    close(fd);
    return taken;
  }

  bool blocks_start() {
    const std::array ports {
      net::map_port(nvhttp::PORT_HTTP),
      net::map_port(nvhttp::PORT_HTTPS),
      net::map_port(confighttp::PORT_HTTPS),
      net::map_port(rtsp_stream::RTSP_SETUP_PORT)
    };
    if (!is_app_running() && std::ranges::none_of(ports, is_port_taken)) {
      return false;
    }
    BOOST_LOG(fatal) << REASON;
    // It does not wait for an answer: nobody may sit at this Mac
    CFUserNotificationDisplayNotice(0, kCFUserNotificationCautionAlertLevel, nullptr, nullptr, nullptr, CFSTR(PROJECT_NAME), (__bridge CFStringRef) @(desktop_texts::translated(REASON)), nullptr);
    return true;
  }
}  // namespace remote_ultra::stock
