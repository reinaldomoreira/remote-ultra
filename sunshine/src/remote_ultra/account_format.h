/**
 * @file src/remote_ultra/account_format.h
 * @brief The bytes of the optional account, as docs/account-format.md defines them. No files, clock, network or random numbers.
 */
#pragma once

// standard includes
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

// lib includes
#include <boost/asio/ip/address.hpp>
#include <nlohmann/json.hpp>

// local includes
#include "src/crypto.h"

namespace remote_ultra::account_format {
  constexpr std::size_t max_envelope = 196608;  ///< Bytes of an envelope.
  constexpr std::size_t max_list = 131072;  ///< Bytes of a list.
  constexpr std::size_t max_certificate = 2048;  ///< Bytes of a certificate in DER.
  constexpr std::size_t max_name = 64;  ///< Bytes of a device name.
  constexpr std::size_t max_addresses = 16;  ///< Addresses in an answer.
  constexpr std::size_t max_invite = 8192;  ///< Bytes of an envelope of an invitation.

  /**
   * @brief A message or list that is not used. Its text is the code of the format.
   */
  struct refusal_t: std::runtime_error {
    using std::runtime_error::runtime_error;
  };

  // Every text below that is not said to be hexadecimal or base64 holds raw bytes.

  /**
   * @brief Write bytes in lowercase hexadecimal.
   *
   * @param bytes Bytes to write.
   * @return The text.
   */
  std::string to_hex(std::string_view bytes);

  /**
   * @brief Read lowercase hexadecimal of an exact length.
   *
   * @param text Text to read.
   * @param size Bytes it must hold.
   * @return The bytes, or nothing when it is anything else.
   */
  std::optional<std::string> from_hex(std::string_view text, std::size_t size);

  /**
   * @brief Write bytes in standard base64 with padding.
   *
   * @param bytes Bytes to write.
   * @return The text.
   */
  std::string to_base64(std::string_view bytes);

  /**
   * @brief Read base64 that is written in the only right way.
   *
   * @param text Text to read.
   * @param max Most bytes it may hold.
   * @return The bytes, or nothing when it is empty, too long or written differently.
   */
  std::optional<std::string> from_base64(std::string_view text, std::size_t max);

  /**
   * @brief Hash bytes.
   *
   * @param bytes Bytes to hash.
   * @return SHA-256.
   */
  std::string sha256(std::string_view bytes);

  /**
   * @brief Derive a key for one use.
   *
   * @param secret Where it comes from.
   * @param name Use, without the affixes of the format.
   * @param context What else it depends on.
   * @return 32 bytes.
   */
  std::string derive(std::string_view secret, std::string_view name, std::string_view context = {});

  /**
   * @brief Get the public half of an X25519 key.
   *
   * @param private_key Private half.
   * @return Public half.
   */
  std::string public_key(std::string_view private_key);

  /**
   * @brief Keys of a tunnel, one for each direction. Whoever holds them erases them.
   */
  struct tunnel_keys_t {
    std::array<std::uint8_t, 32> client;  ///< For what the client sends.
    std::array<std::uint8_t, 32> host;  ///< For what the host sends.
  };

  /**
   * @brief Derive the keys of a tunnel.
   *
   * @param mine Private key that this side made for the tunnel.
   * @param theirs Public key that the other side made for it.
   * @param client Public key that the client made for it.
   * @param host Public key that the host made for it.
   * @param client_device Public device key of the client.
   * @param host_device Public device key of the host.
   * @return The keys.
   * @throws refusal_t `unreadable`, for a key of low order.
   */
  tunnel_keys_t tunnel_keys(std::string_view mine, std::string_view theirs, std::string_view client, std::string_view host, std::string_view client_device, std::string_view host_device);

  /**
   * @brief Get the address at the mailbox that belongs to a secret.
   *
   * @param secret Address secret.
   * @return Address in hexadecimal.
   */
  std::string topic(std::string_view secret);

  /**
   * @brief Read a join code as a person types it.
   *
   * @param input Typed text.
   * @return The 20 characters.
   * @throws refusal_t `bad_code`.
   */
  std::string normalize_code(std::string_view input);

