/**
 * @file tests/unit/remote_ultra/test_account.cpp
 * @brief Test src/remote_ultra/account.cpp against a trusted client and a hostile mailbox in this process.
 */
// test includes
#include "../../certificate_test_utils.h"
#include "account_peers.h"

// standard includes
#include <filesystem>
#include <fstream>

// platform includes
#ifdef _WIN32
  #include <WinSock2.h>
  #include <Windows.h>
  // after Windows.h
  #include <sddl.h>
#endif

// local includes
#include <src/config.h>
#include <src/globals.h>
#include <src/input.h>
#include <src/network.h>
#include <src/nvhttp.h>
#include <src/platform/virtualhid_input.h>
#include <src/rtsp.h>
#include <src/stream.h>
#include <src/uuid.h>

namespace stream {
  std::shared_ptr<session_t> test_monitor_session(const std::string &cert);
}

namespace rtsp_stream {
  void test_insert_session(const std::shared_ptr<stream::session_t> &session);
}

namespace {
  using namespace std::literals;
  using namespace account_peers;
  using remote_ultra::access::level_e;
  using remote_ultra::account::account_t;
  using remote_ultra::mailbox_client::message_t;
  using remote_ultra::mailbox_client::response_t;
  namespace fs = std::filesystem;

  constexpr auto code = "0123-4567-89AB-CDEF-GHJK";  ///< Join code.

  /**
   * @brief A host with its own state file, and the client whose account it joins.
   */
  struct AccountTest: BaseTest {
    void SetUp() override {
      BaseTest::SetUp();
      directory = fs::path {SUNSHINE_TEST_BIN_DIR} / ("account-" + uuid_util::uuid_t::generate().string());
      ASSERT_TRUE(fs::create_directory(directory));
      original_state_file = std::exchange(config::nvhttp.file_state, (directory / "state.json").string());
      nvhttp::test_support::reset_client_state();
      start();
    }

    void TearDown() override {
      account.reset();
      nvhttp::test_support::reset_client_state();
      config::nvhttp.file_state = original_state_file;
      std::error_code ec;
      fs::remove_all(directory, ec);
      BaseTest::TearDown();
    }

    /**
     * @brief Start the host, or start it again with what is in its files.
     */
    void start() {
      account.reset();
      account = std::make_unique<account_t>(remote_ultra::account::host_t {
        .file = file(),
        .certificate = host_credentials.x509,
        .name = "Office",
        .mailbox = mailbox.functions(),
        .now = [this]() {
          return now;
        },
      });
    }

    [[nodiscard]] std::string file() const {
      return (directory / "account.json").string();
    }

    [[nodiscard]] std::string content() const {
      return content(file());
    }

    static std::string content(const std::string &path) {
      std::ifstream stream {path, std::ios::binary};
      return {std::istreambuf_iterator<char> {stream}, {}};
    }

    /**
     * @brief Replace a text that a file must have.
     */
    static void change(const std::string &path, const std::string &from, const std::string &to) {
      auto text = content(path);
      const auto position = text.find(from);
      ASSERT_NE(position, std::string::npos) << text;
      text.replace(position, from.size(), to);
      std::ofstream {path, std::ios::binary} << text;
    }

    /**
     * @brief Get the refusal of a call.
     */
    static std::string refusal(const std::function<void()> &call) {
      try {
        call();
      } catch (const format::refusal_t &refusal) {
        return refusal.what();
      }
      return "none";
    }

    [[nodiscard]] json join_status() const {
      return account->status().value("join", json::object());
    }

    /**
     * @brief Give the host the response to its last message.
     */
    std::optional<message_t> respond(unsigned status, const std::string &body = {}, std::chrono::seconds retry_after = {}) {
      const response_t response {status, body, retry_after};
      return mailbox.exchanges.back().second(&response);
    }

    std::optional<message_t> answer(const std::string &text) {
      return respond(200, format::seal_shared(format::join_envelope, keys.answer, crypto::rand(12), text));
    }

    /**
     * @brief Join until both screens show the digits.
     */
    void start_joining() {
      account->join(code);
      const auto first = mailbox.exchanges.back().second(nullptr);
      ASSERT_TRUE(first);
      EXPECT_EQ(mailbox.exchanges.back().first, format::topic(keys.listen));
      request = format::parse(format::open_shared(format::join_envelope, keys.request, first->envelope));
      welcome = {.code = format::normalize_code(code), .waiting = json {{"reply_to", request["id"]}, {"code", "waiting"}, {"nonce", format::to_hex(crypto::rand(32))}, {"account", format::to_hex(signing_public(owner.account_key))}}.dump()};
      ASSERT_EQ(welcome.receive(first->envelope), "waiting");
      const auto open = answer(welcome.waiting);
      ASSERT_TRUE(open);
      ASSERT_EQ(welcome.receive(open->envelope), "waiting");
      EXPECT_EQ(join_status()["state"], "compare");
      EXPECT_EQ(join_status()["digits"], welcome.check);
    }

    /**
     * @brief Put the host in the list, and make the answer that brings it.
     */
    std::string approve() {
      owner.host = unhex(request["device"]["key"]);
      owner.add(request["device"]);
      owner.edit();
      return json {{"reply_to", request["id"]}, {"code", "joined"}, {"list", format::to_base64(owner.list)}, {"signature", format::to_hex(owner.signature)}}.dump();
    }

    void join() {
      ASSERT_NO_FATAL_FAILURE(start_joining());
      account->confirm();
      EXPECT_FALSE(answer(approve()));
      ASSERT_EQ(account->status()["joined"], true);
    }

    [[nodiscard]] std::string host_topic() const {
      return request["device"]["topic"].get<std::string>();
    }

    [[nodiscard]] std::string recovery_topic() const {
      return format::topic(format::recovery_keys(format::derive(owner.seed, "recovery")).listen);
    }

    /**
     * @brief Send an envelope to the address of the host.
     *
     * @return Code of the answer, or `nothing`.
     */
    std::string send(const std::string &envelope) {
      return owner.code_of(mailbox.send(host_topic(), envelope));
    }

    std::string bring_list() {
      return send(owner.bring_list(now.utc));
    }

    /**
     * @brief Join an account that the host left.
     */
    void join_again() {
      owner.remove("Office");
      join();
    }

    static std::string uuid_of(const crypto::creds_t &credentials) {
      const auto client = nvhttp::find_client(credentials.x509);
      return client ? client->uuid : std::string {};
    }

