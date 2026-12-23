/**
 * @file src/remote_ultra/pinhole.cpp
 * @brief Opens and closes IPv6 firewall holes over UPnP from a chosen address of this computer.
 * @details Routers accept a hole only from the address it leads to, and miniupnpc cannot choose where it sends from.
 */
// standard includes
#include <array>
#include <cctype>
#include <charconv>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

// lib includes
#include <curl/curl.h>
#include <miniupnpc/miniupnpc.h>
#include <miniupnpc/upnpcommands.h>

// local includes
#include "reachability.h"
#include "src/logging.h"

using namespace std::literals;

namespace remote_ultra::reachability {
  namespace {
    constexpr int ADDRESS_GONE = -100;  ///< Not a miniupnpc result: this computer no longer has the address of the hole.

    /**
     * @brief Read the number in the first element whose name ends with `tag`, whatever its prefix and attributes.
     */
    std::optional<int> number_in(std::string_view xml, std::string_view tag) {
      auto position = xml.find('>', xml.find(tag));
      if (position == std::string_view::npos) {
        return std::nullopt;
      }
      do {
        ++position;
      } while (position < xml.size() && std::isspace(static_cast<unsigned char>(xml[position])));
      int number;
      const auto [end, error] = std::from_chars(xml.data() + position, xml.data() + xml.size(), number);
      return error == std::errc {} ? std::optional {number} : std::nullopt;
    }

    /**
     * @brief Send one command to the router from the address of the hole.
     *
     * @return A miniupnpc result or `ADDRESS_GONE`.
     */
    int send_command(const pinhole_t &pinhole, std::string_view action, std::string_view arguments, std::string &answer) {
      const std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl {curl_easy_init(), &curl_easy_cleanup};
      // The router names this URL, and curl also speaks file:// and others.
      if (!curl || !pinhole.control_url.starts_with("http://")) {
        return UPNPCOMMAND_HTTP_ERROR;
      }

      const auto body = std::format(
        R"(<?xml version="1.0"?>)"
        "\r\n"
        R"(<s:Envelope xmlns:s="http://schemas.xmlsoap.org/soap/envelope/" s:encodingStyle="http://schemas.xmlsoap.org/soap/encoding/">)"
        R"(<s:Body><u:{0} xmlns:u="{1}">{2}</u:{0}></s:Body></s:Envelope>)"
        "\r\n",
        action,
        pinhole.service_type,
        arguments
      );
      std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> headers {curl_slist_append(nullptr, "Content-Type: text/xml; charset=\"utf-8\""), &curl_slist_free_all};
      curl_slist_append(headers.get(), std::format("SOAPAction: \"{}#{}\"", pinhole.service_type, action).c_str());

      constexpr curl_write_callback append = [](char *data, std::size_t size, std::size_t count, void *context) -> std::size_t {
        constexpr std::size_t MAX_ANSWER = 64 * 1024;
        auto &text = *static_cast<std::string *>(context);
        if (text.size() + size * count > MAX_ANSWER) {
          return 0;
        }
        text.append(data, size * count);
        return size * count;
      };

      curl_easy_setopt(curl.get(), CURLOPT_URL, pinhole.control_url.c_str());
      curl_easy_setopt(curl.get(), CURLOPT_INTERFACE, ("host!" + pinhole.client).c_str());
      curl_easy_setopt(curl.get(), CURLOPT_PROXY, "");  // the router is on this network, whatever the environment says
      curl_easy_setopt(curl.get(), CURLOPT_NOSIGNAL, 1L);
      // As patient as miniupnpc: a hole whose answer comes too late has no known identifier to close it with
      curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT, 3L);
      curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT, 8L);
      curl_easy_setopt(curl.get(), CURLOPT_HTTPHEADER, headers.get());
      curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDS, body.c_str());
      curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, append);
      curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &answer);
      if (const auto code = curl_easy_perform(curl.get()); code != CURLE_OK) {
        return code == CURLE_INTERFACE_FAILED ? ADDRESS_GONE : UPNPCOMMAND_HTTP_ERROR;
      }
      long status = 0;
      curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &status);
      return number_in(answer, "errorCode").value_or(status == 200 ? UPNPCOMMAND_SUCCESS : UPNPCOMMAND_UNKNOWN_ERROR);
    }
  }  // namespace

  int open_pinhole(pinhole_t &pinhole, bool fall_back, const std::string &lan_client, const std::string &port, const std::string &protocol, const std::string &lifetime) {
    if (pinhole.client == lan_client) {
      std::array<char, 8> id {};
      const int result = UPNP_AddPinhole(pinhole.control_url.c_str(), pinhole.service_type.c_str(), "", "0", lan_client.c_str(), port.c_str(), protocol.c_str(), lifetime.c_str(), id.data());
      pinhole.id = id.data();
      return result;
    }

    const auto arguments = std::format(
      "<RemoteHost></RemoteHost><RemotePort>0</RemotePort><Protocol>{}</Protocol><InternalPort>{}</InternalPort>"
      "<InternalClient>{}</InternalClient><LeaseTime>{}</LeaseTime>",
      protocol,
      port,
      pinhole.client,
      lifetime
    );
    std::string answer;
    const int result = send_command(pinhole, "AddPinhole", arguments, answer);
    if (const auto id = number_in(answer, "UniqueID"); id && result == UPNPCOMMAND_SUCCESS) {
      pinhole.id = std::to_string(*id);
    }
    if (result != UPNPCOMMAND_SUCCESS && fall_back) {
      BOOST_LOG(debug) << "The router opens no IPv6 pinhole for "sv << pinhole.client << ": "sv << result;
      pinhole.client = lan_client;
      return open_pinhole(pinhole, false, lan_client, port, protocol, lifetime);
    }
    return result;
  }

  int close_pinhole(const pinhole_t &pinhole) {
    std::string answer;
    const int result = send_command(pinhole, "DeletePinhole", std::format("<UniqueID>{}</UniqueID>", pinhole.id), answer);
    if (result != ADDRESS_GONE) {
      return result;
    }
    // Some routers let another one close the hole, the others drop it when its time is up.
    return UPNP_DeletePinhole(pinhole.control_url.c_str(), pinhole.service_type.c_str(), pinhole.id.c_str());
  }
}  // namespace remote_ultra::reachability