  /**
   * @brief Keys behind a join code.
   */
  struct join_keys_t {
    std::string listen;  ///< Address secret.
    std::string request;  ///< From the new device to the trusted client.
    std::string answer;  ///< From the trusted client to the new device.
  };

  /**
   * @brief Derive the keys behind a join code.
   *
   * @param code Code from normalize_code().
   * @return The keys.
   */
  join_keys_t join_keys(std::string_view code);

  /**
   * @brief Keys behind the recovery key.
   */
  struct recovery_keys_t {
    std::string listen;  ///< Address secret.
    std::string request;  ///< Seals the requests.
  };

  /**
   * @brief Derive the keys behind the recovery key.
   *
   * @param recovery Recovery key.
   * @return The keys.
   */
  recovery_keys_t recovery_keys(std::string_view recovery);

  /**
   * @brief Seal a message from one device to another.
   *
   * @param from Private key of the sender.
   * @param to Public key of the receiver.
   * @param nonce 12 random bytes, never used twice.
   * @param text Message.
   * @return The envelope.
   * @throws refusal_t `unreadable` when the key of the receiver is none.
   */
  std::string seal_device(std::string_view from, std::string_view to, std::string_view nonce, std::string_view text);

  /**
   * @brief An opened envelope between devices.
   */
  struct opened_t {
    std::string sender;  ///< Public key of the sender, proven.
    std::string text;  ///< Message.
  };

  /**
   * @brief Open a message from another device.
   *
   * @param private_key Private key of this device.
   * @param envelope Envelope.
   * @return Sender and message.
   * @throws refusal_t `too_large` or `unreadable`.
   */
  opened_t open_device(std::string_view private_key, std::string_view envelope);

  constexpr char join_envelope = 2;  ///< First byte of the envelopes of a join.
  constexpr char recovery_envelope = 3;  ///< First byte of a recovery request.
  constexpr char invite_envelope = 4;  ///< First byte of the envelopes of an invitation.

  /**
   * @brief Seal a message with a key that both sides derived.
   *
   * @param kind First byte.
   * @param key Key.
   * @param nonce 12 random bytes, never used twice.
   * @param text Message.
   * @return The envelope.
   */
  std::string seal_shared(char kind, std::string_view key, std::string_view nonce, std::string_view text);

  /**
   * @brief Open a message sealed with a key that both sides derived.
   *
   * @param kind First byte it must have.
   * @param key Key.
   * @param envelope Envelope.
   * @return Message.
   * @throws refusal_t `too_large` or `unreadable`.
   */
  std::string open_shared(char kind, std::string_view key, std::string_view envelope);

  /**
   * @brief Open a secret that the list has for one device.
   *
   * @param name `seed` or `host-recovery`.
   * @param private_key Private key of the device.
   * @param sealed Sealed secret.
   * @return The secret.
   * @throws refusal_t `unreadable`.
   */
  std::string open_secret(std::string_view name, std::string_view private_key, std::string_view sealed);

  /**
   * @brief Read a message.
   *
   * @param bytes Message.
   * @return A JSON object.
   * @throws refusal_t `malformed`.
   */
  nlohmann::json parse(std::string_view bytes);

  /**
   * @brief Read a certificate that is written in the only right way.
   *
   * @param der Certificate in DER.
   * @return The certificate, or null.
   */
  crypto::x509_t certificate(std::string_view der);

  /**
   * @brief Write a certificate in DER.
   *
   * @param x509 Certificate.
   * @return The bytes.
   */
  std::string to_der(const X509 *x509);

  /**
   * @brief Make the name of a computer fit the list.
   *
   * @param name Any text.
   * @return The name without what the list refuses, or `host` when nothing is left.
   */
  std::string fit_name(std::string_view name);

  /**
   * @brief Tell whether a client may try an address that a host sent.
   *
   * @param address Address.
   * @return False for addresses that only mean something on the computer that has them.
   */
  bool is_usable(const boost::asio::ip::address &address);

  /**
   * @brief A device in the list. One of an unknown kind has only its kind and key.
   */
  struct device_t {
    std::string kind;  ///< `client`, `host` or something newer.
    std::string name;  ///< Name, to be shown as plain text.
    std::string certificate;  ///< Certificate in DER.
    std::string key;  ///< Public X25519 key, which identifies it.
    std::string topic;  ///< Address of a host at the mailbox, in hexadecimal.
    std::string secret;  ///< What the list has for this device only: the seed of a client, the recovery key of a host.
  };