    /**
     * @brief Join with a laptop that may only watch, a phone whose access is over and a trusted client that is switched off.
     */
    void join_and_limit() {
      owner.add(client_t::make_client("Laptop", laptop()));
      owner.add(client_t::make_client("Phone", phone()));
      ASSERT_NO_FATAL_FAILURE(join());
      ASSERT_TRUE(nvhttp::set_client_access(uuid_of(laptop()), level_e::view, std::nullopt));
      ASSERT_TRUE(nvhttp::set_client_access(uuid_of(phone()), level_e::gamepad, 3600));
      ASSERT_TRUE(nvhttp::set_client_enabled(uuid_of(owner.credentials), false));
      const auto end = std::to_string(nvhttp::find_client(phone().x509)->grant.expires_at);
      ASSERT_NO_FATAL_FAILURE(change(config::nvhttp.file_state, R"("expires_at": ")" + end, R"("expires_at": "1000)"));
      nvhttp::test_support::reload_client_state();
      ASSERT_NO_FATAL_FAILURE(expect_limits());
    }

    /**
     * @brief Expect what `join_and_limit()` chose.
     */
    void expect_limits() const {
      const auto watching = nvhttp::find_client(laptop().x509);
      const auto over = nvhttp::find_client(phone().x509);
      const auto off = nvhttp::find_client(owner.credentials.x509);
      ASSERT_TRUE(watching && over && off);
      EXPECT_EQ(remote_ultra::access::handle(watching->cert)->level(), level_e::view);
      EXPECT_TRUE(nvhttp::is_client_allowed(laptop().x509));
      EXPECT_TRUE(over->enabled);
      EXPECT_EQ(over->grant.level, level_e::gamepad);
      EXPECT_EQ(over->grant.expires_at, 1000);
      EXPECT_FALSE(nvhttp::is_client_allowed(phone().x509));
      EXPECT_FALSE(off->enabled);
      EXPECT_FALSE(nvhttp::is_client_allowed(owner.credentials.x509));
    }

    /**
     * @brief Expect that the limited devices are listed, and that none has access.
     */
    void expect_closed() const {
      for (const auto &credentials : {laptop(), phone(), owner.credentials}) {
        const auto client = nvhttp::find_client(credentials.x509);
        ASSERT_TRUE(client);
        EXPECT_FALSE(client->enabled);
        EXPECT_FALSE(nvhttp::is_client_allowed(credentials.x509));
      }
    }

    [[nodiscard]] static bool is_paired(const crypto::creds_t &credentials) {
      return nvhttp::find_client(credentials.x509).has_value();
    }

    static const crypto::creds_t &laptop() {
      static const auto credentials = crypto::gen_creds("Laptop", 2048);
      return credentials;
    }

    static const crypto::creds_t &phone() {
      static const auto credentials = crypto::gen_creds("Phone", 2048);
      return credentials;
    }

    static const crypto::creds_t &office() {
      static const auto credentials = crypto::gen_creds("Office", 2048);
      return credentials;
    }

    crypto::creds_t host_credentials = office();  ///< TLS certificate of the host.
    fs::path directory;  ///< Files of this test.
    remote_ultra::access::instant_t now {1'800'000'000, {}};  ///< The present.
    account_peers::mailbox_t mailbox;  ///< Mailbox.
    account_peers::client_t owner;  ///< Trusted client.
    std::unique_ptr<account_t> account;  ///< Account of the host.
    format::join_keys_t keys = format::join_keys(format::normalize_code(code));  ///< Keys behind the code.
    json request;  ///< First message of the host.
    welcome_t welcome;  ///< How the trusted client judges the host.

  private:
    std::string original_state_file;
  };

  // Joining

  TEST_F(AccountTest, HostOutsideAnAccountListensNowhereAndHasNoFile) {
    const auto status = account->status();
    EXPECT_EQ(status["joined"], false);
    EXPECT_EQ(status["devices"], json::array());
    EXPECT_EQ(mailbox.count(), 0);
    EXPECT_FALSE(fs::exists(file()));
  }

  TEST_F(AccountTest, JoiningPairsTheClientsOfTheAccount) {
    owner.add(client_t::make_client("Laptop", laptop()));
    ASSERT_NO_FATAL_FAILURE(join());
    for (const auto &credentials : {owner.credentials, laptop()}) {
      const auto client = nvhttp::find_client(credentials.x509);
      ASSERT_TRUE(client);
      EXPECT_EQ(client->grant.level, level_e::full);
      EXPECT_TRUE(client->enabled);
    }
    EXPECT_FALSE(is_paired(host_credentials)) << "a host never connects";

    const auto status = account->status();
    EXPECT_EQ(status["connected"], true);
    EXPECT_EQ(status["list_version"], 2);
    EXPECT_EQ(status["problems"], json::array());
    EXPECT_FALSE(status.contains("join"));
    ASSERT_EQ(status["devices"].size(), 3);
    EXPECT_EQ(status["devices"][2]["name"], "Office");
    EXPECT_EQ(status["devices"][2]["this"], true);
    EXPECT_EQ(status["devices"][2]["certificate_sha256"], format::to_hex(format::sha256(client_t::der_of(host_credentials))));
    EXPECT_TRUE(mailbox.listens(host_topic()));
    EXPECT_TRUE(mailbox.listens(recovery_topic()));
  }

  TEST_F(AccountTest, NothingChangesBeforeThePersonConfirms) {
    ASSERT_NO_FATAL_FAILURE(start_joining());
    EXPECT_FALSE(answer(approve())) << "it stops asking";
    EXPECT_EQ(join_status()["state"], "compare");
    EXPECT_FALSE(is_paired(owner.credentials));
    EXPECT_FALSE(fs::exists(file()));
    account->confirm();
    EXPECT_EQ(account->status()["joined"], true);
    EXPECT_TRUE(is_paired(owner.credentials));
  }

  TEST_F(AccountTest, CancelledJoinIgnoresTheList) {
    ASSERT_NO_FATAL_FAILURE(start_joining());
    account->cancel();
    EXPECT_FALSE(answer(approve()));
    EXPECT_EQ(refusal([this]() {
                account->confirm();
              }),
              "not_joining");
    EXPECT_EQ(account->status()["joined"], false);
    EXPECT_FALSE(is_paired(owner.credentials));
  }

