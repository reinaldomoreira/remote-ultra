/**
 * @file tests/unit/remote_ultra/test_clipboard.cpp
 * @brief Test src/remote_ultra/clipboard.cpp over HTTPS, with a fake desktop clipboard.
 */
// test includes
#include "../../tests_common.h"

// standard includes
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

// lib includes
#include <Simple-Web-Server/client_https.hpp>

// local includes
#include <src/config.h>
#include <src/remote_ultra/access.h>
#include <src/remote_ultra/clipboard.h>
#include <src/remote_ultra/stream_access.h>
#include <src/utility.h>
#include <src/uuid.h>

namespace {
  using namespace std::literals;
  using namespace remote_ultra::clipboard;
  using remote_ultra::stream_access::session_token;
  using remote_ultra::stream_access::track;
  namespace fs = std::filesystem;

  /**
   * @brief Build the start of a PNG, which is all the server looks at.
   * @param width Width in the header.
   * @param height Height in the header.
   * @return Signature and header chunk.
   */
  std::string png(std::uint32_t width, std::uint32_t height) {
    std::string data {"\x89PNG\r\n\x1a\n\0\0\0\rIHDR"sv};
    for (const auto value : {width, height}) {
      for (int shift = 24; shift >= 0; shift -= 8) {
        data += static_cast<char>(value >> shift & 0xFF);
      }
    }
    return data + "\x08\x06\0\0\0"s;
  }

  /**
   * @brief Response as a client sees it.
   */
  struct answer_t {
    bool done = false;  ///< Whether the request finished.
    std::string status;  ///< Status line, empty when the connection failed.
    std::string seq;  ///< Item number header.
    std::string type;  ///< Content type.
    std::string body;  ///< Content.
  };

  /**
   * @brief Stream and the key its requests derive their token from.
   */
  struct stream_t {
    std::string token;  ///< Token of the stream.
    bool running = true;  ///< Whether the stream is running.
    int checks = 0;  ///< Times the server asked, which tells when a poll has been handled.
    std::shared_ptr<void> access;  ///< Guard returned by track().
  };

