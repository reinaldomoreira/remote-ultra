#include "packets.h"
#include "sockets.h"

#include <map>
#include <mutex>
#include <openssl/rand.h>
#include <thread>

namespace tunnel {
  namespace {
    using Time = Path::Time;
    using std::chrono::milliseconds;

    constexpr int lanes = 3;  // video, control, audio: LANE_VIDEO and Service VIDEO are the first
    constexpr int listeners = 3;  // HTTP, HTTPS, RTSP
    constexpr int batch = 256;  // datagrams of one socket before the others get their turn
    constexpr std::size_t max_streams = 32;
    constexpr std::size_t max_data = 16 * 1024;
    constexpr std::uint32_t max_credit = 256 * 1024;
    constexpr std::uint32_t credit_step = max_credit / 4;
    constexpr std::size_t max_waiting = 4096;  // messages that ENet holds because one before them is missing
    constexpr std::size_t max_queued = 16384;  // parts of messages that the peer has not confirmed; 32 full streams have 9,700
    constexpr milliseconds flow_idle {10000};  // before another program may have it
    constexpr milliseconds stream_idle {30000};  // before it makes room when all places are taken
    constexpr milliseconds stun_for {1000};
    constexpr milliseconds stun_every {250};
    constexpr milliseconds route_every {5000};
    constexpr enet_uint32 enet_timeout = 60'000;  // longer than the path's own limits, which decide

    enum Message : std::uint8_t { OPEN = 1, DATA, CREDIT, CLOSE, RESET };

    Time now() {
      return std::chrono::duration_cast<milliseconds>(std::chrono::steady_clock::now().time_since_epoch()) + milliseconds {clock_ahead};
    }

    struct Stream {
      Socket tcp;
      bool connecting = false;
      std::vector<std::uint8_t> incoming;  // for the program
      std::uint32_t may_send = max_credit;
      std::uint32_t passed_on = 0;  // not yet credited to the peer
      bool sent_close = false;
      bool got_close = false;
      bool shut = false;  // the program knows of the close
      std::uint16_t port = 0;  // ours, on the host
      Time used {};
      bool over = false;
    };

    // Where programs of the client send from, by flow
    struct Sender {
      Endpoint program;
      Time used {};
      Outbox outbox;  // for the program
    };
  }  // namespace

  struct Tunnel::Impl {
    Config config;
    Ports local_ports {};
    std::array<Socket, 2> outside;  // IPv4, IPv6
    std::array<Socket, lanes> lane_sockets;  // client
    std::array<Socket, listeners> listening;  // client
    std::array<std::array<Socket, max_flows>, lanes> flow_sockets;  // host
    std::array<std::array<Sender, max_flows>, lanes> senders;  // client
    Socket wake;  // sends to itself
    Socket relay;  // the only one that ENet hears
    std::uint16_t relay_port = 0;  // as in the packet
    Socket enet_socket;  // ENet's own; released before ENet closes it
    ENetHost *enet = nullptr;
    ENetPeer *enet_peer = nullptr;
    bool connected = false;
    Time enet_next {};
    bool enet_served = false;  // since enet_next was planned
    std::map<std::uint16_t, Stream> streams;
    std::uint16_t next_stream = 0;
    std::uint32_t messages = 0;

    std::optional<Sealer> sealer;
    std::optional<Opener> opener;
    std::optional<Path> path;
    Endpoint remote;
    Endpoint route;  // our address on the way to remote
    Time route_next {};
    Outbox outbox;  // for remote
    std::vector<PollEntry> polls;
    std::vector<Socket *> polled;
    std::array<std::uint8_t, 65536> received;  // what drain() reads
    std::array<std::uint8_t, max_packet> payload;

    std::thread thread;
    std::atomic<bool> stopping {false};
    mutable std::mutex mutex;  // for the four below
    State state = State::waiting;
    End end = End::none;
    Address peer;
    std::vector<std::uint16_t> owned;

    ~Impl() {
      close_all();
    }

