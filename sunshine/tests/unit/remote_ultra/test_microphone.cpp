/**
 * @file tests/unit/remote_ultra/test_microphone.cpp
 * @brief Test src/remote_ultra/microphone.cpp with a fake virtual device.
 */
// test includes
#include "../../tests_common.h"

// standard includes
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <mutex>

// lib includes
#include <opus/opus.h>
#include <Simple-Web-Server/client_https.hpp>

// local includes
#include <src/config.h>
#include <src/network.h>
#include <src/remote_ultra/access.h>
#include <src/remote_ultra/microphone.h>
#include <src/remote_ultra/stream_access.h>
#include <src/rtsp.h>
#include <src/stream.h>
#include <src/utility.h>
#include <src/uuid.h>

namespace {
  using namespace std::literals;
  using namespace remote_ultra::microphone;
  namespace fs = std::filesystem;

  crypto::aes_t vector_key() {
    crypto::aes_t key;
    for (std::uint8_t byte = 0; byte < 16; ++byte) {
      key.push_back(byte);
    }
    return key;
  }

  /**
   * @brief Build a packet as a client does.
   * @param rikey Key of the stream.
   * @param sequence Number of the packet.
   * @param content Encoded sound.
   * @return The packet.
   */
  std::string seal(const crypto::aes_t &rikey, std::uint64_t sequence, std::string_view content) {
    const auto derive = [&rikey](std::string label) {
      label.append(rikey.begin(), rikey.end());
      return crypto::hash(label);
    };
    const auto key = derive("remote-ultra-microphone-v1");
    const auto id = derive("remote-ultra-microphone-id-v1");
    crypto::aes_t nonce(4);
    for (int shift = 56; shift >= 0; shift -= 8) {
      nonce.push_back(static_cast<std::uint8_t>(sequence >> shift));
    }
    std::array<std::uint8_t, 16> tag {};
    std::vector<std::uint8_t> cipher(content.size() + 16);
    crypto::cipher::gcm_t {{key.begin(), key.begin() + 16}, false}.encrypt(content, tag.data(), cipher.data(), &nonce);

    std::string packet {"RUM1"};
    packet.append(id.begin(), id.begin() + 8);
    packet.append(nonce.begin() + 4, nonce.end());
    packet.append(tag.begin(), tag.end());
    packet.append(cipher.begin(), cipher.begin() + static_cast<std::ptrdiff_t>(content.size()));
    return packet;
  }

  bool opens(receiver_t &receiver, std::string_view packet) {
    return receiver.owns(packet) && receiver.open(packet).has_value();
  }

  receiver_t::opened_packet_t sound(std::uint64_t sequence) {
    return {sequence, {static_cast<std::uint8_t>(sequence)}};
  }

  /**
   * @brief Describe the next piece: "5" plays packet 5, "~5" fills the gap before it, "~" fills without data, "-" waits.
   */
  std::string next(jitter_t &jitter) {
    const auto frame = jitter.pop();
    if (!frame) {
      return "-";
    }
    return (frame->lost ? "~"s : ""s) + (frame->opus.empty() ? ""s : std::to_string(frame->opus[0]));
  }

  const std::vector<endpoint_t> OUTPUTS {
    {"{1}", "Speakers (Realtek)", "Realtek"},
    {"{2}", "CABLE In 16 Ch (VB-Audio Virtual Cable)", "VB-Audio Virtual Cable"},
    {"{3}", "CABLE Input (VB-Audio Virtual Cable)", "VB-Audio Virtual Cable"},
    {"{4}", "Speakers (Steam Streaming Microphone)", "Steam Streaming Microphone"},
  };
  constexpr std::array WANTED {"Steam Streaming Microphone"sv, "CABLE Input"sv};

  std::string chosen(const std::vector<std::string> &taken) {
    const auto *endpoint = choose(OUTPUTS, WANTED, taken);
    return endpoint ? endpoint->id : "none";
  }
}  // namespace

