/**
 * @file tests/unit/remote_ultra/test_pairing_dialog.cpp
 * @brief Test src/remote_ultra/pairing_dialog.cpp
 */
// test includes
#include "invite_friend.h"

#if defined(SUNSHINE_TRAY) && SUNSHINE_TRAY >= 1

  // standard includes
  #include <algorithm>
  #include <array>
  #include <chrono>
  #include <cstdio>
  #include <cstdlib>
  #include <format>
  #include <functional>
  #include <future>
  #include <sstream>
  #include <thread>

  // lib includes
  #include <boost/property_tree/xml_parser.hpp>
  #include <Simple-Web-Server/client_http.hpp>
  #include <Simple-Web-Server/server_http.hpp>

  // local includes
  #include <src/config.h>
  #include <src/crypto.h>
  #include <src/remote_ultra/pairing_dialog.h>

  // lib includes, after the others because Qt defines macros such as `emit` and `slots`
  #include <QApplication>
  #include <QComboBox>
  #include <QDialog>
  #include <QLabel>
  #include <QLineEdit>
  #include <QPushButton>
  #include <QTimer>
  #include <QTreeWidget>

using namespace remote_ultra::pairing;

namespace {
  /**
   * @brief Add a pairing request.
   *
   * @param unique_id Identifier sent by the client.
   * @param name Device name sent by the client.
   * @return Approval identifier of the request.
   */
  std::string add_request(const std::string &unique_id, const std::string &name = "Laptop") {
    nvhttp::pair_session_t session;
    session.client.uniqueID = unique_id;
    session.async_insert_pin.salt = "ff5dc6eda99339a8a0793e216c4257c4";
    session.async_insert_pin.device_name = name;
    session.async_insert_pin.address = "192.0.2.30";
    std::string id;
    EXPECT_EQ(nvhttp::insert_pair_session(std::move(session), id), nvhttp::pair_session_insert_e::ADDED);
    return id;
  }

  /**
   * @brief The visible pairing window and its controls.
   */
  struct window_t {
    std::unique_ptr<QDialog> dialog;
    QTreeWidget *requests = dialog->findChild<QTreeWidget *>("requests");
    QLineEdit *pin = dialog->findChild<QLineEdit *>("pin");
    QPushButton *pair = dialog->findChild<QPushButton *>("pair");
    QPushButton *reject = dialog->findChild<QPushButton *>("reject");
    QComboBox *who = dialog->findChild<QComboBox *>("who");
    QComboBox *level = dialog->findChild<QComboBox *>("level");
    QComboBox *duration = dialog->findChild<QComboBox *>("duration");
    QLabel *warning = dialog->findChild<QLabel *>("warning");
    QLabel *status = dialog->findChild<QLabel *>("status");
    QTimer *timer = dialog->findChild<QTimer *>(QString(), Qt::FindDirectChildrenOnly);

    explicit window_t(std::function<bool()> is_streaming = []() {
      return false;
    }):
        dialog {make_dialog(std::move(is_streaming))} {
      dialog->show();
      // Tests refresh by hand, so that no result depends on the clock.
      timer->stop();
    }

    /**
     * @brief Do what the timer does every second.
     */
    void refresh() const {
      QMetaObject::invokeMethod(timer, "timeout");
    }

    /**
     * @brief Type a PIN and say that the device is the user's own.
     *
     * @param typed_pin PIN to type.
     */
    void answer(const char *typed_pin) const {
      pin->setText(typed_pin);
      who->setCurrentIndex(1);
    }

    /**
     * @brief Select a request as the user would.
     *
     * @param id Approval identifier of the request.
     */
    void choose(const std::string &id) const {
      for (int row = 0; row < requests->topLevelItemCount(); ++row) {
        if (auto *item = requests->topLevelItem(row); item->data(0, Qt::UserRole).toString().toStdString() == id) {
          requests->setCurrentItem(item);
          return;
        }
      }
      ADD_FAILURE() << "No such request on screen";
    }
  };

  constexpr auto client_pin = "1234";  ///< PIN shown by the client in pair_with_client().

