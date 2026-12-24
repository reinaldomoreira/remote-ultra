/**
 * @file tests/unit/remote_ultra/test_invite.cpp
 * @brief Test src/remote_ultra/invite.cpp with the shared vectors, and against friends in this process.
 */
// test includes
#include "invite_friend.h"

// standard includes
#include <filesystem>
#include <fstream>

// local includes
#include <src/config.h>
#include <src/nvhttp.h>
#include <src/uuid.h>

namespace {
  using namespace std::literals;
  using namespace account_peers;
  using remote_ultra::access::level_e;
  using remote_ultra::access::make_grant;
  using remote_ultra::invite::invite_t;
  namespace invite = remote_ultra::invite;
  namespace fs = std::filesystem;

  TEST(InviteVectorsTest, HostAnswersAndDecidesAsAgreed) {
    std::ifstream file {std::string {SUNSHINE_SOURCE_DIR} + "/../tooling/account-vectors/invite.json"};
    const auto runs = json::parse(file)["host"];
    ASSERT_FALSE(runs.empty());
    for (const auto &run : runs) {
      const auto at = [](const json &step) {
        const std::chrono::seconds time {step["at"].get<int>()};
        return remote_ultra::access::instant_t {time.count(), std::chrono::steady_clock::time_point {time}};
      };
      invite::link_t link {code_of(run["code"].get<std::string>()), {0, {}}};
      for (const auto &step : run["steps"]) {
        SCOPED_TRACE(run["name"].get<std::string>() + ": " + step["name"].get<std::string>());
        if (step.contains("cancel")) {
          link.cancelled = true;
          continue;
        }
        if (step.contains("number")) {
          const auto number = step["number"].is_null() ? std::string {} : step["number"].get<std::string>();
          EXPECT_EQ(step["expect"], invite::decide(link, at(step), step["id"].get<std::string>(), step["number"].is_null() ? std::nullopt : std::optional<std::string_view> {number}));
          continue;
        }
        try {
          const auto verdict = invite::judge(link, at(step), unhex(step["envelope"]), [&run](const std::string &id) {
            return invite::waiting_t {run["waiting"][id].get<std::string>(), {}};
          });
          EXPECT_EQ(verdict.code, step.value("expect", "an error"));
          if (step.contains("check")) {
            EXPECT_EQ(step["check"], link.requests.at(verdict.id).number);
          }
        } catch (const format::refusal_t &refusal) {
          EXPECT_EQ(refusal.what(), step.value("error", "an answer"));
        }
      }
    }
  }

  /**
   * @brief A host that can make links, with its own state file.
   */
  struct InviteTest: BaseTest {
    void SetUp() override {
      BaseTest::SetUp();
      directory = fs::path {SUNSHINE_TEST_BIN_DIR} / ("invite-" + uuid_util::uuid_t::generate().string());
      ASSERT_TRUE(fs::create_directory(directory));
      original_state_file = std::exchange(config::nvhttp.file_state, (directory / "state.json").string());
      nvhttp::test_support::reset_client_state();
      guard = invite::serve(host);
    }

    void TearDown() override {
      guard.reset();
      host.reset();
      nvhttp::test_support::reset_client_state();
      config::nvhttp.file_state = original_state_file;
      std::error_code ec;
      fs::remove_all(directory, ec);
      BaseTest::TearDown();
    }

    std::string make_link() {
      host->make();
      return host->status()["link"].get<std::string>();
    }

    void pass(std::chrono::seconds time) {
      now.utc += time.count();
      now.monotonic += time;
    }

    std::string ask(friend_t &guest) {
      return guest.read(mailbox.send(guest.topic(), guest.ask()));
    }

    std::string open(friend_t &guest) {
      return guest.read(mailbox.send(guest.topic(), guest.open()));
    }

    /**
     * @brief Ask and open, so that the owner sees the request.
     */
    void arrive(friend_t &guest) {
      ASSERT_EQ(ask(guest), "waiting");
      ASSERT_EQ(open(guest), "waiting");
    }

    /**
     * @brief Let a friend ask and open. Again with another one if this link already gave the number, one time in 10,000.
     */
    friend_t arrived(const std::string &link) {
      for (int i = 0; i < 2; ++i) {
        friend_t guest {link, phone()};
        EXPECT_EQ(ask(guest), "waiting");
        if (open(guest) == "waiting") {
          return guest;
        }
      }
      friend_t last {link, phone()};
      arrive(last);
      return last;
    }

    static bool approve(const friend_t &guest, level_e level = level_e::view, std::int64_t seconds = 7200) {
      return nvhttp::pin(guest.id, guest.number(), "Ana", make_grant(level, seconds));
    }

    static std::string wrong(const friend_t &guest) {
      return guest.number() == "0000" ? "0001" : "0000";
    }

