/**
 * @file src/remote_ultra/microphone.cpp
 * @brief A client's microphone, played into a virtual device that the host's apps can record from.
 */
// standard includes
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <stop_token>
#include <thread>
#include <utility>

// lib includes
#include <opus/opus.h>

// local includes
#include "microphone.h"
#include "src/config.h"
#include "src/logging.h"
#include "src/network.h"
#include "src/platform/common.h"
#include "src/rtsp.h"
#include "src/stream.h"
#include "stream_access.h"

using namespace std::literals;

namespace remote_ultra::microphone {
  namespace {
    using server_t = SimpleWeb::ServerBase<nvhttp::SunshineHTTPS>;
    using response_t = std::shared_ptr<server_t::Response>;
    using request_t = std::shared_ptr<server_t::Request>;
    using status_e = SimpleWeb::StatusCode;
    using stream_access::stream_t;

    constexpr std::size_t ID_OFFSET = 4;  // after the magic
    constexpr std::size_t SEQUENCE_OFFSET = ID_OFFSET + 8;
    constexpr std::size_t TAG_OFFSET = SEQUENCE_OFFSET + 8;
    constexpr std::size_t HEADER_SIZE = TAG_OFFSET + crypto::cipher::tag_size;
    constexpr std::size_t MAX_PACKET_SIZE = 1400;
    constexpr std::size_t MAX_QUEUED = 32;
    constexpr std::size_t MAX_DEVICE_HEADER = 300;

    constexpr std::size_t BUFFERED_PACKETS = 3;  // 60 ms
    constexpr std::size_t MAX_BUFFERED_PACKETS = 6;
    constexpr std::uint64_t MAX_GAP = 5;  // a longer one is a jump, not a loss to fill

    constexpr auto ACCESS_CHECK_INTERVAL = 1s;

    constexpr auto BUSY = "Another microphone is already in use on this computer."sv;
    constexpr auto NO_STREAM = "The microphone needs a running stream with full access to this computer."sv;
    constexpr auto NO_INPUT = "This computer doesn't let clients type, so it doesn't accept their microphone either."sv;

    /**
     * @brief Everything the microphone keeps, protected by the mutex of the streams.
     */
    struct state_t {
      std::map<const stream_t *, std::shared_ptr<receiver_t>> receivers;  ///< Live as long as the streams, so that turning the microphone off and on allows no replay.
      const stream_t *owner = nullptr;  ///< Stream whose microphone is on.
      bool ready = false;  ///< Whether the owner's device is open.
      std::string device;  ///< Name of the open device, percent-encoded.
      response_t waiting;  ///< Request of the owner that waits for the device.
    };

    /**
     * @brief What the network thread hands to the playback thread. Its mutex is locked last and only for a moment.
     */
    struct line_t {
      std::mutex mutex;  ///< Protects the other members.
      std::condition_variable_any changed;  ///< Signals a new turn or packet.
      std::uint64_t turn = 0;  ///< Times the microphone was turned on or off; changes with the mutex of the streams locked too.
      std::shared_ptr<receiver_t> receiver;  ///< Receiver of the owner, or null.
      std::deque<std::string> packets;  ///< Packets of the owner, not decrypted yet.
      std::atomic_bool open = false;  ///< Whether to accept packets; read without the mutex, so that nobody pays for an unused microphone.
    };

    /**
     * @brief Access the process-wide state.
     *
     * @return State that is never destroyed: streams may outlive static objects.
     */
    state_t &state() {
      static auto *instance = new state_t;  // NOSONAR(cpp:S5025): intentionally leaked
      return *instance;
    }

    /**
     * @brief Access the process-wide line.
     *
     * @return Line that is never destroyed: the network thread may outlive static objects.
     */
    line_t &line() {
      static auto *instance = new line_t;  // NOSONAR(cpp:S5025): intentionally leaked
      return *instance;
    }

    /**
     * @brief Answer a request. The mutex of the streams must be locked.
     *
     * @param response Response to fill.
     * @param status HTTP status.
     * @param text Sentence for the user, if any.
     */
    void reply(const response_t &response, status_e status, std::string_view text = {}) {
      SimpleWeb::CaseInsensitiveMultimap headers {{"X-Remote-Ultra-Microphone", std::to_string(net::map_port(stream::AUDIO_STREAM_PORT))}};
      if (!text.empty()) {
        headers.emplace("Content-Type", "text/plain; charset=utf-8");
      } else if (state().ready && !state().device.empty()) {
        headers.emplace("X-Remote-Ultra-Microphone-Device", state().device);
      }
      response->write(status, text, headers);
    }