  /**
   * @brief Server and client on one event loop, so that every step is under the test's control.
   */
  struct ClipboardTest: BaseTest {
    void SetUp() override {
      BaseTest::SetUp();
      remote_ultra::access::sync({{"a", "", "", true, {}}, {"b", "", "", true, {}}});
      const auto credentials = crypto::gen_creds("Clipboard test", 2048);
      const auto prefix = "clipboard-" + uuid_util::uuid_t::generate().string();
      certificate_file = fs::path {SUNSHINE_TEST_BIN_DIR} / (prefix + "-cert.pem");
      private_key_file = fs::path {SUNSHINE_TEST_BIN_DIR} / (prefix + "-key.pem");
      std::ofstream {certificate_file} << credentials.x509;
      std::ofstream {private_key_file} << credentials.pkey;

      server = nvhttp::test_support::make_https_server(certificate_file.string(), private_key_file.string(), handler_scope);
      mounted = mount(*server, {
                                 [this](auto change, auto active) {
                                   on_change = std::move(change);
                                   is_active = std::move(active);
                                   return has_desktop;
                                 },
                                 [this](content_t content) {
                                   written.push_back(std::move(content));
                                 },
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
     * @brief Run the event loop until something happens.
     * @param done Condition to wait for.
     */
    void run_until(const std::function<bool()> &done) {
      while (!done()) {
        ASSERT_GT(io->run_one_for(10s), 0) << "Nothing left to happen";
      }
    }

    /**
     * @brief Start a stream.
     * @param key First byte of its key.
     * @param cert Certificate of its client.
     * @return The stream.
     */
    std::unique_ptr<stream_t> start_stream(std::uint8_t key, std::string cert) {
      const crypto::aes_t rikey(16, key);
      auto stream = std::make_unique<stream_t>();
      stream->token = session_token(rikey);
      stream->access = track([stream = stream.get()]() {
        ++stream->checks;
        return stream->running;
      },
                             rikey,
                             std::move(cert));
      return stream;
    }

    /**
     * @brief Send a request without waiting for the answer.
     * @param method HTTP method.
     * @param token Session token.
     * @param query Query string with its question mark.
     * @param content Item to post.
     * @return Answer, filled when it arrives.
     */
    std::shared_ptr<answer_t> send(const std::string &method, const std::string &token, const std::string &query = {}, const content_t &content = {}) {
      auto answer = std::make_shared<answer_t>();
      SimpleWeb::CaseInsensitiveMultimap headers {{"X-Remote-Ultra-Session", token}};
      if (!content.type.empty()) {
        headers.emplace("Content-Type", content.type);
      }
      client->request(method, "/remote-ultra/clipboard" + query, content.body, headers, [answer](auto response, const auto &ec) {
        answer->done = true;
        if (ec) {
          return;
        }
        const auto header = [&response](const char *name) {
          const auto found = response->header.find(name);
          return found == response->header.end() ? ""s : found->second;
        };
        answer->status = response->status_code.substr(0, 3);
        answer->seq = header("X-Remote-Ultra-Clipboard");
        answer->type = header("Content-Type");
        answer->body = response->content.string();
      });
      return answer;
    }

    /**
     * @brief Send a request and wait for the answer. Takes the arguments of send().
     * @return The answer.
     */
    template<class... Args>
    answer_t ask(Args &&...args) {
      const auto answer = send(std::forward<Args>(args)...);
      run_until([&answer]() {
        return answer->done;
      });
      return *answer;
    }

    /**
     * @brief Send a poll for anything newer than now and wait until the server holds it.
     * @param stream Stream that polls.
     * @return Answer, filled when it arrives.
     */
    std::shared_ptr<answer_t> hold(stream_t &stream) {
      const auto seq = ask("GET", stream.token).seq;
      const auto checks = stream.checks;
      auto answer = send("GET", stream.token, "?after=" + seq);
      run_until([&stream, checks]() {
        return stream.checks > checks;
      });
      return answer;
    }

    /**
     * @brief Wait for an answer sent earlier.
     * @param answer Answer to wait for.
     */
    void finish(const std::shared_ptr<answer_t> &answer) {
      run_until([&answer]() {
        return answer->done;
      });
    }

    std::shared_ptr<boost::asio::io_context> io = std::make_shared<boost::asio::io_context>();  ///< Loop shared by both ends.
    std::shared_ptr<SimpleWeb::ScopeRunner> handler_scope;  ///< Unused guard of the server.
    std::unique_ptr<server_t> server;  ///< Server under test.
    std::unique_ptr<SimpleWeb::Client<SimpleWeb::HTTPS>> client;  ///< Client of every stream.
    std::shared_ptr<void> mounted;  ///< Guard returned by mount().
    fs::path certificate_file;  ///< Generated server certificate.
    fs::path private_key_file;  ///< Generated server private key.

    bool has_desktop = true;  ///< Whether the fake desktop has a clipboard.
    std::vector<content_t> written;  ///< Items written to the fake desktop.
    std::function<void(content_t)> on_change;  ///< Reports a change of the fake desktop.
    std::function<bool()> is_active;  ///< Tells the fake desktop whether to look.
  };

  const content_t text {text_type, "h\u00e9llo"};  ///< Valid text item.
  const content_t other_text {text_type, "other"};  ///< Another valid text item.
}  // namespace

TEST_F(ClipboardTest, UnknownTokenIsForbidden) {
  const auto stream = start_stream(1, "a");
  const auto answer = ask("GET", session_token(crypto::aes_t(16, 2)));
  EXPECT_EQ(answer.status, "403");
  EXPECT_FALSE(answer.seq.empty());
}

TEST_F(ClipboardTest, StreamThatIsNotRunningIsForbidden) {
  const auto stream = start_stream(1, "a");
  stream->running = false;
  EXPECT_EQ(ask("POST", stream->token, "", text).status, "403");
  EXPECT_TRUE(written.empty());
}

TEST_F(ClipboardTest, HeldPollOfAClientWithLimitedAccessIsForbidden) {
  const auto guest = start_stream(1, "a");
  const auto owner = start_stream(2, "b");
  const auto poll = hold(*guest);
  remote_ultra::access::sync({{"a", "", "", true, {remote_ultra::access::level_e::gamepad}}, {"b", "", "", true, {}}});
  on_change(text);
  finish(poll);
  EXPECT_EQ(poll->status, "403");
  EXPECT_TRUE(poll->body.empty());
}

TEST_F(ClipboardTest, EndedStreamIsForbidden) {
  const auto stream = start_stream(1, "a");
  stream->access.reset();
  EXPECT_EQ(ask("GET", stream->token).status, "403");
}

TEST_F(ClipboardTest, HostWithoutDesktopIsNotImplemented) {
  has_desktop = false;
  const auto stream = start_stream(1, "a");
  const auto answer = ask("GET", stream->token);
  EXPECT_EQ(answer.status, "501");
  EXPECT_FALSE(answer.seq.empty());
}

TEST_F(ClipboardTest, ProbeReturnsTheSequenceWithoutTheItem) {
  const auto stream = start_stream(1, "a");
  const auto before = ask("GET", stream->token);
  on_change(text);
  const auto after = ask("GET", stream->token);
  EXPECT_EQ(before.status, "204");
  EXPECT_EQ(after.status, "204");
  EXPECT_TRUE(after.body.empty());
  EXPECT_EQ(std::stoull(after.seq), std::stoull(before.seq) + 1);
}

TEST_F(ClipboardTest, PollReturnsANewerItemAtOnce) {
  const auto stream = start_stream(1, "a");
  const auto seq = ask("GET", stream->token).seq;
  on_change(text);
  const auto answer = ask("GET", stream->token, "?after=" + seq);
  EXPECT_EQ(answer.status, "200");
  EXPECT_EQ(answer.type, text.type);
  EXPECT_EQ(answer.body, text.body);
  EXPECT_EQ(std::stoull(answer.seq), std::stoull(seq) + 1);
}

TEST_F(ClipboardTest, MalformedAfterIsABadRequest) {
  const auto stream = start_stream(1, "a");
  EXPECT_EQ(ask("GET", stream->token, "?after=1x").status, "400");
}

TEST_F(ClipboardTest, HeldPollReceivesTheNextItem) {
  const auto stream = start_stream(1, "a");
  const auto poll = hold(*stream);
  const content_t image {png_type, png(2, 2)};
  on_change(image);
  finish(poll);
  EXPECT_EQ(poll->status, "200");
  EXPECT_EQ(poll->type, png_type);
  EXPECT_EQ(poll->body, image.body);
}

TEST_F(ClipboardTest, NewPollReplacesTheHeldOne) {
  const auto stream = start_stream(1, "a");
  const auto first = hold(*stream);
  const auto second = hold(*stream);
  finish(first);
  EXPECT_EQ(first->status, "204");
  on_change(text);
  finish(second);
  EXPECT_EQ(second->status, "200");
}

TEST_F(ClipboardTest, PostIsWrittenToTheDesktop) {
  const auto stream = start_stream(1, "a");
  EXPECT_EQ(ask("POST", stream->token, "", text).status, "204");
  ASSERT_EQ(written.size(), 1);
  EXPECT_EQ(written[0].type, text.type);
  EXPECT_EQ(written[0].body, text.body);
}

TEST_F(ClipboardTest, PostReachesOtherClientsOnly) {
  const auto sender = start_stream(1, "a");
  const auto receiver = start_stream(2, "b");
  const auto own = hold(*sender);
  const auto other = hold(*receiver);
  ask("POST", sender->token, "", text);
  finish(other);
  EXPECT_EQ(other->status, "200");
  EXPECT_EQ(other->body, text.body);

  on_change(other_text);
  finish(own);
  EXPECT_EQ(own->body, other_text.body);
}

TEST_F(ClipboardTest, EveryWindowOfAClientReceivesTheHostItem) {
  const auto first = start_stream(1, "a");
  const auto second = start_stream(2, "a");
  const auto first_poll = hold(*first);
  const auto second_poll = hold(*second);
  on_change(text);
  finish(first_poll);
  finish(second_poll);
  EXPECT_EQ(first_poll->body, text.body);
  EXPECT_EQ(second_poll->body, text.body);
}

TEST_F(ClipboardTest, ItemSkippedByAWindowCanBeAskedForAgain) {
  const auto stream = start_stream(1, "a");
  const auto seq = ask("GET", stream->token).seq;
  on_change(text);
  ask("GET", stream->token, "?after=" + seq);
  EXPECT_EQ(ask("GET", stream->token, "?after=" + seq).body, text.body);
}

TEST_F(ClipboardTest, RepeatedPostIsWrittenAgain) {
  // The host's clipboard may have changed to something it does not share.
  const auto stream = start_stream(1, "a");
  ask("POST", stream->token, "", text);
  EXPECT_EQ(ask("POST", stream->token, "", text).status, "204");
  EXPECT_EQ(written.size(), 2);
}

TEST_F(ClipboardTest, RepeatedHostItemIsSentAgain) {
  // The client's clipboard may have changed since.
  const auto stream = start_stream(1, "a");
  ask("GET", stream->token);
  on_change(text);
  const auto poll = hold(*stream);
  on_change(text);
  finish(poll);
  EXPECT_EQ(poll->body, text.body);
}

TEST_F(ClipboardTest, PostReportedBackByTheDesktopIsIgnored) {
  const auto stream = start_stream(1, "a");
  const auto seq = ask("POST", stream->token, "", text).seq;
  on_change(text);
  EXPECT_EQ(ask("GET", stream->token).seq, seq);
}

TEST_F(ClipboardTest, HostWithoutKeyboardInputIsForbidden) {
  const auto stream = start_stream(1, "a");
  ask("GET", stream->token);
  auto restore = util::fail_guard([keyboard = config::input.keyboard]() {
    config::input.keyboard = keyboard;
  });
  config::input.keyboard = false;
  EXPECT_EQ(ask("GET", stream->token).status, "403");
  EXPECT_EQ(ask("POST", stream->token, "", text).status, "403");
  EXPECT_FALSE(is_active());
  EXPECT_TRUE(written.empty());
}

TEST_F(ClipboardTest, NewStreamNeverReceivesOlderItems) {
  const auto first = start_stream(1, "a");
  ask("POST", first->token, "", text);
  const auto second = start_stream(2, "b");
  const auto checks = second->checks;
  const auto poll = send("GET", second->token, "?after=0");
  run_until([&second, checks]() {
    return second->checks > checks;
  });
  on_change(other_text);
  finish(poll);
  EXPECT_EQ(poll->body, other_text.body);
}

TEST_F(ClipboardTest, EndingTheStreamReleasesItsPoll) {
  const auto stream = start_stream(1, "a");
  const auto poll = hold(*stream);
  stream->access.reset();
  finish(poll);
  EXPECT_EQ(poll->status, "403");
}

TEST_F(ClipboardTest, LastStreamTakesTheItemWithIt) {
  auto stream = start_stream(1, "a");
  ask("POST", stream->token, "", text);
  const auto seq = ask("GET", stream->token).seq;
  stream->access.reset();

  // Were the item still there, this would be taken for its echo.
  stream = start_stream(1, "a");
  on_change(text);
  EXPECT_EQ(std::stoull(ask("GET", stream->token).seq), std::stoull(seq) + 1);
}

TEST_F(ClipboardTest, DesktopIsInactiveWithoutARunningStream) {
  const auto stream = start_stream(1, "a");
  const auto seq = ask("GET", stream->token).seq;
  EXPECT_TRUE(is_active());
  stream->running = false;
  EXPECT_FALSE(is_active());
  on_change(text);
  stream->running = true;
  EXPECT_EQ(ask("GET", stream->token).seq, seq);
}

TEST_F(ClipboardTest, InvalidDesktopItemIsDropped) {
  const auto stream = start_stream(1, "a");
  const auto seq = ask("GET", stream->token).seq;
  on_change({png_type, ""});
  on_change({text_type, std::string(max_body_size + 1, 'a')});
  EXPECT_EQ(ask("GET", stream->token).seq, seq);
}

TEST_F(ClipboardTest, LargestBodyIsAccepted) {
  const auto stream = start_stream(1, "a");
  EXPECT_EQ(ask("POST", stream->token, "", content_t {text_type, std::string(max_body_size, 'a')}).status, "204");
  ASSERT_EQ(written.size(), 1);
  EXPECT_EQ(written[0].body.size(), max_body_size);
}

TEST_F(ClipboardTest, OversizeBodyIsRefusedWithoutAnAnswer) {
  const auto stream = start_stream(1, "a");
  EXPECT_EQ(ask("POST", stream->token, "", content_t {text_type, std::string(max_body_size + 1, 'a')}).status, "");
  EXPECT_TRUE(written.empty());
}

TEST_F(ClipboardTest, DestroyingTheGuardReleasesHeldPolls) {
  const auto stream = start_stream(1, "a");
  const auto poll = hold(*stream);
  mounted.reset();
  client.reset();
  server->stop();
  io->restart();
  io->poll();
  server.reset();
  on_change(text);
  EXPECT_NE(poll->status, "200");
}

/**
 * @brief Body the server must refuse, with the status it answers.
 */
struct rejected_t {
  const char *name;  ///< Name of the case.
  content_t content;  ///< Item to post.
  const char *status;  ///< Expected status.
};

struct ClipboardRejectionTest: ClipboardTest, testing::WithParamInterface<rejected_t> {};

TEST_P(ClipboardRejectionTest, NeverReachesTheDesktop) {
  const auto stream = start_stream(1, "a");
  EXPECT_EQ(ask("POST", stream->token, "", GetParam().content).status, GetParam().status);
  EXPECT_TRUE(written.empty());
}

INSTANTIATE_TEST_SUITE_P(
  Bodies,
  ClipboardRejectionTest,
  testing::Values(
    rejected_t {"OtherType", {"text/html", "<b>"}, "415"},
    rejected_t {"NoType", {"", "a"}, "415"},
    rejected_t {"NotAPng", {png_type, "GIF89a"}, "400"},
    rejected_t {"TruncatedPng", {png_type, png(1, 1).substr(0, 20)}, "400"},
    rejected_t {"EmptyPng", {png_type, png(0, 1)}, "400"},
    rejected_t {"TooManyPixels", {png_type, png(6000, 6001)}, "400"},
    rejected_t {"HugeDimensions", {png_type, png(0xFFFFFFFF, 0xFFFFFFFF)}, "400"}
  ),
  [](const auto &info) {
    return info.param.name;
  }
);

TEST_F(ClipboardTest, LargestImageIsAccepted) {
  const auto stream = start_stream(1, "a");
  EXPECT_EQ(ask("POST", stream->token, "", content_t {png_type, png(6000, 6000)}).status, "204");
}