  /**
   * @brief Pair as a Moonlight client that knows its PIN.
   *
   * @param port Port of the host.
   */
  void run_client(const unsigned short port) {
    const std::string salt = "ff5dc6eda99339a8a0793e216c4257c4";
    const auto credentials = crypto::gen_creds("Client", 2048);
    crypto::cipher::ecb_t cipher {crypto::gen_aes_key(util::from_hex<std::array<uint8_t, 16>>(salt, true), client_pin), false};
    SimpleWeb::Client<SimpleWeb::HTTP> client {std::format("127.0.0.1:{}", port)};
    const auto request = [&client](const std::string &query) {
      std::istringstream body {client.request("GET", "/pair?uniqueid=client&" + query)->content.string()};
      boost::property_tree::ptree tree;
      boost::property_tree::read_xml(body, tree);
      return tree;
    };
    const auto encrypt = [&cipher](const std::string &plaintext) {
      std::vector<uint8_t> encrypted;
      cipher.encrypt(plaintext, encrypted);
      return util::hex_vec(encrypted, true);
    };

    request(std::format("phrase=getservercert&devicename=Laptop&salt={}&clientcert={}", salt, util::hex_vec(credentials.x509, true)));
    const auto challenge = request("clientchallenge=" + encrypt(crypto::rand(16)));
    std::vector<uint8_t> answer;
    cipher.decrypt(util::from_hex_vec(challenge.get<std::string>("root.challengeresponse"), true), answer);
    ASSERT_EQ(answer.size(), 48);

    const auto certificate = crypto::x509(credentials.x509);
    const auto secret = crypto::rand(16);
    std::string proof {answer.begin() + 32, answer.end()};
    proof += crypto::signature(certificate);
    proof += secret;
    const auto hash = crypto::hash(proof);
    request("serverchallengeresp=" + encrypt({hash.begin(), hash.end()}));

    const auto sign = crypto::sign256(crypto::pkey(credentials.pkey), secret);
    request("clientpairingsecret=" + util::hex_vec(secret + std::string {sign.begin(), sign.end()}, true));
  }

  /**
   * @brief Type a PIN for a client that completes the real handshake.
   *
   * @param typed_pin PIN typed in the window.
   * @param who Entry chosen for whose device it is.
   * @return Result shown by the window.
   */
  QString pair_with_client(const char *typed_pin, const int who = 1) {
    config::sunshine.flags[config::flag::FRESH_STATE] = true;  // Never write the paired client to disk.
    nvhttp::test_support::reset_client_state();
    const auto host = crypto::gen_creds("Host", 2048);
    nvhttp::setup(host.pkey, host.x509);

    SimpleWeb::Server<SimpleWeb::HTTP> server;
    server.config.port = 0;
    server.config.address = "127.0.0.1";
    server.resource["^/pair$"]["GET"] = nvhttp::test_support::pair_http;
    std::promise<unsigned short> port;
    std::jthread server_thread {[&server, &port]() {
      server.start([&port](const unsigned short assigned) {
        port.set_value(assigned);
      });
    }};
    std::jthread client_thread {run_client, port.get_future().get()};

    const window_t window;
    while (window.requests->topLevelItemCount() == 0) {
      window.refresh();
      std::this_thread::yield();
    }
    window.answer(typed_pin);
    window.who->setCurrentIndex(who);
    window.pair->click();
    while (!window.pin->isEnabled()) {
      QCoreApplication::processEvents(QEventLoop::WaitForMoreEvents);
    }
    client_thread.join();
    server.stop();
    return window.status->text();
  }

  /**
   * @brief Run a test body with an offscreen QApplication, then end the process.
   *
   * A process holds a single QApplication and the tray tests need a real one, so this runs in a death test's child.
   *
   * @param body Test body.
   */
  [[noreturn]] void run_offscreen(const std::function<void()> &body) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    static int argc = 1;
    static char name[] = "test_sunshine";
    static char *argv[] = {name, nullptr};
    new QApplication(argc, argv);
    if (QApplication::platformName() != QStringLiteral("offscreen")) {
      std::_Exit(2);
    }
    body();
    std::fflush(nullptr);
    std::_Exit(testing::Test::HasFailure() ? 1 : 0);
  }

  /**
   * @brief Fixture for tests of the window itself.
   */
  class PairingDialogTest: public testing::Test {
  protected:
    void SetUp() override {
      GTEST_FLAG_SET(death_test_style, "threadsafe");
    }

    void TearDown() override {
      GTEST_FLAG_SET(death_test_style, saved_style_);
    }

    static void expect_passes(const std::function<void()> &body) {
      EXPECT_EXIT(run_offscreen(body), testing::ExitedWithCode(0), "");
    }

  private:
    std::string saved_style_ = GTEST_FLAG_GET(death_test_style);
  };

  /**
   * @brief Build a list of requests.
   *
   * @param ids Approval identifiers.
   * @return Requests with those identifiers.
   */
  std::vector<nvhttp::pending_pairing_t> requests_of(const std::initializer_list<const char *> ids) {
    std::vector<nvhttp::pending_pairing_t> requests;
    for (const auto *id : ids) {
      requests.push_back({id, "Laptop", "192.0.2.30"});
    }
    return requests;
  }
}  // namespace