    /**
     * @brief Give the microphone to a stream, or to nobody. The mutex of the streams must be locked.
     *
     * @param owner New owner, or null.
     * @param status Answer to the request that still waits for the previous turn.
     * @param text Sentence for the user.
     */
    void set_owner(const stream_t *owner, status_e status, std::string_view text) {
      auto &state = microphone::state();
      state.ready = false;
      if (const auto waiting = std::exchange(state.waiting, nullptr)) {
        reply(waiting, status, text);
      }
      state.owner = owner;

      auto &line = microphone::line();
      const std::scoped_lock lock {line.mutex};
      ++line.turn;
      line.receiver = owner ? state.receivers.at(owner) : nullptr;
      line.packets.clear();
      line.open = false;
      line.changed.notify_all();
    }

    /**
     * @brief Turn the microphone of a stream on. The mutex of the streams must be locked.
     *
     * @param response Response to fill, or to hold until the device is open.
     * @param stream Stream that asks.
     */
    void turn_on(const response_t &response, const stream_t *stream) {
      auto &state = microphone::state();
      if (state.owner != stream) {
        // A client that reconnects takes over from its old stream.
        if (state.owner && state.owner->cert != stream->cert && stream_access::may_use(*state.owner)) {
          return reply(response, status_e::client_error_conflict, BUSY);
        }
        set_owner(stream, status_e::client_error_conflict, BUSY);
      }
      if (state.ready) {
        return reply(response, status_e::success_no_content);
      }
      if (const auto older = std::exchange(state.waiting, response)) {
        reply(older, status_e::client_error_conflict, BUSY);
      }
    }

    /**
     * @brief Play the packets of one stream until its turn ends.
     *
     * @param stop Ends the playback.
     * @param receiver Receiver of the stream to play.
     * @param turn Its turn.
     * @param open Opens the virtual device.
     */
    void serve(const std::stop_token &stop, receiver_t &receiver, std::uint64_t turn, const std::function<opened_t()> &open) {
      auto &line = microphone::line();
      const auto give_up = [&line, turn](std::string_view text) {
        const std::scoped_lock lock {stream_access::mutex()};
        if (line.turn == turn) {
          set_owner(nullptr, status_e::server_error_not_implemented, text);
        }
      };

      // Access can be lowered at any time, and a broken device leads back here.
      const auto ended = [&line, turn]() {
        const std::scoped_lock lock {stream_access::mutex()};
        if (line.turn == turn && !stream_access::may_use(*state().owner)) {
          set_owner(nullptr, status_e::client_error_forbidden, NO_STREAM);
        }
        return line.turn != turn;
      };
      if (ended()) {
        return;
      }

      const auto device = open();
      if (!device) {
        BOOST_LOG(warning) << "No microphone for the client: "sv << device.error();
        return give_up(device.error());
      }
      int error = OPUS_OK;
      const std::unique_ptr<OpusDecoder, decltype(&opus_decoder_destroy)> decoder {opus_decoder_create(SAMPLE_RATE, 1, &error), opus_decoder_destroy};
      if (error != OPUS_OK) {
        return give_up("The host couldn't start the microphone.");
      }
      {
        const std::scoped_lock lock {stream_access::mutex()};
        if (line.turn != turn) {
          return;
        }
        auto &state = microphone::state();
        state.ready = true;
        state.device = SimpleWeb::Percent::encode((*device)->microphone);
        if (state.device.size() > MAX_DEVICE_HEADER) {
          state.device.clear();
        }
        if (const auto waiting = std::exchange(state.waiting, nullptr)) {
          reply(waiting, status_e::success_no_content);
        }
        line.open = true;
      }
      BOOST_LOG(info) << "The client's microphone is on"sv;

      jitter_t jitter;
      std::vector<float> samples(MAX_FRAME_SAMPLES);
      int length = FRAME_SAMPLES;
      bool wait = true;
      auto check_at = std::chrono::steady_clock::now();
      while (true) {
        if (const auto now = std::chrono::steady_clock::now(); now >= check_at) {
          if (ended()) {
            break;
          }
          check_at = now + ACCESS_CHECK_INTERVAL;
        }
        std::deque<std::string> packets;
        {
          std::unique_lock lock {line.mutex};
          if (wait) {
            line.changed.wait_until(lock, stop, check_at, [&line, turn]() {
              return line.turn != turn || !line.packets.empty();
            });
          }
          if (line.turn != turn || stop.stop_requested()) {
            break;
          }
          packets.swap(line.packets);
        }
        for (const auto &packet : packets) {
          if (auto opened = receiver.open(packet)) {
            jitter.push(std::move(*opened));
          }
        }

        const auto frame = jitter.pop();
        wait = !frame;
        if (!frame) {
          continue;
        }
        const bool next_only = frame->lost && !frame->opus.empty();
        const auto decoded = opus_decode_float(decoder.get(), frame->opus.empty() ? nullptr : frame->opus.data(), static_cast<opus_int32>(frame->opus.size()), samples.data(), frame->lost ? length : MAX_FRAME_SAMPLES, next_only);
        if (decoded <= 0) {
          continue;
        }
        length = decoded;
        if (!(*device)->play({samples.data(), static_cast<std::size_t>(decoded)})) {
          BOOST_LOG(warning) << "The virtual microphone stopped working; opening it again"sv;
          break;  // still this stream's turn, so run() starts over
        }
      }
      BOOST_LOG(info) << "The client's microphone is off"sv;
    }