    bool create() {
      const Endpoint loopback {Address {"127.0.0.1", 0}};
      outside[0] = make_socket(SOCK_DGRAM, Endpoint {Address {config.test ? "127.0.0.1" : "0.0.0.0", 0}}, true);
      outside[1] = make_socket(SOCK_DGRAM, Endpoint {Address {config.test ? "::1" : "::", 0}}, true);
      wake = make_socket(SOCK_DGRAM, loopback);
      relay = make_socket(SOCK_DGRAM, loopback);
      if ((!outside[0] && !outside[1]) || !wake || !relay || !wake.connect(wake.local())) {
        return false;
      }

      ENetAddress address {};
      std::memcpy(&address.address, loopback.get(), loopback.size);
      address.addressLength = loopback.size;
      // shortcut: on Windows ENet has one QoS flow for the whole process, and this socket takes it if it sends first after a
      // direct client's asked for one, which then goes without; give ENet a flow per socket when that shows
      enet = enet_host_create(AF_INET, &address, 1, max_streams, 0, 0);
      if (!enet) {
        return false;
      }
      enet_socket = Socket {enet->socket};
      enet->maximumPacketSize = max_data + 3;
      enet->maximumWaitingData = 1024 * 1024;
      relay_port = htons(relay.local().port());
      enet->peers[0].data = &relay_port;
      enet->intercept = only_relay;
      if (!enet_socket.prepare() || !relay.connect(enet_socket.local())) {
        return false;
      }

      if (config.host) {
        return Endpoint {Address {config.service_address, 0}}.size != 0;
      }
      for (int i = 0; i < listeners; i++) {
        listening[i] = make_socket(SOCK_STREAM, loopback);
        if (!listening[i] || ::listen(listening[i].get(), SOMAXCONN) != 0) {
          return false;
        }
        local_ports[HTTP + i] = listening[i].local().port();
      }
      for (int i = 0; i < lanes; i++) {
        lane_sockets[i] = make_socket(SOCK_DGRAM, loopback);
        if (!lane_sockets[i]) {
          return false;
        }
        local_ports[VIDEO + i] = lane_sockets[i].local().port();
      }
      return true;
    }

    void close_all() {
      for (auto &[id, stream] : streams) {
        reset(stream);
      }
      streams.clear();
      enet_socket.release();
      if (enet) {
        enet_host_destroy(enet);
        enet = nullptr;
      }
      outside = {};
      lane_sockets = {};
      listening = {};
      flow_sockets = {};
      relay = {};
      sealer.reset();
      opener.reset();
      const std::lock_guard lock {mutex};
      owned.clear();
    }

    Socket &outside_for(const Endpoint &to) {
      return outside[to.family() == AF_INET ? 0 : 1];
    }

    std::vector<Address> ask_stun() {
      struct Question {
        Endpoint server;
        StunId id;
        std::optional<Address> answer;
      };
      std::vector<Question> questions;
      for (const auto &server : config.stun) {
        Question question {Endpoint {server}, {}, {}};
        if (question.server.size != 0 && outside_for(question.server) && RAND_bytes(question.id.data(), int(question.id.size())) == 1) {
          questions.push_back(question);
        }
      }

      const auto deadline = now() + stun_for;
      auto next = now();
      for (auto time = next; time < deadline; time = now()) {
        polls.clear();
        for (auto &question : questions) {
          if (!question.answer) {
            auto &socket = outside_for(question.server);
            if (time >= next) {
              const auto request = stun_request(question.id);
              socket.send(request.data(), request.size(), &question.server);
            }
            polls.push_back({socket.get(), POLLIN, 0});
          }
        }
        if (polls.empty()) {
          break;
        }
        if (time >= next) {
          next = time + stun_every;
        }
        poll_sockets(polls.data(), polls.size(), int((std::min(next, deadline) - time).count()));
        for (auto &socket : outside) {
          drain(socket, [&](const std::uint8_t *data, std::size_t size, const Endpoint &from) {
            for (auto &question : questions) {
              if (!question.answer && from == question.server) {
                question.answer = stun_answer(data, size, question.id);
              }
            }
          });
        }
      }

      std::vector<Address> found;
      for (const auto &question : questions) {
        if (question.answer && usable(*question.answer, false)) {
          found.push_back(*question.answer);
        }
      }
      return found;
    }

