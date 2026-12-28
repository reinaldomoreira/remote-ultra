/**
 * @file src/remote_ultra/account_format.cpp
 * @brief The bytes of the optional account, as docs/account-format.md defines them. No files, clock, network or random numbers.
 */
// standard includes
#include <algorithm>
#include <array>
#include <cstdlib>
#include <format>
#include <memory>
#include <set>
#include <utility>

// lib includes
#include <openssl/core_names.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/kdf.h>
#include <openssl/params.h>
#include <openssl/x509.h>

// local includes
#include "account_format.h"
#include "files.h"

using namespace std::literals;

namespace remote_ultra::account_format {
  namespace {
    using nlohmann::json;

    constexpr std::size_t key_size = 32;  ///< Bytes of a key, of a hash and of a secret.
    constexpr std::size_t nonce_size = 12;  ///< Bytes of an AES-GCM nonce.
    constexpr std::size_t tag_size = 16;  ///< Bytes of an AES-GCM tag.
    constexpr std::size_t id_size = 16;  ///< Bytes of the identifier of a request and of an address.
    constexpr std::size_t signature_size = 64;  ///< Bytes of a signature.
    constexpr std::size_t max_devices = 32;  ///< Devices in a list.
    constexpr std::size_t max_removed = 64;  ///< Removed devices in a list.
    constexpr std::size_t max_links = 32;  ///< Replacements of the account key in a list.
    constexpr std::size_t max_seen = 64;  ///< Requests remembered for one client.
    constexpr std::int64_t max_version = 0x7FFFFFFF;  ///< Highest version of a list.
    constexpr std::int64_t clock_tolerance = 600;  ///< Seconds that two clocks may differ.

    using kdf_t = std::unique_ptr<EVP_KDF, decltype(&EVP_KDF_free)>;
    using kdf_ctx_t = std::unique_ptr<EVP_KDF_CTX, decltype(&EVP_KDF_CTX_free)>;

    [[noreturn]] void refuse(const char *code) {
      throw refusal_t {code};
    }

    /**
     * @brief Stop when OpenSSL can't do what it always can.
     */
    void require(bool worked) {
      if (!worked) {
        throw std::runtime_error {"OpenSSL failed"};
      }
    }

    const unsigned char *raw(std::string_view bytes) {
      return reinterpret_cast<const unsigned char *>(bytes.data());
    }

    unsigned char *raw(std::string &bytes) {
      return reinterpret_cast<unsigned char *>(bytes.data());
    }

    std::string label(std::string_view name) {
      auto text = std::format("remote-ultra-{}-v1", name);
      text.push_back('\0');
      return text;
    }

    template<class... parts_t>
    std::string concat(const parts_t &...parts) {
      std::string result;
      (result.append(parts), ...);
      return result;
    }

    /**
     * @brief Get the number that both sides of a conversation compute.
     *
     * @param name Use, without the affixes of the format.
     * @param first First message.
     * @param waiting Its first answer.
     * @param nonce Random bytes of who sent the first message.
     * @return A number, of which the last digits are shown.
     */
    std::uint32_t check_number(std::string_view name, std::string_view first, std::string_view waiting, std::string_view nonce) {
      const auto hash = sha256(label(name).append(sha256(first)).append(sha256(waiting)).append(nonce));
      std::uint32_t number = 0;
      for (const char byte : hash.substr(0, 4)) {
        number = number << 8 | static_cast<unsigned char>(byte);
      }
      return number;
    }

    std::string agree(std::string_view mine, std::string_view theirs) {
      crypto::pkey_t own {EVP_PKEY_new_raw_private_key(EVP_PKEY_X25519, nullptr, raw(mine), mine.size())};
      crypto::pkey_t other {EVP_PKEY_new_raw_public_key(EVP_PKEY_X25519, nullptr, raw(theirs), theirs.size())};
      crypto::pkey_ctx_t ctx {own ? EVP_PKEY_CTX_new(own.get(), nullptr) : nullptr};
      std::string secret(key_size, '\0');
      auto size = secret.size();
      // Fails for a key of low order, which would give everybody the same secret.
      if (!ctx || !other || EVP_PKEY_derive_init(ctx.get()) != 1 || EVP_PKEY_derive_set_peer(ctx.get(), other.get()) != 1 || EVP_PKEY_derive(ctx.get(), raw(secret), &size) != 1 || size != key_size) {
        refuse("unreadable");
      }
      return secret;
    }

