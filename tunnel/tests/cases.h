// The library's tests. Host and client build the library themselves, so both run these, each in its own framework.
// A case returns what failed, or an empty text. Everything stays on loopback and waits for conditions, up to a deadline.
#pragma once

#include "../packets.h"
#include "../sockets.h"

#include <condition_variable>
#include <map>
#include <mutex>
#include <set>
#include <thread>

namespace tunnel_cases {
  using namespace tunnel;
  using namespace std::chrono_literals;
  using Bytes = std::vector<std::uint8_t>;

#define TUNNEL_CHECK(condition) \
  do { \
    if (!(condition)) { \
      return "line " + std::to_string(__LINE__) + ": " + #condition; \
    } \
  } while (false)

  inline Bytes bytes(const std::string &text) {
    return {text.begin(), text.end()};
  }

  inline Bytes sealed(Sealer &sealer, const std::string &text, std::uint8_t lane = LANE_VIDEO, std::uint8_t flow = 0) {
    Bytes packet(text.size() + overhead);
    const auto payload = bytes(text);
    packet.resize(sealer.seal(lane, flow, payload.data(), payload.size(), packet.data()));
    return packet;
  }

  // The payload, or "refused"
  inline std::string opened(Opener &opener, const Bytes &packet) {
    Bytes payload(max_packet);
    const auto size = opener.open(packet.data(), packet.size(), payload.data());
    return size ? std::string(payload.begin(), payload.begin() + std::ptrdiff_t(*size)) : "refused";
  }

  constexpr Key KEY {1, 2, 3};
  constexpr Key OTHER_KEY {4, 5, 6};

  // --- packets

  inline std::string changed_packets_are_refused() {
    Sealer sealer {KEY};
    Opener opener {KEY};
    const auto good = sealed(sealer, "hello", LANE_CONTROL, 7);
    TUNNEL_CHECK(good.size() == 5 + overhead);
    TUNNEL_CHECK(good[0] == LANE_CONTROL && good[1] == 7);
    for (std::size_t i = 0; i < good.size(); i++) {
      auto bad = good;
      bad[i] ^= 1;
      TUNNEL_CHECK(opened(opener, bad) == "refused");
    }
    TUNNEL_CHECK(opened(opener, good) == "hello");
    return {};
  }

  inline std::string wrong_lengths_are_refused() {
    Sealer sealer {KEY};
    Opener opener {KEY};
    const auto good = sealed(sealer, "hello");
    for (std::size_t size = 0; size < good.size(); size++) {
      TUNNEL_CHECK(opened(opener, Bytes(good.begin(), good.begin() + std::ptrdiff_t(size))) == "refused");
    }
    auto longer = good;
    longer.push_back(0);
    TUNNEL_CHECK(opened(opener, longer) == "refused");
    TUNNEL_CHECK(opened(opener, Bytes(max_packet + 1)) == "refused");
    TUNNEL_CHECK(opened(opener, sealed(sealer, "")).empty());
    TUNNEL_CHECK(opened(opener, sealed(sealer, std::string(max_payload, 'a'))).size() == max_payload);
    TUNNEL_CHECK(sealed(sealer, std::string(max_payload + 1, 'a')).empty());
    return {};
  }

  inline std::string another_key_is_refused() {
    Sealer sealer {OTHER_KEY};
    Opener opener {KEY};
    TUNNEL_CHECK(opened(opener, sealed(sealer, "hello")) == "refused");
    return {};
  }

  inline std::string reordered_packets_open_once() {
    Sealer sealer {KEY};
    Opener opener {KEY};
    std::vector<Bytes> packets;
    for (int i = 0; i < 2049; i++) {
      packets.push_back(sealed(sealer, std::to_string(i)));
    }
    TUNNEL_CHECK(opened(opener, packets[2048]) == "2048");
    TUNNEL_CHECK(opened(opener, packets[0]) == "refused");  // 2,048 behind
    for (int i = 2047; i > 0; i--) {
      TUNNEL_CHECK(opened(opener, packets[i]) == std::to_string(i));
    }
    for (const auto &packet : packets) {
      TUNNEL_CHECK(opened(opener, packet) == "refused");
    }
    return {};
  }

  inline std::string a_jump_forgets_only_what_is_too_old() {
    Sealer first {KEY};
    Sealer later {KEY, 1000};
    Sealer ahead {KEY, 1'000'000};
    Opener opener {KEY};
    const auto one = sealed(first, "1");
    const auto two = sealed(first, "2");
    TUNNEL_CHECK(opened(opener, one) == "1");
    TUNNEL_CHECK(opened(opener, sealed(later, "1000")) == "1000");
    TUNNEL_CHECK(opened(opener, one) == "refused");
    TUNNEL_CHECK(opened(opener, two) == "2");
    TUNNEL_CHECK(opened(opener, sealed(ahead, "far")) == "far");
    TUNNEL_CHECK(opened(opener, sealed(first, "3")) == "refused");
    TUNNEL_CHECK(opened(opener, sealed(ahead, "next")) == "next");
    return {};
  }

  // --- the path

  inline const Address A {"203.0.113.7", 50000};
  inline const Address B {"198.51.100.9", 40000};
  inline const Address C {"192.0.2.1", 30000};

  // "probe 203.0.113.7:50000, ..."
  inline std::string text(const std::vector<Path::Packet> &packets) {
    const char *names[] {"keep-alive", "probe", "seen", "chosen", "end"};
    std::string all;
    for (const auto &packet : packets) {
      all += (all.empty() ? "" : ", ") + std::string {names[packet.step]} + " " + packet.to.ip;
    }
    return all;
  }

  inline Path open_path(bool host) {
    Path path {host, {A}, 0ms};
    path.due(0ms);
    path.received(A, host ? STEP_CHOSEN : STEP_SEEN, 0ms);
    if (!host) {
      path.received(A, STEP_KEEP_ALIVE, 0ms);
    }
    path.due(0ms);
    path.sent(0ms);
    return path;
  }