    // Calls each(data, size, from) for what is there
    template<typename Each>
    void drain(Socket &socket, const Each &each) {
      for (int i = 0; socket && i < batch; i++) {
        Endpoint from;
        std::size_t segment = 0;
        const int length = socket.receive_joined(received.data(), received.size(), from, segment);
        if (length < 0) {
          if (would_block()) {
            return;
          }
          continue;
        }
        const auto size = std::size_t(length);
        if (segment == 0 || segment >= size) {
          each(received.data(), size, from);
          continue;
        }
        for (std::size_t at = 0; at < size; at += segment, i++) {
          each(received.data() + at, std::min(segment, size - at), from);
        }
      }
    }

    // --- the path

    bool is_open() const {
      return path->state() == State::open;
    }

    void send(const Endpoint &to, std::uint8_t lane, std::uint8_t flow, const std::uint8_t *data, std::size_t size) {
      std::array<std::uint8_t, max_packet> sealed;
      const auto length = sealer->seal(lane, flow, data, size, sealed.data());
      auto &socket = outside_for(to);
      if (length == 0 || !socket) {
        return;
      }
      if (!is_open()) {
        socket.send(sealed.data(), length, &to);
        return;
      }
      path->sent(now());
      outbox.push(sealed.data(), length);
    }

    void flush_outside() {
      if (!outbox.empty()) {
        outbox.flush(outside_for(remote), remote);
      }
    }

    void send_step(const Address &to, std::uint8_t step) {
      send(Endpoint {to}, LANE_PATH, 0, &step, 1);
    }

    void read_outside(Socket &socket) {
      drain(socket, [this](const std::uint8_t *packet, std::size_t size, const Endpoint &from) {
        if (is_open() && !(from == remote)) {
          return;
        }
        const auto length = opener->open(packet, size, payload.data());
        if (!length) {
          return;
        }
        const auto lane = packet[0];
        const auto flow = packet[1];
        if (lane == LANE_PATH) {
          if (*length == 1) {
            const bool was_open = is_open();
            path->received(from.address(), payload[0], now());
            if (!was_open && is_open()) {
              opened(from);
            }
          }
        } else if (is_open()) {
          path->heard(now());
          if (lane == LANE_STREAMS) {
            relay.send(payload.data(), *length);
          } else if (lane >= LANE_VIDEO && lane < LANE_VIDEO + lanes && flow < max_flows) {
            path->used(now());
            deliver(lane - LANE_VIDEO, flow, *length);
          }
        }
      });
    }

    void opened(const Endpoint &from) {
      remote = from;
      if (!config.host) {
        route = route_to_remote();
        route_next = now() + route_every;
        ENetAddress address {};
        const auto to = relay.local();
        std::memcpy(&address.address, to.get(), to.size);
        address.addressLength = to.size;
        enet_peer = enet_host_connect(enet, &address, max_streams, 0);
        if (!enet_peer) {
          path->finish(End::error);
          return;
        }
        prepare_peer();
      }
    }

    Endpoint route_to_remote() const {
      Socket probe {::socket(remote.family(), SOCK_DGRAM, 0)};  // connecting it sends nothing
      return probe && probe.connect(remote) ? probe.local() : Endpoint {};
    }

    void check_route() {
      if (!config.host && is_open() && now() >= route_next) {
        route_next = now() + route_every;
        const auto current = route_to_remote();
        if (current.size != 0 && route.size != 0 && !current.same_ip(route)) {
          path->finish(End::moved);
        }
      }
    }

    // --- datagrams