  TEST_F(AccountTest, ASecondFirstAnswerEndsTheJoin) {
    ASSERT_NO_FATAL_FAILURE(start_joining());
    auto other = json::parse(welcome.waiting);
    other["nonce"] = format::to_hex(crypto::rand(32));
    EXPECT_FALSE(answer(other.dump()));
    EXPECT_EQ(join_status()["state"], "failed");
    EXPECT_EQ(join_status()["reason"], "ended");
  }

  TEST_F(AccountTest, AListOfAnotherAccountEndsTheJoin) {
    ASSERT_NO_FATAL_FAILURE(start_joining());
    account->confirm();
    owner.replace_key();
    EXPECT_FALSE(answer(approve())) << "links don't count here";
    EXPECT_EQ(join_status()["reason"], "ended");
    EXPECT_FALSE(is_paired(owner.credentials));
  }

  TEST_F(AccountTest, NobodyListensAtAWrongCode) {
    account->join(code);
    EXPECT_FALSE(respond(404));
    EXPECT_EQ(join_status()["reason"], "nobody");
  }

  TEST_F(AccountTest, SilenceEndsTheJoin) {
    account->join(code);
    EXPECT_TRUE(respond(0));
    now.monotonic += 59s;
    EXPECT_TRUE(respond(504));
    now.monotonic += 1s;
    EXPECT_FALSE(respond(200, "garbage"));
    EXPECT_EQ(join_status()["reason"], "unreachable");
  }

  TEST_F(AccountTest, TheCodeExpiresEvenIfTheClockIsSetBack) {
    ASSERT_NO_FATAL_FAILURE(start_joining());
    answer(approve());
    now.utc -= 86400;
    now.monotonic += 720s;
    EXPECT_EQ(join_status()["reason"], "expired");
    EXPECT_EQ(refusal([this]() {
                account->confirm();
              }),
              "not_joining");
    EXPECT_FALSE(is_paired(owner.credentials));
  }

  TEST_F(AccountTest, TheMailboxCanAskForPatience) {
    account->join(code);
    EXPECT_EQ(respond(429, {}, 30s)->delay, 30s);
    EXPECT_EQ(respond(504)->delay, 2s);
  }

  TEST_F(AccountTest, OnlyOneJoinAtATime) {
    const auto join_again = [this]() {
      account->join(code);
    };
    EXPECT_EQ(refusal([this]() {
                account->join("0123");
              }),
              "bad_code");
    EXPECT_EQ(refusal(join_again), "none");
    EXPECT_EQ(refusal(join_again), "joining");
    account->cancel();
    ASSERT_NO_FATAL_FAILURE(join());
    EXPECT_EQ(refusal(join_again), "joined");
  }

  TEST_F(AccountTest, CertificateOfAnAuthorityCannotJoin) {
    host_credentials = test_utils::certificates::generate_derived_leaf(test_utils::certificates::generate_ca_credentials());
    start();
    EXPECT_EQ(refusal([this]() {
                account->join(code);
              }),
              "certificate");
    EXPECT_TRUE(mailbox.exchanges.empty());
  }

  TEST_F(AccountTest, JoinThatCannotBeSavedChangesNothing) {
    ASSERT_NO_FATAL_FAILURE(start_joining());
    account->confirm();
    config::nvhttp.file_state = directory.string();  // a folder, so it can't be read or written
    answer(approve());
    EXPECT_EQ(join_status()["reason"], "not_saved");
    EXPECT_EQ(account->status()["joined"], false);
    EXPECT_FALSE(is_paired(owner.credentials));
    EXPECT_FALSE(fs::exists(file()));
    EXPECT_EQ(mailbox.count(), 0);
  }

  // Lists

  TEST_F(AccountTest, NewClientBringsTheListThatAddsIt) {
    ASSERT_NO_FATAL_FAILURE(join());
    const auto private_key = crypto::rand(32);
    owner.add(client_t::make_client("Laptop", laptop(), private_key));
    owner.edit();
    owner.private_key = private_key;
    EXPECT_EQ(bring_list(), "accepted");
    EXPECT_TRUE(is_paired(laptop()));
    EXPECT_EQ(bring_list(), "same");
  }

  TEST_F(AccountTest, TheOwnersChoicesSurviveTheNextList) {
    ASSERT_TRUE(!nvhttp::test_support::add_client("Phone", phone().x509, true).empty());
    owner.add(client_t::make_client("Laptop", laptop()));
    owner.add(client_t::make_client("Phone", phone()));
    ASSERT_TRUE(nvhttp::set_client_access(nvhttp::find_client(phone().x509)->uuid, level_e::view, 3600));
    const auto before = nvhttp::find_client(phone().x509);
    ASSERT_NO_FATAL_FAILURE(join());
    ASSERT_TRUE(nvhttp::set_client_enabled(nvhttp::find_client(owner.credentials.x509)->uuid, false));
    ASSERT_TRUE(nvhttp::unpair_client(nvhttp::find_client(laptop().x509)->uuid));

    owner.edit();
    EXPECT_EQ(bring_list(), "accepted");
    EXPECT_FALSE(nvhttp::find_client(owner.credentials.x509)->enabled);
    EXPECT_FALSE(is_paired(laptop()));
    const auto after = nvhttp::find_client(phone().x509);
    EXPECT_EQ(after->grant.level, level_e::view);
    EXPECT_EQ(after->grant.expires_at, before->grant.expires_at);
    EXPECT_EQ(after->uuid, before->uuid);
  }

  TEST_F(AccountTest, RemovedDevicePairedAgainByPinStays) {
    owner.add(client_t::make_client("Laptop", laptop()));
    ASSERT_NO_FATAL_FAILURE(join());
    owner.remove("Laptop");
    owner.edit();
    EXPECT_EQ(bring_list(), "accepted");
    EXPECT_FALSE(is_paired(laptop()));
    nvhttp::test_support::add_client("Laptop", laptop().x509, true);
    owner.edit();
    EXPECT_EQ(bring_list(), "accepted");
    EXPECT_TRUE(is_paired(laptop()));
  }