  inline std::string client_takes_the_first_path_that_works() {
    Path path {false, {A, B}, 0ms};
    TUNNEL_CHECK(path.next() == 0ms);
    TUNNEL_CHECK(text(path.due(0ms)) == "probe 203.0.113.7, probe 198.51.100.9");
    TUNNEL_CHECK(path.next() == 200ms);
    path.received(B, STEP_PROBE, 100ms);
    TUNNEL_CHECK(text(path.due(100ms)) == "seen 198.51.100.9");
    TUNNEL_CHECK(path.state() == State::probing);
    path.received(B, STEP_SEEN, 150ms);
    TUNNEL_CHECK(path.state() == State::open && path.peer().ip == B.ip);
    TUNNEL_CHECK(text(path.due(150ms)) == "chosen 198.51.100.9");
    TUNNEL_CHECK(path.due(349ms).empty());
    TUNNEL_CHECK(text(path.due(350ms)) == "chosen 198.51.100.9");  // the host didn't confirm it yet
    path.heard(360ms);
    TUNNEL_CHECK(path.due(560ms).empty());
    return {};
  }

  inline std::string host_waits_for_the_choice() {
    Path path {true, {A}, 0ms};
    path.received(A, STEP_SEEN, 0ms);
    path.received(A, STEP_KEEP_ALIVE, 0ms);
    path.received(A, STEP_END, 0ms);
    TUNNEL_CHECK(path.state() == State::probing);
    path.received(C, STEP_PROBE, 0ms);
    TUNNEL_CHECK(text(path.due(0ms)) == "seen 192.0.2.1, probe 203.0.113.7");
    path.received(C, STEP_CHOSEN, 10ms);  // a router may use another address than STUN saw
    TUNNEL_CHECK(path.state() == State::open && path.peer().ip == C.ip);
    TUNNEL_CHECK(text(path.due(10ms)) == "keep-alive 192.0.2.1");
    path.received(C, STEP_CHOSEN, 20ms);
    TUNNEL_CHECK(text(path.due(20ms)) == "keep-alive 192.0.2.1");
    TUNNEL_CHECK(path.due(300ms).empty());
    return {};
  }

  inline std::string probes_get_two_hundred_answers() {
    Path path {true, {}, 0ms};
    for (int i = 0; i < 300; i++) {
      path.received(A, STEP_PROBE, 0ms);
    }
    TUNNEL_CHECK(path.due(0ms).size() == 200);
    return {};
  }

  inline std::string only_a_usable_address_becomes_the_path() {
    for (const bool host : {true, false}) {
      Path path {host, {}, 0ms};
      for (const auto &from : {Address {"192.168.1.5", 50000}, Address {"127.0.0.1", 50000}, Address {"203.0.113.7", 53}}) {
        path.received(from, STEP_PROBE, 0ms);
        path.received(from, STEP_SEEN, 0ms);
        path.received(from, STEP_CHOSEN, 0ms);
      }
      TUNNEL_CHECK(path.due(0ms).empty() && path.state() == State::probing);
    }
    return {};
  }

  inline std::string a_waiting_side_only_answers() {
    Path path {true, {A}, 0ms, false, 2s};
    TUNNEL_CHECK(path.due(0ms).empty());
    TUNNEL_CHECK(path.next() == 2s);
    path.received(B, STEP_PROBE, 1s);
    TUNNEL_CHECK(text(path.due(1s)) == "seen 198.51.100.9");
    TUNNEL_CHECK(text(path.due(2s)) == "probe 203.0.113.7");
    return {};
  }

  inline std::string no_path_ends_after_ten_seconds() {
    Path path {false, {A}, 0ms};
    int probes = 0;
    for (auto now = 0ms; now < 10s; now = path.next()) {
      probes += int(path.due(now).size());
      TUNNEL_CHECK(path.state() == State::probing);
      TUNNEL_CHECK(path.next() > now);
    }
    TUNNEL_CHECK(probes == 50);
    TUNNEL_CHECK(path.due(10s).empty());
    TUNNEL_CHECK(path.state() == State::ended && path.end() == End::no_path);
    return {};
  }

  inline std::string silence_ends_after_twenty_seconds() {
    auto path = open_path(true);
    path.used(19s);
    path.due(19999ms);
    TUNNEL_CHECK(path.state() == State::open);
    path.due(20s);
    TUNNEL_CHECK(path.end() == End::silent);
    return {};
  }

  inline std::string an_unused_path_is_kept_for_two_minutes() {
    auto path = open_path(false);
    int kept = 0;
    for (auto now = 1000ms; now < 2min; now += 1s) {
      path.received(A, STEP_KEEP_ALIVE, now);
      const auto packets = path.due(now);
      if (!packets.empty()) {
        TUNNEL_CHECK(text(packets) == "keep-alive 203.0.113.7");
        path.sent(now);
        kept++;
      }
      TUNNEL_CHECK(path.state() == State::open);
    }
    TUNNEL_CHECK(kept == 23);
    path.due(2min);
    TUNNEL_CHECK(path.end() == End::idle);
    return {};
  }

  inline std::string the_first_end_stays() {
    auto path = open_path(false);
    path.received(A, STEP_END, 1s);
    path.finish(End::error);
    path.received(A, STEP_SEEN, 1s);
    TUNNEL_CHECK(path.state() == State::ended && path.end() == End::closed);
    TUNNEL_CHECK(path.due(1min).empty());
    return {};
  }

  // --- STUN

  constexpr StunId STUN_ID {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};

  // mapped: an attribute's family, port and address, not yet mixed with cookie and id
  inline Bytes stun_packet(const Bytes &mapped, const StunId &id = STUN_ID) {
    Bytes packet {0x01, 0x01, 0, std::uint8_t(8 + 4 + mapped.size()), 0x21, 0x12, 0xA4, 0x42};
    packet.insert(packet.end(), id.begin(), id.end());
    const Bytes other {0x80, 0x22, 0, 3, 'a', 'b', 'c', 0};  // one that nobody asked for, padded
    packet.insert(packet.end(), other.begin(), other.end());
    packet.insert(packet.end(), {0x00, 0x20, 0, std::uint8_t(mapped.size())});
    for (std::size_t i = 0; i < mapped.size(); i++) {
      packet.push_back(i < 2 ? mapped[i] : mapped[i] ^ packet[i < 4 ? 4 + i - 2 : 4 + i - 4]);
    }
    return packet;
  }