    void deliver(int lane, std::uint8_t flow, std::size_t size) {
      if (!config.host) {
        auto &sender = senders[lane][flow];
        if (sender.program.size != 0) {
          sender.used = now();
          sender.outbox.push(payload.data(), size);
          if (sender.outbox.full_batch()) {
            sender.outbox.flush(lane_sockets[lane], sender.program);
          }
        }
        return;
      }
      auto &socket = flow_sockets[lane][flow];
      if (!socket) {
        socket = make_socket(SOCK_DGRAM, Endpoint {Address {config.service_address, 0}}, lane == 0);
        if (!socket || !socket.connect(Endpoint {Address {config.service_address, config.services[VIDEO + lane]}})) {
          socket = {};
          return;
        }
      }
      socket.send(payload.data(), size);
    }

    void flush_programs() {
      for (int lane = 0; lane < lanes; lane++) {
        for (auto &sender : senders[lane]) {
          sender.outbox.flush(lane_sockets[lane], sender.program);
        }
      }
    }

    // Nothing if 16 other programs use the lane now
    std::optional<std::uint8_t> flow_of(int lane, const Endpoint &program) {
      auto &known = senders[lane];
      auto found = std::find_if(known.begin(), known.end(), [&](const Sender &sender) {
        return sender.program == program;
      });
      if (found == known.end()) {
        found = std::min_element(known.begin(), known.end(), [](const Sender &a, const Sender &b) {
          return a.used < b.used;
        });
        if (found->program.size != 0 && now() - found->used < flow_idle) {
          return std::nullopt;
        }
        *found = {};
        found->program = program;
      }
      found->used = now();
      return std::uint8_t(found - known.begin());
    }

    // fixed_flow: the host's side has a socket for each
    void read_lane(Socket &socket, int lane, std::optional<std::uint8_t> fixed_flow) {
      if (socket.readable) {
        drain(socket, [&](const std::uint8_t *data, std::size_t size, const Endpoint &from) {
          const auto flow = fixed_flow ? fixed_flow : flow_of(lane, from);
          if (flow) {
            path->used(now());
            send(remote, std::uint8_t(LANE_VIDEO + lane), *flow, data, size);
            if (outbox.full_batch()) {
              flush_outside();
            }
          }
        });
      }
    }

    void read_lanes() {
      for (int lane = 0; lane < lanes; lane++) {
        read_lane(lane_sockets[lane], lane, std::nullopt);
        for (std::uint8_t flow = 0; flow < max_flows; flow++) {
          read_lane(flow_sockets[lane][flow], lane, flow);
        }
      }
      if (relay.readable) {
        drain(relay, [this](const std::uint8_t *data, std::size_t size, const Endpoint &) {
          send(remote, LANE_STREAMS, 0, data, size);
        });
      }
    }

    // --- ENet

    void prepare_peer() {
      enet_peer_timeout(enet_peer, 0, enet_timeout, enet_timeout);
      enet_peer_ping_interval(enet_peer, 5000);
    }

    void serve_enet() {
      if (!enet_socket.readable && now() < enet_next) {
        return;
      }
      enet_served = true;
      ENetEvent event;
      int result = 0;
      while (is_open() && (result = enet_host_service(enet, &event, 0)) > 0) {
        if (event.type == ENET_EVENT_TYPE_CONNECT) {
          enet_peer = event.peer;
          connected = true;
          if (config.host) {
            prepare_peer();
          }
        } else if (event.type == ENET_EVENT_TYPE_DISCONNECT) {
          path->finish(End::error);
        } else if (event.type == ENET_EVENT_TYPE_RECEIVE) {
          take_message(event.packet->data, event.packet->dataLength);
          enet_packet_destroy(event.packet);
        }
      }
      if (result < 0 || (enet_peer && waiting_messages() > max_waiting)) {
        path->finish(End::error);
      }
    }

    // Empty messages count for nothing in ENet's own limit
    std::size_t waiting_messages() const {
      std::size_t count = 0;
      for (std::size_t i = 0; i < enet_peer->channelCount; i++) {
        count += enet_list_size(&enet_peer->channels[i].incomingReliableCommands) + enet_list_size(&enet_peer->channels[i].incomingUnreliableCommands);
      }
      return count;
    }

