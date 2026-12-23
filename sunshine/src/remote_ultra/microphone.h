/**
 * @file src/remote_ultra/microphone.h
 * @brief A client's microphone, played into a virtual device that the host's apps can record from.
 */
#pragma once

// standard includes
#include <array>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// local includes
#include "src/crypto.h"
#include "src/nvhttp.h"

namespace remote_ultra::microphone {
  constexpr int SAMPLE_RATE = 48000;  ///< Sample rate of the mono sound the client sends.
  constexpr int FRAME_SAMPLES = SAMPLE_RATE / 50;  ///< Samples of a 20 ms packet.
  constexpr int MAX_FRAME_SAMPLES = SAMPLE_RATE * 120 / 1000;  ///< Longest packet Opus allows.

  /**
   * @brief Playback side of a virtual audio cable. Opened, used and destroyed on one thread.
   */
  class device_t {
  public:
    virtual ~device_t() = default;

    /**
     * @brief Queue sound, then wait until one or two FRAME_SAMPLES are left to play. This paces the caller.
     *
     * @param samples Mono samples, up to MAX_FRAME_SAMPLES.
     * @return False when the device is gone or stuck.
     */
    virtual bool play(std::span<const float> samples) = 0;

    std::string microphone;  ///< Name in the microphone list of the host's apps; empty if unknown.
  };

  /**
   * @brief Open device, or a sentence for the user, up to 300 characters, about what is missing.
   */
  using opened_t = std::expected<std::unique_ptr<device_t>, std::string>;

  /**
   * @brief Open the virtual microphone of this system. May take seconds.
   *
   * @return The device, or why there is none.
   */
  opened_t open_device();

  /**
   * @brief Audio output of the host.
   */
  struct endpoint_t {
    std::string id;  ///< Unique identifier.
    std::string name;  ///< Name the user sees.
    std::string adapter;  ///< Name of the device it belongs to.
  };

  /**
   * @brief Choose the output that feeds a virtual microphone.
   *
   * @param endpoints Outputs of the host.
   * @param wanted Parts of known names, best first.
   * @param taken Identifiers or names of the outputs the host streams sound from: the client would hear itself there.
   * @return The output, or null.
   */
  const endpoint_t *choose(std::span<const endpoint_t> endpoints, std::span<const std::string_view> wanted, std::span<const std::string> taken);

  /**
   * @brief Opens the packets of one stream, each at most once.
   */
  class receiver_t {
  public:
    /**
     * @brief Derive the keys of a stream.
     *
     * @param rikey Raw `rikey` bytes of the stream.
     */
    explicit receiver_t(const crypto::aes_t &rikey);

    /**
     * @brief Check cheaply whether a packet has a valid size and names this stream.
     *
     * @param packet Packet that is_packet() accepted.
     * @return Whether it does; its sender may still be anyone.
     */
    [[nodiscard]] bool owns(std::string_view packet) const;

    /**
     * @brief Authenticated content of a packet.
     */
    struct opened_packet_t {
      std::uint64_t sequence;  ///< Number of the packet.
      std::vector<std::uint8_t> opus;  ///< Encoded sound.
    };

    /**
     * @brief Decrypt a packet.
     *
     * @param packet Packet that owns() accepted.
     * @return Its content, or nothing when it is forged, repeated or too old.
     */
    std::optional<opened_packet_t> open(std::string_view packet);

  private:
    std::array<std::uint8_t, 8> id;
    crypto::cipher::gcm_t cipher;
    std::uint64_t newest = 0;
    std::uint64_t seen = 0;  // bit n: newest - n has arrived
  };

  /**
   * @brief Puts packets back in order and absorbs uneven arrival.
   */
  class jitter_t {
  public:
    /**
     * @brief What to play next.
     */
    struct frame_t {
      std::vector<std::uint8_t> opus;  ///< Packet to decode; if `lost`, the one after the missing packet, or empty.
      bool lost;  ///< Whether to fill a gap.
    };

    /**
     * @brief Add a packet.
     *
     * @param packet Packet to add; dropped if its turn has passed.
     */
    void push(receiver_t::opened_packet_t packet);

    /**
     * @brief Take the next piece of sound.
     *
     * @return The piece, or nothing until enough packets have arrived.
     */
    std::optional<frame_t> pop();

  private:
    std::map<std::uint64_t, std::vector<std::uint8_t>> packets;
    std::uint64_t next = 0;
    std::size_t concealed = 0;
    bool filling = true;
  };

  /**
   * @brief Check whether a datagram on the audio port is microphone sound rather than a ping.
   *
   * @param packet Received bytes.
   * @return Whether it is.
   */
  inline bool is_packet(std::string_view packet) {
    return packet.starts_with("RUM1");
  }

  /**
   * @brief Hand a packet to the thread that plays it. Neither decrypts nor waits for the device.
   *
   * @param packet Packet that is_packet() accepted; dropped unless the microphone it names is on.
   */
  void receive(std::string_view packet);

  /**
   * @brief Let a stream turn its microphone on.
   *
   * @param is_running Whether the stream is running. Called until the returned guard is destroyed.
   * @param rikey Raw `rikey` bytes of the stream.
   * @param cert Certificate of the client that owns the stream.
   * @return Guard that turns the microphone off and ends the permission when destroyed.
   */
  [[nodiscard]] std::shared_ptr<void> track(std::function<bool()> is_running, const crypto::aes_t &rikey, std::string cert);

  /**
   * @brief Serve the microphone switch. Call before the server starts.
   *
   * @param server Server that receives the resource.
   * @param open Opens the virtual device.
   * @return Guard that ends the playback thread; destroy it before the server.
   */
  [[nodiscard]] std::shared_ptr<void> mount(SimpleWeb::ServerBase<nvhttp::SunshineHTTPS> &server, std::function<opened_t()> open = open_device);
}  // namespace remote_ultra::microphone