  /**
   * @brief A device that was removed.
   */
  struct removed_t {
    std::string key;  ///< Its public X25519 key.
    std::string certificate;  ///< Hash of its certificate.
  };

  /**
   * @brief A replacement of the account key.
   */
  struct link_t {
    std::string from;  ///< Old public key.
    std::string to;  ///< New public key.
    std::string signature;  ///< By the old key.
  };

  /**
   * @brief The list of devices, read.
   */
  struct list_t {
    std::int64_t version;  ///< Version.
    std::string key;  ///< Public account key that signs it.
    std::string recovery_check;  ///< Tells whether a recovery key is of this account.
    std::vector<device_t> devices;  ///< Devices, without the removed ones.
    std::vector<removed_t> removed;  ///< Removed devices, oldest first.
    std::vector<link_t> links;  ///< Replacements of the account key, oldest first.

    /**
     * @brief Find a device.
     *
     * @param device_key Its public key.
     * @return The device, or null.
     */
    [[nodiscard]] const device_t *find(std::string_view device_key) const;
  };

  /**
   * @brief Read a list. This does not check who signed it.
   *
   * @param bytes The list as received.
   * @return The list.
   * @throws refusal_t `too_large`, `malformed` or `newer_format`.
   */
  list_t read_list(std::string_view bytes);

  /**
   * @brief Judge a list.
   *
   * @param trusted Public account key that this device trusts.
   * @param mine The list it has, or nothing right after joining.
   * @param bytes The new list as received.
   * @param signature Its signature.
   * @return `accepted`, `same`, `older`, `conflict`, `bad_signature` or `unknown_key`.
   * @throws refusal_t What read_list() throws.
   */
  std::string judge_list(std::string_view trusted, const std::optional<std::string> &mine, std::string_view bytes, std::string_view signature);

  /**
   * @brief What a list changes in the paired devices of a host.
   */
  struct changes_t {
    std::vector<device_t> pair;  ///< Clients to pair.
    std::vector<std::string> unpair;  ///< Hashes of the certificates to unpair.
  };

  /**
   * @brief Find what an accepted list changes.
   *
   * @param before The previous list, or null right after joining.
   * @param after The accepted list.
   * @return The changes.
   */
  changes_t host_changes(const list_t *before, const list_t &after);

  /**
   * @brief Get the recovery key out of the list.
   *
   * @param list The list.
   * @param private_key Private key of this device.
   * @return The key, or nothing when the list has none for this device or one that is not of this account.
   */
  std::optional<std::string> recovery_key(const list_t &list, std::string_view private_key);

  /**
   * @brief What a host needs to answer.
   */
  struct member_t {
    std::string private_key;  ///< Private X25519 key of the host.
    std::string key;  ///< Public account key it trusts.
    std::string list;  ///< The list it has, as received.
    std::map<std::string, std::map<std::string, std::int64_t>> seen {};  ///< Requests of each client: their id and time.
  };

  /**
   * @brief What a host answers to a request.
   */
  struct verdict_t {
    std::string sender;  ///< Public key to answer to.
    std::string id;  ///< Identifier of the request, in hexadecimal.
    std::string code;  ///< Code of the answer.
    bool attach = false;  ///< Whether the answer carries the list of the host.
    std::string list {};  ///< With `accepted`, the new list. The caller stores it.
    std::string signature {};  ///< With `accepted`, its signature.
    nlohmann::json tunnel {};  ///< With `ring_ok`, the tunnel that the device asks for, not checked; null without one.
  };

  /**
   * @brief Judge a request of another device. Changes only which requests were seen.
   *
   * @param host The host.
   * @param now Current UTC seconds.
   * @param envelope Request.
   * @return What to answer.
   * @throws refusal_t When it gets no answer.
   */
  verdict_t judge_request(member_t &host, std::int64_t now, std::string_view envelope);

  /**
   * @brief Judge a request of somebody who lost every trusted client.
   *
   * @param host The host.
   * @param envelope Request.
   * @return `recovered`, with the list of the host, or `wrong_words`.
   * @throws refusal_t When it gets no answer.
   */
  verdict_t judge_recovery(const member_t &host, std::string_view envelope);