TEST(MicrophonePacketTest, MatchesTheContractVector) {
  const auto packet = "RUM1"s + "\xdf\x1c\xf8\x43\xc5\xbf\x08\x83"s + "\0\0\0\0\0\0\0\x01"s + "\xfa\x7d\x3b\x4e\x97\x16\x5e\x08\x6a\x88\xe4\xc8\x2d\xdb\xc7\x8a"s + "\x78\x52\x1e\xca"s;
  EXPECT_EQ(seal(vector_key(), 1, "test"), packet);

  receiver_t receiver {vector_key()};
  ASSERT_TRUE(is_packet(packet));
  ASSERT_TRUE(receiver.owns(packet));
  const auto opened = receiver.open(packet);
  ASSERT_TRUE(opened);
  EXPECT_EQ(opened->sequence, 1);
  EXPECT_EQ(std::string(opened->opus.begin(), opened->opus.end()), "test");
}

TEST(MicrophonePacketTest, PingsAreNotPackets) {
  EXPECT_FALSE(is_packet("PING"));
  EXPECT_FALSE(is_packet("0123456789ABCDEF\0\0\0\x01"sv));
  EXPECT_FALSE(is_packet("RUM"));
}

TEST(MicrophonePacketTest, WrongSizesAreRefused) {
  const receiver_t receiver {vector_key()};
  const auto packet = seal(vector_key(), 1, std::string(1400 - 36, 'x'));
  EXPECT_TRUE(receiver.owns(packet));
  EXPECT_FALSE(receiver.owns(packet + "x"));
  EXPECT_FALSE(receiver.owns(packet.substr(0, 36)));
  EXPECT_FALSE(receiver.owns("RUM1"));
}

TEST(MicrophonePacketTest, PacketOfAnotherStreamIsRefused) {
  const receiver_t receiver {vector_key()};
  EXPECT_FALSE(receiver.owns(seal(crypto::aes_t(16, 9), 1, "test")));
}

TEST(MicrophonePacketTest, RepeatedPacketIsRefused) {
  receiver_t receiver {vector_key()};
  for (const auto sequence : {0, 5, 3}) {
    const auto packet = seal(vector_key(), sequence, "test");
    EXPECT_TRUE(opens(receiver, packet)) << sequence;
    EXPECT_FALSE(opens(receiver, packet)) << sequence;
  }
}

TEST(MicrophonePacketTest, PacketOlderThanTheWindowIsRefused) {
  receiver_t receiver {vector_key()};
  EXPECT_TRUE(opens(receiver, seal(vector_key(), 100, "test")));
  EXPECT_TRUE(opens(receiver, seal(vector_key(), 37, "test")));
  EXPECT_FALSE(opens(receiver, seal(vector_key(), 36, "test")));
}

TEST(MicrophonePacketTest, ForgedPacketDoesNotMoveTheWindow) {
  receiver_t receiver {vector_key()};
  auto forged = seal(vector_key(), 1'000'000, "test");
  forged.back() ^= 1;
  EXPECT_FALSE(opens(receiver, forged));
  EXPECT_TRUE(opens(receiver, seal(vector_key(), 1, "test")));
}

TEST(MicrophoneJitterTest, WaitsForThreePacketsAndSortsThem) {
  jitter_t jitter;
  jitter.push(sound(12));
  jitter.push(sound(10));
  EXPECT_EQ(next(jitter), "-");
  jitter.push(sound(11));
  EXPECT_EQ(next(jitter), "10");
  EXPECT_EQ(next(jitter), "11");
  EXPECT_EQ(next(jitter), "12");
}

TEST(MicrophoneJitterTest, LostPacketIsRebuiltFromTheNextOne) {
  jitter_t jitter;
  for (const auto sequence : {1, 4, 5}) {
    jitter.push(sound(sequence));
  }
  EXPECT_EQ(next(jitter), "1");
  EXPECT_EQ(next(jitter), "~");
  EXPECT_EQ(next(jitter), "~4");
  EXPECT_EQ(next(jitter), "4");
}