    // Sends what is queued, and sets when ENet has to look for lost packets
    void flush_enet() {
      if (enet_peer) {
        enet_host_flush(enet);
        const bool quiet = enet_list_empty(&enet_peer->sentReliableCommands) && enet_list_empty(&enet_peer->outgoingSendReliableCommands) && enet_list_empty(&enet_peer->outgoingCommands);
        plan_enet(milliseconds {quiet ? 1000 : 10});
      } else {
        plan_enet(milliseconds {1000});
      }
    }

    // Never later than planned before, or steady datagrams would put it off for ever
    void plan_enet(milliseconds wait) {
      const auto next = now() + wait;
      enet_next = enet_served ? next : std::min(enet_next, next);
      enet_served = false;
    }

    // --- streams

    void send_message(Message type, std::uint16_t id, const std::uint8_t *data = nullptr, std::size_t size = 0) {
      auto *message = enet_packet_create(nullptr, size + 3, ENET_PACKET_FLAG_RELIABLE);
      if (!message) {
        path->finish(End::error);
        return;
      }
      message->data[0] = type;
      message->data[1] = std::uint8_t(id >> 8);
      message->data[2] = std::uint8_t(id);
      if (size > 0) {
        std::memcpy(message->data + 3, data, size);
      }
      if (enet_peer_send(enet_peer, enet_uint8(id % max_streams), message) != 0) {
        enet_packet_destroy(message);
        path->finish(End::error);
      }
      if (++messages % 1024 == 0 && queued_parts() > max_queued) {
        path->finish(End::error);
      }
    }

    std::size_t queued_parts() const {
      return enet_list_size(&enet_peer->outgoingCommands) + enet_list_size(&enet_peer->outgoingSendReliableCommands) + enet_list_size(&enet_peer->sentReliableCommands);
    }

    void take_message(const std::uint8_t *data, std::size_t size) {
      if (size < 3) {
        return;
      }
      const auto id = std::uint16_t(data[1] << 8 | data[2]);
      const auto type = data[0];
      data += 3;
      size -= 3;
      const auto found = streams.find(id);
      if (type == OPEN) {
        if (config.host && size == 1 && found == streams.end()) {
          open_stream(id, data[0]);
        }
        return;
      }
      if (found == streams.end() || found->second.over) {
        return;
      }

      auto &stream = found->second;
      if (type == DATA && size > 0 && !stream.got_close) {
        if (size > max_data || stream.incoming.size() + stream.passed_on + size > max_credit) {
          path->finish(End::error);
          return;
        }
        path->used(now());
        stream.used = now();
        stream.incoming.insert(stream.incoming.end(), data, data + size);
        write_stream(id, stream);
      } else if (type == CREDIT && size == 4) {
        const auto credit = std::uint32_t(data[0]) << 24 | std::uint32_t(data[1]) << 16 | std::uint32_t(data[2]) << 8 | data[3];
        if (credit > max_credit - stream.may_send) {
          path->finish(End::error);
          return;
        }
        stream.may_send += credit;
      } else if (type == CLOSE && size == 0) {
        stream.got_close = true;
        write_stream(id, stream);
      } else if (type == RESET && size == 0) {
        reset(stream);
      }
    }

    void open_stream(std::uint16_t id, std::uint8_t service) {
      remove_finished();  // the client counts their places as free
      Stream stream;
      if (streams.size() < max_streams && service < listeners) {
        stream.tcp = make_socket(SOCK_STREAM, Endpoint {Address {config.service_address, 0}});
      }
      if (stream.tcp) {
        // Before connecting, so that the service's first question about it gets the right answer
        const std::lock_guard lock {mutex};
        stream.port = stream.tcp.local().port();
        owned.push_back(stream.port);
      }
      if (!stream.tcp || !stream.tcp.connect(Endpoint {Address {config.service_address, config.services[service]}})) {
        disown(stream);
        send_message(RESET, id);
        return;
      }
      stream.connecting = true;
      stream.used = now();
      streams.emplace(id, std::move(stream));
    }

