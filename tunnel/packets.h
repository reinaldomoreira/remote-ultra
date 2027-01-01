// What a tunnel sends and when, without sockets or a clock.
#pragma once

#include "tunnel.h"

#include <bitset>
#include <chrono>
#include <optional>

using EVP_CIPHER_CTX = struct evp_cipher_ctx_st;

namespace tunnel {
  enum Lane : std::uint8_t { LANE_VIDEO = 0x11, LANE_CONTROL, LANE_AUDIO, LANE_STREAMS, LANE_PATH };
  enum Step : std::uint8_t { STEP_KEEP_ALIVE, STEP_PROBE, STEP_SEEN, STEP_CHOSEN, STEP_END };

  constexpr std::size_t head_size = 10;  // lane, flow, counter
  constexpr std::size_t overhead = head_size + 16;
  constexpr std::size_t max_payload = 1500;
  constexpr std::size_t max_packet = max_payload + overhead;
  constexpr std::uint8_t max_flows = 16;

  struct CipherFree {
    void operator()(EVP_CIPHER_CTX *context) const;  // erases the key too
  };
  using Cipher = std::unique_ptr<EVP_CIPHER_CTX, CipherFree>;

  class Sealer {
  public:
    explicit Sealer(const Key &key, std::uint64_t counter = 1);
    // Room for size + overhead in packet, which must not overlap payload. Its length, 0 on failure
    std::size_t seal(std::uint8_t lane, std::uint8_t flow, const std::uint8_t *payload, std::size_t size, std::uint8_t *packet);

  private:
    Cipher cipher;
    std::uint64_t counter;
  };

  class Opener {
  public:
    explicit Opener(const Key &key);
    // Room for size - overhead in payload. The payload's length, nothing for a packet that is not valid or came before
    std::optional<std::size_t> open(const std::uint8_t *packet, std::size_t size, std::uint8_t *payload);

  private:
    static constexpr std::uint64_t window = 2048;
    Cipher cipher;
    std::uint64_t newest = 0;
    std::bitset<window> seen;  // by counter % window
  };

  // Finds the path and notices its end. Every call takes the time
  class Path {
  public:
    using Time = std::chrono::milliseconds;  // since any fixed moment

    struct Packet {
      Address to;
      Step step;
    };

    Path(bool host, std::vector<Address> peer, Time now, bool test = false, Time wait = {});
    void received(const Address &from, std::uint8_t step, Time now);  // a valid packet of LANE_PATH; once open only from peer(), before that ignored unless usable()
    void heard(Time now);  // a valid packet of another lane from peer()
    void sent(Time now);  // any packet to peer()
    void used(Time now);  // traffic of the programs, either way
    void finish(End reason);  // the first reason stays
    std::vector<Packet> due(Time now);  // what to send now; also notices the limits
    Time next() const;  // when to call due() again, unless something is received

    State state() const { return current; }
    End end() const { return reason; }
    const Address &peer() const { return chosen; }

  private:
    void open(const Address &address, Time now);

    bool host;
    bool test;
    State current = State::probing;
    End reason = End::none;
    std::vector<Address> candidates;
    std::vector<Packet> answers;
    int seen_left = max_candidates * 50;  // what an honest peer can need; the sender's address of a probe may be false
    Address chosen;
    bool confirmed = false;  // client: the host knows the choice
    Time deadline, next_probe, last_heard {}, last_sent {}, last_used {};
  };

  using StunId = std::array<std::uint8_t, 12>;
  std::array<std::uint8_t, 20> stun_request(const StunId &id);
  std::optional<Address> stun_answer(const std::uint8_t *data, std::size_t size, const StunId &id);  // our public address
}