TEST(MicrophoneJitterTest, LatePacketStillPlaysAfterFilling) {
  jitter_t jitter;
  for (const auto sequence : {1, 2, 3}) {
    jitter.push(sound(sequence));
  }
  for (int played = 0; played < 3; ++played) {
    next(jitter);
  }
  EXPECT_EQ(next(jitter), "~");
  jitter.push(sound(4));
  EXPECT_EQ(next(jitter), "4");
}

TEST(MicrophoneJitterTest, SilenceEndsTheFilling) {
  jitter_t jitter;
  for (const auto sequence : {1, 2, 3}) {
    jitter.push(sound(sequence));
  }
  for (int played = 0; played < 6; ++played) {
    EXPECT_NE(next(jitter), "-");
  }
  EXPECT_EQ(next(jitter), "-");
  jitter.push(sound(4));
  EXPECT_EQ(next(jitter), "-") << "it must buffer again";
}

TEST(MicrophoneJitterTest, BacklogIsSkipped) {
  jitter_t jitter;
  for (std::uint64_t sequence = 1; sequence <= 7; ++sequence) {
    jitter.push(sound(sequence));
  }
  EXPECT_EQ(next(jitter), "5");
  jitter.push(sound(2));
  EXPECT_EQ(next(jitter), "6");
}

TEST(MicrophoneJitterTest, JumpInTheSequenceIsNotFilled) {
  jitter_t jitter;
  jitter.push(sound(1));
  jitter.push({UINT64_MAX - 1, {7}});
  jitter.push({UINT64_MAX, {8}});
  EXPECT_EQ(next(jitter), "1");
  EXPECT_EQ(next(jitter), "7");
  EXPECT_EQ(next(jitter), "8");
}

TEST(MicrophoneDeviceTest, BestKnownDeviceIsChosen) {
  EXPECT_EQ(chosen({"", "{1}"}), "{4}");
}

TEST(MicrophoneDeviceTest, DeviceTheHostStreamsFromIsNotChosen) {
  EXPECT_EQ(chosen({"Steam Streaming Microphone"}), "{3}");
  EXPECT_EQ(chosen({"{4}"}), "{3}");
}

TEST(MicrophoneDeviceTest, OtherOutputOfATakenCableIsNotChosen) {
  EXPECT_EQ(chosen({"{4}", "CABLE In 16 Ch"}), "none");
}

namespace {
  /**
   * @brief Device that records what it is asked to play.
   */
  struct speaker_t {
    std::mutex mutex;  ///< Protects the other members.
    std::condition_variable changed;  ///< Signals a new sound.
    std::size_t samples = 0;  ///< Samples played.
    int asked = 0;  ///< Times the device was asked for.
    bool held = false;  ///< Whether opening it takes until this is cleared.
    bool broken = false;  ///< Whether the next sound fails.
    std::function<void()> on_play;  ///< Called with each sound, if set.
    int closed = 0;  ///< Times it was closed.
  };

  class fake_device_t: public device_t {
  public:
    explicit fake_device_t(speaker_t &speaker):
        speaker {speaker} {
      microphone = "Micr\u00f3fono (Test)";
    }

    ~fake_device_t() override {
      const std::scoped_lock lock {speaker.mutex};
      ++speaker.closed;
      speaker.changed.notify_all();
    }

    bool play(std::span<const float> samples) override {
      const std::scoped_lock lock {speaker.mutex};
      speaker.samples += samples.size();
      if (speaker.on_play) {
        speaker.on_play();
      }
      speaker.changed.notify_all();
      return !std::exchange(speaker.broken, false);
    }

  private:
    speaker_t &speaker;
  };

  /**
   * @brief Response as a client sees it.
   */
  struct answer_t {
    bool done = false;  ///< Whether the request finished.
    std::string status;  ///< Status code, empty when the connection failed.
    std::string port;  ///< Port header.
    std::string device;  ///< Device header.
    std::string body;  ///< Content.
  };