    static const crypto::creds_t &office() {
      static const auto credentials = crypto::gen_creds("Office", 2048);
      return credentials;
    }

    static const crypto::creds_t &phone() {
      static const auto credentials = crypto::gen_creds("Phone", 2048);
      return credentials;
    }

    fs::path directory;  ///< Files of this test.
    remote_ultra::access::instant_t now {1'800'000'000, {}};  ///< The present.
    account_peers::mailbox_t mailbox;  ///< Mailbox.
    int notices = 0;  ///< How often the owner was told that somebody asks.
    std::shared_ptr<invite_t> host = std::make_shared<invite_t>(invite::host_t {
      .certificate = office().x509,
      .name = "Office",
      .page = "https://example.com/invite/",
      .listen = mailbox.functions().listen,
      .notify = [this]() {
        ++notices;
      },
      .now = [this]() {
        return now;
      },
    });
    std::shared_ptr<void> guard;  ///< Keeps the host in use.

  private:
    std::string original_state_file;
  };

  TEST_F(InviteTest, WithoutALinkNobodyIsContacted) {
    EXPECT_EQ(host->status(), json({{"status", true}, {"available", true}}));
    EXPECT_EQ(mailbox.count(), 0);
  }

  TEST_F(InviteTest, LinkHoldsThePageAndTheAddress) {
    const auto link = make_link();
    EXPECT_TRUE(link.starts_with("https://example.com/invite/#A")) << link;
    EXPECT_EQ(link.size(), "https://example.com/invite/#"sv.size() + 44);
    EXPECT_TRUE(mailbox.listens(friend_t {link, phone()}.topic()));
    EXPECT_EQ(host->status()["expires_in"], 24 * 60 * 60);
    EXPECT_EQ(host->status()["connected"], true);
  }

  TEST_F(InviteTest, SecondLinkIsRefusedWhileThereIsOne) {
    const auto link = make_link();
    EXPECT_THROW(host->make(), format::refusal_t);
    EXPECT_EQ(host->status()["link"], link);
  }

  TEST_F(InviteTest, CertificateThatIsNotReadableMakesNoLink) {
    const invite::host_t other {.certificate = "none", .listen = mailbox.functions().listen, .now = remote_ultra::access::now};
    invite_t without {other};
    EXPECT_THROW(without.make(), format::refusal_t);
    EXPECT_EQ(mailbox.count(), 0);
  }

  TEST_F(InviteTest, RequestIsShownOnceItIsOpened) {
    friend_t guest {make_link(), phone(), "Phone of Ana"};
    ASSERT_EQ(ask(guest), "waiting");
    EXPECT_TRUE(nvhttp::get_pending_pairings().empty());
    EXPECT_EQ(notices, 0);
    ASSERT_EQ(open(guest), "waiting");
    ASSERT_EQ(open(guest), "waiting");
    EXPECT_EQ(notices, 1);
    const auto pending = nvhttp::get_pending_pairings();
    ASSERT_EQ(pending.size(), 1);
    EXPECT_EQ(pending.front().id, guest.id);
    EXPECT_EQ(pending.front().name, "Phone of Ana");
    EXPECT_TRUE(pending.front().invitation);
    EXPECT_FALSE(pending.front().paired_as);
  }

  TEST_F(InviteTest, CertificateOfTheHostComesOnlyWithTheApproval) {
    friend_t guest {make_link(), phone()};
    ASSERT_NO_FATAL_FAILURE(arrive(guest));
    EXPECT_FALSE(guest.answer.contains("certificate"));
    EXPECT_FALSE(guest.answer.contains("salt"));
    ASSERT_TRUE(approve(guest));
    ASSERT_EQ(open(guest), "approved");
    const auto certificate = format::from_base64(guest.answer["certificate"].get<std::string>(), format::max_certificate).value();
    EXPECT_EQ(certificate, client_t::der_of(office()));
    EXPECT_EQ(json::parse(guest.waiting)["host"], format::to_hex(format::invite_host(unhex(guest.answer["salt"]), certificate)));
    EXPECT_EQ(guest.answer["name"], "Office");
    EXPECT_TRUE(guest.answer["addresses"].is_array());
    EXPECT_TRUE(guest.answer["network"].is_string());
  }