    void accept_streams() {
      for (int service = 0; service < listeners; service++) {
        while (listening[service].readable && streams.size() < max_streams) {
          Socket program {::accept(listening[service].get(), nullptr, nullptr)};
          if (!program) {
            break;
          }
          if (!program.prepare()) {
            continue;
          }
          program.set(IPPROTO_TCP, TCP_NODELAY, 1);
          while (streams.count(next_stream) != 0) {
            next_stream++;
          }
          const auto number = std::uint8_t(service);
          send_message(OPEN, next_stream, &number, 1);
          Stream stream;
          stream.tcp = std::move(program);
          stream.used = now();
          stream.tcp.readable = true;  // most programs have written already
          streams.emplace(next_stream++, std::move(stream));
        }
      }
    }

    void disown(const Stream &stream) {
      const std::lock_guard lock {mutex};
      owned.erase(std::remove(owned.begin(), owned.end(), stream.port), owned.end());
    }

    // Ends it so that the program sees a failure and not a complete answer
    void reset(Stream &stream) {
      if (!stream.over && stream.tcp) {
        const linger at_once {1, 0};
        setsockopt(stream.tcp.get(), SOL_SOCKET, SO_LINGER, reinterpret_cast<const char *>(&at_once), sizeof(at_once));
      }
      stream.over = true;
    }

    // The program is gone
    void abort_stream(std::uint16_t id, Stream &stream) {
      reset(stream);
      send_message(RESET, id);
    }

    void read_stream(std::uint16_t id, Stream &stream) {
      std::array<std::uint8_t, max_data> data;
      while (!stream.over && stream.may_send > 0 && !stream.sent_close) {
        const int size = stream.tcp.receive(data.data(), std::min<std::size_t>(data.size(), stream.may_send));
        if (size > 0) {
          path->used(now());
          stream.used = now();
          stream.may_send -= std::uint32_t(size);
          send_message(DATA, id, data.data(), std::size_t(size));
        } else if (size == 0) {
          send_message(CLOSE, id);
          stream.sent_close = true;
        } else {
          if (!would_block()) {
            abort_stream(id, stream);
          }
          return;
        }
      }
    }

    void write_stream(std::uint16_t id, Stream &stream) {
      if (stream.over || stream.connecting) {
        return;
      }
      std::size_t written = 0;
      while (written < stream.incoming.size()) {
        const int size = stream.tcp.send(stream.incoming.data() + written, stream.incoming.size() - written);
        if (size < 0) {
          if (!would_block()) {
            abort_stream(id, stream);
            return;
          }
          break;
        }
        written += std::size_t(size);
      }
      stream.incoming.erase(stream.incoming.begin(), stream.incoming.begin() + std::ptrdiff_t(written));
      stream.passed_on += std::uint32_t(written);
      if (stream.passed_on >= credit_step && !stream.got_close) {
        const std::uint8_t credit[] {std::uint8_t(stream.passed_on >> 24), std::uint8_t(stream.passed_on >> 16), std::uint8_t(stream.passed_on >> 8), std::uint8_t(stream.passed_on)};
        send_message(CREDIT, id, credit, sizeof(credit));
        stream.passed_on = 0;
      }
      if (stream.got_close && stream.incoming.empty() && !stream.shut) {
#ifdef _WIN32
        ::shutdown(stream.tcp.get(), SD_SEND);
#else
        ::shutdown(stream.tcp.get(), SHUT_WR);
#endif
        stream.shut = true;
      }
    }

    void finish_connecting(std::uint16_t id, Stream &stream) {
      int error = 0;
      socklen_t size = sizeof(error);
      if (getsockopt(stream.tcp.get(), SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(&error), &size) != 0 || error != 0) {
        abort_stream(id, stream);
        return;
      }
      stream.connecting = false;
      write_stream(id, stream);
    }