  /**
   * @brief Server and client on one event loop; the device is opened on the playback thread.
   */
  struct MicrophoneTest: BaseTest {
    void SetUp() override {
      BaseTest::SetUp();
      set_access(remote_ultra::access::level_e::full);
      const auto credentials = crypto::gen_creds("Microphone test", 2048);
      const auto prefix = "microphone-" + uuid_util::uuid_t::generate().string();
      certificate_file = fs::path {SUNSHINE_TEST_BIN_DIR} / (prefix + "-cert.pem");
      private_key_file = fs::path {SUNSHINE_TEST_BIN_DIR} / (prefix + "-key.pem");
      std::ofstream {certificate_file} << credentials.x509;
      std::ofstream {private_key_file} << credentials.pkey;

      server = nvhttp::test_support::make_https_server(certificate_file.string(), private_key_file.string(), handler_scope);
      mounted = mount(*server, [this]() -> opened_t {
        {
          std::unique_lock lock {speaker.mutex};
          ++speaker.asked;
          speaker.changed.notify_all();
          speaker.changed.wait(lock, [this]() {
            return !speaker.held;
          });
        }
        if (!missing.empty()) {
          return std::unexpected {missing};
        }
        return std::make_unique<fake_device_t>(speaker);
      });
      server->io_service = io;
      server->config.address = "127.0.0.1";
      server->config.port = 0;
      unsigned short port = 0;
      server->start([&port](unsigned short assigned) {
        port = assigned;
      });
      io->poll();
      ASSERT_NE(port, 0);
      client = std::make_unique<SimpleWeb::Client<SimpleWeb::HTTPS>>(std::format("127.0.0.1:{}", port), false);
      client->io_service = io;
    }

    void TearDown() override {
      // The server's TLS shutdown waits for its peer, so the client goes first.
      client.reset();
      mounted.reset();
      if (server) {
        server->stop();
        io->restart();
        io->poll();
        server.reset();
      }
      std::error_code ec;
      fs::remove(certificate_file, ec);
      fs::remove(private_key_file, ec);
      remote_ultra::access::sync({});
      BaseTest::TearDown();
    }

    /**
     * @brief Send a request and wait for the answer.
     * @param method HTTP method.
     * @param rikey Key of the stream.
     * @return The answer.
     */
    answer_t ask(const std::string &method, const crypto::aes_t &rikey) {
      return finish(send(method, rikey));
    }

    /**
     * @brief Send a request without waiting for the answer. Takes the arguments of ask().
     * @return Answer, filled when it arrives.
     */
    std::shared_ptr<answer_t> send(const std::string &method, const crypto::aes_t &rikey) {
      const auto answer = std::make_shared<answer_t>();
      const SimpleWeb::CaseInsensitiveMultimap headers {{"X-Remote-Ultra-Session", remote_ultra::stream_access::session_token(rikey)}};
      client->request(method, "/remote-ultra/microphone", "", headers, [answer](auto response, const auto &ec) {
        answer->done = true;
        if (ec) {
          return;
        }
        const auto header = [&response](const char *name) {
          const auto found = response->header.find(name);
          return found == response->header.end() ? ""s : found->second;
        };
        answer->status = response->status_code.substr(0, 3);
        answer->port = header("X-Remote-Ultra-Microphone");
        answer->device = header("X-Remote-Ultra-Microphone-Device");
        answer->body = response->content.string();
      });
      return answer;
    }

    /**
     * @brief Wait for an answer.
     * @param answer Answer to wait for.
     * @return The answer.
     */
    answer_t finish(const std::shared_ptr<answer_t> &answer) {
      while (!answer->done && io->run_one_for(10s) > 0) {
      }
      EXPECT_TRUE(answer->done);
      return *answer;
    }

    /**
     * @brief Pair the clients "a" and "b".
     * @param level Access of "a"; "b" has full access.
     */
    static void set_access(remote_ultra::access::level_e level) {
      remote_ultra::access::sync({{"a", "", "", true, {level}}, {"b", "", "", true, {}}});
    }