    /**
     * @brief Serve one owner after another.
     *
     * @param stop Ends the thread.
     * @param open Opens the virtual device.
     */
    void run(const std::stop_token &stop, const std::function<opened_t()> &open) {
      platf::set_thread_name("microphone");
      auto &line = microphone::line();
      while (true) {
        std::shared_ptr<receiver_t> receiver;
        std::uint64_t turn;
        {
          std::unique_lock lock {line.mutex};
          line.changed.wait(lock, stop, [&line]() {
            return line.receiver != nullptr;
          });
          if (stop.stop_requested()) {
            return;
          }
          receiver = line.receiver;
          turn = line.turn;
        }
        serve(stop, *receiver, turn, open);
      }
    }

    /**
     * @brief Keep a receiver for every stream, and free the microphone when its stream ends.
     */
    void follow_streams() {
      stream_access::observe({
        [](const stream_t &stream) {
          state().receivers.emplace(&stream, std::make_shared<receiver_t>(stream.key));
        },
        [](const stream_t &stream) {
          if (state().owner == &stream) {
            set_owner(nullptr, status_e::client_error_forbidden, NO_STREAM);
          }
          state().receivers.erase(&stream);
        },
      });
    }

    /**
     * @brief Hash a stream's key for one purpose.
     *
     * @param purpose Label of the purpose.
     * @param rikey Raw `rikey` bytes of the stream.
     * @return SHA-256 of both.
     */
    crypto::sha256_t derive(std::string purpose, const crypto::aes_t &rikey) {
      purpose.append(rikey.begin(), rikey.end());
      return crypto::hash(purpose);
    }

    /**
     * @brief Derive the key that encrypts the packets.
     *
     * @param rikey Raw `rikey` bytes of the stream.
     * @return AES-128 key.
     */
    crypto::aes_t packet_key(const crypto::aes_t &rikey) {
      const auto digest = derive("remote-ultra-microphone-v1", rikey);
      return {digest.begin(), digest.begin() + 16};
    }
  }  // namespace

  const endpoint_t *choose(std::span<const endpoint_t> endpoints, std::span<const std::string_view> wanted, std::span<const std::string> taken) {
    const auto is_taken = [&](const endpoint_t &candidate) {
      return std::ranges::any_of(endpoints, [&](const endpoint_t &endpoint) {
        return endpoint.adapter == candidate.adapter && std::ranges::any_of(taken, [&endpoint](const std::string &sink) {
                 // Windows shows "description (adapter)", and the settings accept the description alone.
                 return !sink.empty() && (sink == endpoint.id || sink == endpoint.name || sink == endpoint.adapter || endpoint.name.starts_with(sink + " ("));
               });
      });
    };
    for (const auto name : wanted) {
      for (const auto &endpoint : endpoints) {
        if (endpoint.name.find(name) != std::string::npos && !is_taken(endpoint)) {
          return &endpoint;
        }
      }
    }
    return nullptr;
  }

  receiver_t::receiver_t(const crypto::aes_t &rikey):
      cipher {packet_key(rikey), false} {
    const auto digest = derive("remote-ultra-microphone-id-v1", rikey);
    std::copy_n(digest.begin(), id.size(), id.begin());
  }