  TEST_F(InviteTest, RightNumberPairsWithTheChosenAccessAndEnd) {
    friend_t guest {make_link(), phone()};
    ASSERT_NO_FATAL_FAILURE(arrive(guest));
    const auto grant = make_grant(level_e::gamepad, 3600);
    EXPECT_TRUE(nvhttp::pin(guest.id, guest.number(), "Ana", grant));
    const auto client = nvhttp::find_client(phone().x509);
    ASSERT_TRUE(client);
    EXPECT_EQ(client->name, "Ana");
    EXPECT_EQ(client->grant.level, level_e::gamepad);
    EXPECT_EQ(client->grant.expires_at, grant.expires_at);
    EXPECT_TRUE(nvhttp::is_client_allowed(phone().x509));
    EXPECT_TRUE(nvhttp::get_pending_pairings().empty());
    nvhttp::test_support::reload_client_state();
    EXPECT_TRUE(nvhttp::is_client_allowed(phone().x509)) << "it is saved";
  }

  TEST_F(InviteTest, WrongNumberEndsOnlyThatRequest) {
    const auto link = make_link();
    auto guest = arrived(link);
    auto other = arrived(link);
    EXPECT_FALSE(nvhttp::pin(guest.id, wrong(guest), "Ana", make_grant(level_e::view, 0)));
    EXPECT_FALSE(approve(guest)) << "the right one is too late";
    EXPECT_EQ(open(guest), "refused");
    EXPECT_FALSE(nvhttp::find_client(phone().x509));
    EXPECT_EQ(open(other), "waiting");
    EXPECT_TRUE(approve(other));
  }

  TEST_F(InviteTest, RejectedRequestIsRefused) {
    friend_t guest {make_link(), phone()};
    ASSERT_NO_FATAL_FAILURE(arrive(guest));
    EXPECT_TRUE(nvhttp::cancel_pairing(guest.id));
    EXPECT_FALSE(nvhttp::cancel_pairing(guest.id));
    EXPECT_EQ(open(guest), "refused");
    EXPECT_FALSE(nvhttp::find_client(phone().x509));
  }

  TEST_F(InviteTest, ApprovalWithoutAChoiceLeavesTheRequestWaiting) {
    friend_t guest {make_link(), phone()};
    ASSERT_NO_FATAL_FAILURE(arrive(guest));
    EXPECT_FALSE(nvhttp::pin(guest.id, guest.number(), "Ana"));
    EXPECT_FALSE(nvhttp::find_client(phone().x509));
    EXPECT_EQ(open(guest), "waiting");
    EXPECT_TRUE(approve(guest));
  }

  TEST_F(InviteTest, RequestEndsAfterFiveMinutes) {
    friend_t guest {make_link(), phone()};
    ASSERT_NO_FATAL_FAILURE(arrive(guest));
    pass(299s);
    EXPECT_EQ(open(guest), "waiting");
    pass(1s);
    EXPECT_TRUE(nvhttp::get_pending_pairings().empty());
    EXPECT_FALSE(approve(guest));
    EXPECT_EQ(open(guest), "refused");
  }

  TEST_F(InviteTest, LinkEndsAfterADayAndTheHostStopsListening) {
    const auto code = host->make();
    pass(24h - 1s);
    EXPECT_TRUE(host->is_needed(code));
    pass(1s);
    EXPECT_FALSE(host->is_needed(code));
    EXPECT_FALSE(host->status().contains("link"));
    EXPECT_EQ(mailbox.count(), 0);
  }

  TEST_F(InviteTest, LinkEndsThoughOneClockStoodStill) {
    auto code = host->make();
    now.utc += 24 * 60 * 60;
    EXPECT_FALSE(host->is_needed(code)) << "the computer slept";
    code = host->make();
    now.utc -= 48 * 60 * 60;
    now.monotonic += 24h;
    EXPECT_FALSE(host->is_needed(code)) << "somebody set the clock back";
  }

  TEST_F(InviteTest, FifthRequestIsBusyAndPinRequestsHaveTheirOwnPlaces) {
    const auto link = make_link();
    for (int i = 0; i < 4; ++i) {
      friend_t guest {link, phone()};
      EXPECT_EQ(ask(guest), "waiting");
    }
    friend_t fifth {link, phone()};
    EXPECT_EQ(ask(fifth), "busy");

    nvhttp::pair_session_t session;
    session.client.uniqueID = "local";
    session.async_insert_pin.address = "192.0.2.30";
    std::string id;
    EXPECT_EQ(nvhttp::insert_pair_session(std::move(session), id), nvhttp::pair_session_insert_e::ADDED);
    EXPECT_TRUE(nvhttp::cancel_pairing(id));
    pass(300s);
    EXPECT_EQ(ask(fifth), "waiting");
  }

  TEST_F(InviteTest, CancelledLinkStopsAtOnceAndKeepsWhoWasApproved) {
    const auto link = make_link();
    friend_t guest {link, phone()};
    ASSERT_NO_FATAL_FAILURE(arrive(guest));
    ASSERT_TRUE(approve(guest));
    pass(120s);
    const auto waiting = arrived(link);
    host->cancel();
    EXPECT_EQ(mailbox.count(), 0);
    EXPECT_FALSE(host->status().contains("link"));
    EXPECT_TRUE(nvhttp::get_pending_pairings().empty());
    EXPECT_FALSE(approve(waiting));
    EXPECT_TRUE(nvhttp::is_client_allowed(phone().x509));
  }