    /**
     * @brief Start a running stream.
     * @param rikey Key of the stream.
     * @param cert Certificate of its client.
     * @return Guard that ends it.
     */
    static std::shared_ptr<void> start_stream(const crypto::aes_t &rikey, std::string cert) {
      return remote_ultra::stream_access::track(
        []() {
          return true;
        },
        rikey,
        std::move(cert)
      );
    }

    /**
     * @brief Check whether the playback thread asked for the device.
     * @return Whether it did.
     */
    bool asked() {
      const std::scoped_lock lock {speaker.mutex};
      return speaker.asked > 0;
    }

    /**
     * @brief Let the device open.
     */
    void release() {
      const std::scoped_lock lock {speaker.mutex};
      speaker.held = false;
      speaker.changed.notify_all();
    }

    /**
     * @brief Wait for the playback thread.
     * @param condition Condition on the fake device.
     * @return Whether it came true.
     */
    template<class Condition>
    bool eventually(Condition condition) {
      std::unique_lock lock {speaker.mutex};
      return speaker.changed.wait_for(lock, 10s, condition);
    }

    std::shared_ptr<boost::asio::io_context> io = std::make_shared<boost::asio::io_context>();  ///< Loop shared by both ends.
    std::shared_ptr<SimpleWeb::ScopeRunner> handler_scope;  ///< Unused guard of the server.
    std::unique_ptr<SimpleWeb::ServerBase<nvhttp::SunshineHTTPS>> server;  ///< Server under test.
    std::unique_ptr<SimpleWeb::Client<SimpleWeb::HTTPS>> client;  ///< Client of every stream.
    fs::path certificate_file;  ///< Generated server certificate.
    fs::path private_key_file;  ///< Generated server private key.
    std::string missing;  ///< Why there is no device, if so.
    speaker_t speaker;  ///< What the device played.
    std::shared_ptr<void> mounted;  ///< Guard returned by mount().

    const crypto::aes_t first = crypto::aes_t(16, 1);  ///< Key of a stream.
    const crypto::aes_t second = crypto::aes_t(16, 2);  ///< Key of another one.
  };
}  // namespace

TEST_F(MicrophoneTest, StreamGetsThePortAndTheDevice) {
  const auto stream = start_stream(first, "a");
  const auto answer = ask("POST", first);
  EXPECT_EQ(answer.status, "204");
  EXPECT_EQ(answer.port, std::to_string(net::map_port(stream::AUDIO_STREAM_PORT)));
  EXPECT_EQ(SimpleWeb::Percent::decode(answer.device), "Micr\u00f3fono (Test)");
}

TEST_F(MicrophoneTest, UnknownStreamIsForbidden) {
  const auto stream = start_stream(first, "a");
  const auto answer = ask("POST", second);
  EXPECT_EQ(answer.status, "403");
  EXPECT_FALSE(answer.port.empty());
  EXPECT_FALSE(answer.body.empty());
}

TEST_F(MicrophoneTest, EndedStreamIsForbidden) {
  auto stream = start_stream(first, "a");
  stream.reset();
  EXPECT_EQ(ask("POST", first).status, "403");
}

TEST_F(MicrophoneTest, LimitedGuestIsForbiddenAndNeverOpensTheDevice) {
  using remote_ultra::access::level_e;
  const auto stream = start_stream(first, "a");
  for (const auto level : {level_e::view, level_e::gamepad}) {
    set_access(level);
    EXPECT_EQ(ask("POST", first).status, "403") << remote_ultra::access::to_string(level);
    EXPECT_EQ(ask("DELETE", first).status, "403") << remote_ultra::access::to_string(level);
  }
  const auto other = start_stream(second, "b");
  EXPECT_EQ(ask("POST", second).status, "204");
  const std::scoped_lock lock {speaker.mutex};
  EXPECT_EQ(speaker.asked, 1);
}

