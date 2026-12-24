/**
 * @file tests/unit/remote_ultra/invite_friend.h
 * @brief A friend who got an invitation link, for the tests.
 */
#pragma once

// test includes
#include "account_peers.h"

// local includes
#include <src/remote_ultra/invite.h>

namespace account_peers {
  /**
   * @brief Read the code in an invitation link or in the vectors.
   *
   * @param link Text that ends with the 44 characters.
   * @return The 33 bytes.
   */
  inline std::string code_of(const std::string &link) {
    auto text = link.substr(link.size() - 44);
    std::ranges::replace(text, '-', '+');
    std::ranges::replace(text, '_', '/');
    return format::from_base64(text, 33).value();
  }

  /**
   * @brief One request of a friend.
   */
  class friend_t {
  public:
    /**
     * @brief Prepare a request.
     *
     * @param link The link.
     * @param credentials TLS certificate of the friend.
     * @param name Name of their device.
     */
    friend_t(const std::string &link, const crypto::creds_t &credentials, const std::string &name = "Friend"):
        code {code_of(link)},
        ask_text {json {{"type", "ask"}, {"id", id}, {"commit", format::to_hex(format::invite_commit(nonce))}, {"name", name}, {"certificate", format::to_base64(client_t::der_of(credentials))}}.dump()} {
    }

    [[nodiscard]] std::string topic() const {
      return format::to_hex(code.substr(1, 16));
    }

    [[nodiscard]] std::string ask() const {
      return seal(ask_text);
    }

    [[nodiscard]] std::string open() const {
      return seal(json {{"type", "open"}, {"id", id}, {"nonce", format::to_hex(nonce)}}.dump());
    }

    /**
     * @brief Read an answer, and keep the first one for the number.
     *
     * @param envelope Answer, or nothing.
     * @return Its code, or `nothing`.
     */
    std::string read(const std::optional<std::string> &envelope) {
      if (!envelope) {
        return "nothing";
      }
      const auto text = format::open_shared(format::invite_envelope, format::invite_keys(code).answer, *envelope);
      answer = format::parse(text);
      EXPECT_EQ(answer["reply_to"], id);
      if (answer["code"] == "waiting") {
        waiting = waiting.empty() ? text : waiting;
        EXPECT_EQ(waiting, text) << "always the same bytes";
      }
      return answer["code"].get<std::string>();
    }

    [[nodiscard]] std::string number() const {
      return format::invite_check(ask_text, waiting, nonce);
    }

    const std::string id = format::to_hex(crypto::rand(16));  ///< Identifier of the request.
    json answer;  ///< Last answer.
    std::string waiting;  ///< First answer.

  private:
    [[nodiscard]] std::string seal(const std::string &text) const {
      return format::seal_shared(format::invite_envelope, format::invite_keys(code).request, crypto::rand(12), text);
    }

    std::string nonce = crypto::rand(32);
    std::string code;
    std::string ask_text;
  };
}  // namespace account_peers