  /**
   * @brief Get the promise that a new device makes about its number.
   *
   * @param nonce Its number, 32 random bytes.
   * @return 32 bytes.
   */
  std::string join_commit(std::string_view nonce);

  /**
   * @brief Get the digits that both screens show.
   *
   * @param join First message of the new device.
   * @param waiting First answer of the trusted client.
   * @param nonce Number of the new device.
   * @return Six digits.
   */
  std::string join_check(std::string_view join, std::string_view waiting, std::string_view nonce);

  /**
   * @brief A new device while it joins.
   */
  struct joining_t {
    std::string answer_key;  ///< Key of the answers.
    std::string join;  ///< The message it sent.
    std::string nonce;  ///< Its number.
    std::string private_key;  ///< Its private X25519 key.
    std::string waiting {};  ///< First answer of the trusted client.
    bool over = false;  ///< Whether a surprise ended it.
  };

  /**
   * @brief What an answer means to a new device.
   */
  struct progress_t {
    std::string code;  ///< `waiting`, `accepted` or `ended`.
    std::string check {};  ///< With `waiting`, the digits.
    std::string list {};  ///< With `accepted`, the list. It counts only once the person said that the digits are equal.
    std::string signature {};  ///< With `accepted`, its signature.
  };

  /**
   * @brief Judge an answer of the trusted client.
   *
   * @param joining The new device.
   * @param envelope Answer.
   * @return What it means.
   * @throws refusal_t When it means nothing, because it is not for this device.
   */
  progress_t judge_join_answer(joining_t &joining, std::string_view envelope);

  /**
   * @brief Make the code of an invitation link.
   *
   * @param secret Address secret of the host.
   * @param key 16 random bytes.
   * @return The 33 bytes that the link holds.
   */
  std::string invite_code(std::string_view secret, std::string_view key);

  /**
   * @brief Write the code of an invitation link as text.
   *
   * @param code Code from invite_code().
   * @return 44 characters.
   */
  std::string invite_text(std::string_view code);

  /**
   * @brief Keys behind an invitation link.
   */
  struct invite_keys_t {
    std::string request;  ///< From the friend to the host.
    std::string answer;  ///< From the host to the friend.
  };

  /**
   * @brief Derive the keys behind an invitation link.
   *
   * @param code Code from invite_code().
   * @return The keys.
   */
  invite_keys_t invite_keys(std::string_view code);

  /**
   * @brief Get the promise that a friend makes about their random bytes.
   *
   * @param nonce The 32 random bytes.
   * @return 32 bytes.
   */
  std::string invite_commit(std::string_view nonce);

  /**
   * @brief Get the promise that the host makes about its certificate, which only an approval reveals.
   *
   * @param salt 32 random bytes.
   * @param certificate Certificate in DER.
   * @return 32 bytes.
   */
  std::string invite_host(std::string_view salt, std::string_view certificate);

  /**
   * @brief Get the number that the friend tells to the owner of the host.
   *
   * @param ask First message of the friend.
   * @param waiting First answer of the host.
   * @param nonce Random bytes of the friend.
   * @return Four digits.
   */
  std::string invite_check(std::string_view ask, std::string_view waiting, std::string_view nonce);

  /**
   * @brief A message of a friend. What is missing or wrong is empty.
   */
  struct invite_message_t {
    std::string text;  ///< The message as received.
    std::string type {};  ///< `ask`, `open` or something else.
    std::string id {};  ///< Identifier of the request, in hexadecimal. Never empty.
    std::string commit {};  ///< Of `ask`, the promise.
    std::string nonce {};  ///< Of `open`, the random bytes.
    std::string name {};  ///< Of `ask`, the name of the device, to be shown as plain text.
    std::string certificate {};  ///< Of `ask`, the certificate of the device in DER.
  };

  /**
   * @brief Open and read a message of a friend.
   *
   * @param key Key from the friend to the host.
   * @param envelope Envelope.
   * @return The message.
   * @throws refusal_t `too_large`, `unreadable` or `malformed`, when it gets no answer.
   */
  invite_message_t read_invite_message(std::string_view key, std::string_view envelope);
}  // namespace remote_ultra::account_format
