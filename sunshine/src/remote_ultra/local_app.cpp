/**
 * @file src/remote_ultra/local_app.cpp
 * @brief Lets the app on this computer manage the host: where the app finds it, and the key that stands for a login.
 */
// standard includes
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <iomanip>
#include <string>
#include <string_view>

// lib includes
#include <boost/algorithm/string/case_conv.hpp>
#include <boost/property_tree/ptree.hpp>
#include <nlohmann/json.hpp>
#include <openssl/crypto.h>

// local includes
#include "first_run.h"
#include "local_app.h"
#include "src/config.h"
#include "src/crypto.h"
#include "src/file_handler.h"
#include "src/httpcommon.h"
#include "src/logging.h"
#include "src/network.h"
#include "src/platform/common.h"
#include "src/rtsp.h"
#include "src/utility.h"
#include "state_file.h"

namespace remote_ultra::local_app {
  namespace {
    using confighttp::req_https_t;
    using confighttp::resp_https_t;

    constexpr std::string_view SCHEME = "Bearer ";
    constexpr std::size_t HASH_SIZE = 64;  ///< SHA-256 in hexadecimal.

    std::filesystem::path data_dir() {
#ifdef SUNSHINE_TESTS
      if (!data_dir_for_testing.empty()) {
        return data_dir_for_testing;
      }
#endif
      return platf::appdata();
    }

    void send_error(const resp_https_t &response, SimpleWeb::StatusCode code, const char *message) {
      const nlohmann::json tree {{"status_code", code}, {"status", false}, {"error", message}};
      response->write(code, tree.dump(), {{"Content-Type", "application/json"}, {"X-Frame-Options", "DENY"}, {"Content-Security-Policy", "frame-ancestors 'none';"}});
    }

    /**
     * @brief Let only the app through: a login of the web page is not enough here.
     *
     * @param response HTTP response, answered when the request is refused.
     * @param request HTTP request.
     * @return `true` when the handler may go on.
     */
    bool authenticate_app(const resp_https_t &response, const req_https_t &request) {
      if (!has_key(request->header)) {
        confighttp::send_unauthorized(response, request);
        return false;
      }
      return confighttp::authenticate(response, request);
    }

    void get_password(const resp_https_t &response, const req_https_t &request) {
      if (authenticate_app(response, request)) {
        confighttp::send_response(response, {{"status", true}, {"username", config::sunshine.username}, {"streaming", rtsp_stream::session_count() > 0}});
      }
    }

    // No CSRF check: a browser never adds the app key by itself.
    void set_password(const resp_https_t &response, const req_https_t &request) {
      if (!confighttp::check_content_type(response, request, "application/json") || !authenticate_app(response, request) || refuse_while_streaming(response, request)) {
        return;
      }
      try {
        const auto input = nlohmann::json::parse(request->content.string());
        const auto username = input.value("username", "");
        const auto password = input.value("password", "");
        if (username.empty() || password.empty()) {
          confighttp::bad_request(response, "The username and the password can't be empty");
          return;
        }
        const auto &file = config::sunshine.credentials_file;
        if (http::save_user_creds(file, username, password) != 0 || http::reload_user_creds(file) != 0) {
          send_error(response, SimpleWeb::StatusCode::server_error_internal_server_error, "The password could not be saved");
          return;
        }
        confighttp::send_response(response, {{"status", true}});
      } catch (const nlohmann::json::exception &e) {
        confighttp::bad_request(response, e.what());
      }
    }
  }  // namespace

  void write_link(std::uint16_t port) {
    try {
      boost::property_tree::ptree link;
      link.put("url", std::format("https://{}:{}", net::get_bind_address_url_host(), port));
      link.put("certificate", file_handler::read_file(config::nvhttp.cert.c_str()));
      state_file::write((data_dir() / "app_link.json").string(), link);
    } catch (const std::exception &e) {
      BOOST_LOG(warning) << "The app on this computer can't manage this host, because app_link.json could not be written: " << e.what();
    }
  }

  bool has_key(const SimpleWeb::CaseInsensitiveMultimap &headers) {
    const auto header = headers.find("Authorization");
    return header != headers.end() && header->second.starts_with(SCHEME);
  }

  bool is_allowed(const boost::asio::ip::address &remote, const boost::asio::ip::address &local, const SimpleWeb::CaseInsensitiveMultimap &headers) {
    if (!has_key(headers) || !first_run::is_from_host(remote, local, headers)) {
      return false;
    }
    // Read each time: the app replaces it on each of its runs.
    std::string expected;
    std::ifstream {data_dir() / "credentials" / "app_key"} >> std::setw(HASH_SIZE + 1) >> expected;

    const auto key = std::string_view {headers.find("Authorization")->second}.substr(SCHEME.size());
    auto actual = util::hex(crypto::hash(key), true).to_string();
    boost::to_lower(actual);
    return expected.size() == actual.size() && CRYPTO_memcmp(expected.data(), actual.data(), actual.size()) == 0;
  }

  bool refuse_while_streaming(const resp_https_t &response, const req_https_t &request) {
    if (!has_key(request->header) || rtsp_stream::session_count() == 0) {
      return false;
    }
    send_error(response, SimpleWeb::StatusCode::client_error_conflict, "This can't be changed in the app while this computer is being streamed");
    return true;
  }

  void add_routes(confighttp::https_server_t &server) {
    auto &resource = server.resource[confighttp::web_ui_route("^/api/remote-ultra/password$")];
    resource["GET"] = get_password;
    resource["POST"] = set_password;
  }
}  // namespace remote_ultra::local_app
