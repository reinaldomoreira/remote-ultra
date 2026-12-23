/**
 * @file tests/unit/remote_ultra/account_peers.h
 * @brief The other side of an account, for its tests: a trusted client, and a mailbox without a network.
 */
#pragma once

// test includes
#include "../../tests_common.h"

// standard includes
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// lib includes
#include <nlohmann/json.hpp>
#include <openssl/evp.h>

// local includes
#include <src/remote_ultra/account.h>
#include <src/remote_ultra/account_format.h>

namespace account_peers {
  namespace format = remote_ultra::account_format;
  using nlohmann::json;

  inline std::string unhex(const json &text) {
    const auto hex = text.get<std::string>();
    return format::from_hex(hex, hex.size() / 2).value();
  }

  inline crypto::pkey_t signing_key(const std::string &key) {
    return crypto::pkey_t {EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, nullptr, reinterpret_cast<const unsigned char *>(key.data()), key.size())};
  }

  /**
   * @brief Sign as the account key does.
   */
  inline std::string sign(const std::string &key, const std::string &name, const std::string &message) {
    const auto text = "remote-ultra-" + name + "-v1" + '\0' + message;
    crypto::md_ctx_t ctx {EVP_MD_CTX_create()};
    std::string signature(64, '\0');
    auto size = signature.size();
    EXPECT_EQ(EVP_DigestSignInit(ctx.get(), nullptr, nullptr, nullptr, signing_key(key).get()), 1);
    EXPECT_EQ(EVP_DigestSign(ctx.get(), reinterpret_cast<unsigned char *>(signature.data()), &size, reinterpret_cast<const unsigned char *>(text.data()), text.size()), 1);
    return signature;
  }

  /**
   * @brief Get the public half of an account key.
   */
  inline std::string signing_public(const std::string &key) {
    std::string result(32, '\0');
    auto size = result.size();
    EXPECT_EQ(EVP_PKEY_get_raw_public_key(signing_key(key).get(), reinterpret_cast<unsigned char *>(result.data()), &size), 1);
    return result;
  }

  /**
   * @brief Seal a secret in the list for one device.
   */
  inline std::string seal_secret(const std::string &name, const std::string &secret, const std::string &to) {
    // An envelope has the same exchange but another key, so this repeats it.
    const auto ephemeral = crypto::rand(32);
    crypto::pkey_t own {EVP_PKEY_new_raw_private_key(EVP_PKEY_X25519, nullptr, reinterpret_cast<const unsigned char *>(ephemeral.data()), 32)};
    crypto::pkey_t other {EVP_PKEY_new_raw_public_key(EVP_PKEY_X25519, nullptr, reinterpret_cast<const unsigned char *>(to.data()), 32)};
    crypto::pkey_ctx_t ctx {EVP_PKEY_CTX_new(own.get(), nullptr)};
    std::string shared(32, '\0');
    auto size = shared.size();
    EXPECT_EQ(EVP_PKEY_derive_init(ctx.get()), 1);
    EXPECT_EQ(EVP_PKEY_derive_set_peer(ctx.get(), other.get()), 1);
    EXPECT_EQ(EVP_PKEY_derive(ctx.get(), reinterpret_cast<unsigned char *>(shared.data()), &size), 1);
    const auto sender = format::public_key(ephemeral);
    const auto key = format::derive(shared, name, sender + to);

    crypto::cipher_ctx_t cipher {EVP_CIPHER_CTX_new()};
    const std::string nonce(12, '\0');
    std::string sealed(secret.size() + 16, '\0');
    auto *const out = reinterpret_cast<unsigned char *>(sealed.data());
    int length = 0;
    EXPECT_EQ(EVP_EncryptInit_ex(cipher.get(), EVP_aes_256_gcm(), nullptr, reinterpret_cast<const unsigned char *>(key.data()), reinterpret_cast<const unsigned char *>(nonce.data())), 1);
    EXPECT_EQ(EVP_EncryptUpdate(cipher.get(), out, &length, reinterpret_cast<const unsigned char *>(secret.data()), static_cast<int>(secret.size())), 1);
    EXPECT_EQ(EVP_EncryptFinal_ex(cipher.get(), out + length, &length), 1);
    EXPECT_EQ(EVP_CIPHER_CTX_ctrl(cipher.get(), EVP_CTRL_AEAD_GET_TAG, 16, out + secret.size()), 1);
    return sender + sealed;
  }

  /**
   * @brief Read the answer of a host, as a client does.
   *
   * @return The answer.
   * @throws format::refusal_t When it is not the answer to this request.
   */
  inline json read_answer(const std::string &private_key, const std::string &host, const std::string &id, const std::string &envelope) {
    const auto opened = format::open_device(private_key, envelope);
    if (opened.sender != host) {
      throw format::refusal_t {"wrong_sender"};
    }
    auto answer = format::parse(opened.text);
    if (!answer.contains("reply_to") || answer["reply_to"] != id || !answer.contains("code") || !answer["code"].is_string()) {
      throw format::refusal_t {"wrong_answer"};
    }
    return answer;
  }

  /**
   * @brief A client in an account, and the account itself: its key, seed and list.
   */
  class client_t {
  public:
    client_t():
        content {{"format", 1}, {"version", 0}, {"devices", json::array()}, {"removed", json::array()}, {"links", json::array()}} {
      add({{"kind", "client"}, {"name", "Trusted"}, {"certificate", format::to_base64(der_of(credentials))}, {"key", format::to_hex(key)}});
      edit();
    }

    static std::string der_of(const crypto::creds_t &credentials) {
      return format::to_der(crypto::x509(credentials.x509).get());
    }

    /**
     * @brief Make the entry of another client.
     */
    static json make_client(const std::string &name, const crypto::creds_t &credentials, const std::string &private_key = crypto::rand(32)) {
      return {{"kind", "client"}, {"name", name}, {"certificate", format::to_base64(der_of(credentials))}, {"key", format::to_hex(format::public_key(private_key))}};
    }

    /**
     * @brief Add a device to the next list.
     */
    void add(const json &device) {
      content["devices"].push_back(device);
    }

    /**
     * @brief Remove the devices with a name from the next list, and replace the account key.
     */
    void remove(const std::string &name) {
      auto devices = json::array();
      for (const auto &device : content["devices"]) {
        if (device["name"] == name) {
          content["removed"].push_back({{"key", device["key"]}, {"certificate", format::to_hex(format::sha256(format::from_base64(device["certificate"].get<std::string>(), 4096).value()))}});
        } else {
          devices.push_back(device);
        }
      }
      content["devices"] = devices;
      replace_key();
    }

    /**
     * @brief Replace the account key in the next list.
     */
    void replace_key() {
      const auto old = std::exchange(account_key, crypto::rand(32));
      seed = crypto::rand(16);
      const auto from = signing_public(old);
      const auto to = signing_public(account_key);
      content["links"].push_back({{"from", format::to_hex(from)}, {"to", format::to_hex(to)}, {"signature", format::to_hex(sign(old, "link", from + to))}});
    }

    /**
     * @brief Make the next version of the list out of `content`.
     */
    void edit() {
      const auto recovery = format::derive(seed, "recovery");
      content["version"] = content["version"].get<int>() + 1;
      content["key"] = format::to_hex(signing_public(account_key));
      content["recovery_check"] = format::to_hex(format::sha256("remote-ultra-recovery-check-v1" + std::string(1, '\0') + recovery));
      for (auto &device : content["devices"]) {
        if (device["kind"] == "client") {
          device["seed"] = format::to_hex(seal_secret("seed", seed, unhex(device["key"])));
        } else if (device["kind"] == "host") {
          device["recovery"] = format::to_hex(seal_secret("host-recovery", recovery, unhex(device["key"])));
        }
      }
      list = content.dump();
      signature = sign(account_key, "list", list);
    }

    /**
     * @brief Make a request to a host.
     *
     * @param request Its fields, without id and time.
     * @param now UTC seconds.
     * @return The envelope.
     */
    std::string request(json request, std::int64_t now) {
      id = format::to_hex(crypto::rand(16));
      request["id"] = id;
      request["ts"] = now;
      return format::seal_device(private_key, host, crypto::rand(12), request.dump());
    }

    /**
     * @brief Make the request that brings the list to a host.
     */
    std::string bring_list(std::int64_t now) {
      return request({{"type", "list"}, {"list", format::to_base64(list)}, {"signature", format::to_hex(signature)}}, now);
    }

    /**
     * @brief Read the code of the answer to the last request.
     *
     * @return The code, or `nothing`.
     */
    std::string code_of(const std::optional<std::string> &envelope) const {
      return envelope ? read_answer(private_key, host, id, *envelope)["code"].get<std::string>() : "nothing";
    }

    static const crypto::creds_t &trusted() {
      static const auto made = crypto::gen_creds("Trusted", 2048);
      return made;
    }

    crypto::creds_t credentials = trusted();  ///< TLS certificate.
    std::string private_key = crypto::rand(32);  ///< Device key.
    std::string key = format::public_key(private_key);  ///< Its public half.
    std::string account_key = crypto::rand(32);  ///< Private account key.
    std::string seed = crypto::rand(16);  ///< Seed.
    json content;  ///< The next list.
    std::string list;  ///< Bytes of the current list.
    std::string signature;  ///< Its signature.
    std::string host;  ///< Public key of the host it talks to.
    std::string id;  ///< Identifier of the last request.
  };

  /**
   * @brief The trusted client's side of a join.
   */
  struct welcome_t {
    std::string code;  ///< Normalized join code.
    std::string waiting;  ///< Its first answer.
    std::string join {};  ///< The first message of the new device.
    bool over = false;  ///< Whether a surprise ended it.
    bool approved = false;  ///< Whether the person typed the words.
    std::string check {};  ///< Digits.

    /**
     * @brief Judge a message.
     *
     * @return `waiting`, `joined` or `refused`.
     * @throws format::refusal_t When it does nothing.
     */
    std::string receive(const std::string &envelope) {
      if (over) {
        return "refused";
      }
      const auto bytes = format::open_shared(format::join_envelope, format::join_keys(code).request, envelope);
      const auto message = format::parse(bytes);
      const auto text = [&message](const char *name) {
        return message.contains(name) && message[name].is_string() ? message[name].get<std::string>() : std::string {};
      };
      const auto type = text("type");
      if (type == "join" && format::from_hex(text("id"), 16) && format::from_hex(text("commit"), 32) && is_joiner(message)) {
        if (join.empty()) {
          join = bytes;
        }
        if (join == bytes) {
          return "waiting";
        }
      } else if (const auto nonce = format::from_hex(text("nonce"), 32); type == "open" && nonce && !join.empty()) {
        const auto first = format::parse(join);
        if (first["id"] == text("id") && first["commit"] == format::to_hex(format::join_commit(*nonce))) {
          check = format::join_check(join, waiting, *nonce);
          return approved ? "joined" : "waiting";
        }
      }
      over = true;
      return "refused";
    }

    /**
     * @brief Tell whether the device that wants to join has every field right.
     */
    static bool is_joiner(const json &message) {
      if (!message.contains("device") || !message["device"].is_object()) {
        return false;
      }
      auto device = message["device"];
      const auto kind = device.value("kind", json {});
      if (kind != "client" && kind != "host") {
        return false;
      }
      try {
        device[kind == "host" ? "recovery" : "seed"] = std::string(kind == "host" ? 160 : 128, '0');
        const json list {{"format", 1}, {"version", 1}, {"key", std::string(64, '0')}, {"recovery_check", std::string(64, '0')}, {"devices", json::array({device})}, {"removed", json::array()}, {"links", json::array()}};
        const auto entry = format::read_list(list.dump()).devices.at(0);
        const auto *position = reinterpret_cast<const unsigned char *>(entry.certificate.data());
        const crypto::x509_t certificate {d2i_X509(nullptr, &position, static_cast<long>(entry.certificate.size()))};
        if (!certificate || position != reinterpret_cast<const unsigned char *>(entry.certificate.data()) + entry.certificate.size()) {
          return false;
        }
        format::seal_device(std::string(32, '1'), entry.key, std::string(12, '0'), "");  // refuses a key of low order
        return true;
      } catch (const std::exception &) {
        return false;
      }
    }
  };

  /**
   * @brief A mailbox without a network, driven by the test.
   */
  class mailbox_t {
  public:
    using handler_t = remote_ultra::mailbox_client::client_t::handler_t;
    using next_t = remote_ultra::mailbox_client::client_t::next_t;

    /**
     * @brief Get the functions that the account uses.
     */
    remote_ultra::account::mailbox_t functions() {
      return {
        [this](const std::string &secret, handler_t handler) {
          auto connected = std::make_shared<const std::atomic<bool>>(true);
          listeners.push_back({format::topic(secret), std::move(handler), connected});
          return connected;
        },
        [this](const std::string &topic, next_t next) {
          exchanges.emplace_back(topic, std::move(next));
        }
      };
    }

    /**
     * @brief Send a message to whoever listens.
     *
     * @return The first answer.
     */
    std::optional<std::string> send(const std::string &topic, const std::string &envelope) {
      const auto current = listeners;  // an answer can change who listens
      for (const auto &listener : current) {
        if (listener.topic == topic && !listener.connected.expired()) {
          return listener.handler(envelope);
        }
      }
      return std::nullopt;
    }

    /**
     * @brief Tell whether somebody listens.
     */
    [[nodiscard]] bool listens(const std::string &topic) const {
      return std::ranges::any_of(listeners, [&topic](const listener_t &listener) {
        return listener.topic == topic && !listener.connected.expired();
      });
    }

    /**
     * @brief Get how many listen.
     */
    [[nodiscard]] auto count() const {
      return std::ranges::count_if(listeners, [](const listener_t &listener) {
        return !listener.connected.expired();
      });
    }

    std::vector<std::pair<std::string, next_t>> exchanges;  ///< Who sends messages, and to where.

  private:
    struct listener_t {
      std::string topic;
      handler_t handler;
      std::weak_ptr<const std::atomic<bool>> connected;
    };

    std::vector<listener_t> listeners;
  };
}  // namespace account_peers