  TEST_F(InviteTest, ApprovalCanBeFetchedForTwoMinutesAfterCancelling) {
    const auto code = host->make();
    friend_t guest {host->status()["link"].get<std::string>(), phone()};
    ASSERT_NO_FATAL_FAILURE(arrive(guest));
    ASSERT_TRUE(approve(guest));
    host->cancel();
    EXPECT_FALSE(host->status().contains("link"));
    EXPECT_TRUE(host->is_needed(code));
    friend_t late {"#" + format::invite_text(code), phone()};
    EXPECT_EQ(ask(late), "refused");
    pass(119s);
    EXPECT_EQ(open(guest), "approved");
    pass(1s);
    EXPECT_FALSE(host->is_needed(code));
    EXPECT_EQ(mailbox.count(), 0);
  }

  TEST_F(InviteTest, NewLinkEndsTheOldOneAtOnce) {
    friend_t guest {make_link(), phone()};
    ASSERT_NO_FATAL_FAILURE(arrive(guest));
    ASSERT_TRUE(approve(guest));
    host->cancel();
    make_link();
    EXPECT_EQ(mailbox.count(), 1);
    EXPECT_EQ(open(guest), "nothing");
  }

  TEST_F(InviteTest, RemovedGuestCanAskAgain) {
    const auto link = make_link();
    friend_t guest {link, phone()};
    ASSERT_NO_FATAL_FAILURE(arrive(guest));
    ASSERT_TRUE(approve(guest));
    ASSERT_TRUE(nvhttp::unpair_client(nvhttp::find_client(phone().x509)->uuid));
    EXPECT_FALSE(nvhttp::is_client_allowed(phone().x509));
    const auto again = arrived(link);
    EXPECT_FALSE(nvhttp::is_client_allowed(phone().x509)) << "asking gives nothing";
    EXPECT_TRUE(approve(again));
    EXPECT_TRUE(nvhttp::is_client_allowed(phone().x509));
  }

  TEST_F(InviteTest, ApprovalReplacesADeviceThatIsPairedAlready) {
    nvhttp::test_support::add_client("Old name", phone().x509, true);
    friend_t guest {make_link(), phone()};
    ASSERT_NO_FATAL_FAILURE(arrive(guest));
    EXPECT_EQ(nvhttp::get_pending_pairings().at(0).paired_as, "Old name");
    ASSERT_TRUE(approve(guest));
    EXPECT_EQ(nvhttp::get_all_clients().size(), 1);
    EXPECT_EQ(nvhttp::find_client(phone().x509)->name, "Ana");
    EXPECT_EQ(nvhttp::find_client(phone().x509)->grant.level, level_e::view);
  }

  TEST_F(InviteTest, PairedDeviceWithoutANameIsAnnouncedToo) {
    nvhttp::test_support::add_client("", phone().x509, true);
    friend_t guest {make_link(), phone()};
    ASSERT_NO_FATAL_FAILURE(arrive(guest));
    EXPECT_EQ(nvhttp::get_pending_pairings().at(0).paired_as, "");
  }

  TEST_F(InviteTest, ApprovalThatCannotBeSavedChangesNothing) {
    nvhttp::test_support::add_client("Old name", phone().x509, true);
    friend_t guest {make_link(), phone()};
    ASSERT_NO_FATAL_FAILURE(arrive(guest));
    const auto original = std::exchange(config::nvhttp.file_state, directory.string());
    EXPECT_FALSE(approve(guest));
    config::nvhttp.file_state = original;
    EXPECT_EQ(open(guest), "refused");
    ASSERT_EQ(nvhttp::get_all_clients().size(), 1);
    EXPECT_EQ(nvhttp::find_client(phone().x509)->name, "Old name");
    EXPECT_EQ(nvhttp::find_client(phone().x509)->grant.level, level_e::full);
    EXPECT_TRUE(nvhttp::is_client_allowed(phone().x509));
  }

  TEST_F(InviteTest, MessagesOfStrangersGetNoAnswer) {
    friend_t guest {make_link(), phone()};
    auto changed = guest.ask();
    changed.back() = static_cast<char>(changed.back() ^ 1);
    EXPECT_FALSE(mailbox.send(guest.topic(), changed));
    EXPECT_FALSE(mailbox.send(guest.topic(), ""));
    EXPECT_FALSE(mailbox.send(guest.topic(), guest.ask() + std::string(format::max_invite, '\0')));
    EXPECT_EQ(ask(guest), "waiting");
  }
}  // namespace