  TEST_F(AccountTest, HostRemovedFromTheAccountForgetsIt) {
    nvhttp::test_support::add_client("Phone", phone().x509, true);
    ASSERT_NO_FATAL_FAILURE(join());
    owner.remove("Office");
    owner.edit();
    EXPECT_EQ(bring_list(), "accepted");
    EXPECT_EQ(account->status()["joined"], false);
    EXPECT_FALSE(is_paired(owner.credentials));
    EXPECT_TRUE(is_paired(phone())) << "the account did not pair it";
    EXPECT_FALSE(fs::exists(file()));
    EXPECT_EQ(mailbox.count(), 0);
  }

  TEST_F(AccountTest, LeavingUnpairsOnlyWhatTheAccountPaired) {
    nvhttp::test_support::add_client("Phone", phone().x509, true);
    owner.add(client_t::make_client("Phone", phone()));
    ASSERT_NO_FATAL_FAILURE(join());
    account->leave();
    EXPECT_FALSE(is_paired(owner.credentials));
    EXPECT_TRUE(is_paired(phone()));
    EXPECT_FALSE(fs::exists(file()));
    EXPECT_EQ(mailbox.count(), 0);
    EXPECT_EQ(refusal([this]() {
                account->leave();
              }),
              "not_joined");
  }

  TEST_F(AccountTest, LeavingThatCannotBeSavedKeepsTheAccount) {
    ASSERT_NO_FATAL_FAILURE(join());
    const auto original = std::exchange(config::nvhttp.file_state, directory.string());
    EXPECT_EQ(refusal([this]() {
                account->leave();
              }),
              "not_saved");
    EXPECT_EQ(account->status()["joined"], true);
    config::nvhttp.file_state = original;
    account->leave();
    nvhttp::test_support::reload_client_state();
    EXPECT_FALSE(is_paired(owner.credentials));
  }

  // The owner's limits, after the host left

  TEST_F(AccountTest, LimitsSurviveLeavingAndJoiningAgain) {
    ASSERT_NO_FATAL_FAILURE(join_and_limit());
    account->leave();
    ASSERT_NO_FATAL_FAILURE(expect_closed());
    nvhttp::test_support::reload_client_state();
    start();
    ASSERT_NO_FATAL_FAILURE(expect_closed());
    ASSERT_NO_FATAL_FAILURE(join_again());
    ASSERT_NO_FATAL_FAILURE(expect_limits());
    account->leave();
    ASSERT_NO_FATAL_FAILURE(expect_closed());
  }

  TEST_F(AccountTest, ListOfPairedDevicesTellsWhatJoiningAgainRestores) {
    const auto restored = [](const crypto::creds_t &credentials) {
      for (const auto &client : nvhttp::get_all_clients()) {
        if (client["uuid"] == uuid_of(credentials)) {
          return client.value("before_leaving", nlohmann::json {});
        }
      }
      return nlohmann::json {"not paired"};
    };
    ASSERT_NO_FATAL_FAILURE(join_and_limit());
    EXPECT_TRUE(restored(laptop()).is_null());
    account->leave();
    EXPECT_EQ(restored(laptop()), true);
    EXPECT_EQ(restored(owner.credentials), false);
    ASSERT_NO_FATAL_FAILURE(join_again());
    EXPECT_TRUE(restored(laptop()).is_null());
  }

  TEST_F(AccountTest, LimitsSurviveTheAccountRemovingTheHost) {
    ASSERT_NO_FATAL_FAILURE(join_and_limit());
    owner.remove("Office");
    owner.edit();
    EXPECT_EQ(bring_list(), "accepted");
    ASSERT_NO_FATAL_FAILURE(expect_closed());
    ASSERT_NO_FATAL_FAILURE(join());
    ASSERT_NO_FATAL_FAILURE(expect_limits());
  }

  TEST_F(AccountTest, LimitsSurviveALostAccountFile) {
    ASSERT_NO_FATAL_FAILURE(join_and_limit());
    fs::remove(file());
    start();
    nvhttp::test_support::reload_client_state();
    ASSERT_NO_FATAL_FAILURE(expect_closed());
    ASSERT_NO_FATAL_FAILURE(join_again());
    ASSERT_NO_FATAL_FAILURE(expect_limits());
  }

  TEST_F(AccountTest, LimitsSurviveACrashWhileLeaving) {
    ASSERT_NO_FATAL_FAILURE(join_and_limit());
    const auto old = content();
    account->leave();
    std::ofstream {file(), std::ios::binary} << old;
    nvhttp::test_support::reload_client_state();
    start();
    EXPECT_EQ(account->status()["joined"], true);
    ASSERT_NO_FATAL_FAILURE(expect_closed());
    account->leave();
    ASSERT_NO_FATAL_FAILURE(expect_closed());
    ASSERT_NO_FATAL_FAILURE(join_again());
    ASSERT_NO_FATAL_FAILURE(expect_limits());
  }

  TEST_F(AccountTest, LeavingAtTheSecondAttemptClosesWhatWasEnabledInBetween) {
    ASSERT_NO_FATAL_FAILURE(join_and_limit());
    const auto old = content();
    account->leave();
    std::ofstream {file(), std::ios::binary} << old;
    start();
    ASSERT_TRUE(nvhttp::set_client_enabled(uuid_of(laptop()), true));
    account->leave();
    ASSERT_NO_FATAL_FAILURE(expect_closed());
    ASSERT_NO_FATAL_FAILURE(join_again());
    ASSERT_NO_FATAL_FAILURE(expect_limits());
  }

  TEST_F(AccountTest, JoiningOverAnUnreadableFileClosesWhatWasEnabledAfterAFailedLeave) {
    ASSERT_NO_FATAL_FAILURE(join_and_limit());
    account->leave();
    std::ofstream {file(), std::ios::binary} << "{";
    start();
    ASSERT_TRUE(nvhttp::set_client_enabled(uuid_of(laptop()), true));
    owner = {};
    ASSERT_NO_FATAL_FAILURE(join());
    EXPECT_FALSE(nvhttp::is_client_allowed(laptop().x509));
  }

  TEST_F(AccountTest, LimitsSurviveACrashWhileJoiningAgain) {
    ASSERT_NO_FATAL_FAILURE(join_and_limit());
    account->leave();
    const auto old = content(config::nvhttp.file_state);
    ASSERT_NO_FATAL_FAILURE(join_again());
    std::ofstream {config::nvhttp.file_state, std::ios::binary} << old;
    ASSERT_NO_FATAL_FAILURE(change(file(), R"("applied": "true")", R"("applied": "false")"));
    nvhttp::test_support::reload_client_state();
    ASSERT_NO_FATAL_FAILURE(expect_closed());
    start();
    ASSERT_NO_FATAL_FAILURE(expect_limits());
  }