    // Else a program that only keeps connections would shut the others out
    void make_room() {
      if (config.host || streams.size() < max_streams) {
        return;
      }
      const auto oldest = std::min_element(streams.begin(), streams.end(), [](const auto &a, const auto &b) {
        return a.second.used < b.second.used;
      });
      if (!oldest->second.over && now() - oldest->second.used >= stream_idle) {
        abort_stream(oldest->first, oldest->second);
      }
    }

    void serve_streams() {
      if (connected) {
        accept_streams();
        make_room();
      }
      for (auto &[id, stream] : streams) {
        if (stream.tcp.writable && !stream.over) {
          stream.connecting ? finish_connecting(id, stream) : write_stream(id, stream);
        }
        if (stream.tcp.readable && !stream.over) {
          read_stream(id, stream);
        }
      }
      remove_finished();
    }

    void remove_finished() {
      for (auto entry = streams.begin(); entry != streams.end();) {
        const auto &stream = entry->second;
        if (stream.over || (stream.shut && stream.sent_close)) {
          disown(stream);
          entry = streams.erase(entry);
        } else {
          ++entry;
        }
      }
    }

    // --- the thread

    void watch(Socket &socket, short events) {
      socket.readable = socket.writable = false;
      if (socket && events != 0) {
        polls.push_back({socket.get(), events, 0});
        polled.push_back(&socket);
      }
    }

    void wait() {
      polls.clear();
      polled.clear();
      watch(wake, POLLIN);
      for (auto &socket : outside) {
        watch(socket, short(POLLIN | (!outbox.empty() && &socket == &outside_for(remote) ? POLLOUT : 0)));
      }
      auto next = path->next();
      if (is_open()) {
        for (int lane = 0; lane < lanes; lane++) {
          const bool behind = std::any_of(senders[lane].begin(), senders[lane].end(), [](const Sender &sender) {
            return !sender.outbox.empty();
          });
          watch(lane_sockets[lane], short(POLLIN | (behind ? POLLOUT : 0)));
        }
        for (auto &sockets : flow_sockets) {
          for (auto &socket : sockets) {
            watch(socket, POLLIN);
          }
        }
        watch(relay, POLLIN);
        watch(enet_socket, POLLIN);
        for (auto &socket : listening) {
          watch(socket, connected && streams.size() < max_streams ? POLLIN : short(0));
        }
        for (auto &[id, stream] : streams) {
          const bool read = !stream.connecting && stream.may_send > 0 && !stream.sent_close;
          const bool write = stream.connecting || !stream.incoming.empty();
          watch(stream.tcp, short((read ? POLLIN : 0) | (write ? POLLOUT : 0)));
        }
        next = std::min(next, enet_next);
        if (!config.host) {
          next = std::min(next, route_next);
        }
      }

      const auto timeout = std::max<Time::rep>((next - now()).count(), 0);
      if (poll_sockets(polls.data(), polls.size(), int(timeout)) <= 0) {
        return;
      }
      for (std::size_t i = 0; i < polls.size(); i++) {
        const auto failed = polls[i].revents & (POLLERR | POLLHUP | POLLNVAL);
        polled[i]->readable = (polls[i].events & POLLIN) && (failed || (polls[i].revents & POLLIN));
        polled[i]->writable = (polls[i].events & POLLOUT) && (failed || (polls[i].revents & POLLOUT));
      }
    }

    void publish(State now_state) {
      {
        const std::lock_guard lock {mutex};
        if (state == now_state) {
          return;
        }
        state = now_state;
        end = path->end();
        peer = path->peer();
      }
      if (config.changed) {
        config.changed(now_state, path->end());
      }
    }

#ifdef __cpp_exceptions
    // Memory ran out, or the caller's function threw
    void fail() {
      path->finish(End::error);
      close_all();
      try {
        publish(State::ended);
      } catch (...) {
        // state() tells it too
      }
    }
#endif