  inline std::string stun_answers_are_read() {
    const Bytes v4 {0, 1, 0xC3, 0x50, 203, 0, 113, 7};
    const Bytes v6 {0, 2, 0xC3, 0x50, 0x20, 0x01, 0x0D, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 7};
    for (const auto &[mapped, ip] : {std::pair {v4, "203.0.113.7"}, std::pair {v6, "2001:db8::7"}}) {
      const auto packet = stun_packet(mapped);
      const auto address = stun_answer(packet.data(), packet.size(), STUN_ID);
      TUNNEL_CHECK(address && address->ip == ip && address->port == 50000);
    }
    return {};
  }

  inline std::string bad_stun_answers_are_refused() {
    const auto good = stun_packet({0, 1, 0xC3, 0x50, 203, 0, 113, 7});
    const auto refused = [](const Bytes &packet) {
      return !stun_answer(packet.data(), packet.size(), STUN_ID);
    };
    for (std::size_t size = 0; size < good.size(); size++) {
      Bytes cut {good.begin(), good.begin() + std::ptrdiff_t(size)};
      TUNNEL_CHECK(refused(cut));
      if (size >= 20) {
        cut[3] = std::uint8_t(size - 20);  // with a length that fits
        TUNNEL_CHECK(refused(cut));
      }
    }
    TUNNEL_CHECK(refused(stun_packet({0, 1, 0xC3, 0x50, 203, 0, 113, 7}, StunId {})));
    TUNNEL_CHECK(refused(stun_packet({0, 3, 0xC3, 0x50, 203, 0, 113, 7})));
    TUNNEL_CHECK(refused(stun_packet({0, 2, 0xC3, 0x50, 203, 0, 113, 7})));
    auto long_attribute = good;
    long_attribute[22] = 0xFF;
    TUNNEL_CHECK(refused(long_attribute));
    return {};
  }

  // --- two tunnels in one process

  constexpr auto DEADLINE = 20s;