    bool verify(std::string_view key, std::string_view signature, std::string_view name, std::string_view message) {
      crypto::pkey_t account {EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr, raw(key), key.size())};
      crypto::md_ctx_t ctx {EVP_MD_CTX_create()};
      const auto text = label(name).append(message);
      return account && signature.size() == signature_size && EVP_DigestVerifyInit(ctx.get(), nullptr, nullptr, nullptr, account.get()) == 1 && EVP_DigestVerify(ctx.get(), raw(signature), signature.size(), raw(text), text.size()) == 1;
    }

    std::string encrypt(std::string_view key, std::string_view nonce, std::string_view aad, std::string_view text) {
      crypto::cipher_ctx_t ctx {EVP_CIPHER_CTX_new()};
      std::string sealed(text.size() + tag_size, '\0');
      int size = 0;
      int rest = 0;
      require(key.size() == key_size && nonce.size() == nonce_size);
      require(EVP_EncryptInit_ex(ctx.get(), EVP_aes_256_gcm(), nullptr, raw(key), raw(nonce)) == 1);
      require(EVP_EncryptUpdate(ctx.get(), nullptr, &size, raw(aad), static_cast<int>(aad.size())) == 1);
      require(EVP_EncryptUpdate(ctx.get(), raw(sealed), &size, raw(text), static_cast<int>(text.size())) == 1);
      require(EVP_EncryptFinal_ex(ctx.get(), raw(sealed) + size, &rest) == 1);
      require(EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_AEAD_GET_TAG, tag_size, raw(sealed) + text.size()) == 1);
      return sealed;
    }

    std::string decrypt(std::string_view key, std::string_view nonce, std::string_view aad, std::string_view sealed) {
      if (sealed.size() < tag_size) {
        refuse("unreadable");
      }
      crypto::cipher_ctx_t ctx {EVP_CIPHER_CTX_new()};
      std::string tag {sealed.substr(sealed.size() - tag_size)};
      sealed.remove_suffix(tag_size);
      std::string text(sealed.size() + tag_size, '\0');
      int size = 0;
      int rest = 0;
      require(EVP_DecryptInit_ex(ctx.get(), EVP_aes_256_gcm(), nullptr, raw(key), raw(nonce)) == 1);
      require(aad.empty() || EVP_DecryptUpdate(ctx.get(), nullptr, &size, raw(aad), static_cast<int>(aad.size())) == 1);
      require(EVP_DecryptUpdate(ctx.get(), raw(text), &size, raw(sealed), static_cast<int>(sealed.size())) == 1);
      require(EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_AEAD_SET_TAG, tag_size, raw(tag)) == 1);
      if (EVP_DecryptFinal_ex(ctx.get(), raw(text) + size, &rest) != 1) {
        refuse("unreadable");
      }
      text.resize(sealed.size());
      return text;
    }

    std::string envelope_key(std::string_view secret, std::string_view sender, std::string_view receiver) {
      return derive(secret, "envelope", concat(sender, receiver));
    }

    // Fields. What is missing or of another type reads as nothing.

    std::string text_of(const json &object, const char *name) {
      const auto field = object.find(name);
      return field != object.end() && field->is_string() ? field->get<std::string>() : std::string {};
    }

    std::optional<std::string> bytes_of(const json &object, const char *name, std::size_t size) {
      return from_hex(text_of(object, name), size);
    }

    std::optional<std::int64_t> number_of(const json &object, const char *name) {
      constexpr std::int64_t exact = 0x1FFFFFFFFFFFFF;  // what every JSON library can hold
      const auto field = object.find(name);
      if (field == object.end() || !field->is_number_integer() || (field->is_number_unsigned() && field->get<std::uint64_t>() > static_cast<std::uint64_t>(exact)) || field->get<std::int64_t>() < -exact) {
        return std::nullopt;
      }
      return field->get<std::int64_t>();
    }

    /**
     * @brief Tell whether names may not have a character: it is not seen, or it changes how the others are.
     */
    bool is_invisible(char32_t character) {
      constexpr std::array<std::pair<char32_t, char32_t>, 6> ranges {{{0, 0x1F}, {0x7F, 0x9F}, {0x200B, 0x200F}, {0x2028, 0x202E}, {0x2060, 0x206F}, {0xFEFF, 0xFEFF}}};
      return std::ranges::any_of(ranges, [character](const auto &range) {
        return character >= range.first && character <= range.second;
      });
    }

    bool is_name(const std::string &name) {
      return !name.empty() && fit_name(name) == name;
    }

    /**
     * @brief Read a device.
     *
     * @param object Its JSON.
     * @param listed Whether it is in a list, and so has a secret.
     * @return The device, or nothing when a field is wrong.
     */
    std::optional<device_t> read_device(const json &object, bool listed) {
      if (!object.is_object()) {
        return std::nullopt;
      }
      const auto key = bytes_of(object, "key", key_size);
      const auto kind = object.find("kind");
      if (!key || kind == object.end() || !kind->is_string()) {
        return std::nullopt;
      }
      device_t device;
      device.kind = kind->get<std::string>();
      device.key = *key;
      const bool host = device.kind == "host";
      if (!host && device.kind != "client") {
        return device;  // of a newer version: kept, without any right
      }
      const auto certificate = from_base64(text_of(object, "certificate"), max_certificate);
      const auto secret = host ? bytes_of(object, "recovery", 80) : bytes_of(object, "seed", 64);
      device.name = text_of(object, "name");
      device.topic = text_of(object, "topic");
      if (!is_name(device.name) || !certificate || (host && !from_hex(device.topic, id_size)) || (listed && !secret)) {
        return std::nullopt;
      }
      device.certificate = *certificate;
      device.secret = secret.value_or("");
      return device;
    }

    /**
     * @brief Read an array of the list.
     *
     * @param list JSON of the list.
     * @param name Name of the array.
     * @param max Most entries.
     * @param read Reads an entry, or returns nothing.
     * @return The entries.
     * @throws refusal_t `malformed`.
     */
    template<class entry_t>
    std::vector<entry_t> read_array(const json &list, const char *name, std::size_t max, std::optional<entry_t> (*read)(const json &)) {
      const auto array = list.find(name);
      if (array == list.end() || !array->is_array() || array->size() > max) {
        refuse("malformed");
      }
      std::vector<entry_t> entries;
      for (const auto &item : *array) {
        auto entry = item.is_object() ? read(item) : std::nullopt;
        if (!entry) {
          refuse("malformed");
        }
        entries.push_back(std::move(*entry));
      }
      return entries;
    }

    /**
     * @brief Tell whether signed replacements lead from one account key to another.
     */
    bool leads_to(const std::vector<link_t> &links, const std::string &from, const std::string &to) {
      std::vector<std::string> reached {from};
      for (std::size_t i = 0; i < reached.size(); ++i) {
        const auto key = reached[i];
        for (const auto &link : links) {
          if (link.from == key && !std::ranges::contains(reached, link.to) && verify(link.from, link.signature, "link", concat(link.from, link.to))) {
            reached.push_back(link.to);
          }
        }
      }
      return std::ranges::contains(reached, to);
    }

    /**
     * @brief Tell whether a list is the right one for a device that joins.
     */
    bool is_first_list(const std::string &account, const device_t &device, std::string_view private_key, std::string_view bytes, std::string_view signature) {
      try {
        if (judge_list(account, std::nullopt, bytes, signature) != "accepted") {
          return false;
        }
        const auto list = read_list(bytes);
        const auto *entry = list.find(device.key);
        // Signed by exactly this key: links would lead to any other.
        return list.key == account && entry && entry->kind == device.kind && entry->certificate == device.certificate && entry->topic == device.topic && recovery_key(list, private_key);
      } catch (const refusal_t &) {
        return false;
      }
    }
  }  // namespace

  std::string to_hex(std::string_view bytes) {
    std::string text;
    for (const char byte : bytes) {
      text += std::format("{:02x}", static_cast<unsigned char>(byte));
    }
    return text;
  }

  std::optional<std::string> from_hex(std::string_view text, std::size_t size) {
    constexpr auto digits = "0123456789abcdef"sv;
    if (text.size() != size * 2 || text.find_first_not_of(digits) != std::string_view::npos) {
      return std::nullopt;
    }
    std::string bytes;
    for (std::size_t i = 0; i < text.size(); i += 2) {
      bytes.push_back(static_cast<char>(digits.find(text[i]) << 4 | digits.find(text[i + 1])));
    }
    return bytes;
  }

  std::string to_base64(std::string_view bytes) {
    std::string text((bytes.size() + 2) / 3 * 4 + 1, '\0');  // OpenSSL adds a zero
    EVP_EncodeBlock(raw(text), raw(bytes), static_cast<int>(bytes.size()));
    text.pop_back();
    return text;
  }

  std::optional<std::string> from_base64(std::string_view text, std::size_t max) {
    if (text.empty() || text.size() % 4 != 0 || text.size() / 4 > (max + 2) / 3) {
      return std::nullopt;
    }
    std::string bytes(text.size() / 4 * 3, '\0');
    if (EVP_DecodeBlock(raw(bytes), raw(text), static_cast<int>(text.size())) < 0) {
      return std::nullopt;
    }
    if (text.ends_with('=')) {
      bytes.resize(bytes.size() - (text.ends_with("==") ? 2 : 1));
    }
    if (bytes.size() > max || to_base64(bytes) != text) {
      return std::nullopt;
    }
    return bytes;
  }

  std::string sha256(std::string_view bytes) {
    const auto hash = crypto::hash(bytes);
    return {hash.begin(), hash.end()};
  }

  std::string derive(std::string_view secret, std::string_view name, std::string_view context) {
    auto info = label(name).append(context);
    std::string input {secret};
    std::string digest {"SHA256"};
    const std::array params {
      OSSL_PARAM_construct_utf8_string(OSSL_KDF_PARAM_DIGEST, digest.data(), 0),
      OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_KEY, input.data(), input.size()),
      OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_INFO, info.data(), info.size()),
      OSSL_PARAM_construct_end(),
    };
    const kdf_t kdf {EVP_KDF_fetch(nullptr, "HKDF", nullptr), &EVP_KDF_free};
    const kdf_ctx_t ctx {EVP_KDF_CTX_new(kdf.get()), &EVP_KDF_CTX_free};
    std::string key(key_size, '\0');
    require(ctx && EVP_KDF_derive(ctx.get(), raw(key), key.size(), params.data()) == 1);
    OPENSSL_cleanse(input.data(), input.size());
    return key;
  }

  std::string public_key(std::string_view private_key) {
    crypto::pkey_t key {EVP_PKEY_new_raw_private_key(EVP_PKEY_X25519, nullptr, raw(private_key), private_key.size())};
    std::string result(key_size, '\0');
    auto size = result.size();
    require(key && EVP_PKEY_get_raw_public_key(key.get(), raw(result), &size) == 1);
    return result;
  }

  tunnel_keys_t tunnel_keys(std::string_view mine, std::string_view theirs, std::string_view client, std::string_view host, std::string_view client_device, std::string_view host_device) {
    auto secret = agree(mine, theirs);
    const auto context = concat(client, host, client_device, host_device);
    auto from_client = derive(secret, "tunnel-client", context);
    auto from_host = derive(secret, "tunnel-host", context);
    tunnel_keys_t keys {};
    std::ranges::copy(from_client, keys.client.begin());
    std::ranges::copy(from_host, keys.host.begin());
    for (auto *const text : {&secret, &from_client, &from_host}) {
      OPENSSL_cleanse(text->data(), text->size());
    }
    return keys;
  }

  std::string topic(std::string_view secret) {
    return to_hex(sha256(label("topic").append(secret)).substr(0, id_size));
  }

  std::string normalize_code(std::string_view input) {
    std::string code;
    for (char letter : input) {
      if (" \t\r\n-"sv.contains(letter)) {
        continue;
      }
      if (letter >= 'a' && letter <= 'z') {
        letter = static_cast<char>(letter - 'a' + 'A');
      }
      if (letter == 'O') {
        letter = '0';
      } else if (letter == 'I' || letter == 'L') {
        letter = '1';
      }
      code.push_back(letter);
    }
    if (code.size() != 20 || code.find_first_not_of("0123456789ABCDEFGHJKMNPQRSTVWXYZ") != std::string::npos) {
      refuse("bad_code");
    }
    return code;
  }

  join_keys_t join_keys(std::string_view code) {
    return {derive(code, "join-listen"), derive(code, "join-request"), derive(code, "join-answer")};
  }

  recovery_keys_t recovery_keys(std::string_view recovery) {
    return {derive(recovery, "recovery-listen"), derive(recovery, "recovery-request")};
  }

  std::string seal_device(std::string_view from, std::string_view to, std::string_view nonce, std::string_view text) {
    const auto sender = public_key(from);
    const auto head = concat("\1"sv, sender);
    return concat(head, nonce, encrypt(envelope_key(agree(from, to), sender, to), nonce, concat(head, to), text));
  }

  opened_t open_device(std::string_view private_key, std::string_view envelope) {
    if (envelope.size() > max_envelope) {
      refuse("too_large");
    }
    constexpr auto head = 1 + key_size;
    if (envelope.size() < head + nonce_size + tag_size || envelope.front() != 1) {
      refuse("unreadable");
    }
    const auto sender = envelope.substr(1, key_size);
    const auto receiver = public_key(private_key);
    const auto key = envelope_key(agree(private_key, sender), sender, receiver);
    return {std::string {sender}, decrypt(key, envelope.substr(head, nonce_size), concat(envelope.substr(0, head), receiver), envelope.substr(head + nonce_size))};
  }

  std::string seal_shared(char kind, std::string_view key, std::string_view nonce, std::string_view text) {
    const std::string head(1, kind);
    return concat(head, nonce, encrypt(key, nonce, head, text));
  }

  std::string open_shared(char kind, std::string_view key, std::string_view envelope) {
    if (envelope.size() > max_envelope) {
      refuse("too_large");
    }
    if (envelope.size() < 1 + nonce_size + tag_size || envelope.front() != kind) {
      refuse("unreadable");
    }
    return decrypt(key, envelope.substr(1, nonce_size), envelope.substr(0, 1), envelope.substr(1 + nonce_size));
  }

  std::string open_secret(std::string_view name, std::string_view private_key, std::string_view sealed) {
    if (sealed.size() < key_size) {
      refuse("unreadable");
    }
    const auto sender = sealed.substr(0, key_size);
    const auto key = derive(agree(private_key, sender), name, concat(sender, public_key(private_key)));
    return decrypt(key, std::string(nonce_size, '\0'), {}, sealed.substr(key_size));  // the key is used once
  }

  json parse(std::string_view bytes) {
    // The library skips the first and stops at the second.
    if (bytes.starts_with("\xEF\xBB\xBF") || bytes.contains('\0')) {
      refuse("malformed");
    }
    auto value = json::parse(bytes, nullptr, false);
    if (!value.is_object()) {
      refuse("malformed");
    }
    return value;
  }

  crypto::x509_t certificate(std::string_view der) {
    const auto *position = raw(der);
    crypto::x509_t x509 {d2i_X509(nullptr, &position, static_cast<long>(der.size()))};
    // Otherwise its hash in the list would not be the one of the paired device, and removing it would find nothing.
    if (x509 && to_der(x509.get()) != der) {
      return {};
    }
    return x509;
  }

  std::string to_der(const X509 *x509) {
    unsigned char *der = nullptr;
    const auto size = i2d_X509(x509, &der);
    require(size > 0);
    std::string bytes {reinterpret_cast<const char *>(der), static_cast<std::size_t>(size)};
    OPENSSL_free(der);
    return bytes;
  }

  std::string fit_name(std::string_view name) {
    std::string result;
    while (!name.empty()) {
      const auto [character, size] = files::decode(name);
      if (size != 0 && !is_invisible(character)) {
        if (result.size() + size > max_name) {
          break;
        }
        result.append(name.substr(0, size));
      }
      name.remove_prefix(std::max<std::size_t>(size, 1));
    }
    return result.empty() ? "host" : result;
  }

  bool is_usable(const boost::asio::ip::address &address) {
    if (address.is_v4()) {
      const auto bytes = address.to_v4().to_bytes();
      return bytes[0] != 0 && bytes[0] != 127 && !(bytes[0] == 169 && bytes[1] == 254) && bytes[0] < 224;
    }
    const auto v6 = address.to_v6();
    const auto bytes = v6.to_bytes();
    const bool low = std::ranges::all_of(bytes.begin(), bytes.begin() + 12, [](auto byte) {
      return byte == 0;
    });
    return v6.scope_id() == 0 && !low && !v6.is_v4_mapped() && !v6.is_link_local() && !v6.is_multicast();
  }

  const device_t *list_t::find(std::string_view device_key) const {
    const auto device = std::ranges::find(devices, device_key, &device_t::key);
    return device == devices.end() ? nullptr : &*device;
  }

  list_t read_list(std::string_view bytes) {
    if (bytes.size() > max_list) {
      refuse("too_large");
    }
    const auto object = parse(bytes);
    const auto format = number_of(object, "format");
    if (format && *format > 1) {
      refuse("newer_format");
    }
    const auto version = number_of(object, "version");
    const auto key = bytes_of(object, "key", key_size);
    const auto recovery_check = bytes_of(object, "recovery_check", key_size);
    if (format != 1 || !version || *version < 1 || *version > max_version || !key || !recovery_check) {
      refuse("malformed");
    }

    list_t list;
    list.version = *version;
    list.key = *key;
    list.recovery_check = *recovery_check;
    list.devices = read_array<device_t>(object, "devices", max_devices, [](const json &item) {
      return read_device(item, true);
    });
    list.removed = read_array<removed_t>(object, "removed", max_removed, [](const json &item) -> std::optional<removed_t> {
      const auto device = bytes_of(item, "key", key_size);
      const auto hash = bytes_of(item, "certificate", key_size);
      if (!device || !hash) {
        return std::nullopt;
      }
      return removed_t {*device, *hash};
    });
    list.links = read_array<link_t>(object, "links", max_links, [](const json &item) -> std::optional<link_t> {
      const auto from = bytes_of(item, "from", key_size);
      const auto to = bytes_of(item, "to", key_size);
      const auto signature = bytes_of(item, "signature", signature_size);
      if (!from || !to || !signature) {
        return std::nullopt;
      }
      return link_t {*from, *to, *signature};
    });

    // From the JSON, so that devices of unknown kinds count too. Copying a deeply nested value would overflow the stack.
    for (const auto *field : {"key", "certificate", "topic"}) {
      std::set<json> values;
      for (const auto &item : object.at("devices")) {
        if (const auto value = item.find(field); value != item.end() && !value->is_structured() && !values.insert(*value).second) {
          refuse("malformed");
        }
      }
    }
    std::erase_if(list.devices, [&list](const device_t &device) {
      return std::ranges::contains(list.removed, device.key, &removed_t::key);
    });
    return list;
  }

  std::string judge_list(std::string_view trusted, const std::optional<std::string> &mine, std::string_view bytes, std::string_view signature) {
    const auto list = read_list(bytes);
    if (!verify(list.key, signature, "list", bytes)) {
      return "bad_signature";
    }
    if (!leads_to(list.links, std::string {trusted}, list.key)) {
      return "unknown_key";
    }
    if (!mine) {
      return "accepted";
    }
    if (const auto version = read_list(*mine).version; list.version != version) {
      return list.version > version ? "accepted" : "older";
    }
    return bytes == *mine ? "same" : "conflict";
  }

  changes_t host_changes(const list_t *before, const list_t &after) {
    const auto client_hashes = [](const list_t &list) {
      std::vector<std::string> hashes;
      for (const auto &device : list.devices) {
        if (device.kind == "client") {
          hashes.push_back(sha256(device.certificate));
        }
      }
      return hashes;
    };
    changes_t changes;
    for (const auto &device : after.devices) {
      if (device.kind == "client" && !(before && before->find(device.key))) {
        changes.pair.push_back(device);
      }
    }
    auto gone = before ? client_hashes(*before) : std::vector<std::string> {};
    for (const auto &entry : after.removed) {
      if (!before || !std::ranges::contains(before->removed, entry.key, &removed_t::key)) {
        gone.push_back(entry.certificate);
      }
    }
    const auto now = client_hashes(after);
    for (const auto &hash : gone) {
      if (!std::ranges::contains(now, hash) && !std::ranges::contains(changes.unpair, hash)) {
        changes.unpair.push_back(hash);
      }
    }
    return changes;
  }

  std::optional<std::string> recovery_key(const list_t &list, std::string_view private_key) {
    const auto *entry = list.find(public_key(private_key));
    if (!entry || entry->secret.empty()) {
      return std::nullopt;
    }
    try {
      auto key = entry->kind == "host" ? open_secret("host-recovery", private_key, entry->secret) : derive(open_secret("seed", private_key, entry->secret), "recovery");
      if (sha256(label("recovery-check").append(key)) == list.recovery_check) {
        return key;
      }
    } catch (const refusal_t &) {
      // Sealed for another device.
    }
    return std::nullopt;
  }

  verdict_t judge_request(member_t &host, std::int64_t now, std::string_view envelope) {
    const auto request = open_device(host.private_key, envelope);
    const auto &sender = request.sender;
    const auto message = parse(request.text);
    const auto type = message.find("type");
    const auto id = text_of(message, "id");
    const auto ts = number_of(message, "ts");
    if (type == message.end() || !type->is_string() || !from_hex(id, id_size) || !ts) {
      refuse("malformed");
    }
    const auto answer = [&sender, &id](std::string code, bool attach = false) {
      return verdict_t {.sender = sender, .id = id, .code = std::move(code), .attach = attach};
    };

    const auto list = read_list(host.list);
    const auto *device = list.find(sender);
    const bool brings_list = *type == "list" && message.contains("list");
    if (device && device->kind != "client") {
      return answer("not_allowed");
    }
    if (!device && !brings_list) {
      return answer("unknown_sender");
    }
    if (std::abs(*ts - now) > clock_tolerance) {
      return answer("clock");
    }
    if (device) {
      auto &seen = host.seen[sender];
      std::erase_if(seen, [now](const auto &entry) {
        return now - entry.second > clock_tolerance;
      });
      if (seen.contains(id)) {
        return answer("replay");
      }
      if (seen.size() >= max_seen) {
        return answer("busy");
      }
      seen.emplace(id, *ts);
    }
    if (*type == "ring") {
      auto ring = answer("ring_ok");
      ring.tunnel = message.value("tunnel", json {});
      return ring;
    }
    if (*type != "list") {
      return answer("unknown_type");
    }
    if (!brings_list) {
      return answer("current", true);
    }

    const auto bytes = from_base64(text_of(message, "list"), max_envelope);
    const auto signature = bytes_of(message, "signature", signature_size);
    if (!bytes || !signature) {
      refuse("malformed");
    }
    std::string code;
    try {
      code = judge_list(host.key, host.list, *bytes, *signature);
    } catch (const refusal_t &refusal) {
      code = refusal.what();
    }
    if (code == "accepted") {
      auto accepted = answer(code);
      accepted.list = *bytes;
      accepted.signature = *signature;
      return accepted;
    }
    if (!device) {
      return answer("unknown_sender");  // it learns nothing about the list
    }
    return answer(code, code != "same");
  }

  verdict_t judge_recovery(const member_t &host, std::string_view envelope) {
    const auto recovery = recovery_key(read_list(host.list), host.private_key);
    if (!recovery) {
      refuse("unreadable");
    }
    const auto message = parse(open_shared(recovery_envelope, recovery_keys(*recovery).request, envelope));
    const auto id = bytes_of(message, "id", id_size);
    const auto key = bytes_of(message, "key", key_size);
    const auto signature = bytes_of(message, "signature", signature_size);
    if (text_of(message, "type") != "recover" || !id || !key || !signature) {
      refuse("malformed");
    }
    const bool right = verify(host.key, *signature, "recover", concat(*id, *key));
    return {.sender = *key, .id = to_hex(*id), .code = right ? "recovered" : "wrong_words", .attach = right};
  }

  std::string join_commit(std::string_view nonce) {
    return sha256(label("join-commit").append(nonce));
  }

  std::string join_check(std::string_view join, std::string_view waiting, std::string_view nonce) {
    return std::format("{:06}", check_number("join-check", join, waiting, nonce) % 1000000);
  }

  progress_t judge_join_answer(joining_t &joining, std::string_view envelope) {
    const auto request = parse(joining.join);
    const auto bytes = open_shared(join_envelope, joining.answer_key, envelope);
    const auto answer = parse(bytes);
    if (text_of(answer, "reply_to") != text_of(request, "id")) {
      refuse("wrong_answer");
    }
    if (joining.over) {
      return {.code = "ended"};
    }
    const auto code = text_of(answer, "code");
    if (code == "waiting" && bytes_of(answer, "nonce", key_size) && bytes_of(answer, "account", key_size)) {
      if (joining.waiting.empty()) {
        joining.waiting = bytes;
      }
      // Only the first: who knows our number could make another one that gives the digits they want.
      if (joining.waiting == bytes) {
        return {.code = code, .check = join_check(joining.join, bytes, joining.nonce)};
      }
    } else if (code == "joined" && !joining.waiting.empty()) {
      const auto account = bytes_of(parse(joining.waiting), "account", key_size);
      const auto device = read_device(request.at("device"), false);
      const auto list = from_base64(text_of(answer, "list"), max_list);
      const auto signature = bytes_of(answer, "signature", signature_size);
      if (account && device && list && signature && is_first_list(*account, *device, joining.private_key, *list, *signature)) {
        return {.code = "accepted", .list = *list, .signature = *signature};
      }
    }
    joining.over = true;
    return {.code = "ended"};
  }

  std::string invite_code(std::string_view secret, std::string_view key) {
    return concat("\x01"sv, from_hex(topic(secret), id_size).value(), key);
  }

  std::string invite_text(std::string_view code) {
    auto text = to_base64(code);
    std::ranges::replace(text, '+', '-');
    std::ranges::replace(text, '/', '_');
    return text;
  }

  invite_keys_t invite_keys(std::string_view code) {
    return {derive(code, "invite-request"), derive(code, "invite-answer")};
  }

  std::string invite_commit(std::string_view nonce) {
    return sha256(label("invite-commit").append(nonce));
  }

  std::string invite_host(std::string_view salt, std::string_view certificate) {
    return sha256(label("invite-host").append(salt).append(certificate));
  }

  std::string invite_check(std::string_view ask, std::string_view waiting, std::string_view nonce) {
    return std::format("{:04}", check_number("invite-check", ask, waiting, nonce) % 10000);
  }

  invite_message_t read_invite_message(std::string_view key, std::string_view envelope) {
    if (envelope.size() > max_invite) {
      refuse("too_large");
    }
    invite_message_t message {.text = open_shared(invite_envelope, key, envelope)};
    const auto object = parse(message.text);
    message.id = text_of(object, "id");
    if (!from_hex(message.id, id_size)) {
      refuse("malformed");
    }
    message.type = text_of(object, "type");
    message.commit = bytes_of(object, "commit", key_size).value_or("");
    message.nonce = bytes_of(object, "nonce", key_size).value_or("");
    if (auto name = text_of(object, "name"); is_name(name)) {
      message.name = std::move(name);
    }
    if (const auto der = from_base64(text_of(object, "certificate"), max_certificate); der && account_format::certificate(*der)) {
      message.certificate = *der;
    }
    return message;
  }
}  // namespace remote_ultra::account_format