TEST_F(MicrophoneTest, LoweredAccessTurnsTheMicrophoneOff) {
  const auto stream = start_stream(first, "a");
  EXPECT_EQ(ask("POST", first).status, "204");
  set_access(remote_ultra::access::level_e::gamepad);
  EXPECT_TRUE(eventually([this]() {
    return speaker.closed == 1;
  }));
  EXPECT_EQ(ask("POST", first).status, "403");

  set_access(remote_ultra::access::level_e::full);
  EXPECT_EQ(ask("POST", first).status, "204") << "it stays off until asked for again";
  const std::scoped_lock lock {speaker.mutex};
  EXPECT_EQ(speaker.asked, 2);
}

TEST_F(MicrophoneTest, BrokenDeviceIsNotOpenedAgainForLoweredAccess) {
  const auto stream = start_stream(first, "a");
  const auto other = start_stream(second, "b");
  EXPECT_EQ(ask("POST", first).status, "204");
  {
    const std::scoped_lock lock {speaker.mutex};
    speaker.broken = true;
    speaker.on_play = []() {
      set_access(remote_ultra::access::level_e::view);
    };
  }
  for (std::uint64_t sequence = 1; sequence <= 3; ++sequence) {
    receive(seal(first, sequence, "\xf8\xff\xfe"));  // 20 ms of silence
  }
  EXPECT_TRUE(eventually([this]() {
    return speaker.closed == 1;
  }));
  EXPECT_EQ(ask("POST", second).status, "204");
  const std::scoped_lock lock {speaker.mutex};
  EXPECT_EQ(speaker.asked, 2) << "once for each client";
}

TEST_F(MicrophoneTest, HostThatRefusesTypingOnlyLetsTheMicrophoneBeTurnedOff) {
  const auto restore = util::fail_guard([keyboard = config::input.keyboard]() {
    config::input.keyboard = keyboard;
  });
  const auto stream = start_stream(first, "a");
  EXPECT_EQ(ask("POST", first).status, "204");
  config::input.keyboard = false;
  EXPECT_EQ(ask("POST", first).status, "403");
  EXPECT_EQ(ask("DELETE", first).status, "204");
}

TEST_F(MicrophoneTest, HostWithoutDeviceSaysWhatToInstall) {
  missing = "Install something.";
  const auto stream = start_stream(first, "a");
  const auto answer = ask("POST", first);
  EXPECT_EQ(answer.status, "501");
  EXPECT_EQ(answer.body, missing);
}

TEST_F(MicrophoneTest, SecondClientIsRefused) {
  const auto stream = start_stream(first, "a");
  const auto other = start_stream(second, "b");
  EXPECT_EQ(ask("POST", first).status, "204");
  EXPECT_EQ(ask("POST", second).status, "409");
  EXPECT_EQ(ask("DELETE", second).status, "204");
  EXPECT_EQ(ask("POST", second).status, "409") << "only the owner may turn it off";
}

TEST_F(MicrophoneTest, NewStreamOfTheSameClientTakesOver) {
  const auto stream = start_stream(first, "a");
  const auto other = start_stream(second, "a");
  EXPECT_EQ(ask("POST", first).status, "204");
  EXPECT_EQ(ask("POST", second).status, "204");
}

TEST_F(MicrophoneTest, EndOfTheStreamFreesTheMicrophone) {
  auto stream = start_stream(first, "a");
  const auto other = start_stream(second, "b");
  EXPECT_EQ(ask("POST", first).status, "204");
  stream.reset();
  EXPECT_TRUE(eventually([this]() {
    return speaker.closed == 1;
  }));
  EXPECT_EQ(ask("POST", second).status, "204");
}

TEST_F(MicrophoneTest, StreamThatEndsWhileTheDeviceOpensIsForbidden) {
  speaker.held = true;
  auto stream = start_stream(first, "a");
  const auto answer = send("POST", first);
  while (!answer->done && !asked()) {
    io->run_one_for(10ms);
  }
  stream.reset();
  EXPECT_EQ(finish(answer).status, "403");

  const auto other = start_stream(second, "b");
  const auto next = send("POST", second);
  release();
  EXPECT_EQ(finish(next).status, "204");
}