    void run() {
      publish(State::probing);
      while (path->state() != State::ended) {
        for (const auto &step : path->due(now())) {
          send_step(step.to, step.step);
        }
        if (path->state() == State::ended) {
          break;
        }
        flush_outside();
        wait();
        if (stopping) {
          path->finish(End::closed);
          break;
        }
        for (auto &socket : outside) {
          if (socket.readable) {
            read_outside(socket);
          }
        }
        if (is_open()) {
          flush_programs();
          read_lanes();
          flush_outside();
          serve_enet();
        }
        if (is_open()) {
          serve_streams();
          flush_enet();
          check_route();
        }
        if (path->state() != State::ended) {
          publish(path->state());
        }
      }

      if (remote.size != 0) {
        for (int i = 0; i < 3; i++) {
          send_step(path->peer(), STEP_END);
        }
      }
      close_all();
      publish(State::ended);
    }
  };

  Tunnel::Tunnel(std::unique_ptr<Impl> impl):
      impl(std::move(impl)) {}

  Tunnel::~Tunnel() {
    if (impl->thread.joinable()) {
      impl->stopping = true;
      impl->wake.send("", 1);
      impl->thread.join();
    }
  }

  std::unique_ptr<Tunnel> Tunnel::create(Config config) {
    if (!start_sockets()) {
      return nullptr;
    }
    auto impl = std::make_unique<Impl>();
    impl->config = std::move(config);
    return impl->create() ? std::unique_ptr<Tunnel>(new Tunnel(std::move(impl))) : nullptr;
  }

  std::vector<Address> Tunnel::candidates() {
    if (!impl->config.test) {
      return impl->ask_stun();
    }
    std::vector<Address> own;
    for (const auto &socket : impl->outside) {
      if (socket) {
        own.push_back(socket.local().address());
      }
    }
    return own;
  }

  void Tunnel::start(const Key &send, const Key &receive, std::vector<Address> peer) {
    peer.erase(std::remove_if(peer.begin(), peer.end(), [this](const Address &address) {
                 return !usable(address, impl->config.test);
               }),
      peer.end());
    peer.resize(std::min(peer.size(), max_candidates));
    impl->sealer.emplace(send);
    impl->opener.emplace(receive);
    impl->path.emplace(impl->config.host, std::move(peer), now(), impl->config.test, impl->config.wait);
    impl->thread = std::thread {[impl = impl.get()] {
#ifdef __cpp_exceptions  // Android builds without
      try {
        impl->run();
      } catch (...) {
        impl->fail();
      }
#else
      impl->run();
#endif
    }};
  }

  Ports Tunnel::ports() const {
    return impl->local_ports;
  }

  State Tunnel::state() const {
    const std::lock_guard lock {impl->mutex};
    return impl->state;
  }

  End Tunnel::end() const {
    const std::lock_guard lock {impl->mutex};
    return impl->end;
  }

  Address Tunnel::peer() const {
    const std::lock_guard lock {impl->mutex};
    return impl->peer;
  }

  bool Tunnel::owns(std::uint16_t tcp_port) const {
    const std::lock_guard lock {impl->mutex};
    return std::find(impl->owned.begin(), impl->owned.end(), tcp_port) != impl->owned.end();
  }

  bool usable(const Address &address, bool test) {
    const Endpoint endpoint {address};
    if (endpoint.size == 0 || address.port < 1024) {
      return false;
    }
    const auto *ip = endpoint.ip();
    if (test) {
      return endpoint.family() == AF_INET ? ip[0] == 127 : endpoint.same_ip(Endpoint {Address {"::1", 0}});
    }
    if (endpoint.family() == AF_INET6) {
      return (ip[0] & 0xE0) == 0x20;
    }
    return ip[0] != 0 && ip[0] != 10 && ip[0] != 127 && ip[0] < 224 && !(ip[0] == 100 && (ip[1] & 0xC0) == 64) &&
           !(ip[0] == 169 && ip[1] == 254) && !(ip[0] == 172 && (ip[1] & 0xF0) == 16) && !(ip[0] == 192 && ip[1] == 168);
  }
}  // namespace tunnel