  TEST_F(AccountTest, LimitsSurviveLeavingThatCannotBeSaved) {
    ASSERT_NO_FATAL_FAILURE(join_and_limit());
    const auto original = std::exchange(config::nvhttp.file_state, directory.string());
    EXPECT_EQ(refusal([this]() {
                account->leave();
              }),
              "not_saved");
    ASSERT_NO_FATAL_FAILURE(expect_closed());
    config::nvhttp.file_state = original;
    account->leave();
    nvhttp::test_support::reload_client_state();
    ASSERT_NO_FATAL_FAILURE(expect_closed());
    ASSERT_NO_FATAL_FAILURE(join_again());
    ASSERT_NO_FATAL_FAILURE(expect_limits());
  }

  TEST_F(AccountTest, LimitedDeviceStaysClosedWhenItsReturnCannotBeSaved) {
    ASSERT_NO_FATAL_FAILURE(join_and_limit());
    account->leave();
    owner = {};
    ASSERT_NO_FATAL_FAILURE(join());
    owner.add(client_t::make_client("Laptop", laptop()));
    owner.edit();
    const auto original = std::exchange(config::nvhttp.file_state, directory.string());
    EXPECT_EQ(bring_list(), "nothing");
    EXPECT_FALSE(nvhttp::is_client_allowed(laptop().x509));
    config::nvhttp.file_state = original;
    EXPECT_EQ(bring_list(), "accepted");
    EXPECT_TRUE(nvhttp::is_client_allowed(laptop().x509));
    EXPECT_EQ(nvhttp::find_client(laptop().x509)->grant.level, level_e::view);
  }

  TEST_F(AccountTest, LimitedDeviceDeletedAfterLeavingIsNewWhenTheHostJoinsAgain) {
    ASSERT_NO_FATAL_FAILURE(join_and_limit());
    account->leave();
    ASSERT_TRUE(nvhttp::unpair_client(uuid_of(laptop())));
    nvhttp::test_support::reload_client_state();
    start();
    EXPECT_FALSE(is_paired(laptop()));
    ASSERT_NO_FATAL_FAILURE(join_again());
    EXPECT_EQ(nvhttp::find_client(laptop().x509)->grant.level, level_e::full);
  }

  TEST_F(AccountTest, SwitchChangedAfterLeavingHolds) {
    ASSERT_NO_FATAL_FAILURE(join_and_limit());
    account->leave();
    ASSERT_TRUE(nvhttp::set_client_enabled(uuid_of(laptop()), true));
    nvhttp::test_support::reload_client_state();
    start();
    EXPECT_TRUE(nvhttp::is_client_allowed(laptop().x509));
    ASSERT_TRUE(nvhttp::set_client_enabled(uuid_of(laptop()), false));
    ASSERT_NO_FATAL_FAILURE(join_again());
    EXPECT_FALSE(nvhttp::find_client(laptop().x509)->enabled);
  }

  TEST_F(AccountTest, DamagedMemoryOfTheSwitchKeepsTheDeviceOff) {
    owner.add(client_t::make_client("Laptop", laptop()));
    ASSERT_NO_FATAL_FAILURE(join());
    ASSERT_TRUE(nvhttp::set_client_access(uuid_of(laptop()), level_e::view, std::nullopt));
    account->leave();
    ASSERT_NO_FATAL_FAILURE(change(config::nvhttp.file_state, R"("before_leaving": "true")", R"("before_leaving": "maybe")"));
    nvhttp::test_support::reload_client_state();
    ASSERT_NO_FATAL_FAILURE(join_again());
    ASSERT_TRUE(is_paired(laptop()));
    EXPECT_FALSE(nvhttp::is_client_allowed(laptop().x509));
  }

  TEST_F(AccountTest, LimitedDevicePairedByPinStaysAsItIsAfterLeaving) {
    nvhttp::test_support::add_client("Phone", phone().x509, true);
    ASSERT_TRUE(nvhttp::set_client_access(uuid_of(phone()), level_e::view, std::nullopt));
    owner.add(client_t::make_client("Phone", phone()));
    ASSERT_NO_FATAL_FAILURE(join());
    account->leave();
    EXPECT_TRUE(nvhttp::is_client_allowed(phone().x509));
    EXPECT_EQ(nvhttp::find_client(phone().x509)->grant.level, level_e::view);
  }

  TEST_F(AccountTest, LimitedDeviceRemovedWhileTheHostWasAwayIsUnpairedOnJoining) {
    ASSERT_NO_FATAL_FAILURE(join_and_limit());
    account->leave();
    owner.remove("Laptop");
    ASSERT_NO_FATAL_FAILURE(join_again());
    EXPECT_FALSE(is_paired(laptop()));
  }

  TEST_F(AccountTest, LimitedDeviceRemovedFromTheAccountIsUnpaired) {
    ASSERT_NO_FATAL_FAILURE(join_and_limit());
    owner.remove("Laptop");
    owner.edit();
    EXPECT_EQ(bring_list(), "accepted");
    EXPECT_FALSE(is_paired(laptop()));
  }

  // Files

  TEST_F(AccountTest, TheAccountSurvivesARestart) {
    ASSERT_NO_FATAL_FAILURE(join());
    const auto saved = content();
    start();
    EXPECT_EQ(content(), saved);
    EXPECT_EQ(account->status()["joined"], true);
    EXPECT_TRUE(mailbox.listens(host_topic()));
    owner.edit();
    EXPECT_EQ(bring_list(), "accepted");
  }

  TEST_F(AccountTest, CrashBeforeTheFirstPairingRepeatsIt) {
    ASSERT_NO_FATAL_FAILURE(join());
    ASSERT_NO_FATAL_FAILURE(change(file(), R"("applied": "true")", R"("applied": "false")"));
    nvhttp::test_support::reset_client_state();
    start();
    EXPECT_TRUE(is_paired(owner.credentials));
    EXPECT_NE(content().find(R"("applied": "true")"), std::string::npos);
  }