TEST_F(MicrophoneTest, OffAndOnWhileTheDeviceOpensAnswersEveryRequest) {
  speaker.held = true;
  const auto stream = start_stream(first, "a");
  const auto before = send("POST", first);
  while (!before->done && !asked()) {
    io->run_one_for(10ms);
  }
  EXPECT_EQ(ask("DELETE", first).status, "204");
  EXPECT_EQ(finish(before).status, "409");

  const auto after = send("POST", first);
  release();
  EXPECT_EQ(finish(after).status, "204");
}

TEST_F(MicrophoneTest, RepeatedRequestOfTheOwnerChangesNothing) {
  const auto play = [this](std::uint64_t from, int count) {
    for (auto sequence = from; sequence < from + count; ++sequence) {
      receive(seal(first, sequence, "\xf8\xff\xfe"));  // 20 ms of silence
    }
  };
  const auto stream = start_stream(first, "a");
  EXPECT_EQ(ask("POST", first).status, "204");
  play(1, 2);  // one short of what playback waits for: a reset would lose them

  const auto again = ask("POST", first);
  EXPECT_EQ(again.status, "204");
  EXPECT_FALSE(again.device.empty());
  play(1, 2);  // replays
  play(3, 1);

  // Three packets, then three filled gaps before it goes quiet.
  EXPECT_TRUE(eventually([this]() {
    return speaker.samples == 6 * FRAME_SAMPLES;
  }));
  const std::scoped_lock lock {speaker.mutex};
  EXPECT_EQ(speaker.asked, 1);
  EXPECT_EQ(speaker.closed, 0);
}

TEST_F(MicrophoneTest, BrokenDeviceIsOpenedAgain) {
  const auto stream = start_stream(first, "a");
  EXPECT_EQ(ask("POST", first).status, "204");
  speaker.broken = true;
  for (std::uint64_t sequence = 1; sequence <= 3; ++sequence) {
    receive(seal(first, sequence, "\xf8\xff\xfe"));  // 20 ms of silence
  }
  EXPECT_TRUE(eventually([this]() {
    return speaker.asked == 2;
  }));
}

TEST_F(MicrophoneTest, SoundReachesTheDeviceAndIsNotReplayedAfterOffAndOn) {
  int error = OPUS_OK;
  const std::unique_ptr<OpusEncoder, decltype(&opus_encoder_destroy)> encoder {opus_encoder_create(SAMPLE_RATE, 1, OPUS_APPLICATION_VOIP, &error), opus_encoder_destroy};
  ASSERT_EQ(error, OPUS_OK);
  const std::vector<float> silence(FRAME_SAMPLES);
  std::array<unsigned char, 1000> encoded {};
  const auto size = opus_encode_float(encoder.get(), silence.data(), FRAME_SAMPLES, encoded.data(), encoded.size());
  ASSERT_GT(size, 0);
  const std::string_view opus {reinterpret_cast<const char *>(encoded.data()), static_cast<std::size_t>(size)};
  const auto send = [&](std::uint64_t from, int count = 3) {
    for (auto sequence = from; sequence < from + count; ++sequence) {
      receive(seal(first, sequence, opus));
    }
  };

  const auto stream = start_stream(first, "a");
  send(1);
  EXPECT_EQ(ask("POST", first).status, "204");
  EXPECT_EQ(speaker.samples, 0) << "the microphone was off";
  send(4);
  // Three packets, then three filled gaps before it goes quiet.
  EXPECT_TRUE(eventually([this]() {
    return speaker.samples == 6 * FRAME_SAMPLES;
  }));
  EXPECT_EQ(ask("DELETE", first).status, "204");
  EXPECT_TRUE(eventually([this]() {
    return speaker.closed == 1;
  }));

  EXPECT_EQ(ask("POST", first).status, "204");
  // Replays that got through would complete the three packets that playback waits for.
  send(4);
  send(7, 2);
  EXPECT_EQ(ask("DELETE", first).status, "204");
  EXPECT_TRUE(eventually([this]() {
    return speaker.closed == 2;
  }));
  EXPECT_EQ(speaker.samples, 6 * FRAME_SAMPLES);
}