  bool receiver_t::owns(std::string_view packet) const {
    return packet.size() > HEADER_SIZE && packet.size() <= MAX_PACKET_SIZE && std::equal(id.begin(), id.end(), packet.begin() + ID_OFFSET, [](std::uint8_t expected, char byte) {
             return expected == static_cast<std::uint8_t>(byte);
           });
  }

  std::optional<receiver_t::opened_packet_t> receiver_t::open(std::string_view packet) {
    opened_packet_t opened {};
    crypto::aes_t nonce(12);
    for (std::size_t i = 0; i < 8; ++i) {
      nonce[4 + i] = static_cast<std::uint8_t>(packet[SEQUENCE_OFFSET + i]);
      opened.sequence = opened.sequence << 8 | nonce[4 + i];
    }

    const bool is_newest = !seen || opened.sequence > newest;
    const auto age = is_newest ? 0 : newest - opened.sequence;
    if (age >= 64 || (!is_newest && (seen >> age & 1))) {
      return std::nullopt;
    }
    if (cipher.decrypt(packet.substr(TAG_OFFSET), opened.opus, &nonce) || opened.opus.empty()) {
      return std::nullopt;
    }

    // Only now: a forged packet must not move the window.
    if (is_newest) {
      const auto step = opened.sequence - newest;
      seen = step < 64 ? seen << step : 0;
      newest = opened.sequence;
    }
    seen |= std::uint64_t {1} << age;
    return opened;
  }

  void jitter_t::push(receiver_t::opened_packet_t packet) {
    if (packet.sequence < next) {
      return;
    }
    packets.emplace(packet.sequence, std::move(packet.opus));
    // The client's clock runs faster than the device's, or a stall ended: catch up.
    if (packets.size() > MAX_BUFFERED_PACKETS) {
      while (packets.size() > BUFFERED_PACKETS) {
        packets.erase(packets.begin());
      }
      next = packets.begin()->first;
    }
  }

  std::optional<jitter_t::frame_t> jitter_t::pop() {
    if (filling) {
      if (packets.size() < BUFFERED_PACKETS) {
        return std::nullopt;
      }
      filling = false;
      next = packets.begin()->first;
    }
    if (packets.empty()) {
      // Late rather than lost: fill in without skipping it, and give up after a while.
      if (++concealed > BUFFERED_PACKETS) {
        concealed = 0;
        filling = true;
        return std::nullopt;
      }
      return frame_t {{}, true};
    }
    concealed = 0;

    const auto first = packets.begin();
    if (first->first != next && first->first - next <= MAX_GAP) {
      ++next;
      return frame_t {first->first == next ? first->second : std::vector<std::uint8_t> {}, true};
    }
    next = first->first + 1;
    frame_t frame {std::move(first->second), false};
    packets.erase(first);
    return frame;
  }

  void receive(std::string_view packet) {
    auto &line = microphone::line();
    if (!line.open.load(std::memory_order_relaxed)) {
      return;
    }
    const std::scoped_lock lock {line.mutex};
    if (line.open && line.packets.size() < MAX_QUEUED && line.receiver->owns(packet)) {
      line.packets.emplace_back(packet);
      line.changed.notify_all();
    }
  }

  std::shared_ptr<void> mount(server_t &server, std::function<opened_t()> open) {
    [[maybe_unused]] static const auto following = (follow_streams(), true);
    const auto thread = std::make_shared<std::jthread>();

    auto &resource = server.resource["^/remote-ultra/microphone$"];
    resource["POST"] = resource["DELETE"] = [thread, open = std::move(open)](const response_t &response, const request_t &request) {
      const std::scoped_lock lock {stream_access::mutex()};
      const auto *const stream = stream_access::authorize(request->header, nvhttp::client_cert(*request));
      if (!stream) {
        return reply(response, status_e::client_error_forbidden, NO_STREAM);
      }
      if (request->method == "DELETE") {
        if (state().owner == stream) {
          set_owner(nullptr, status_e::client_error_conflict, "The microphone was turned off.");
        }
        return reply(response, status_e::success_no_content);
      }
      if (!config::input.keyboard) {
        return reply(response, status_e::client_error_forbidden, NO_INPUT);
      }
      if (!thread->joinable()) {
        *thread = std::jthread {run, open};
      }
      turn_on(response, stream);
    };

    return {nullptr, [thread](std::nullptr_t) {
              {
                const std::scoped_lock lock {stream_access::mutex()};
                set_owner(nullptr, status_e::server_error_service_unavailable, "The host is shutting down.");
              }
              *thread = {};
            }};
  }
}  // namespace remote_ultra::microphone
