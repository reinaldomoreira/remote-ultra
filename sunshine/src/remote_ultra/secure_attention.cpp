/**
 * @file src/remote_ultra/secure_attention.cpp
 * @brief Presses Ctrl+Alt+Del on a Windows host for a client with full access.
 */
// standard includes
#include <memory>
#include <mutex>
#include <utility>

// local includes
#include "secure_attention.h"
#include "src/logging.h"
#include "stream_access.h"

namespace remote_ultra::secure_attention {
#ifndef _WIN32
  bool is_available() {
    return false;
  }

  bool press() {
    return false;
  }
#endif

  void mount(SimpleWeb::ServerBase<nvhttp::SunshineHTTPS> &server, std::function<bool()> available, std::function<bool()> press) {
    using server_t = SimpleWeb::ServerBase<nvhttp::SunshineHTTPS>;
    using status_e = SimpleWeb::StatusCode;

    server.resource["^/remote-ultra/ctrl-alt-del$"]["POST"] = [available = std::move(available), press = std::move(press)](const std::shared_ptr<server_t::Response> &response, const std::shared_ptr<server_t::Request> &request) {
      const std::scoped_lock lock {stream_access::mutex()};
      if (!stream_access::authorize(request->header, nvhttp::client_cert(*request))) {
        response->write(status_e::client_error_forbidden);
      } else if (!available() || !press()) {
        response->write(status_e::server_error_not_implemented);
      } else {
        BOOST_LOG(info) << "A client pressed Ctrl+Alt+Del";
        response->write(status_e::success_no_content);
      }
    };
  }
}  // namespace remote_ultra::secure_attention