TEST(PairingSelectionTest, NoRequestSelectsNothing) {
  EXPECT_EQ(select_request({}, "", true), "");
}

TEST(PairingSelectionTest, SingleRequestIsPreselected) {
  EXPECT_EQ(select_request(requests_of({"a"}), "", true), "a");
}

TEST(PairingSelectionTest, SeveralRequestsSelectNothing) {
  EXPECT_EQ(select_request(requests_of({"a", "b"}), "", true), "");
}

TEST(PairingSelectionTest, ChosenRequestStaysSelected) {
  EXPECT_EQ(select_request(requests_of({"a", "b"}), "b", true), "b");
}

TEST(PairingSelectionTest, ChosenRequestThatLeftIsNotReplacedAmongSeveral) {
  EXPECT_EQ(select_request(requests_of({"a", "b"}), "c", true), "");
}

TEST(PairingSelectionTest, LoneRequestIsNotSelectedAfterAnotherWas) {
  EXPECT_EQ(select_request(requests_of({"a"}), "", false), "");
}

TEST(PairingNameTest, OrdinaryNameIsKept) {
  EXPECT_EQ(display_name("Jos\xC3\xA9's laptop"), "Jos\xC3\xA9's laptop");
}

TEST(PairingNameTest, ControlAndDirectionCharactersAreRemoved) {
  EXPECT_EQ(display_name("a\r\nb\x1B[31m\xE2\x80\xAEx\xE2\x80\x8By"), "ab[31mxy");
}

TEST(PairingNameTest, LongNameIsTruncated) {
  EXPECT_EQ(display_name(std::string(5000, 'x')), std::string(40, 'x'));
}

TEST(PairingNameTest, LongestNameCanBeStored) {
  std::string name;
  for (int i = 0; i < 100; ++i) {
    name += "\xE4\xB8\xAD";
  }
  EXPECT_TRUE(nvhttp::is_valid_pairing_name(display_name(name)));
}

TEST(PairingNameTest, InvisibleNameGetsAPlaceholder) {
  EXPECT_EQ(display_name(""), "Unnamed device");
  EXPECT_EQ(display_name(" \xE2\x80\x8B\t"), "Unnamed device");
}

TEST(PairingNameTest, InvalidUtf8StaysStorable) {
  EXPECT_TRUE(nvhttp::is_valid_pairing_name(display_name(std::string(200, '\xFF'))));
}

TEST_F(PairingDialogTest, PairNeedsFourDigits) {
  expect_passes([]() {
    add_request("a");
    const window_t window;
    window.answer("123");
    EXPECT_FALSE(window.pair->isEnabled());
    window.answer("1234");
    EXPECT_TRUE(window.pair->isEnabled());
  });
}

TEST_F(PairingDialogTest, PairNeedsToKnowWhoseDeviceItIs) {
  expect_passes([]() {
    add_request("a");
    const window_t window;
    window.pin->setText("1234");
    EXPECT_FALSE(window.pair->isEnabled());
    window.who->setCurrentIndex(2);
    EXPECT_TRUE(window.pair->isEnabled());
  });
}

TEST_F(PairingDialogTest, GuestStartsWithViewOnlyForTwoHours) {
  expect_passes([]() {
    add_request("a");
    const window_t window;
    window.who->setCurrentIndex(2);
    EXPECT_EQ(window.level->currentText().toStdString(), "View only");
    EXPECT_EQ(window.duration->currentData().toInt(), 7200);
    EXPECT_FALSE(window.warning->isVisible());
  });
}

TEST_F(PairingDialogTest, MoreThanViewingShowsAWarning) {
  expect_passes([]() {
    add_request("a");
    const window_t window;
    window.who->setCurrentIndex(2);
    window.level->setCurrentIndex(window.level->count() - 1);
    EXPECT_TRUE(window.warning->isVisible());
    EXPECT_TRUE(window.warning->text().contains("approving other devices"));
  });
}