  // What a program does with its sockets: it waits, but not for ever
  inline void make_blocking(Socket &socket) {
#ifdef _WIN32
    u_long off = 0;
    ioctlsocket(socket.get(), FIONBIO, &off);
    const DWORD timeout = 20'000;
#else
    fcntl(socket.get(), F_SETFL, 0);
    const timeval timeout {20, 0};
#endif
    setsockopt(socket.get(), SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&timeout), sizeof(timeout));
    setsockopt(socket.get(), SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char *>(&timeout), sizeof(timeout));
  }

  inline Endpoint local(std::uint16_t port) {
    return Endpoint {Address {"127.0.0.1", port}};
  }

  inline Socket program(int type) {
    auto socket = make_socket(type, local(0));
    make_blocking(socket);
    return socket;
  }

  inline Socket service() {
    auto socket = program(SOCK_STREAM);
    ::listen(socket.get(), 64);
    return socket;
  }

  inline Socket accepted(Socket &service, Endpoint *from = nullptr) {
    Endpoint peer;
    peer.size = sizeof(peer.storage);
    PollEntry entry {service.get(), POLLIN, 0};
    if (poll_sockets(&entry, 1, 20'000) <= 0) {  // accept() of Windows knows no deadline
      return {};
    }
    Socket socket {::accept(service.get(), peer.get(), &peer.size)};
    if (socket) {
      make_blocking(socket);
    }
    if (from) {
      *from = peer;
    }
    return socket;
  }

  inline Socket connected(std::uint16_t port) {
    auto socket = program(SOCK_STREAM);
    return socket.connect(local(port)) ? std::move(socket) : Socket {};
  }

  inline bool send_all(Socket &socket, const std::string &data) {
    for (std::size_t sent = 0; sent < data.size();) {
      const int size = socket.send(data.data() + sent, data.size() - sent);
      if (size <= 0) {
        return false;
      }
      sent += std::size_t(size);
    }
    return true;
  }

  inline void close_sending(Socket &socket) {
    ::shutdown(socket.get(), 1);
  }

  // Up to size bytes, less if the other side closes. An error adds "!"
  inline std::string read_up_to(Socket &socket, std::size_t size) {
    std::string all;
    std::vector<char> part(65536);
    while (all.size() < size) {
      const int length = socket.receive(part.data(), std::min(part.size(), size - all.size()));
      if (length < 0) {
        return all + "!";
      }
      if (length == 0) {
        break;
      }
      all.append(part.data(), std::size_t(length));
    }
    return all;
  }

  inline std::string datagram(Socket &socket, Endpoint *from = nullptr) {
    std::array<char, 2000> data;
    const int size = socket.receive(data.data(), data.size(), from);
    return size < 0 ? "!" : std::string(data.data(), std::size_t(size));
  }

  inline std::string pattern(std::size_t size, unsigned seed) {
    std::string data(size, '\0');
    for (auto &byte : data) {
      seed = seed * 1103515245 + 12345;
      byte = char(seed >> 16);
    }
    return data;
  }

  // Undoes what a case changed for all tunnels
  struct Restore {
    ~Restore() {
      clock_ahead = 0;
      may_join = true;
    }
  };

  struct Pair {
    bool started = start_sockets();
    std::array<Socket, 3> streams {service(), service(), service()};
    std::array<Socket, 3> datagrams {program(SOCK_DGRAM), program(SOCK_DGRAM), program(SOCK_DGRAM)};
    std::mutex mutex;
    std::condition_variable changed;
    std::array<State, 2> states {State::waiting, State::waiting};
    std::array<End, 2> ends {End::none, End::none};
    std::array<std::vector<Address>, 2> candidates;
    std::unique_ptr<Tunnel> host;
    std::unique_ptr<Tunnel> client;

    Pair() {
      Config config;
      config.test = true;
      config.changed = note(1);
      client = Tunnel::create(config);
      config.host = true;
      config.changed = note(0);
      for (int i = 0; i < 3; i++) {
        config.services[HTTP + i] = streams[i].local().port();
        config.services[VIDEO + i] = datagrams[i].local().port();
      }
      host = Tunnel::create(config);
      if (host && client) {
        candidates = {host->candidates(), client->candidates()};
      }
    }

    std::function<void(State, End)> note(int side) {
      return [this, side](State state, End end) {
        const std::lock_guard lock {mutex};
        states[side] = state;
        ends[side] = end;
        changed.notify_all();
      };
    }

    bool wait_for(int side, State state) {
      std::unique_lock lock {mutex};
      return changed.wait_for(lock, DEADLINE, [&] {
        return states[side] == state;
      });
    }

    bool open() {
      if (!host || !client) {
        return false;
      }
      host->start(KEY, OTHER_KEY, candidates[1]);
      client->start(OTHER_KEY, KEY, candidates[0]);
      return wait_for(0, State::open) && wait_for(1, State::open);
    }

    std::uint16_t port(Service service) const {
      return client->ports()[service];
    }
  };

  inline std::string datagrams_find_their_program() {
    Pair pair;
    TUNNEL_CHECK(pair.open());
    TUNNEL_CHECK(pair.host->state() == State::open && usable(pair.host->peer(), true));
    std::array<Socket, 2> programs {program(SOCK_DGRAM), program(SOCK_DGRAM)};
    for (int lane = 0; lane < 3; lane++) {
      const auto to = local(pair.port(Service(VIDEO + lane)));
      std::array<Endpoint, 2> seen;
      for (int i = 0; i < 2; i++) {
        const auto question = "question " + std::to_string(lane) + std::to_string(i);
        TUNNEL_CHECK(programs[i].send(question.data(), question.size(), &to) > 0);
        TUNNEL_CHECK(datagram(pair.datagrams[lane], &seen[i]) == question);
      }
      TUNNEL_CHECK(!(seen[0] == seen[1]));
      for (int i = 1; i >= 0; i--) {
        const auto answer = "answer " + std::to_string(lane) + std::to_string(i);
        TUNNEL_CHECK(pair.datagrams[lane].send(answer.data(), answer.size(), &seen[i]) > 0);
        Endpoint from;
        TUNNEL_CHECK(datagram(programs[i], &from) == answer);
        TUNNEL_CHECK(from == to);
      }
    }
    return {};
  }

  inline std::string a_seventeenth_program_waits_for_an_idle_flow() {
    Restore restore;
    Pair pair;
    TUNNEL_CHECK(pair.open());
    const auto to = local(pair.port(CONTROL));
    std::vector<Socket> programs;
    std::vector<std::uint16_t> seen;
    const auto passes = [&](int i, const std::string &text) {
      Endpoint from;
      const bool passed = programs[i].send(text.data(), text.size(), &to) > 0 && datagram(pair.datagrams[1], &from) == text;
      seen.push_back(from.port());
      return passed;
    };
    for (int i = 0; i < 17; i++) {
      programs.push_back(program(SOCK_DGRAM));
    }
    for (int i = 0; i < 16; i++) {
      TUNNEL_CHECK(passes(i, "hi"));
      TUNNEL_CHECK(std::count(seen.begin(), seen.end(), seen[i]) == 1);
    }
    TUNNEL_CHECK(programs[16].send("early", 5, &to) == 5);
    TUNNEL_CHECK(passes(0, "after it"));  // and "early" didn't come
    clock_ahead += 11'000;
    for (int i = 1; i < 16; i++) {
      if (i != 7) {
        TUNNEL_CHECK(passes(i, "still here"));
      }
    }
    TUNNEL_CHECK(passes(0, "still here"));
    TUNNEL_CHECK(passes(16, "late"));
    TUNNEL_CHECK(seen.back() == seen[7]);
    return {};
  }

  // Sends frames as the host does, in joined parts, and says how many of the packets arrive. Each has its number
  inline std::string send_frames(Pair &pair, const std::vector<int> &frames, int &arrived) {
    auto receiver = program(SOCK_DGRAM);
    const auto to = local(pair.port(VIDEO));
    TUNNEL_CHECK(receiver.send("PING", 4, &to) == 4);
    Endpoint from;
    TUNNEL_CHECK(datagram(pair.datagrams[0], &from) == "PING");

    std::mutex mutex;
    std::condition_variable heard;
    int ends = 0;  // frames that the receiver saw the end of
    bool wrong = false;
    std::set<int> numbers;
    std::thread receives {[&] {
      while (true) {
        const auto packet = datagram(receiver);
        const std::lock_guard lock {mutex};
        int number = 0;
        std::memcpy(&number, packet.data(), std::min(packet.size(), sizeof(number)));
        if (packet.size() == 5) {
          ends = std::max(ends, number);
          heard.notify_all();
          if (number == int(frames.size())) {
            return;
          }
        } else if (packet.size() != 1040 || packet.substr(4) != pattern(1036, unsigned(number)) || !numbers.insert(number).second) {
          wrong = true;
          if (packet == "!") {
            return;
          }
        }
      }
    }};
    const auto numbered = [](int number, const std::string &rest) {
      Bytes packet(4);
      std::memcpy(packet.data(), &number, 4);
      packet.insert(packet.end(), rest.begin(), rest.end());
      return packet;
    };
    int number = 0;
    for (std::size_t frame = 1; frame <= frames.size(); frame++) {
      Outbox outbox;
      for (int i = 0; i < frames[frame - 1]; i++, number++) {
        const auto packet = numbered(number, pattern(1036, unsigned(number)));
        outbox.push(packet.data(), packet.size());
      }
      while (!outbox.empty()) {
        outbox.flush(pair.datagrams[0], from);
      }
      const auto end = numbered(int(frame), "e");
      std::unique_lock lock {mutex};
      do {
        pair.datagrams[0].send(end.data(), end.size(), &from);
      } while (!heard.wait_for(lock, 20ms, [&] {
        return ends >= int(frame) || wrong;
      }));
      if (wrong) {
        break;
      }
    }
    if (wrong) {
      receiver.send("!", 1, &to);
      const auto last = numbered(int(frames.size()), "e");
      pair.datagrams[0].send(last.data(), last.size(), &from);
    }
    receives.join();
    TUNNEL_CHECK(!wrong);
    arrived = int(numbers.size());
    return {};
  }

  inline std::string an_outbox_keeps_datagrams_of_all_lengths_apart() {
    auto from = program(SOCK_DGRAM);
    auto to = program(SOCK_DGRAM);
    const std::vector<std::size_t> lengths {100, 100, 50, 200, 200, 300, 1, 1, 0, 200};
    Outbox outbox;
    for (std::size_t i = 0; i < lengths.size(); i++) {
      const auto text = pattern(lengths[i], unsigned(i));
      outbox.push(reinterpret_cast<const std::uint8_t *>(text.data()), text.size());
    }
    outbox.flush(from, to.local());
    TUNNEL_CHECK(outbox.empty());
    for (std::size_t i = 0; i < lengths.size(); i++) {
      TUNNEL_CHECK(datagram(to) == pattern(lengths[i], unsigned(i)));
    }
    return {};
  }

#if defined(_WIN32) || defined(__linux__)
  inline std::string datagrams_leave_joined_also_after_a_failure() {
    auto from = program(SOCK_DGRAM);
    auto to = program(SOCK_DGRAM);
    const Bytes data(250);
    const std::uint16_t sizes[] {100, 100, 50};
    TUNNEL_CHECK(from.send_joined(data.data(), sizes, 3, Endpoint {Address {"::1", 50000}}) == 1);  // fails on an IPv4 socket
    TUNNEL_CHECK(from.send_joined(data.data(), sizes, 3, to.local()) == 3);
    return {};
  }
#endif

  // Has room for some datagrams, then for none
  struct NarrowSocket {
    std::size_t room = 0;
    std::string sent;

    std::size_t send_joined(const std::uint8_t *data, const std::uint16_t *sizes, std::size_t count, const Endpoint &) {
      const auto taken = std::min(room, count);
      for (std::size_t i = 0; i < taken; data += sizes[i++]) {
        sent.append(data, data + sizes[i]);
      }
      room -= taken;
      return taken;
    }
  };

  inline std::string an_outbox_goes_on_where_it_was_blocked() {
    NarrowSocket socket;
    Outbox outbox;
    std::string all;
    const auto push = [&](int count) {
      for (int i = 0; i < count; i++) {
        const auto text = pattern(all.size() % 90 + 10, unsigned(all.size()));
        outbox.push(reinterpret_cast<const std::uint8_t *>(text.data()), text.size());
        all += text;
      }
    };
    push(20);
    TUNNEL_CHECK(outbox.full_batch());
    for (const std::size_t room : {2, 15, 1}) {  // less than half is sent, then more, then less again
      socket.room = room;
      outbox.flush(socket, {});
      push(20);
      TUNNEL_CHECK(!outbox.empty() && !outbox.full_batch());
    }
    socket.room = 1000;
    outbox.flush(socket, {});
    TUNNEL_CHECK(outbox.empty() && socket.sent == all);
    push(16);
    TUNNEL_CHECK(outbox.full_batch());
    return {};
  }

  inline std::string small_frames_arrive_whole() {
    Pair pair;
    TUNNEL_CHECK(pair.open());
    int arrived = 0;
    const auto failed = send_frames(pair, std::vector<int>(20, 60), arrived);
    TUNNEL_CHECK(failed.empty());
    TUNNEL_CHECK(arrived == 20 * 60);
    return {};
  }

  inline std::string frames_arrive_whole_without_joining() {
    Restore restore;
    may_join = false;
    return small_frames_arrive_whole();
  }

  // 150 Mbit/s at 60 fps, and a key frame. Without any gap and with the buffers that Linux gives, a busy machine may lose some:
  // what the stream's own error correction repairs is accepted
  inline std::string large_frames_arrive_nearly_whole() {
    Pair pair;
    TUNNEL_CHECK(pair.open());
    std::vector<int> frames(30, 300);
    frames[10] = 1500;
    int arrived = 0;
    const auto failed = send_frames(pair, frames, arrived);
    TUNNEL_CHECK(failed.empty());
    TUNNEL_CHECK(arrived >= (29 * 300 + 1500) * 9 / 10);
    return {};
  }

  // Passes the packets of two tunnels on, but not every 20th of the streams
  inline void lossy_way(Socket &way, const Endpoint &host, const std::atomic<bool> &stop) {
    Endpoint client;
    Bytes packet(2000);
    for (int streams = 0; !stop;) {
      Endpoint from;
      const int size = way.receive(packet.data(), packet.size(), &from);
      if (size <= 0 || (packet[0] == LANE_STREAMS && ++streams % 20 == 0)) {
        continue;
      }
      if (!(from == host)) {
        client = from;
      }
      const auto &to = from == host ? client : host;
      if (to.size != 0) {
        way.send(packet.data(), std::size_t(size), &to);
      }
    }
  }

  inline std::string lost_stream_packets_come_again_beside_datagrams() {
    Pair pair;
    TUNNEL_CHECK(pair.host && pair.client && !pair.candidates[0].empty());
    auto way = program(SOCK_DGRAM);
    const Endpoint host {pair.candidates[0][0]};
    std::atomic<bool> stop {false};
    std::thread passes {[&] {
      lossy_way(way, host, stop);
    }};
    pair.candidates = {std::vector {way.local().address()}, std::vector {way.local().address()}};
    const auto run = [&]() -> std::string {
      TUNNEL_CHECK(pair.open());
      auto caller = connected(pair.port(HTTP));
      auto callee = accepted(pair.streams[HTTP]);
      TUNNEL_CHECK(caller && callee);
      const auto data = pattern(300'000, 4);
      std::atomic<bool> done {false};
      std::string got;
      std::thread reads {[&] {
        send_all(callee, data);
        got = read_up_to(caller, data.size());
        done = true;
      }};
      // One datagram always on its way, so that no end of the tunnel ever rests
      auto player = program(SOCK_DGRAM);
      const auto to = local(pair.port(CONTROL));
      bool lost = false;
      const auto start = std::chrono::steady_clock::now();
      while (!done && !lost) {
        Endpoint from;
        lost = player.send("a", 1, &to) != 1 || datagram(pair.datagrams[1], &from) != "a" || pair.datagrams[1].send("b", 1, &from) != 1 || datagram(player) != "b";
      }
      const auto took = std::chrono::steady_clock::now() - start;
      reads.join();
      TUNNEL_CHECK(!lost);
      TUNNEL_CHECK(got == data);
      TUNNEL_CHECK(took < 5s);  // without ENet's timers it takes 15 s
      return {};
    };
    const auto result = run();
    stop = true;
    pair.client.reset();
    pair.host.reset();
    const auto to = way.local();
    way.send("", 0, &to);
    passes.join();
    return result;
  }

  inline std::string streams_carry_five_megabytes_both_ways() {
    Pair pair;
    TUNNEL_CHECK(pair.open());
    const auto up = pattern(5'000'000, 1);
    const auto down = pattern(5'000'000, 2);
    auto caller = connected(pair.port(HTTPS));
    TUNNEL_CHECK(caller);
    Endpoint from;
    auto callee = accepted(pair.streams[HTTPS], &from);
    TUNNEL_CHECK(callee);
    TUNNEL_CHECK(pair.host->owns(from.port()) && !pair.host->owns(std::uint16_t(from.port() + 1)) && !pair.client->owns(from.port()));
    std::thread caller_sends {[&] {
      send_all(caller, up);
      close_sending(caller);
    }};
    std::thread callee_sends {[&] {
      send_all(callee, down);
      close_sending(callee);
    }};
    std::string got_down;
    std::thread caller_reads {[&] {
      got_down = read_up_to(caller, down.size() + 1);
    }};
    const auto got_up = read_up_to(callee, up.size() + 1);
    caller_sends.join();
    callee_sends.join();
    caller_reads.join();
    TUNNEL_CHECK(got_up == up);
    TUNNEL_CHECK(got_down == down);
    return {};
  }

  inline std::string an_answer_comes_after_the_question_is_closed() {
    Pair pair;
    TUNNEL_CHECK(pair.open());
    auto caller = connected(pair.port(RTSP));
    TUNNEL_CHECK(caller && send_all(caller, "question"));
    close_sending(caller);
    auto callee = accepted(pair.streams[RTSP]);
    TUNNEL_CHECK(callee && read_up_to(callee, 100) == "question");
    TUNNEL_CHECK(send_all(callee, "answer"));
    callee = {};
    TUNNEL_CHECK(read_up_to(caller, 100) == "answer");
    return {};
  }

  inline std::string a_slow_reader_stops_only_its_own_stream() {
    Pair pair;
    TUNNEL_CHECK(pair.open());
    auto slow = connected(pair.port(HTTP));
    auto slow_callee = accepted(pair.streams[HTTP]);
    TUNNEL_CHECK(slow && slow_callee);
    const auto large = pattern(20'000'000, 3);
    std::thread sends {[&] {
      send_all(slow_callee, large);
      close_sending(slow_callee);
    }};
    std::string failed;
    for (int i = 0; i < 20 && failed.empty(); i++) {
      auto caller = connected(pair.port(HTTP));
      auto callee = accepted(pair.streams[HTTP]);
      if (!caller || !callee || !send_all(caller, "ping") || read_up_to(callee, 4) != "ping" || !send_all(callee, "pong") || read_up_to(caller, 4) != "pong") {
        failed = "another stream waits";
      }
    }
    const auto got = read_up_to(slow, large.size() + 1);
    sends.join();
    TUNNEL_CHECK(failed.empty());
    TUNNEL_CHECK(got == large);
    return {};
  }

  inline std::string the_33rd_stream_waits_for_a_free_place() {
    Pair pair;
    TUNNEL_CHECK(pair.open());
    std::vector<Socket> caller;
    std::vector<Socket> callee;
    for (int i = 0; i < 32; i++) {
      caller.push_back(connected(pair.port(HTTP)));
      callee.push_back(accepted(pair.streams[HTTP]));
      TUNNEL_CHECK(caller.back() && callee.back());
    }
    auto last = connected(pair.port(HTTP));  // the system takes it, the tunnel not yet
    TUNNEL_CHECK(last && send_all(last, "last"));
    TUNNEL_CHECK(send_all(caller[5], "still here") && read_up_to(callee[5], 10) == "still here");
    PollEntry waiting {pair.streams[HTTP].get(), POLLIN, 0};
    TUNNEL_CHECK(poll_sockets(&waiting, 1, 0) == 0);
    caller[3] = {};
    TUNNEL_CHECK(read_up_to(callee[3], 1).empty());
    callee[3] = {};
    auto last_callee = accepted(pair.streams[HTTP]);
    TUNNEL_CHECK(last_callee && read_up_to(last_callee, 4) == "last");
    return {};
  }

  inline std::string idle_streams_make_room_when_all_places_are_taken() {
    Restore restore;
    Pair pair;
    TUNNEL_CHECK(pair.open());
    std::vector<Socket> callers;
    std::vector<Socket> callees;
    for (int i = 0; i < 32; i++) {
      callers.push_back(connected(pair.port(HTTP)));
      callees.push_back(accepted(pair.streams[HTTP]));
      TUNNEL_CHECK(callers.back() && callees.back());
    }
    auto last = connected(pair.port(HTTP));
    TUNNEL_CHECK(last && send_all(last, "last"));
    for (int i = 0; i < 2; i++) {  // in two steps: the path itself must not fall silent
      clock_ahead += 15'500;
      TUNNEL_CHECK(send_all(callers[0], "a") && read_up_to(callees[0], 1) == "a");
      TUNNEL_CHECK(send_all(callees[0], "b") && read_up_to(callers[0], 1) == "b");
    }
    auto last_callee = accepted(pair.streams[HTTP]);
    TUNNEL_CHECK(last_callee && read_up_to(last_callee, 4) == "last");
    TUNNEL_CHECK(send_all(callers[0], "c") && read_up_to(callees[0], 1) == "c");
    return {};
  }

  inline std::string a_service_that_is_off_ends_the_stream() {
    Pair pair;
    TUNNEL_CHECK(pair.open());
    pair.streams[HTTP] = {};
    auto caller = connected(pair.port(HTTP));
    TUNNEL_CHECK(caller);
    TUNNEL_CHECK(read_up_to(caller, 1) == "!");
    auto other = connected(pair.port(HTTPS));
    auto callee = accepted(pair.streams[HTTPS]);
    TUNNEL_CHECK(other && callee && send_all(other, "a") && read_up_to(callee, 1) == "a");
    return {};
  }

  inline std::string a_program_that_breaks_off_ends_the_service_side() {
    Pair pair;
    TUNNEL_CHECK(pair.open());
    auto caller = connected(pair.port(HTTP));
    auto callee = accepted(pair.streams[HTTP]);
    TUNNEL_CHECK(caller && callee);
    const linger at_once {1, 0};
    setsockopt(caller.get(), SOL_SOCKET, SO_LINGER, reinterpret_cast<const char *>(&at_once), sizeof(at_once));
    caller = {};
    TUNNEL_CHECK(read_up_to(callee, 1) == "!");
    return {};
  }

  inline std::string destroying_one_end_closes_the_other() {
    Pair pair;
    TUNNEL_CHECK(pair.open());
    auto caller = connected(pair.port(HTTP));
    auto callee = accepted(pair.streams[HTTP]);
    TUNNEL_CHECK(caller && callee);
    pair.host.reset();
    TUNNEL_CHECK(pair.wait_for(1, State::ended));
    TUNNEL_CHECK(pair.client->end() == End::closed && pair.ends[1] == End::closed);
    TUNNEL_CHECK(read_up_to(caller, 1) == "!" && read_up_to(callee, 1) == "!");
    TUNNEL_CHECK(!connected(pair.port(HTTP)));
    return {};
  }

  inline std::string strangers_change_nothing() {
    Pair pair;
    TUNNEL_CHECK(pair.open());
    auto stranger = program(SOCK_DGRAM);
    Sealer wrong {Key {9}};
    Sealer right {KEY, 1'000'000};  // even with the key: it isn't the chosen address
    for (const auto &candidates : pair.candidates) {
      const Endpoint to {candidates[0]};
      const std::uint8_t end = STEP_END;
      for (const auto &packet : {Bytes {}, Bytes(25), Bytes(1400), sealed(wrong, std::string(1, char(end)), LANE_PATH), sealed(right, std::string(1, char(end)), LANE_PATH)}) {
        stranger.send(packet.data(), packet.size(), &to);
      }
    }
    auto caller = program(SOCK_DGRAM);
    const auto to = local(pair.port(AUDIO));
    TUNNEL_CHECK(caller.send("hi", 2, &to) == 2);
    TUNNEL_CHECK(datagram(pair.datagrams[2]) == "hi");
    TUNNEL_CHECK(pair.host->state() == State::open && pair.client->state() == State::open);
    return {};
  }

  inline std::string only_our_socket_speaks_to_enet() {
    std::uint16_t port = htons(1234);
    ENetPeer peer {};
    peer.data = &port;
    auto host = std::make_unique<ENetHost>();
    host->peers = &peer;
    const auto ignored = [&](const Address &from) {
      const Endpoint endpoint {from};
      std::memcpy(&host->receivedPeerAddress.address, endpoint.get(), endpoint.size);
      return only_relay(host.get(), nullptr) == 1;
    };
    TUNNEL_CHECK(!ignored({"127.0.0.1", 1234}));
    TUNNEL_CHECK(ignored({"127.0.0.1", 1235}));
    TUNNEL_CHECK(ignored({"127.0.0.2", 1234}));
    TUNNEL_CHECK(ignored({"::1", 1234}));
    return {};
  }

  // A client that has the keys and speaks to the host's end as it likes
  struct RawClient {
    Socket outside = make_socket(SOCK_DGRAM, local(0));
    Socket relay = make_socket(SOCK_DGRAM, local(0));
    Sealer sealer {KEY};
    Opener opener {OTHER_KEY};
    Endpoint to;
    ENetHost *enet = nullptr;
    ENetPeer *peer = nullptr;
    bool connected = false;
    bool deaf = false;  // nothing of the host arrives any more

    ~RawClient() {
      enet_host_destroy(enet);
    }

    void send(std::uint8_t lane, const std::string &text) {
      const auto packet = sealed(sealer, text, lane);
      outside.send(packet.data(), packet.size(), &to);
    }

    // One round; it waits 5 ms at most
    void pump() {
      PollEntry entries[] {{outside.get(), POLLIN, 0}, {relay.get(), POLLIN, 0}};
      poll_sockets(entries, 2, 5);
      Bytes packet(2000);
      for (int size; (size = outside.receive(packet.data(), packet.size())) >= 0;) {
        const auto text = opened(opener, Bytes(packet.begin(), packet.begin() + size));
        if (packet[0] == LANE_STREAMS && !deaf) {
          relay.send(text.data(), text.size());
        } else if (packet[0] == LANE_PATH && text[0] == STEP_SEEN && !enet) {
          send(LANE_PATH, std::string(1, char(STEP_CHOSEN)));
          connect();
        }
      }
      ENetEvent event;
      while (enet && enet_host_service(enet, &event, 0) > 0) {
        connected = connected || event.type == ENET_EVENT_TYPE_CONNECT;
        if (event.type == ENET_EVENT_TYPE_RECEIVE) {
          enet_packet_destroy(event.packet);
        }
      }
      for (int size; (size = relay.receive(packet.data(), packet.size())) >= 0;) {
        send(LANE_STREAMS, std::string(packet.begin(), packet.begin() + size));
      }
    }

    void connect() {
      const auto address_of = [](const Endpoint &endpoint) {
        ENetAddress address {};
        std::memcpy(&address.address, endpoint.get(), endpoint.size);
        address.addressLength = endpoint.size;
        return address;
      };
      const auto any = address_of(local(0));
      const auto to_relay = address_of(relay.local());
      enet = enet_host_create(AF_INET, &any, 1, 32, 0, 0);
      peer = enet_host_connect(enet, &to_relay, 32, 0);
      Socket own {enet->socket};
      relay.connect(own.local());
      own.release();
    }

    template<typename Done>
    bool pump_until(const Done &done) {
      const auto deadline = std::chrono::steady_clock::now() + DEADLINE;
      while (!done()) {
        if (std::chrono::steady_clock::now() > deadline) {
          return false;
        }
        pump();
      }
      return true;
    }

    bool open(Pair &pair) {
      if (!pair.host || pair.candidates[0].empty()) {
        return false;
      }
      to = Endpoint {pair.candidates[0][0]};
      pair.host->start(OTHER_KEY, KEY, {outside.local().address()});
      send(LANE_PATH, std::string(1, char(STEP_PROBE)));
      return pump_until([&] {
        return connected;
      });
    }
  };

  inline std::string refused_streams_cant_pile_up() {
    Pair pair;
    RawClient client;
    TUNNEL_CHECK(client.open(pair));
    client.deaf = true;  // so it confirms nothing
    client.peer->windowSize = 1 << 24;
    for (int i = 0; i < 40'000; i++) {
      const std::uint8_t message[] {1, std::uint8_t(i >> 8), std::uint8_t(i), 9};
      TUNNEL_CHECK(enet_peer_send(client.peer, enet_uint8(i % 32), enet_packet_create(message, sizeof(message), ENET_PACKET_FLAG_RELIABLE)) == 0);
    }
    TUNNEL_CHECK(client.pump_until([&] {
      return pair.host->state() == State::ended;
    }));
    TUNNEL_CHECK(pair.host->end() == End::error);
    return {};
  }

#ifdef __cpp_exceptions
  inline std::string an_exception_ends_only_the_tunnel() {
    Pair pair;
    Config config;
    config.test = true;
    const auto note = pair.note(1);
    config.changed = [&](State state, End end) {
      note(state, end);
      if (state == State::probing) {
        throw std::bad_alloc {};
      }
    };
    auto tunnel = Tunnel::create(config);
    TUNNEL_CHECK(tunnel);
    tunnel->start(KEY, KEY, {});
    TUNNEL_CHECK(pair.wait_for(1, State::ended));
    TUNNEL_CHECK(tunnel->state() == State::ended && tunnel->end() == End::error);
    return {};
  }
#endif

  inline std::string a_tunnel_can_end_before_it_starts() {
    Pair pair;
    TUNNEL_CHECK(pair.host && pair.client);
    TUNNEL_CHECK(!pair.candidates[0].empty() && usable(pair.candidates[0][0], true));
    TUNNEL_CHECK(pair.client->state() == State::waiting && pair.client->end() == End::none);
    for (int service = 0; service < SERVICES; service++) {
      TUNNEL_CHECK(pair.port(Service(service)) != 0);
      TUNNEL_CHECK(pair.host->ports()[service] == 0);
    }
    pair.client->start(KEY, KEY, {});
    pair.client.reset();
    TUNNEL_CHECK(pair.ends[1] == End::closed);
    return {};
  }

#ifndef _WIN32  // there the firewall would ask about a socket that isn't on loopback
  inline std::string stun_gives_the_candidates() {
    auto server = program(SOCK_DGRAM);
    Config config;
    config.stun = {server.local().address()};
    auto tunnel = Tunnel::create(config);
    TUNNEL_CHECK(tunnel);
    std::thread answers {[&] {
      Endpoint from;
      datagram(server, &from);  // the first one is lost
      const auto request = datagram(server, &from);
      StunId id {};
      if (request.size() == 20) {
        std::copy(request.begin() + 8, request.end(), id.begin());
      }
      const auto wrong = stun_packet({0, 1, 0xC3, 0x50, 1, 1, 1, 1});
      const auto right = stun_packet({0, 1, 0xC3, 0x50, 203, 0, 113, 7}, id);
      server.send(wrong.data(), wrong.size(), &from);
      server.send(right.data(), right.size(), &from);
    }};
    const auto candidates = tunnel->candidates();
    answers.join();
    TUNNEL_CHECK(candidates.size() == 1 && candidates[0].ip == "203.0.113.7" && candidates[0].port == 50000);
    return {};
  }
#endif

  inline const std::map<std::string, std::string (*)()> &all() {
#define TUNNEL_CASE(name) {#name, name}
    static const std::map<std::string, std::string (*)()> cases {
      TUNNEL_CASE(changed_packets_are_refused),
      TUNNEL_CASE(wrong_lengths_are_refused),
      TUNNEL_CASE(another_key_is_refused),
      TUNNEL_CASE(reordered_packets_open_once),
      TUNNEL_CASE(a_jump_forgets_only_what_is_too_old),
      TUNNEL_CASE(client_takes_the_first_path_that_works),
      TUNNEL_CASE(host_waits_for_the_choice),
      TUNNEL_CASE(probes_get_two_hundred_answers),
      TUNNEL_CASE(only_a_usable_address_becomes_the_path),
      TUNNEL_CASE(a_waiting_side_only_answers),
      TUNNEL_CASE(no_path_ends_after_ten_seconds),
      TUNNEL_CASE(silence_ends_after_twenty_seconds),
      TUNNEL_CASE(an_unused_path_is_kept_for_two_minutes),
      TUNNEL_CASE(the_first_end_stays),
      TUNNEL_CASE(stun_answers_are_read),
      TUNNEL_CASE(bad_stun_answers_are_refused),
      TUNNEL_CASE(datagrams_find_their_program),
      TUNNEL_CASE(a_seventeenth_program_waits_for_an_idle_flow),
      TUNNEL_CASE(an_outbox_keeps_datagrams_of_all_lengths_apart),
#if defined(_WIN32) || defined(__linux__)
      TUNNEL_CASE(datagrams_leave_joined_also_after_a_failure),
#endif
      TUNNEL_CASE(an_outbox_goes_on_where_it_was_blocked),
      TUNNEL_CASE(small_frames_arrive_whole),
      TUNNEL_CASE(frames_arrive_whole_without_joining),
      TUNNEL_CASE(large_frames_arrive_nearly_whole),
      TUNNEL_CASE(lost_stream_packets_come_again_beside_datagrams),
      TUNNEL_CASE(streams_carry_five_megabytes_both_ways),
      TUNNEL_CASE(an_answer_comes_after_the_question_is_closed),
      TUNNEL_CASE(a_slow_reader_stops_only_its_own_stream),
      TUNNEL_CASE(the_33rd_stream_waits_for_a_free_place),
      TUNNEL_CASE(idle_streams_make_room_when_all_places_are_taken),
      TUNNEL_CASE(only_our_socket_speaks_to_enet),
      TUNNEL_CASE(refused_streams_cant_pile_up),
#ifdef __cpp_exceptions
      TUNNEL_CASE(an_exception_ends_only_the_tunnel),
#endif
      TUNNEL_CASE(a_service_that_is_off_ends_the_stream),
      TUNNEL_CASE(a_program_that_breaks_off_ends_the_service_side),
      TUNNEL_CASE(destroying_one_end_closes_the_other),
      TUNNEL_CASE(strangers_change_nothing),
      TUNNEL_CASE(a_tunnel_can_end_before_it_starts),
#ifndef _WIN32
      TUNNEL_CASE(stun_gives_the_candidates),
#endif
    };
#undef TUNNEL_CASE
    return cases;
  }
#undef TUNNEL_CHECK
}  // namespace tunnel_cases