  TEST_F(AccountTest, CrashBetweenTheTwoFilesRepeatsTheChange) {
    owner.add(client_t::make_client("Laptop", laptop()));
    ASSERT_NO_FATAL_FAILURE(join());
    const auto old = content();
    owner.remove("Laptop");
    owner.edit();
    ASSERT_EQ(bring_list(), "accepted");
    std::ofstream {file(), std::ios::binary} << old;
    start();
    EXPECT_EQ(account->status()["list_version"], 2);
    EXPECT_FALSE(is_paired(laptop()));
    EXPECT_EQ(bring_list(), "accepted");
    EXPECT_EQ(account->status()["list_version"], 3);
    EXPECT_FALSE(is_paired(laptop()));
  }

  TEST_F(AccountTest, UnreadableFileIsKeptUntilTheOwnerDecides) {
    for (const auto *const text : {"", "{", R"({"list": "AAAA"})"}) {
      std::ofstream {file(), std::ios::binary} << text;
      start();
      EXPECT_EQ(account->status()["joined"], false);
      EXPECT_EQ(account->status()["problems"], json::array({"unreadable"}));
      EXPECT_EQ(content(), text);
      EXPECT_EQ(mailbox.count(), 0);
    }
    ASSERT_NO_FATAL_FAILURE(join());
    EXPECT_EQ(account->status()["problems"], json::array());
  }

  TEST_F(AccountTest, JoiningOverAnUnreadableFileUnpairsTheOldAccount) {
    owner.add(client_t::make_client("Laptop", laptop()));
    ASSERT_NO_FATAL_FAILURE(join());
    std::ofstream {file(), std::ios::binary} << "{";
    start();
    EXPECT_TRUE(is_paired(laptop())) << "nothing is known about it";
    owner = {};
    ASSERT_NO_FATAL_FAILURE(join());
    EXPECT_FALSE(is_paired(laptop()));
    EXPECT_TRUE(is_paired(owner.credentials));
  }

  TEST_F(AccountTest, ClientsOfALostAccountAreUnpairedAtTheStart) {
    nvhttp::test_support::add_client("Phone", phone().x509, true);
    ASSERT_NO_FATAL_FAILURE(join());
    fs::remove(file());
    start();
    EXPECT_FALSE(is_paired(owner.credentials));
    EXPECT_TRUE(is_paired(phone()));
  }

  TEST_F(AccountTest, ListThatCannotBeStoredGetsNoAnswer) {
    ASSERT_NO_FATAL_FAILURE(join());
    fs::remove(file());
    fs::create_directories(fs::path {file()} / "not empty");  // a folder can't be replaced by a file
    owner.edit();
    EXPECT_EQ(bring_list(), "nothing");
    EXPECT_EQ(account->status()["list_version"], 2);
    EXPECT_EQ(account->status()["problems"], json::array({"unsaved"}));

    fs::remove_all(file());
    EXPECT_EQ(bring_list(), "accepted");
    EXPECT_EQ(account->status()["list_version"], 3);
    EXPECT_EQ(account->status()["problems"], json::array());
  }

  TEST_F(AccountTest, ChangedListInTheFileIsNotUsed) {
    ASSERT_NO_FATAL_FAILURE(join());
    auto text = content();
    const auto position = text.find("\"signature\": \"") + 14;
    text[position] = text[position] == '0' ? '1' : '0';
    std::ofstream {file(), std::ios::binary} << text;
    start();
    EXPECT_EQ(account->status()["problems"], json::array({"unreadable"}));
  }

  TEST_F(AccountTest, OnlyThisProgramCanReadTheFile) {
    ASSERT_NO_FATAL_FAILURE(join());
    for (int version = 0; version < 3; ++version) {
#ifdef _WIN32
      DWORD size = 0;
      const auto path = fs::path {file()};
      GetFileSecurityW(path.c_str(), DACL_SECURITY_INFORMATION, nullptr, 0, &size);
      std::vector<std::byte> descriptor(size);
      ASSERT_TRUE(GetFileSecurityW(path.c_str(), DACL_SECURITY_INFORMATION, descriptor.data(), size, &size));
      LPWSTR text = nullptr;
      ASSERT_TRUE(ConvertSecurityDescriptorToStringSecurityDescriptorW(descriptor.data(), SDDL_REVISION_1, DACL_SECURITY_INFORMATION, &text, nullptr));
      const std::wstring permissions {text};
      LocalFree(text);
      EXPECT_EQ(std::ranges::count(permissions, L'('), 3) << fs::path {permissions}.string();
      EXPECT_NE(permissions.find(L";;;OW)"), std::wstring::npos);
#else
      EXPECT_EQ(fs::status(file()).permissions(), fs::perms::owner_read | fs::perms::owner_write);
#endif
      if (version == 1) {
        fs::remove(file());  // by someone who wanted to start again
      }
      owner.edit();
      ASSERT_EQ(bring_list(), "accepted");
    }
  }

  TEST_F(AccountTest, ReplacedCertificateOfTheHostIsAProblem) {
    ASSERT_NO_FATAL_FAILURE(join());
    host_credentials = crypto::gen_creds("New", 2048);
    start();
    EXPECT_EQ(account->status()["problems"], json::array({"certificate"}));
  }

  // Requests

  TEST_F(AccountTest, RingTellsHowToReachTheHost) {
    ASSERT_NO_FATAL_FAILURE(join());
    const auto envelope = mailbox.send(host_topic(), owner.request({{"type", "ring"}, {"list_version", 2}}, now.utc));
    ASSERT_TRUE(envelope);
    const auto answer = read_answer(owner.private_key, owner.host, owner.id, *envelope);
    EXPECT_EQ(answer["code"], "ring_ok");
    EXPECT_EQ(answer["list_version"], 2);
    EXPECT_TRUE(answer["network"].get<std::string>().starts_with("1;v4="));
    EXPECT_LE(answer["addresses"].size(), format::max_addresses);
    for (const auto &address : answer["addresses"]) {
      EXPECT_TRUE(format::is_usable(boost::asio::ip::make_address(address["ip"].get<std::string>())));
      EXPECT_EQ(address["port"], net::map_port(nvhttp::PORT_HTTP));
    }
  }

  TEST_F(AccountTest, RingHandsOnTheTunnelThatTheDeviceAsksFor) {
    ASSERT_NO_FATAL_FAILURE(join());
    auto member = format::member_t {.private_key = format::from_hex(json::parse(content())["private_key"].get<std::string>(), 32).value(), .key = signing_public(owner.account_key), .list = owner.list};
    const json tunnel {{"key", "anything"}};
    EXPECT_EQ(format::judge_request(member, now.utc, owner.request({{"type", "ring"}, {"tunnel", tunnel}}, now.utc)).tunnel, tunnel);
    EXPECT_TRUE(format::judge_request(member, now.utc, owner.request({{"type", "ring"}}, now.utc)).tunnel.is_null());
  }