TEST_F(PairingDialogTest, AnotherRequestAsksAgainWhoseDeviceItIs) {
  expect_passes([]() {
    const auto first = add_request("a");
    const auto second = add_request("b");
    const window_t window;
    window.choose(first);
    window.who->setCurrentIndex(1);
    window.choose(second);
    EXPECT_EQ(window.who->currentIndex(), 0);
  });
}

TEST_F(PairingDialogTest, MarkupInTheNameIsShownAsText) {
  expect_passes([]() {
    add_request("a", "<b>PC</b>");
    const window_t window;
    ASSERT_EQ(window.requests->topLevelItemCount(), 1);
    EXPECT_EQ(window.requests->topLevelItem(0)->text(0).toStdString(), "<b>PC</b>");
    EXPECT_EQ(window.requests->topLevelItem(0)->text(1).toStdString(), "192.0.2.30");
    EXPECT_EQ(window.status->textFormat(), Qt::PlainText);
  });
}

TEST_F(PairingDialogTest, SecondRequestRemovesThePreselection) {
  expect_passes([]() {
    add_request("a");
    const window_t window;
    window.answer("1234");
    ASSERT_TRUE(window.pair->isEnabled());
    add_request("b");
    window.refresh();
    EXPECT_TRUE(window.requests->selectedItems().isEmpty());
    EXPECT_FALSE(window.pair->isEnabled());
    EXPECT_FALSE(window.reject->isEnabled());
  });
}

TEST_F(PairingDialogTest, EndedRequestIsNotReplacedByAnother) {
  expect_passes([]() {
    const auto first = add_request("a");
    const window_t window;
    window.answer("1234");
    ASSERT_TRUE(window.pair->isEnabled());
    nvhttp::cancel_pairing(first);
    add_request("b");
    window.refresh();
    EXPECT_EQ(window.requests->topLevelItemCount(), 1);
    EXPECT_TRUE(window.requests->selectedItems().isEmpty());
    EXPECT_TRUE(window.pin->text().isEmpty());
  });
}

TEST_F(PairingDialogTest, ReopenedWindowPreselectsALoneRequest) {
  expect_passes([]() {
    const auto first = add_request("a");
    const window_t window;
    nvhttp::cancel_pairing(first);
    add_request("b");
    window.refresh();
    window.dialog->close();
    window.dialog->show();
    EXPECT_EQ(window.requests->selectedItems().size(), 1);
  });
}

TEST_F(PairingDialogTest, StreamBlocksPairing) {
  expect_passes([]() {
    add_request("a");
    const window_t window {[]() {
      return true;
    }};
    window.answer("1234");
    EXPECT_FALSE(window.pin->isEnabled());
    EXPECT_FALSE(window.pair->isEnabled());
    EXPECT_TRUE(window.status->text().contains("End the stream"));
  });
}

TEST_F(PairingDialogTest, StreamThatStartedSinceTheLastRefreshBlocksPairing) {
  expect_passes([]() {
    add_request("a");
    bool streaming = false;
    const window_t window {[&streaming]() {
      return streaming;
    }};
    window.answer("1234");
    ASSERT_TRUE(window.pair->isEnabled());
    streaming = true;
    window.pair->click();
    EXPECT_EQ(nvhttp::get_pending_pairings().size(), 1);
    EXPECT_TRUE(window.pin->text().isEmpty());
    EXPECT_TRUE(window.status->text().contains("End the stream"));
  });
}

TEST_F(PairingDialogTest, PairingIsPossibleAgainAfterTheStream) {
  expect_passes([]() {
    add_request("a");
    bool streaming = true;
    const window_t window {[&streaming]() {
      return streaming;
    }};
    streaming = false;
    window.refresh();
    window.answer("1234");
    EXPECT_TRUE(window.pair->isEnabled());
    EXPECT_TRUE(window.status->text().isEmpty());
  });
}

TEST_F(PairingDialogTest, WrongPinDoesNotPair) {
  expect_passes([]() {
    EXPECT_TRUE(pair_with_client("0000").startsWith("Not paired"));
    EXPECT_TRUE(nvhttp::get_pending_pairings().empty());
    EXPECT_TRUE(nvhttp::get_all_clients().empty());
  });
}

TEST_F(PairingDialogTest, RightPinPairs) {
  expect_passes([]() {
    EXPECT_EQ(pair_with_client(client_pin).toStdString(), "Laptop is paired.");
    ASSERT_EQ(nvhttp::get_all_clients().size(), 1);
    EXPECT_EQ(nvhttp::get_all_clients().front()["access"], "full");
  });
}

TEST_F(PairingDialogTest, GuestIsPairedWithTheChosenAccess) {
  expect_passes([]() {
    pair_with_client(client_pin, 2);
    ASSERT_EQ(nvhttp::get_all_clients().size(), 1);
    const auto guest = nvhttp::get_all_clients().front();
    EXPECT_EQ(guest["access"], "view");
    EXPECT_GT(guest["expires_at"], 0);
  });
}

TEST_F(PairingDialogTest, WhoComesThroughALinkIsAlwaysAGuest) {
  expect_passes([]() {
    config::sunshine.flags[config::flag::FRESH_STATE] = true;  // Never write the paired client to disk.
    const auto credentials = crypto::gen_creds("Office", 2048);
    account_peers::mailbox_t mailbox;
    const auto invite = std::make_shared<remote_ultra::invite::invite_t>(remote_ultra::invite::host_t {
      .certificate = credentials.x509,
      .name = "Office",
      .page = "https://example.com/invite/",
      .listen = mailbox.functions().listen,
      .notify = []() {},
    });
    const auto guard = remote_ultra::invite::serve(invite);
    invite->make();
    account_peers::friend_t guest {invite->status()["link"].get<std::string>(), credentials};
    ASSERT_EQ(guest.read(mailbox.send(guest.topic(), guest.ask())), "waiting");
    ASSERT_EQ(guest.read(mailbox.send(guest.topic(), guest.open())), "waiting");
    nvhttp::test_support::add_client("Laptop of Ana", credentials.x509, true);
    const auto local = add_request("a");

    const window_t window;
    ASSERT_EQ(window.requests->topLevelItemCount(), 2);
    EXPECT_EQ(window.requests->topLevelItem(1)->text(1).toStdString(), "Invitation link");
    window.choose(guest.id);
    EXPECT_EQ(window.who->currentIndex(), 2);
    EXPECT_FALSE(window.who->isEnabled());
    auto *const paired_as = window.dialog->findChild<QLabel *>("paired_as");
    EXPECT_TRUE(paired_as->isVisible());
    EXPECT_TRUE(paired_as->text().contains("Laptop of Ana"));
    auto *const help = window.dialog->findChild<QLabel *>("help");
    EXPECT_TRUE(help->text().contains("best in a call"));
    window.pin->setText("1234");
    EXPECT_TRUE(window.pair->isEnabled());

    window.choose(local);
    EXPECT_EQ(window.who->currentIndex(), 0);
    EXPECT_TRUE(window.who->isEnabled());
    EXPECT_FALSE(paired_as->isVisible());
    EXPECT_TRUE(help->text().contains("check the address"));
  });
}

TEST_F(PairingDialogTest, RejectCancelsOnlyTheChosenRequest) {
  expect_passes([]() {
    const auto kept = add_request("a");
    const auto rejected = add_request("b");
    const window_t window;
    window.choose(rejected);
    window.reject->click();
    const auto pending = nvhttp::get_pending_pairings();
    ASSERT_EQ(pending.size(), 1);
    EXPECT_EQ(pending.front().id, kept);
  });
}

TEST_F(PairingDialogTest, RequestThatExpiresWhileOpenDisappears) {
  expect_passes([]() {
    add_request("a");
    const window_t window;
    window.answer("1234");
    nvhttp::expire_pair_sessions(std::chrono::steady_clock::time_point::max());
    window.refresh();
    EXPECT_EQ(window.requests->topLevelItemCount(), 0);
    EXPECT_FALSE(window.pair->isEnabled());
  });
}

TEST_F(PairingDialogTest, ClosingKeepsTheEventLoopRunning) {
  expect_passes([]() {
    const window_t window;
    QMetaObject::invokeMethod(
      qApp,
      [&window]() {
        window.dialog->close();
        // A quit caused by closing would be handled first and end the loop with 0.
        QMetaObject::invokeMethod(
          qApp,
          []() {
            QCoreApplication::exit(42);
          },
          Qt::QueuedConnection
        );
      },
      Qt::QueuedConnection
    );
    EXPECT_EQ(QApplication::exec(), 42);
  });
}

TEST_F(PairingDialogTest, OpeningTwiceShowsOneWindow) {
  expect_passes([]() {
    open_pairing_dialog();
    open_pairing_dialog();
    EXPECT_EQ(std::ranges::count_if(QApplication::topLevelWidgets(), &QWidget::isVisible), 1);
  });
}

#endif