  TEST_F(AccountTest, RingWithAMalformedTunnelIsAnsweredWithoutOne) {
    ASSERT_NO_FATAL_FAILURE(join());
    const auto envelope = mailbox.send(host_topic(), owner.request({{"type", "ring"}, {"tunnel", "nonsense"}}, now.utc));
    ASSERT_TRUE(envelope);
    const auto answer = read_answer(owner.private_key, owner.host, owner.id, *envelope);
    EXPECT_EQ(answer["code"], "ring_ok");
    EXPECT_FALSE(answer.contains("tunnel"));
  }

  TEST_F(AccountTest, RingOfASwitchedOffClientIsRefused) {
    ASSERT_NO_FATAL_FAILURE(join());
    const auto uuid = nvhttp::find_client(owner.credentials.x509)->uuid;
    const auto ring = [this]() {
      return send(owner.request({{"type", "ring"}}, now.utc));
    };
    EXPECT_EQ(ring(), "ring_ok");
    ASSERT_TRUE(nvhttp::set_client_enabled(uuid, false));
    EXPECT_EQ(ring(), "not_allowed");
    ASSERT_TRUE(nvhttp::unpair_client(uuid));
    EXPECT_EQ(ring(), "not_allowed");
  }

  TEST_F(AccountTest, WrongClockGetsTheTimeOfTheHost) {
    ASSERT_NO_FATAL_FAILURE(join());
    const auto envelope = mailbox.send(host_topic(), owner.request({{"type", "ring"}}, now.utc - 601));
    ASSERT_TRUE(envelope);
    const auto answer = read_answer(owner.private_key, owner.host, owner.id, *envelope);
    EXPECT_EQ(answer["code"], "clock");
    EXPECT_EQ(answer["now"], now.utc);
  }

  TEST_F(AccountTest, RecoveryGivesTheListToWhoKnowsTheWords) {
    ASSERT_NO_FATAL_FAILURE(join());
    const auto recover = [this](const std::string &account_key) {
      owner.id = format::to_hex(crypto::rand(16));
      const json message {{"type", "recover"}, {"id", owner.id}, {"key", format::to_hex(owner.key)}, {"signature", format::to_hex(sign(account_key, "recover", unhex(owner.id) + owner.key))}};
      return format::seal_shared(format::recovery_envelope, format::recovery_keys(format::derive(owner.seed, "recovery")).request, crypto::rand(12), message.dump());
    };
    for (const auto &topic : {recovery_topic(), host_topic()}) {
      const auto envelope = mailbox.send(topic, recover(owner.account_key));
      ASSERT_TRUE(envelope);
      const auto answer = read_answer(owner.private_key, owner.host, owner.id, *envelope);
      EXPECT_EQ(answer["code"], "recovered");
      EXPECT_EQ(format::from_base64(answer["list"].get<std::string>(), format::max_list), owner.list);
    }
    const auto envelope = mailbox.send(recovery_topic(), recover(crypto::rand(32)));
    ASSERT_TRUE(envelope);
    const auto answer = read_answer(owner.private_key, owner.host, owner.id, *envelope);
    EXPECT_EQ(answer["code"], "wrong_words");
    EXPECT_FALSE(answer.contains("list"));
    EXPECT_FALSE(mailbox.send(recovery_topic(), owner.bring_list(now.utc))) << "only recoveries go there";
  }

  TEST_F(AccountTest, NewAccountKeyMovesTheRecoveryAddress) {
    ASSERT_NO_FATAL_FAILURE(join());
    const auto old = recovery_topic();
    owner.replace_key();
    owner.edit();
    EXPECT_EQ(bring_list(), "accepted");
    EXPECT_FALSE(mailbox.listens(old));
    EXPECT_TRUE(mailbox.listens(recovery_topic()));
    EXPECT_EQ(mailbox.count(), 2);
  }

  TEST_F(AccountTest, ListWithAWrongRecoveryKeyIsKeptWithoutListeningForRecoveries) {
    owner.add(client_t::make_client("Laptop", laptop()));
    ASSERT_NO_FATAL_FAILURE(join());
    owner.remove("Laptop");
    owner.edit();
    auto spoiled = json::parse(owner.list);
    spoiled["recovery_check"] = std::string(64, '0');
    owner.list = spoiled.dump();
    owner.signature = sign(owner.account_key, "list", owner.list);
    EXPECT_EQ(bring_list(), "accepted") << "a removal must not wait";
    EXPECT_FALSE(is_paired(laptop()));
    EXPECT_EQ(account->status()["problems"], json::array({"recovery"}));
    EXPECT_EQ(mailbox.count(), 1);
  }

  // Attacks

  TEST_F(AccountTest, ChangedCutOrSwappedMessagesDoNothing) {
    ASSERT_NO_FATAL_FAILURE(join());
    owner.add(client_t::make_client("Laptop", laptop()));
    owner.edit();
    const auto envelope = owner.bring_list(now.utc);
    for (std::size_t i = 0; i < envelope.size(); i += i < 80 ? 1 : 97) {
      auto changed = envelope;
      changed[i] = static_cast<char>(changed[i] ^ 1);
      EXPECT_EQ(send(changed), "nothing") << i;
      EXPECT_EQ(send(envelope.substr(0, i)), "nothing") << i;
    }
    EXPECT_FALSE(mailbox.send(recovery_topic(), envelope));
    EXPECT_FALSE(is_paired(laptop()));
    EXPECT_EQ(send(envelope), "accepted") << "none of them used up its identifier";
    EXPECT_EQ(send(envelope), "replay");
  }

  TEST_F(AccountTest, DeeplyNestedListOfAStrangerIsHarmless) {
    ASSERT_NO_FATAL_FAILURE(join());
    owner.private_key = crypto::rand(32);
    owner.key = format::public_key(owner.private_key);
    const auto deep = std::string(30000, '[') + std::string(30000, ']');
    owner.list = R"({"format":1,"version":9,"key":")" + std::string(64, '0') + R"(","recovery_check":")" + std::string(64, '0') + R"(","removed":[],"links":[],"devices":[{"kind":"new","key":")" + std::string(64, '1') + R"(","topic":)" + deep + "}]}";
    EXPECT_EQ(bring_list(), "unknown_sender");
  }

  TEST_F(AccountTest, RemovalIsStoredThoughAnEarlierOneWasNot) {
    nvhttp::test_support::add_client("Laptop", laptop().x509, true);
    owner.add(client_t::make_client("Laptop", laptop()));
    ASSERT_NO_FATAL_FAILURE(join());
    const auto original = std::exchange(config::nvhttp.file_state, directory.string());
    EXPECT_FALSE(nvhttp::unpair_client(nvhttp::find_client(laptop().x509)->uuid));
    config::nvhttp.file_state = original;
    owner.remove("Laptop");
    owner.edit();
    EXPECT_EQ(bring_list(), "accepted");
    nvhttp::test_support::reload_client_state();
    EXPECT_FALSE(is_paired(laptop()));
  }

  TEST_F(AccountTest, HeldBackListsCannotUndoARemoval) {
    ASSERT_NO_FATAL_FAILURE(join());
    owner.add(client_t::make_client("Laptop", laptop()));
    owner.edit();
    const auto held_back = owner.bring_list(now.utc);
    owner.remove("Laptop");
    owner.edit();
    ASSERT_EQ(bring_list(), "accepted");
    EXPECT_TRUE(mailbox.send(host_topic(), held_back));
    EXPECT_FALSE(is_paired(laptop()));
    EXPECT_EQ(account->status()["list_version"], 4);
  }

  TEST_F(AccountTest, RemovedClientLearnsNothingAndChangesNothing) {
    const auto private_key = crypto::rand(32);
    owner.add(client_t::make_client("Laptop", laptop(), private_key));
    ASSERT_NO_FATAL_FAILURE(join());
    auto thief = owner;  // knows words and seed of before
    thief.private_key = private_key;
    owner.remove("Laptop");
    owner.edit();
    ASSERT_EQ(bring_list(), "accepted");

    thief.content["version"] = 50;
    thief.edit();
    for (const auto &envelope : {thief.bring_list(now.utc), thief.request({{"type", "ring"}}, now.utc), thief.request({{"type", "list"}}, now.utc)}) {
      const auto answer = mailbox.send(host_topic(), envelope);
      ASSERT_TRUE(answer);
      const auto text = format::parse(format::open_device(private_key, *answer).text);
      EXPECT_EQ(text["code"], "unknown_sender");
      EXPECT_FALSE(text.contains("list"));
    }
    EXPECT_FALSE(is_paired(laptop()));
    EXPECT_EQ(account->status()["list_version"], 3);
  }

  TEST_F(AccountTest, ConflictingListGetsTheOneOfTheHost) {
    ASSERT_NO_FATAL_FAILURE(join());
    auto other = owner;
    owner.edit();
    ASSERT_EQ(bring_list(), "accepted");
    other.add(client_t::make_client("Laptop", laptop()));
    other.edit();
    const auto envelope = mailbox.send(host_topic(), other.bring_list(now.utc));
    ASSERT_TRUE(envelope);
    const auto answer = read_answer(other.private_key, other.host, other.id, *envelope);
    EXPECT_EQ(answer["code"], "conflict");
    EXPECT_EQ(format::from_base64(answer["list"].get<std::string>(), format::max_list), owner.list);
    EXPECT_FALSE(is_paired(laptop()));
  }

  /**
   * @brief A host in an account, with a stream of a client that was paired by PIN and is in the list.
   */
  struct AccountStreamTest: AccountTest {
    void SetUp() override {
      AccountTest::SetUp();
      original_input = config::input;
      config::input.controller = false;
      auto platform_input = platf::input();
      ASSERT_TRUE(platform_input);
      platf::virtualhid::get_input_context(platform_input) = platf::virtualhid::input_context_t {lvh::BackendKind::fake};
      input::testing::set_platform_input(std::move(platform_input));

      nvhttp::test_support::add_client("Laptop", laptop().x509, true);
      owner.add(client_t::make_client("Laptop", laptop()));
      ASSERT_NO_FATAL_FAILURE(join());
      removed = stream::test_monitor_session(laptop().x509);
      kept = stream::test_monitor_session(owner.credentials.x509);
      rtsp_stream::test_insert_session(removed);
      rtsp_stream::test_insert_session(kept);
      owner.remove("Laptop");
      owner.edit();
    }

    void TearDown() override {
      rtsp_stream::terminate_sessions();
      while (auto task = task_pool.pop()) {
        (*task)->run();
      }
      input::testing::set_platform_input({});
      config::input = original_input;
      AccountTest::TearDown();
    }

    static bool is_running(const std::shared_ptr<stream::session_t> &session) {
      return stream::session::state(*session) == stream::session::state_e::RUNNING;
    }

    std::shared_ptr<stream::session_t> removed;  ///< Stream of the client to remove.
    std::shared_ptr<stream::session_t> kept;  ///< Stream of the other one.

  private:
    config::input_t original_input;
  };

  TEST_F(AccountStreamTest, RemovalEndsTheStream) {
    EXPECT_EQ(bring_list(), "accepted");
    EXPECT_FALSE(is_running(removed));
    EXPECT_TRUE(is_running(kept));
  }

  TEST_F(AccountStreamTest, LeavingEndsTheStreamOfALimitedDevice) {
    ASSERT_TRUE(nvhttp::set_client_access(uuid_of(owner.credentials), level_e::view, std::nullopt));
    account->leave();
    EXPECT_FALSE(is_running(kept));
    EXPECT_TRUE(is_running(removed)) << "the account did not pair it";
  }

  TEST_F(AccountStreamTest, RemovalThatCannotBeSavedEndsTheStreamWithoutAnAnswer) {
    const auto original = std::exchange(config::nvhttp.file_state, directory.string());
    EXPECT_EQ(bring_list(), "nothing");
    EXPECT_FALSE(is_running(removed));
    EXPECT_FALSE(is_paired(laptop()));
    EXPECT_EQ(account->status()["list_version"], 2);

    config::nvhttp.file_state = original;
    EXPECT_EQ(bring_list(), "accepted");
    nvhttp::test_support::reload_client_state();
    EXPECT_FALSE(is_paired(laptop())) << "the first attempt had already taken it out of memory";
    EXPECT_TRUE(is_paired(owner.credentials));
  }
}  // namespace
